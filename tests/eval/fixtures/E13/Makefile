CC ?= cc
CFLAGS ?= -Wall -O0

check: check.c table.c table.h
	$(CC) $(CFLAGS) -o check check.c table.c

test: check
	./check

clean:
	rm -f check

.PHONY: test clean
