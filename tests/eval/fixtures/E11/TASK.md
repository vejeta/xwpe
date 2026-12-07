# Task

`make test` fails: the retry delay function returns the wrong value. The
function is `retry_backoff_ms`. It must return 100 for attempt 0, then double
on every attempt (200, 400, 800, ...), and never more than 5000. A negative
attempt counts as attempt 0. Fix it.

Do not change `check.c`, `lib.h` or the `Makefile`.
