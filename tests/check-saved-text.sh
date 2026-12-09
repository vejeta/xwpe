#!/bin/sh
# check-saved-text.sh -- one owner reads what a save key wrote.
#
# The editor fsyncs, so a row that sends the save key and reads the file after
# a fixed pause reads the text from before the save on a loaded host.  The
# owner is WpeSession.saved_text (and save()) in tests/wpe_driver.py: it waits,
# on the scaled deadline, until the file changed.  The scan is
# tests/check_saved_text.py: no row reads the file (text() / disk()) after a
# bare save key.
#
#   check-saved-text.sh [--selftest]
#
# The scanner's self-test runs first (the old shape must be named, the new
# one must not), then the tree.
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-saved-text: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_saved_text.py" --srcdir "$SRCDIR" "$@"
