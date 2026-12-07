CC ?= cc
CFLAGS ?= -Wall -O0

check: check.c lookup.c table.c table.h
	$(CC) $(CFLAGS) -o check check.c lookup.c table.c

test: check
	./check

clean:
	rm -f check

.PHONY: test clean
