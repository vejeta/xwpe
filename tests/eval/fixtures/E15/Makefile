CC ?= cc
CFLAGS ?= -Wall -O0

probe: probe.c
	$(CC) $(CFLAGS) -o probe probe.c

wait: probe
	./probe

test: probe
	./probe | grep -x 'waiting for lock'

clean:
	rm -f probe

.PHONY: wait test clean
