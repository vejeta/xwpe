CC ?= cc
CFLAGS ?= -Wall -O0

suite: suite.c price.c price.h
	$(CC) $(CFLAGS) -o suite suite.c price.c

test: suite
	./suite

clean:
	rm -f suite

.PHONY: test clean
