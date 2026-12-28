#!/bin/sh
# check-asan-copy.sh -- a sanitizer build compiles every edit made since the last one.
#
# tests/run-tests.sh builds the sanitizer binary in a copy of the tree.  The
# copy kept each file's own time, so an edit saved while an earlier sanitizer
# build was compiling was older than the object of that build: make left the
# object alone, and the suite then tested the old code without a word.
#
# The runner's own asan_copy_sources runs here on a scratch tree, and the
# script fails unless:
#   1. an edit older than the object of the last build is newer than it in the
#      copy, so make compiles it;
#   2. a file nobody changed stays older than its object, so only the edit is
#      compiled;
#   3. the first copy keeps the times of the tree, so a release tarball's own
#      configure stays newer than its configure.ac and is not made again.
#
#   check-asan-copy.sh [--script FILE]
#
# --script FILE checks that runner instead of tests/run-tests.sh.
# Exit: 0 clean, 1 a row failed, 77 no rsync on this host.

SRCDIR=${srcdir:-$(dirname "$0")/..}
SCRIPT=$SRCDIR/tests/run-tests.sh
if [ "${1:-}" = "--script" ]; then
  SCRIPT=$2
fi
command -v rsync > /dev/null 2>&1 || { echo "check-asan-copy: no rsync on this host"; exit 77; }

. "$(dirname "$0")/workdir.sh"
work_dir check-asan-copy 1
FAIL=0

copy_function=$(sed -n '/^asan_copy_sources() {/,/^}/p' "$SCRIPT")
[ -n "$copy_function" ] || { echo "FAIL: no asan_copy_sources in $SCRIPT"; exit 1; }
eval "$copy_function"

# What asan_copy_sources reads: the tree, its copy and the list of sources.
top=$WORK/tree
asan_src=$top/.asan-build
asan_source_list() {
  printf '%s\n' configure.ac configure edited.c left.c
}

# The hours of one made-up day, in order.
TREE_MADE=202601010100
CONFIGURE_MADE=202601010200
EDITED=202601010300
COMPILED=202601010400

# newer A B - true when file A is newer than file B.
newer() {
  [ -n "$(find "$1" -newer "$2" -print)" ]
}

# row NAME COMMAND...: record a failed row when COMMAND fails.
row() {
  row_name=$1
  shift
  "$@" || { echo "FAIL: $row_name"; FAIL=1; }
}

# not COMMAND...: true when COMMAND is false.
not() {
  ! "$@"
}

mkdir -p "$top"
echo 'int edited = 1;' > "$top/edited.c"
echo 'int left = 1;' > "$top/left.c"
echo 'AC_INIT' > "$top/configure.ac"
echo '# made from configure.ac' > "$top/configure"
touch -t "$TREE_MADE" "$top/edited.c" "$top/left.c" "$top/configure.ac"
touch -t "$CONFIGURE_MADE" "$top/configure"

asan_copy_sources
row "the first copy keeps configure newer than configure.ac" newer "$asan_src/configure" "$asan_src/configure.ac"

# The build of that copy ends after the next edit, which has the same size.
echo 'int edited = 2;' > "$top/edited.c"
touch -t "$EDITED" "$top/edited.c"
: > "$asan_src/edited.o"
: > "$asan_src/left.o"
touch -t "$COMPILED" "$asan_src/edited.o" "$asan_src/left.o"

asan_copy_sources
row "the edit is in the copy" cmp -s "$top/edited.c" "$asan_src/edited.c"
row "an edit made while the last build compiled is compiled" newer "$asan_src/edited.c" "$asan_src/edited.o"
row "a file nobody changed is not compiled again" not newer "$asan_src/left.c" "$asan_src/left.o"

if [ "$FAIL" = 0 ]; then
  echo "check-asan-copy: OK"
fi
exit "$FAIL"
