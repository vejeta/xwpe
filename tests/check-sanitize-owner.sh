#!/bin/sh
# check-sanitize-owner.sh -- "built with AddressSanitizer" is asked in one place.
#
# GCC announces the sanitizer with __SANITIZE_ADDRESS__, clang only with
# __has_feature(address_sanitizer).  A unit that asks one of the two alone is
# blind on the other compiler: a test that steps aside under the sanitizer ran
# on a clang build and died there.  we_sanitize.h asks both and defines
# WPE_BUILT_WITH_ASAN; every other unit uses that macro.
#
#   check-sanitize-owner.sh [--srcdir DIR] [--selftest]
#
# Clause S1: neither __SANITIZE_ADDRESS__ nor address_sanitizer appears, in
# code (comments and string literals blanked), in any *.c or *.h of DIR or
# DIR/tests except we_sanitize.h.
#
# --selftest runs only the canaries: a clean fixture that must pass and one
# fixture per spelling that must be named, so a scan gone blind fails.
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
SELFTEST_ONLY=
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST_ONLY=1 ;;
    -*) echo "check-sanitize-owner: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir sanitize-owner $BAD
PROBLEMS=$WORK/problems
: > "$PROBLEMS"
problem() { echo "$*" >> "$PROBLEMS"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# scan DIR: print one line per offender of S1 in DIR and DIR/tests.
scan() {
  dir=$1
  for f in "$dir"/*.c "$dir"/*.h "$dir"/tests/*.c "$dir"/tests/*.h; do
    [ -f "$f" ] || continue
    [ "${f##*/}" = we_sanitize.h ] && continue
    awk "$BLANK_C"'
    FNR == 1 { blank_incom = 0 }
    {
      line = blank_c($0, 0)
      if (line ~ /__SANITIZE_ADDRESS__/ || line ~ /address_sanitizer/)
        print "S1 " FILENAME " line " FNR ": ask WPE_BUILT_WITH_ASAN (we_sanitize.h), not the compiler macro"
    }' "$f"
  done
}

# One fixture tree: a clean unit that uses the owner's macro.
fixture() {
  dir=$1
  mkdir -p "$dir/tests"
  cat > "$dir/we_clean.c" <<'EOF'
/* mentions __SANITIZE_ADDRESS__ only in a comment, and "address_sanitizer" in a string */
#include "we_sanitize.h"
#ifdef WPE_BUILT_WITH_ASAN
static const char *name = "address_sanitizer";
#endif
EOF
  cat > "$dir/we_sanitize.h" <<'EOF'
#if defined(__SANITIZE_ADDRESS__)
#define WPE_BUILT_WITH_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define WPE_BUILT_WITH_ASAN 1
#endif
#endif
EOF
}

expect() {   # expect NAME: the scan of the current fixture must name S1
  out=$(scan "$FIX")
  case $out in
    *S1*) ;;
    *) problem "selftest: the fixture '$1' was not named by S1 (got: $out)" ;;
  esac
}

selftest() {
  FIX=$WORK/fix
  fixture "$FIX"
  out=$(scan "$FIX")
  [ -z "$out" ] || problem "selftest: the clean fixture was named: $out"
  fixture "$FIX"; printf '#ifdef __SANITIZE_ADDRESS__\n#endif\n' > "$FIX/we_bad.c"; expect "the gcc macro in a product unit"
  fixture "$FIX"; printf '#if __has_feature(address_sanitizer)\n#endif\n' > "$FIX/tests/t.c"; expect "the clang feature in a test"
  fixture "$FIX"; printf '#if defined(__SANITIZE_ADDRESS__) || 1\n#endif\n' > "$FIX/tests/t.h"; expect "the gcc macro in a test header"
  fixture "$FIX"; printf '/* open\n#ifdef __SANITIZE_ADDRESS__\n*/\n#ifdef __SANITIZE_ADDRESS__\n#endif\n' > "$FIX/we_bad.h"; expect "a use after a block comment"
}

selftest
if [ -z "$SELFTEST_ONLY" ]; then
  found=$(scan "$SRCDIR")
  [ -z "$found" ] || echo "$found" >> "$PROBLEMS"
fi

if [ -s "$PROBLEMS" ]; then
  sed 's/^/check-sanitize-owner: /' "$PROBLEMS" >&2
  exit $BAD
fi
exit 0
