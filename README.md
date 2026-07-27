# SimpleMail

A command-line email system built from scratch in C using POSIX TCP sockets.
Implements two custom application-layer protocols — **SMTP2** (for sending)
and **SMP** (for retrieval with challenge-response auth) — over TCP, with a
single-threaded concurrent server driven by `select()`.

Built for CS39006 Computer Network Lab, IIT Kharagpur. The full problem
statement is in [`ProblemStatement.pdf`](ProblemStatement.pdf).

---

## Architecture

┌──────────┐ ┌──────────────┐
│ │──── SMTP2 (MODE SEND) ──────────▶│ │
│ smclient │ TCP connection │ smserver │──▶ mailboxes/<user>/<id>.txt
│ │◀─── SMP (MODE RECV) ────────────│ │
└──────────┘ + DJB2 challenge-response └──────────────┘

The system has two programs:

- **smserver** — listens on a single TCP port, multiplexes clients using
  `select()` with per-client state machines, stores mail as flat files on disk.
- **smclient** — interactive CLI that opens a fresh TCP connection for each
  operation (send or receive), handles the protocol dialogue transparently so
  the user never sees raw commands.

Both protocols are text-based, use `\r\n` line terminators, and use `.` on a
line by itself as the multi-line content terminator (same convention as real
SMTP/POP3).

---

## What the spec requires and how it's implemented

### 1. Concurrent connection handling

The spec requires the server to handle multiple clients simultaneously using
`select()` or `poll()`. The server uses a **single-threaded event loop** with
`select()` — no threads, no `fork()`.

- `select()` monitors all active file descriptors with a 1-second timeout.
- Each client is tracked by a `ClientState` struct indexed by its fd
  (`clients[fd]`).
- Incoming bytes accumulate in a per-client buffer (`client_buffers[fd]`).
  Commands are dispatched only when a complete `\r\n`-terminated line is found,
  which correctly handles TCP partial reads and coalesced segments.
- The 1-second timeout also drives the **30-second mode-selection timeout** —
  if a client doesn't send `MODE SEND` or `MODE RECV` within 30 seconds, the
  server drops it.

### 2. SMTP2 — the sending protocol

No authentication is needed to send. The protocol enforces a strict command
sequence via a per-client state machine:

STATE_SMTP_FROM → STATE_SMTP_TO → STATE_SMTP_SUB → STATE_SMTP_BODY → STATE_SMTP_RECEIVING_BODY

Any command arriving out of order gets `ERR Bad sequence`. The state transitions
are:

- `FROM <display_name>` — accepts any free-form string as the sender name.
- `TO <username>` — checked against the in-memory user registry. Duplicates are
  accepted protocol-wise (`OK Recipient accepted`) but internally deduplicated
  so mail is stored only once per recipient.
- `SUB <subject>` — empty subjects are stored as `(no subject)`.
- `BODY` — rejected with `ERR No valid recipients` if no TO succeeded.
  Otherwise transitions to body-receiving mode.
- Body lines accumulate in a 65536-byte buffer. If the limit is exceeded, the
  server sends `ERR Body too large`, sets a discard sentinel (`body[0] = 0x01`),
  and silently consumes all remaining lines until the dot-terminator — then
  resets state without writing anything.
- On the dot-terminator, the server writes one `<id>.txt` file per recipient
  into `mailboxes/<username>/` with headers (From, To, Subject, Date) separated
  from the body by `---`.

After delivery, the client can start a new `FROM` or `QUIT`.

### 3. SMP — the retrieval protocol

Requires authentication. The flow:

1. Server sends `AUTH REQUIRED <nonce>` where nonce is a random 8-char
   alphanumeric string.
2. Client computes `djb2(password + nonce)` and sends `AUTH <user> <hash>`.
3. Server recomputes and compares. Three failed attempts → connection closed.

This challenge-response scheme means the raw password never crosses the wire.

After auth, the client can issue `LIST`, `READ <id>`, `DELETE <id>`, `COUNT`,
or `QUIT` in any order.

### 4. Mailbox storage and ID management

Emails are stored as numbered text files: `mailboxes/<username>/<id>.txt`.

To guarantee IDs are **never reused** (even after deletion or server restart):
on startup, the server scans each user's mailbox directory with `opendir()` /
`readdir()`, parses filenames with `sscanf(name, "%d.txt", &id)` to find the
max existing ID, and initializes `next_mail_id = max + 1`.

So if messages 1, 2, 3 exist and 2 is deleted, the next delivery gets ID 4.

### 5. Dot-stuffing

Both directions handle the dot-termination convention:

- **Client → Server (sending body):** if a body line starts with `.`, the
  client prepends an extra `.` before sending.
- **Server (storing):** strips the leading extra `.` before writing to disk.
- **Server → Client (READ):** if a stored line starts with `.`, the server
  prepends an extra `.` before sending.
- **Client (displaying):** if a received line starts with `..`, it prints from
  the second char onward.

### 6. Client UX

The client presents a simple interactive menu. Protocol commands and responses
are handled transparently — the user sees friendly messages like
`Recipient 'bob' accepted.` or `Error: user 'dave' does not exist on this
server.` instead of raw `OK`/`ERR` lines.

The client opens a fresh TCP connection per operation (send or receive) and
closes it with `QUIT` before returning to the main menu.

---

## Building and running

```bash
make                              # produces smserver and smclient
./smserver 9000 users.txt         # start server
./smclient 127.0.0.1 9000        # connect (separate terminal)
```

`make clean` removes the compiled binaries.

The `users.txt` file has one `username password` pair per line. The included
sample has 5 users (alice, bob, charlie, abhinav, teja).

---

## Testing

A full test checklist is in [`tests.txt`](tests.txt). Key scenarios:

**SMTP2 tests:**
- Single and multi-recipient delivery
- Out-of-sequence commands (raw `telnet`/`nc` to bypass the client UI) →
  `ERR Bad sequence`
- Invalid recipients → `ERR No such user`
- Empty subject → stored as `(no subject)`
- Dot-stuffing — body lines starting with `.` survive the round trip
- Body exceeding 65536 bytes → `ERR Body too large`
- 30-second mode timeout → server drops idle connections

**SMP tests:**
- Valid login, wrong password, nonexistent user
- 3-strike lockout → `ERR Too many failures`
- LIST, READ (with dot-unstuffing), DELETE
- Deleted IDs are never reused
- Empty mailbox handling
- Pre-auth command injection via raw TCP → blocked

**Concurrency tests:**
- Two simultaneous clients sending/receiving without state interference

For raw protocol testing, use:
```bash
nc 127.0.0.1 9000
# or
telnet 127.0.0.1 9000
```

---

## Design choices and assumptions

| Parameter               | Value                              |
| ------------------------| ---------------------------------- |
| Max concurrent clients  | 1024 (bounded by `FD_SETSIZE`)     |
| Max body size           | 65,536 bytes (after de-stuffing)   |
| Max username length     | 20 chars (lowercase a–z only)      |
| Max password length     | 30 chars (alphanumeric)            |
| Max recipients per mail | 100                                |
| Max SMTP2 line length   | 512 bytes including `\r\n`         |

**Duplicate recipients:** protocol-compliant `OK` on each `TO`, but internally
deduplicated — mail stored once per unique recipient.

**Authentication nonce:** generated once per SMP session and reused across retry
attempts (not regenerated per failure). Noted here for interop awareness.

**`select()` limit:** client fd is used as a direct array index into
`clients[]`. Works correctly as long as `fd < 1024`, which holds under default
OS limits.

---

## Files
smserver.c Server implementation
smclient.c Client implementation
Makefile Build config (gcc, -Wall -Wextra -std=c11)
users.txt Sample user registry (5 users)
tests.txt Test checklist for both protocols
ProblemStatement.pdf Assignment specification

