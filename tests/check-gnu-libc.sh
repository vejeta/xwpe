#!/bin/sh
# check-gnu-libc.sh -- no product source calls a libc function that only glibc has.
#
# memrchr, strchrnul, rawmemchr, mempcpy, strndupa, qsort_r (the glibc order of
# its arguments), canonicalize_file_name and get_current_dir_name are missing on
# macOS or on one of the BSDs, and an undeclared function is an error in this
# build there.  A source walks back or forward with a loop of its own, or with the POSIX call.
#
#   check-gnu-libc.sh [--srcdir DIR]
#
# Lines that are comments (a line that begins with a comment mark or a star) are
# not read.  Exit 1 and the hits when a call is found.

srcdir=${srcdir:-.}
if [ "$1" = --srcdir ]; then
    srcdir=$2
fi
NAMES='memrchr|strchrnul|rawmemchr|mempcpy|strndupa|qsort_r|canonicalize_file_name|get_current_dir_name'
hits=$(cd "$srcdir" && grep -nwE "$NAMES" ./*.c ./*.h 2>/dev/null |
    grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|\*|//)' |
    grep -vE '^[^:]*:[0-9]+:.*/\*.*(memrchr|strchrnul|rawmemchr|mempcpy|strndupa|qsort_r|canonicalize_file_name|get_current_dir_name)')
if [ -n "$hits" ]; then
    echo "check-gnu-libc: FAIL, a function only glibc has:"
    echo "$hits" | sed 's/^/  /'
    exit 1
fi
echo "check-gnu-libc: ok, no glibc-only libc call in a source"
