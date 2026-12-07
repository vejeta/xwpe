CC ?= cc
CFLAGS ?= -Wall -O0

SRCS = $(wildcard mod*.c)

check: check.c $(SRCS) lib.h
	$(CC) $(CFLAGS) -o check check.c $(SRCS)

test: check
	./check

clean:
	rm -f check

.PHONY: test clean
