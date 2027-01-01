#!/bin/sh
# ci-run.sh OS
#
# The build-and-test body of the BSD CI job (.github/workflows/bsd.yml), one
# file for FreeBSD, OpenBSD and NetBSD so the three jobs cannot drift apart.
#
#   OS   freebsd, openbsd or netbsd
#
# It runs as the unprivileged user "tester", never as root: the editor is not
# run as root by its users, and root ignores file modes, so every permission
# row of the tests would be skipped or wrong.  The workflow step, which is
# root, makes the user, the output folder and the ownership of the checkout,
# does anything that needs root (OpenBSD's ldconfig), then runs
#     su -m tester -c "sh contrib/bsd-test/ci-run.sh OS"
# `su -m` keeps the environment (SELECTED_TESTS, WPE_EXPECT_BUILT, PATH) but
# also keeps root's HOME, which tester cannot read, so HOME, USER and LOGNAME
# are set here.
#
# Exit status: 0 everything passed, 1 a build or test step failed.  Logs go to
# bsd-out/ next to the checkout; the workflow step copies them back.

usage() {
  echo "usage: ci-run.sh freebsd|openbsd|netbsd" >&2
  exit 2
}

[ $# -eq 1 ] || usage
os=$1
case $os in
  freebsd | openbsd | netbsd) ;;
  *) usage ;;
esac

HOME=/home/tester
USER=tester
LOGNAME=tester
# Tells bsd-known-failures.sh that file modes are honoured in this run, so a
# permission row the tests skipped is a finding, not a pass.
WPE_TEST_UNPRIVILEGED=1
export HOME USER LOGNAME WPE_TEST_UNPRIVILEGED

mkdir -p bsd-out

# find_python: print the Python interpreter the packages installed.  The
# workflow names the Python packages in one place (its prepare script); this
# finds whichever minor version they brought, so a release bump there needs
# no edit here.  Takes python3 when a link by that name exists, otherwise the
# highest python3.N in the package prefixes.  Prints nothing when none is
# installed, and the caller stops with a message instead of a vague pytest
# error later.
find_python() {
  command -v python3 && return 0
  ls /usr/local/bin/python3.[0-9]* /usr/pkg/bin/python3.[0-9]* 2>/dev/null \
    | grep -E 'python3\.[0-9]+$' | sort -t. -k2,2n | tail -1
}

# os_environment OS: set PY (the Python interpreter the packages installed)
# and the variables the system's toolchain needs to find its libraries.
os_environment() {
  case $1 in
    freebsd)
      PY=$(find_python)
      ;;
    openbsd)
      PY=$(find_python)
      AUTOCONF_VERSION="$(ls /usr/local/bin/autoconf-* 2>/dev/null | sed 's/.*autoconf-//' | sort -V | tail -1)"  # gnu-ok: the OpenBSD branch, whose sort has -V
      AUTOMAKE_VERSION="$(ls -d /usr/local/share/automake-* 2>/dev/null | sed 's/.*automake-//' | sort -V | tail -1)"  # gnu-ok: the OpenBSD branch, whose sort has -V
      export AUTOCONF_VERSION AUTOMAKE_VERSION
      PKG_CONFIG_PATH=/usr/X11R6/lib/pkgconfig:/usr/local/lib/pkgconfig
      export PKG_CONFIG_PATH
      ;;
    netbsd)
      PATH=/usr/pkg/bin:/usr/pkg/sbin:$PATH
      PY=$(find_python)
      PKG_CONFIG_PATH=/usr/pkg/lib/pkgconfig:/usr/X11R7/lib/pkgconfig:/usr/lib/pkgconfig
      export PATH PKG_CONFIG_PATH
      ;;
  esac
}

# write_env_log: record what the next classification of a failure needs to
# know about this machine and this user: the path limit, the resource limits
# the user got from its login class, the awk, the identity.
write_env_log() {
  {
    echo "== getconf PATH_MAX /"
    getconf PATH_MAX /
    echo "== ulimit -a"
    ulimit -a
    echo "== awk version"
    awk --version 2>&1 | head -1
    echo "== id"
    id
  } > bsd-out/env.log 2>&1
}

# append_nm_to_env_log: the head of this system's own `nm -g` listing of one
# object, so a symbol-reader row can be judged against the real format.
append_nm_to_env_log() {
  {
    echo "== nm -g we_paint.o (head)"
    nm -g we_paint.o 2>&1 | head -20
  } >> bsd-out/env.log 2>&1
}

# run_selected_tests: run the pytest ids the caller chose, alone, with full
# tracebacks.  Returns pytest's status.
run_selected_tests() {
  # Chosen ids: split on blanks, never glob.
  set -f
  getconf PATH_MAX /
  getconf NAME_MAX /
  WPE_BIN="$PWD/wpe" WITH_DEADLINE_GROUP=1 tests/with-deadline.sh 2400 $PY -m pytest -v --tb=long -p no:cacheprovider $SELECTED_TESTS
}

# run_xvfb_smoke: the X11 smoke test.  FreeBSD installs the server as a
# package, so a missing one is a failure there; the other two ship it in
# their base sets and skip the step when it is not on the PATH.
run_xvfb_smoke() {
  if [ "$os" = freebsd ] || command -v Xvfb >/dev/null 2>&1; then
    WITH_DEADLINE_GROUP=1 tests/with-deadline.sh 300 sh contrib/bsd-test/xvfb_smoke.sh "$PWD" > bsd-out/xvfb.log 2>&1 \
      || { rc=1; tail -20 bsd-out/xvfb.log; }
  fi
}

# The files whose rows hold the debugger on a BSD: pdb (Python's own, in every
# package of it), gdb's line interface and its MI where gdb is installed
# (FreeBSD's package; NetBSD and OpenBSD ship an older one in base), and the
# stand-ins for sdb, dbx and xdb, which need only the shell.  A row that needs
# a tool the machine lacks (dlv, rustc, a68g, scala-cli, lldb-dap, a JDK,
# gcc) skips naming it, through tests/host_tools.py, and the list of what was
# found is written first, so a skip is read against the machine.  The file
# that takes longest stands first (see rows-side-by-side.sh); the first took
# 1700 s of a fast Linux machine by itself, so it runs in three parts.
DEBUGGER_ROW_FILES="tests/test_legacy_debuggers.py:1/3
  tests/test_legacy_debuggers.py:2/3
  tests/test_legacy_debuggers.py:3/3
  tests/test_startplan_pdb_jdb_apart.py
  tests/test_startplan_debug.py
  tests/test_debugger_command_length.py
  tests/test_debugger_chain_outcome.py"

# The files that need neither a debugger nor a display.  The assistant's: a
# system with no sandbox must say so in the pane, keep the logins out of a
# command's environment and give the signing agent to a signed commit only.
# The crash rows: whether an editor ends on a stopped terminal is the kernel's
# doing, and each system has its own.
PLAIN_ROW_FILES="tests/test_menu_file.py
  tests/test_crash_handler.py
  tests/test_ai_contain_credentials.py
  tests/test_file_manager_folder.py
  tests/test_option_file_sections.py
  tests/test_harness_tmp.py"

# run_rows SECS FILE...: the files side by side, one process per CPU at most,
# each with its own log and SECS of its own; the verdict names each.  One
# after another the debugger's files reached 2400 s on all three systems with
# nothing hung, and the last rows never ran (run 52181146020).
run_rows() {
  secs=$1
  shift
  WPE_BIN="$PWD/wpe" PY=$PY sh contrib/bsd-test/rows-side-by-side.sh bsd-out "$(sysctl -n hw.ncpu)" "$secs" "$@"
}

# write_debugger_tools_log: which debugger-side tools this machine has.
write_debugger_tools_log() {
  for tool in python3 gdb egdb lldb lldb-dap dlv rustc a68g scala-cli javac jdb gcc cc; do
    if command -v "$tool" >/dev/null 2>&1; then
      echo "have $tool: $(command -v "$tool")"
    else
      echo "no $tool"
    fi
  done > bsd-out/debugger-tools.log 2>&1
  cat bsd-out/debugger-tools.log
}

rc=0
os_environment "$os"
[ -n "$PY" ] || { echo "ci-run: no python3 installed by the prepare step"; exit 1; }
# A deadline in group mode (WITH_DEADLINE_GROUP=1, below) starts its command in
# a process group of its own.  The wrapper measures at run time which way it
# can: job control, setsid(1) or an interpreter.  A /bin/sh with no terminal
# has no job control, and where setsid(1) is missing too the interpreter is the
# way left, so it gets the one the packages installed: they do not always put it
# on PATH as python3.
WITH_DEADLINE_PYTHON=$PY
export WITH_DEADLINE_PYTHON
write_env_log

autoreconf -fi > bsd-out/autoreconf.log 2>&1 || { tail -20 bsd-out/autoreconf.log; exit 1; }
./configure --without-gpm --disable-dependency-tracking \
  --enable-ai --enable-ai-agent-host > bsd-out/configure.log 2>&1 \
  || { tail -30 bsd-out/configure.log; exit 1; }
grep -E 'math library|libvterm|X11|wide curses|AI' bsd-out/configure.log
WITH_DEADLINE_GROUP=1 tests/with-deadline.sh 600 gmake -j"$(sysctl -n hw.ncpu)" > bsd-out/build.log 2>&1 \
  || { grep -nE 'error:|undefined|ld:' bsd-out/build.log | head -40; exit 1; }
append_nm_to_env_log

if [ -n "$SELECTED_TESTS" ]; then
  run_selected_tests
  exit $?
fi

# Every test runs under with-deadline.sh: base timeout(1) has no KILL.
# The tests run one per CPU: one after another the suite outgrew the
# deadline (4-CPU VMs, serial against -j4, the same results: FreeBSD 15.1
# 1677 s and 458 s, NetBSD 11.1 1351 s and 419 s, OpenBSD 8.0 2619 s and
# 910 s).  A loaded machine gets the wait scale the Linux jobs use, which
# widens only the timing bounds the rows document as load-dependent.
# The outer deadline runs in group mode, so a `gmake check` that reaches it
# ends with its sub-makes and the tests they were running, and its verdict
# names them: a signal to the top make alone left those writing into
# check.log after the verdict, and the FreeBSD job of run 50780956220
# printed NO SUMMARY over a log that ended with 226 passes and no failure.
# The per-test runner stays in the default mode, where a test's children
# are the test's own.
XWPE_TEST_WAIT_SCALE=${XWPE_TEST_WAIT_SCALE:-3}
export XWPE_TEST_WAIT_SCALE
# -k: a test program that does not compile here must not hide the next one, nor
# the tests that do; the status is still a failure.  The errors are shown in the
# job's own log, so the artifact need not be fetched to read them.
#
# OpenBSD starts a process about three times slower than the other two, and the
# source checks start thousands: one that takes 84 s on NetBSD 11.1 was cut at
# 300 s there while it still worked.
case $os in
  openbsd) one_test_s=900 all_tests_s=4500 ;;
  *) one_test_s=300 all_tests_s=2700 ;;
esac
WITH_DEADLINE_GROUP=1 tests/with-deadline.sh "$all_tests_s" gmake -k -j"$(sysctl -n hw.ncpu)" check \
  LOG_COMPILER="$PWD/tests/with-deadline.sh $one_test_s" > bsd-out/check.log 2>&1
check_rc=$?
echo "gmake check exit status: $check_rc"
grep -nE ': error: |undefined (reference|symbol)' bsd-out/check.log | head -40
grep -cE '^(PASS|FAIL|SKIP|ERROR|TIMEOUT):' bsd-out/check.log
# bsd-known-failures.sh reads each failing test's own log from the folder of
# check.log, so the logs must be there before it runs; the copy at the end
# picks up whatever the probes and pytest wrote after.
cp test-suite.log test_*.log tests/*.log bsd-out/ 2>/dev/null
# The verdict goes to a file first so the script's exit status is not lost in
# a pipe; the file is then shown, and the artifact carries it.
sh tests/bsd-known-failures.sh "$os" bsd-out/check.log "$check_rc" > bsd-out/known-failures.log 2>&1 || rc=1
cat bsd-out/known-failures.log
{ cc -O2 -o /tmp/probe contrib/bsd-test/sgr_mouse_probe.c -lutil \
  && WITH_DEADLINE_GROUP=1 tests/with-deadline.sh 300 /tmp/probe ./we xterm-256color; } \
  > bsd-out/probe.log 2>&1 || { rc=1; tail -20 bsd-out/probe.log; }
run_xvfb_smoke
# The lists are split on blanks; a path in them has none.
run_rows 600 $PLAIN_ROW_FILES || rc=1
write_debugger_tools_log
run_rows 2400 $DEBUGGER_ROW_FILES || rc=1
cp test-suite.log test_*.log tests/*.log bsd-out/ 2>/dev/null
exit $rc
