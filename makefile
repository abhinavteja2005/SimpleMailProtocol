# Compiler
CC = gcc

# Flags
CFLAGS = -Wall -Wextra -std=c11

# Targets
all: smserver smclient

smserver: smserver.c
	$(CC) $(CFLAGS) smserver.c -o smserver

smclient: smclient.c
	$(CC) $(CFLAGS) smclient.c -o smclient

# Clean build files
clean:
	rm -f smserver smclient *.o