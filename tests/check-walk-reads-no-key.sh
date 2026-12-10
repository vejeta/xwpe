#!/bin/sh
# check-walk-reads-no-key.sh -- the layout walk reads no key, on any backend.
#
# After a resize the layout owner lays the desk and every box out again.
# Under libx11-compat that walk can run inside an Xlib call held by the
# platform's modal loop, so a key read in it would freeze the window.  The
# scan and its canaries are in tests/check_walk_reads_no_key.py; the counted
# exceptions are in tests/walk-reads-no-key.allow.
#
#   check-walk-reads-no-key.sh [--selftest]
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-walk-reads-no-key: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_walk_reads_no_key.py" --srcdir "$SRCDIR" "$@"
