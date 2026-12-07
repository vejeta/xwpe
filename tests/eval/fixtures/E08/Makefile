CC ?= cc
CFLAGS ?= -Wall -O0

all: check_a check_b check_c

check_a: check_a.c a.c bugs.h
	$(CC) $(CFLAGS) -o check_a check_a.c a.c

check_b: check_b.c b.c bugs.h
	$(CC) $(CFLAGS) -o check_b check_b.c b.c

check_c: check_c.c c.c bugs.h
	$(CC) $(CFLAGS) -o check_c check_c.c c.c

test: all
	./check_a
	./check_b
	./check_c

clean:
	rm -f check_a check_b check_c

.PHONY: all test clean
