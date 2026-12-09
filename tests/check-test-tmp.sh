#!/bin/sh
# check-test-tmp.sh -- a row leaves nothing in TMPDIR.
#
# A pytest row asks pytest for its folder (tmp_path) or removes what it made.
# The scan is tests/check_test_tmp.py: tempfile.mkdtemp or mkstemp in a function
# that removes nothing is an offence.
#
#   check-test-tmp.sh [--selftest]
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-test-tmp: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_test_tmp.py" --srcdir "$SRCDIR" "$@"
