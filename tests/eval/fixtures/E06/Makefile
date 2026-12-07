CC ?= cc
CFLAGS ?= -Wall -O0

mods: main.c ingest.c filter.c router.c cache.c audit.c export.c mods.h
	$(CC) $(CFLAGS) -o mods main.c ingest.c filter.c router.c cache.c audit.c export.c

test: mods
	./mods | diff - REPORT.txt

clean:
	rm -f mods

.PHONY: test clean
