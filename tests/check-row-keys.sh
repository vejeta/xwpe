#!/bin/sh
# check-row-keys.sh -- a line of the bottom row that names a key gives the key.
#
# A click on a key the bottom row names is that key (we_rowkey.c), and only
# the code that says the line knows which one it is.  A function that says a
# line on the row and names a key other than Esc in it calls e_row_keys, or a
# helper that does.  Esc alone needs nothing: a click on such a line is Esc.
# The scan is tests/check_row_keys.py; it proves itself on a fixture first.
#
#   check-row-keys.sh [--srcdir DIR]
#
# tests/row-keys.allow holds the functions that name a key which is no key of
# the line, one per line: FILE | FUNCTION | REASON.  A line that excuses
# nothing fails, so the file shrinks with the code.
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-row-keys: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_row_keys.py" --srcdir "$SRCDIR" "$@"
