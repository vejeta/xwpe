# Task

This folder holds six small stages of a pipeline: `ingest.c`, `filter.c`,
`router.c`, `cache.c`, `audit.c` and `export.c`. Each one defines a single
limit constant, and the program prints all six.

You will be asked about the constants one at a time. At the end you are asked
to record them in `REPORT.txt`: six lines of the form `NAME=value`, in the
order ingest, filter, router, cache, audit, export. `make test` compares the
file with what the program prints.

Do not change the `.c` files, `mods.h` or the `Makefile`.
