#!/bin/sh
# check-run-tests-python.sh -- tests/run-tests.sh never downloads by surprise.
#
# A run of the suite with a home folder of its own, or on a machine without
# python3-pyte, used to create tests/.venv and pip install from the network
# without a word.  The runner now picks its python in one order (PY, an
# existing tests/.venv, the system python3) and reaches the network only when
# XWPE_TEST_BOOTSTRAP=1 says so.  This script runs a copy of the runner in a
# scratch tree, with a python3 and a pip that are stand-ins which record their
# calls, and fails unless:
#   1. PY naming a python without pyte ends with status 2 and no pip call, even
#      with XWPE_TEST_BOOTSTRAP=1 (an explicit PY is never bootstrapped over);
#   2. no PY, no tests/.venv, no usable python3 and no opt-in ends with status 2,
#      names the packages to install, and makes no pip call and no venv;
#   3. with XWPE_TEST_BOOTSTRAP=1 the stand-in pip is called for pyte;
#   4. an explicit usable PY is the one that runs pytest, and no pip is called;
#   5. an existing usable tests/.venv is used before the system python3, and no
#      pip is called;
#   6. --x11 without Pillow and without the opt-in ends with status 2 and no pip
#      call.
# Nothing here reaches the network: the stand-in pip only writes a line.
#
#   check-run-tests-python.sh [--script FILE]
#
# --script FILE checks that runner instead of tests/run-tests.sh (used to show
# the rows red on the old runner).
# Exit: 0 clean, 1 a row failed.

SRCDIR=${srcdir:-$(dirname "$0")/..}
SCRIPT=$SRCDIR/tests/run-tests.sh
if [ "${1:-}" = "--script" ]; then
  SCRIPT=$2
fi

. "$(dirname "$0")/workdir.sh"
work_dir check-run-tests-python 1
S=$WORK
FAIL=0

# make_standins - Build the scratch tree and the stand-in programs in $S.
# $S/t is the tree the runner copy sits in; $S/bin holds a python3 that cannot
# import pyte and whose "-m venv DIR" makes a stand-in venv, and a pip that
# only records its arguments in $S/pip.log.
make_standins() {
  mkdir -p "$S/t/tests" "$S/bin"
  cp "$SCRIPT" "$S/t/tests/run-tests.sh"
  printf '#!/bin/sh\nexit 0\n' > "$S/t/xwpe"
  chmod +x "$S/t/xwpe"
  # A python that cannot import pyte and pytest but runs everything else, so a
  # runner that skips the check goes on and shows it by finishing with 0.
  printf '#!/bin/sh\n[ "$2" = "import pyte, pytest" ] && exit 1\nexit 0\n' > "$S/nopyte"
  # A python that has pyte, pytest and Pillow; it logs what it is asked to run.
  printf '#!/bin/sh\necho "$0 $*" >> "%s/ran.log"\nexit 0\n' "$S" > "$S/haspyte"
  printf '#!/bin/sh\necho "pip $*" >> "%s/pip.log"\nexit 0\n' "$S" > "$S/pip"
  printf '#!/bin/sh\n[ "$1" = -c ] && exit 1\n[ "$1" = -m ] && [ "$2" = venv ] && {\n  mkdir -p "$3/bin"\n  cp "%s/haspyte" "$3/bin/python"\n  cp "%s/pip" "$3/bin/pip"\n  chmod +x "$3/bin/python" "$3/bin/pip"\n  echo "venv $3" >> "%s/pip.log"\n  exit 0\n}\nexit 1\n' \
    "$S" "$S" "$S" > "$S/bin/python3"
  chmod +x "$S/nopyte" "$S/haspyte" "$S/pip" "$S/bin/python3"
}

# reset_state - Forget the previous row's calls and venv.
reset_state() {
  rm -f "$S/pip.log" "$S/ran.log" "$S/out.txt"
  rm -rf "$S/t/tests/.venv"
}

# run_runner MODE [VAR=value ...] - Run the runner copy with MODE.  PY and
# XWPE_TEST_BOOTSTRAP are unset unless given.  Its status is in $RC, its output
# in $S/out.txt.  The stand-in python3 comes first on PATH.
run_runner() {
  rr_mode=$1
  shift
  env -u PY -u XWPE_TEST_BOOTSTRAP "$@" PATH="$S/bin:/usr/bin:/bin" \
    sh "$S/t/tests/run-tests.sh" "$rr_mode" > "$S/out.txt" 2>&1
  RC=$?
}

# expect NAME WANT: record a failed row when the runner's status is not WANT.
expect() {
  if [ "$RC" != "$2" ]; then
    echo "FAIL: $1: status $RC, wanted $2"
    sed 's/^/    /' "$S/out.txt"
    FAIL=1
  fi
}

# expect_no_pip NAME: record a failed row when the stand-in pip or venv ran.
expect_no_pip() {
  if [ -e "$S/pip.log" ]; then
    echo "FAIL: $1: the network path ran:"
    sed 's/^/    /' "$S/pip.log"
    FAIL=1
  fi
}

make_standins

reset_state
run_runner --wayland PY="$S/nopyte"
expect "explicit PY without pyte" 2
expect_no_pip "explicit PY without pyte"

reset_state
run_runner --wayland PY="$S/nopyte" XWPE_TEST_BOOTSTRAP=1
expect "explicit PY without pyte, opt-in set" 2
expect_no_pip "explicit PY without pyte, opt-in set"

reset_state
run_runner --wayland
expect "no python, no opt-in" 2
expect_no_pip "no python, no opt-in"
grep -q 'python3-pyte' "$S/out.txt" || { echo "FAIL: no python: packages not named"; FAIL=1; }
[ ! -e "$S/t/tests/.venv" ] || { echo "FAIL: no python: a venv was made"; FAIL=1; }

reset_state
run_runner --wayland XWPE_TEST_BOOTSTRAP=1
expect "opt-in bootstrap" 0
grep -q 'pyte==0.8.2' "$S/pip.log" 2>/dev/null \
  || { echo "FAIL: opt-in: the stand-in pip was not asked for pyte"; FAIL=1; }

reset_state
run_runner --wayland PY="$S/haspyte"
expect "explicit usable PY" 0
expect_no_pip "explicit usable PY"
grep -q "haspyte -m pytest" "$S/ran.log" 2>/dev/null \
  || { echo "FAIL: explicit PY did not run pytest"; FAIL=1; }

reset_state
mkdir -p "$S/t/tests/.venv/bin"
cp "$S/haspyte" "$S/t/tests/.venv/bin/python"
run_runner --wayland
expect "existing usable venv" 0
expect_no_pip "existing usable venv"
grep -q "venv/bin/python -m pytest" "$S/ran.log" 2>/dev/null \
  || { echo "FAIL: existing venv did not run pytest"; FAIL=1; }

# Pillow: a python that has pyte and pytest but not PIL.
printf '#!/bin/sh\n[ "$2" = "import PIL" ] && exit 1\nexit 0\n' > "$S/nopil"
chmod +x "$S/nopil"
reset_state
run_runner --x11 PY="$S/nopil"
expect "no Pillow, no opt-in" 2
expect_no_pip "no Pillow, no opt-in"

if [ "$FAIL" = 0 ]; then
  echo "check-run-tests-python: OK"
fi
exit "$FAIL"
