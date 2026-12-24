#!/bin/sh
# check-function-length.sh -- a function of the editor fits on a screen.
#
# Finds the functions of each top-folder we_*.c that run past 60 lines and
# holds each one to the length written for it in tests/function-length.allow:
# a function may get shorter, never longer, and a new long one fails.  The
# scan is tests/check_function_length.py; it proves itself first.
#
#   check-function-length.sh [--srcdir DIR] [--list]
#
# Exit: 0 clean, 1 a new or longer function or a stale line, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-function-length: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_function_length.py" --srcdir "$SRCDIR" "$@"
