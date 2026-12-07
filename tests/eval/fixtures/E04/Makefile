CC ?= cc
CFLAGS ?= -Wall -O0

check_trim: check_trim.c trim.c textkit.h
	$(CC) $(CFLAGS) -o check_trim check_trim.c trim.c

test: check_trim
	./check_trim

clean:
	rm -f check_trim

.PHONY: test clean
