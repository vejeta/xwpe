#!/bin/sh
# check-c-test-tmp.sh -- a C test leaves nothing in the temporary folder.
#
# A C unit test that makes a folder of its own (testdir.h's test_dir_make, or
# mkdtemp) and the code it runs make more below it: debug folders, work trees,
# rooms.  A list of names removed at the end forgets some, and every run then
# leaves a folder in $TMPDIR (or /tmp) for good.  The owner of the folder's
# life is the test that made it: test_dir_remove_tree (testdir.h) removes the
# whole tree by its path.  This check runs the tests that make such folders
# with a $TMPDIR of its own and fails when anything is left in it.
#
#   check-c-test-tmp.sh [--selftest]
#   C_TEST_TMP_BIN=<folder>    where the test programs are (default: here)
#   C_TEST_TMP_PROGRAMS="..."  the programs to run (default: the three below)
#
# The default programs are the ones whose folders were seen left behind:
# test_startplan, test_rundir and test_ai_contain.  A program that is not
# built (test_ai_contain needs --enable-ai) is skipped by name.
#
# Canaries (--selftest, and always first): a stand-in that leaves a folder
# must be named, one that leaves nothing must not.
#
# Exit: 0 clean, 1 a folder left behind or a blind check, 77 nothing to run.

SRCDIR=${srcdir:-.}
BAD=1
SKIP=77
SELFTEST=0
BIN=${C_TEST_TMP_BIN:-.}
PROGRAMS=${C_TEST_TMP_PROGRAMS:-"test_startplan test_rundir test_ai_contain"}

while [ $# -gt 0 ]; do
  case $1 in
    --selftest) SELFTEST=1 ;;
    *) echo "check-c-test-tmp: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir c-test-tmp $BAD

# left_by PROGRAM - run PROGRAM with a $TMPDIR and a HOME of its own and print
# what it left in the $TMPDIR, one name a line.
left_by() {
  lb_tmp=$WORK/tmp.$$.$1
  lb_home=$WORK/home.$$.$1
  mkdir "$lb_tmp" "$lb_home" || return 1
  TMPDIR=$lb_tmp HOME=$lb_home XDG_STATE_HOME=$lb_home/state \
    "$BIN/$1" > "$WORK/out.$1" 2>&1 < /dev/null
  ls -A "$lb_tmp"
}

# stand_in NAME BODY - a program of the given name that runs BODY.
stand_in() {
  mkdir -p "$WORK/stand"
  printf '#!/bin/sh\n%s\n' "$2" > "$WORK/stand/$1"
  chmod 755 "$WORK/stand/$1"
}

blind=0
stand_in leaves 'mkdir "$TMPDIR/left-behind"'
stand_in cleans 'mkdir "$TMPDIR/made" && rmdir "$TMPDIR/made"'
BIN_REAL=$BIN
BIN=$WORK/stand
if [ -z "$(left_by leaves)" ]; then
  echo "canary: a program that leaves a folder was not named"
  blind=1
fi
if [ -n "$(left_by cleans)" ]; then
  echo "canary: a program that leaves nothing was named"
  blind=1
fi
BIN=$BIN_REAL
if [ $blind -ne 0 ]; then
  echo "check-c-test-tmp: the check is blind"
  exit $BAD
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-c-test-tmp: canaries ok"
  exit 0
fi

status=0
ran=0
for prog in $PROGRAMS; do
  if [ ! -x "$BIN/$prog" ]; then
    echo "check-c-test-tmp: $prog is not built here, skipped"
    continue
  fi
  ran=$((ran + 1))
  left=$(left_by "$prog")
  if [ -n "$left" ]; then
    echo "check-c-test-tmp: $prog left in its \$TMPDIR:"
    printf '%s\n' "$left"
    status=1
  fi
done
if [ $ran -eq 0 ]; then
  echo "check-c-test-tmp: no test program to run"
  exit $SKIP
fi
if [ $status -eq 0 ]; then
  echo "check-c-test-tmp: clean"
fi
exit $status
