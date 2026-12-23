#!/bin/sh
# check-language-docs.sh -- every language xwpe compiles is in the documents.
#
# The languages that work with no configuration are the entries we_prog.c
# makes at start-up.  A reader looks for theirs in the README's table, in the
# manual's table and introduction, and in the man page; one missing there
# reads as "not supported".  The comparison is tests/check_language_docs.py;
# it proves itself on small texts first.
#
#   check-language-docs.sh [--srcdir DIR]
#
# Exit: 0 clean, 1 a language or an extension missing, or a blind check,
# 77 no python3.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
PYTHON=${PYTHON:-python3}
SKIP=77

if ! command -v "$PYTHON" >/dev/null 2>&1; then
  echo "check-language-docs: SKIP, no $PYTHON"
  exit $SKIP
fi

exec "$PYTHON" "$HERE/check_language_docs.py" --srcdir "$SRCDIR" "$@"
