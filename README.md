# SimpleMail — Mini Project 2
**Name:** Dasari Veera Venkata Abhinav Teja 
**Roll:** 23CS10017

---

## Overview

SimpleMail is a command-line email system built from scratch in C using TCP socket programming. It consists of two programs:

- **smserver** — stores and manages per-user mailboxes on disk, handles multiple concurrent clients
- **smclient** — connects to the server to send and retrieve mail interactively

Two custom text-based protocols operate over TCP:
- **SMTP2** (SimpleMail Transfer Protocol 2) — for sending mail
- **SMP** (SimpleMail Pickup Protocol) — for retrieving mail

---

## Files

```
smserver.c      Server implementation
smclient.c      Client implementation
Makefile        Build configuration
users.txt       Sample user registry (5 users)
README.md       This file
mailboxes/      Auto-created at runtime; stores per-user mail
```

---

## Compilation

```bash
make
```

This produces two executables: `smserver` and `smclient`.

To clean up:
```bash
make clean
```

---

## Running

**Start the server:**
```bash
./smserver <port> <userfile>
```
Example:
```bash
./smserver 9000 users.txt
```

**Start the client (in a separate terminal):**
```bash
./smclient <server_ip> <port>
```
Example:
```bash
./smclient 127.0.0.1 9000
```

---

## Design Decisions

### 1. Concurrency — `select()`-based event loop

The server uses a **single-threaded, non-blocking I/O model** built on `select()`. There are no threads and no `fork()` calls.

- The main loop calls `select()` with a 1-second timeout, monitoring all active file descriptors simultaneously.
- Each connected client is tracked by a `ClientState` struct indexed directly by its file descriptor (`clients[fd]`).
- Incoming bytes are accumulated in a **per-client ring buffer** (`client_buffers[fd]`). Commands are only dispatched once a complete `\r\n`-terminated line is available in the buffer, correctly handling TCP's stream nature and partial reads.
- Once a full command is extracted, it is routed to either `handle_smtp2_command()` or `handle_smp_command()` depending on the session mode.
- The 1-second `select()` timeout also drives a **30-second mode-selection timeout**: if a newly connected client does not send `MODE SEND` or `MODE RECV` within 30 seconds, the server closes its connection.

### 2. Mailbox File ID Management

Emails are stored as numbered text files:
```
mailboxes/<username>/<id>.txt
```

To guarantee IDs are **unique and never reused**, even across server restarts or after deletions:

- On startup, for each user the server scans their mailbox directory using `opendir()` / `readdir()`.
- Each filename is parsed with `sscanf(name, "%d.txt", &id)` to extract the numeric ID.
- The user's `next_mail_id` is initialized to `max_found_id + 1`.
- At delivery time, the server uses and atomically increments `next_mail_id` for each recipient.

This means if messages 1, 2, 3 exist and message 2 is deleted, the next message delivered will be ID 4 — never 2 again.

### 3. Protocol State Machine (SMTP2)

SMTP2 session state is enforced via an integer state field per client:

```
STATE_SMTP_FROM → STATE_SMTP_TO → STATE_SMTP_SUB → STATE_SMTP_BODY → STATE_SMTP_RECEIVING_BODY
```

- Any command arriving out of this sequence returns `ERR Bad sequence`.
- `TO` is blocked after `SUB` has been accepted.
- `BODY` is rejected with `ERR No valid recipients` if no `TO` commands succeeded.
- If the body exceeds 65536 bytes, the server sends `ERR Body too large`, sets a discard sentinel (`body[0] = 0x01`), and silently discards all remaining lines until the dot-terminator, then resets state without writing any file.

### 4. Line Ending and File Format

- Files on disk use Unix line endings (`\n`).
- All protocol communication uses `\r\n` as required.
- When sending file contents over the network (e.g., `READ`), each line is stripped of its `\n` and re-terminated with `\r\n`.
- The mail file format is exactly:

```
From: <display_name>
To: <comma-separated recipients>
Subject: <subject or "(no subject)">
Date: <YYYY-MM-DD HH:MM:SS>
---
<body>
```

The `---` separator is used (not a blank line) to distinguish headers from body when parsing for `LIST`.

### 5. Dot-Stuffing

- **Sending (client → server):** If a body line starts with `.`, the client prepends an extra `.` before sending.
- **Storing (server):** The leading extra `.` is stripped before writing to disk.
- **Reading (server → client, `READ`):** If a stored line starts with `.`, the server prepends an extra `.` before sending.
- **Displaying (client):** If a received line starts with `..`, the client prints from the second character onward.

---

## Assumptions & Constraints

| Parameter | Value |
|---|---|
| Max concurrent clients | 1024 (bounded by `FD_SETSIZE`) |
| Max body size | 65,536 bytes (after de-stuffing) |
| Max username length | 20 characters (lowercase a–z only) |
| Max password length | 30 characters (alphanumeric) |
| Max recipients per mail | 100 |
| Max line length (SMTP2) | 512 bytes including `\r\n` |

**Duplicate recipients:** If the same valid username appears in multiple `TO` commands within one session, the server responds `OK Recipient accepted` each time (protocol compliance) but internally deduplicates, so the mail is stored only once in that user's mailbox.

**Sender name:** The `FROM` display name is free-form and is not validated against the user registry. Anyone can send mail as any display name.

**Authentication nonce:** A single nonce is generated per SMP session and reused across all retry attempts. The nonce is not regenerated on each failed attempt. This is a deliberate simplification noted here for compatibility awareness.

**Username case:** Usernames are stored and matched exactly as they appear in `users.txt` (lowercase). The spec says usernames are case-insensitive, but since the spec also restricts them to lowercase-only characters, this has no practical effect.

**`select()` limit:** The server uses file descriptors as direct indices into the `clients[]` array. This works correctly as long as `fd < MAX_CLIENTS (1024)`, which holds under normal OS defaults.

---

## SMP Authentication — Challenge-Response

The server never receives the raw password. Instead:

1. Server sends a random 8-character alphanumeric **nonce** with `AUTH REQUIRED <nonce>`.
2. Client computes `djb2(password + nonce)` and sends `AUTH <username> <hash>`.
3. Server recomputes the same hash from its stored password and compares.

This prevents replay attacks and ensures credentials are never transmitted in plaintext.

---

## Server Log Format

Every significant event is logged to stdout with a timestamp:

```
[YYYY-MM-DD HH:MM:SS] <event description>
```

Logged events include: server start, new connections, mode selection, mail delivery, mailbox access, authentication success/failure, and disconnections.