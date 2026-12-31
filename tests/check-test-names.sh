#!/bin/sh
# check-test-names.sh -- a test file defines or imports every name it reads.
#
# A row whose line only one system reaches would stop there with NameError
# and pass everywhere else.  The scan is tests/check_test_names.py.
#
#   check-test-names.sh [--selftest]
#
# The script runs the scanner's self-test (a planted offence must be named,
# a clean file must not) and then the tree.
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-test-names: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_test_names.py" --srcdir "$SRCDIR" "$@"
