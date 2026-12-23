#!/bin/sh
# check-test-skips.sh -- a row that skips for an environment variable has a way to run.
#
# A skip condition that reads a variable nothing in the tree sets (no script, Makefile, workflow or test) makes
# its rows skip in every run, the gate's included: they hold nothing while their names say they hold a
# contract.  This check names the variable.  A variable the user's own shell sets on purpose is listed in
# tests/test-skips.allow with its reason.
#
#   check-test-skips.sh [--selftest]
#
# The scanner first plants a skip on an unset variable (it must be named) and one a script sets (it must not).
#
# Exit: 0 clean, 1 an unset variable or a blind scan, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-test-skips: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_test_skips.py" --srcdir "$SRCDIR" "$@"
