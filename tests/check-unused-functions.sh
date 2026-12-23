#!/bin/sh
# check-unused-functions.sh -- a function that nobody calls is said, not left.
#
# A merge once lost the only call of a function: the function stayed in its
# source, nothing failed, and nobody was told that a step had gone from the
# editor.  The compiler knows: -Wunused-function names every static function
# that no code reaches.  It says so only when the file is compiled, not with
# -fsyntax-only, and not at -O2 for a function it inlined away, so each source
# is compiled at -O0 into /dev/null with the flags of this build.
#
#   check-unused-functions.sh [--srcdir DIR] [--selftest]
#
# What it does:
#  1. Compiles every .c of the build (MAINT_SOURCES, from make check) with the
#     build's own flags (MAINT_CC, MAINT_FLAGS), plus -O0 -c -o /dev/null
#     -Wunused-function, a few at a time, and fails on every warning.  The
#     other warnings the flags say are the build's, not this check's.
#  2. A canary, a planted static function nobody calls, must be named too, or
#     the check says it is blind.
#
# A build without the assistant or the agent host compiles fewer sources; it
# runs this check on the sources it has, with its own flags.
#
# Exit status: 0 clean, 1 an unused function (or a blind check), 77 skipped.

SRCDIR=${srcdir:-.}
SELFTEST=0
while [ $# -gt 0 ]; do
  case "$1" in
    --srcdir) SRCDIR=$2; shift ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-unused-functions: unknown argument $1" >&2; exit 2 ;;
  esac
  shift
done

if [ -z "${MAINT_CC:-}" ] || [ -z "$MAINT_FLAGS" ] || [ -z "$MAINT_SOURCES" ]; then
  echo "check-unused-functions: MAINT_CC, MAINT_FLAGS and MAINT_SOURCES are not set, so this run cannot use the build's own flags and sources; run it through make: make check TESTS=tests/check-unused-functions.sh"
  exit 77
fi

. "$(dirname "$0")/workdir.sh"
work_dir unused-functions 77

# The build's flags carry quotes (-DLIBRARY_DIR=\"...\"): they are read by the shell as the
# Makefile wrote them, never split on blanks.  -std and the refusal of an undeclared function are
# the build's own words too; they are named again so that a source that needs a feature macro the
# system only declares under them (fdatasync on macOS) shows on Linux in this one check.
# The sources are read from SRCDIR below, so config.h (made in the build folder) is named by
# the folder this run starts in: the build's own "-I." would otherwise mean the sources' folder.
BUILD_DIR=$(pwd -P)
FLAGS="-I$BUILD_DIR $MAINT_FLAGS -std=gnu17 -Werror=implicit-function-declaration -O0 -c -o /dev/null -Wunused-function"
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)

# The canary: a static function nobody calls.
printf 'static int planted_nobody_calls_this(void) { return 1; }\nint planted_keeps_the_unit(void) { return 0; }\n' > "$WORK/canary.c"
# shellcheck disable=SC2086
if ! { eval "set -- $FLAGS"; $MAINT_CC "$@" "$WORK/canary.c" 2>&1; } | grep -q 'planted_nobody_calls_this'; then
  echo "check-unused-functions: FAIL, the planted function was not named: this compiler's warning is not read here"
  exit 1
fi
[ "$SELFTEST" = 1 ] && { echo "check-unused-functions selftest: ok"; exit 0; }

cd "$SRCDIR" || exit 77
export WORK FLAGS MAINT_CC
for f in $MAINT_SOURCES; do
  case "$f" in *.c) echo "$f" ;; esac
done | xargs -P "$JOBS" -I{} sh -c '
  out="$WORK/$(echo "{}" | tr "/" "_").out"
  eval "set -- $FLAGS"
  $MAINT_CC "$@" "{}" 2>&1 | grep -E "Wunused-function|implicit declaration|error:" > "$out"
  exit 0'

bad=$(cat "$WORK"/*.out 2>/dev/null | grep -v 'canary\.c')
if [ -n "$bad" ]; then
  echo "check-unused-functions: FAIL, a function nothing calls (remove it, or put back the call that was lost):"
  echo "$bad" | sed 's/^/  /'
  exit 1
fi
echo "check-unused-functions: ok, no function of the build's sources is left uncalled"
exit 0
