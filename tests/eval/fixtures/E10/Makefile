CC ?= cc
CFLAGS = -Wall -Werror -O0

demo: main.c fmt.c fmt.h
	$(CC) $(CFLAGS) -o demo main.c fmt.c

test: demo
	./demo | grep -x 'HELLO|   42'

clean:
	rm -f demo

.PHONY: test clean
