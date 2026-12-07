CC ?= cc
CFLAGS ?= -Wall -O0

demo: main.c util.c util.h
	$(CC) $(CFLAGS) -o demo main.c util.c

test: demo
	./demo | grep -x 'sum=5'
	./demo | grep -x 'doubled=42'

clean:
	rm -f demo

.PHONY: test clean
