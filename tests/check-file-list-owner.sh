#!/bin/sh
# check-file-list-owner.sh -- a File Manager file list is built in one place.
#
# The list window holds the rows as drawn (df) and the names the files have
# (names).  A command, a type-ahead and the status row read the names, so the
# two must be set together, every time the list is built again: a place that
# rebuilt the rows and forgot the names left them pointing at a freed list
# (the drag of a file onto another window did).  WpeFileListFill (we_fl_unix.c)
# is the one function that builds both; this script fails when any other line
# of the sources assigns the file list's rows (b->fw->df) or its names
# (->names) to anything but NULL.
#
#   check-file-list-owner.sh [--srcdir DIR] [--selftest]
#
set -u
srcdir=$(dirname "$0")/..
selftest=0
while [ $# -gt 0 ]; do
  case "$1" in
    --srcdir) srcdir=$2; shift ;;
    --selftest) selftest=1 ;;
  esac
  shift
done

# offenders FILES... : lines that assign the rows or the names outside the owner.
offenders() {
  grep -n -e 'b->fw->df *=[^=]' -e '[fd]w->names *=[^=]' "$@" |
    grep -v -e 'WpeFileListFill' -e '->names *= *NULL' -e 'fw->names = \*names;' -e 'fw->df = WpeGraphicalFileList'
}

if [ "$selftest" = 1 ]; then
  tmp=$(mktemp -d "${TMPDIR:-/var/tmp}/flowner.XXXXXX") || exit 99   # workdir: a scratch folder removed below
  printf 'b->fw->df = rows;\n' > "$tmp/a.c"
  printf 'fw->names = b->df;\n' > "$tmp/b.c"
  printf 'fw->names = NULL;\n' > "$tmp/c.c"
  found=$(offenders "$tmp/a.c" "$tmp/b.c" "$tmp/c.c" | wc -l)
  rm -rf "$tmp"
  if [ "$found" != 2 ]; then
    echo "check-file-list-owner: selftest names $found of 2 planted offences" >&2
    exit 1
  fi
  echo "check-file-list-owner: selftest ok (2 planted offences named)"
  exit 0
fi

cd "$srcdir" || exit 2
bad=$(offenders we_*.c)
if [ -n "$bad" ]; then
  echo "check-file-list-owner: the file list's rows or names are set outside WpeFileListFill:"
  echo "$bad"
  exit 1
fi
if ! grep -q 'WpeFileListFill(&b->df, b->fw' we_mouse.c; then
  echo "check-file-list-owner: the drag of a file no longer builds the list through WpeFileListFill"
  exit 1
fi
echo "check-file-list-owner: ok"
