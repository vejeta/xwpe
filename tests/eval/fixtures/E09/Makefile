CC ?= cc
CFLAGS ?= -Wall -O0

all: build/greet

build/greet: greet.c
	mkdir -p build
	$(CC) $(CFLAGS) -o build/greet greet.c

test: build/greet
	./build/greet | grep -x 'hello, world'

.PHONY: all test
