#!/bin/sh
# check-comment-refs.sh -- a comment says what the code gives the user, in words.
#
# A comment of the editor's own C sources names no finding number, no design
# or review file, no workflow document and no fitness script's rule number.
# The scan is tests/check_comment_refs.py; it proves itself on a fixture first.
#
#   check-comment-refs.sh [--srcdir DIR]
#
# Exit: 0 clean, 1 offenders or a blind scanner, 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-comment-refs: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_comment_refs.py" --srcdir "$SRCDIR" "$@"
