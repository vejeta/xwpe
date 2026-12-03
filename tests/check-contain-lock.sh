#!/bin/sh
# check-contain-lock.sh -- Landlock and seccomp have one owner, we_contain_lock.c.
#
# The second layer of a command's sandbox (the helper's file rules and its
# system call filter) is one piece of code: the places a command may reach, the
# calls that undo them and the architecture check that stops a foreign system
# call table from walking round them are judged together.  A second file that
# makes its own Landlock ruleset or its own seccomp filter would be judged by
# nobody, and a rule written for the native system call numbers is bypassed
# by the number of another table.  The system calls are spelled only in
# we_contain_lock.c; the editor (we_contain.c) builds the helper's options and
# the helper (xwpe-contain.c) calls wpe_lock_apply.
#
#   check-contain-lock.sh [--srcdir DIR]
#
# Rule 1: no top-level *.c file but we_contain_lock.c names a Landlock or a
# seccomp system call, constant or header (landlock_create_ruleset,
# landlock_add_rule, landlock_restrict_self, __NR_landlock, <linux/landlock.h>,
# <seccomp.h>, <linux/seccomp.h>, seccomp_*, SCMP_*, PR_SET_SECCOMP,
# SECCOMP_MODE_*, SECCOMP_RET_*).  Comment lines are not read.
# Rule 2: we_contain_lock.c puts its architecture check before its table: the
# function that loads the table's filter is called after the one that loads the
# architecture filter (lock_arch_filter), and it refuses io_uring.
# Rule 3: the helper applies the restrictions before it forks the command: in
# xwpe-contain.c the call helper_restrict( comes before fork(.
#
# Canaries: the same scan over planted offenders must name each, and must not
# name a planted comment; a scan that fails either is wrong and fails the
# script.
#
# Exit: 0 clean, 1 offender or a wrong scanner.

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-contain-lock: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

PATTERN='(landlock_(create_ruleset|add_rule|restrict_self)|__NR_landlock|linux/landlock\.h|seccomp\.h|(^|[^a-z_])seccomp_[a-z]+[[:space:]]*\(|SCMP_|PR_SET_SECCOMP|SECCOMP_MODE_|SECCOMP_RET_)'

# Prints "file:line: text" for each offending line of the files given.
scan() {
  grep -HnE "$PATTERN" "$@" 2>/dev/null |
    grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|\*|//)'
}

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-lock 1
TMP=$WORK
for canary in 'int r = landlock_create_ruleset(0, 0, 1);' \
              '#include <seccomp.h>' \
              ' rc = prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p);' \
              ' ctx = seccomp_init(SCMP_ACT_ALLOW);'; do
  printf '%s\n' "$canary" > "$TMP/canary.c"
  if [ -z "$(scan "$TMP/canary.c")" ]; then
    echo "check-contain-lock: the scan does not see a planted offender (blind): $canary" >&2
    exit 1
  fi
done
for quiet in ' * the landlock_add_rule call is made in we_contain_lock.c' \
             '/* seccomp_load is there */' \
             ' r->landlock = "none";'; do
  printf '%s\n' "$quiet" > "$TMP/quiet.c"
  if [ -n "$(scan "$TMP/quiet.c")" ]; then
    echo "check-contain-lock: the scan names a line that makes no call: $quiet" >&2
    exit 1
  fi
done

FOUND=$(cd "$SRCDIR" && for f in *.c; do [ "$f" = we_contain_lock.c ] || scan "$f"; done)
if [ -n "$FOUND" ]; then
  echo "check-contain-lock: Landlock or seccomp outside we_contain_lock.c:" >&2
  echo "$FOUND" >&2
  exit 1
fi

LOCK="$SRCDIR/we_contain_lock.c"
if [ ! -f "$LOCK" ]; then
  echo "check-contain-lock: we_contain_lock.c is missing" >&2
  exit 1
fi
ARCH=$(grep -n 'lock_arch_filter()' "$LOCK" | grep -v 'static' | head -1 | cut -d: -f1)
TABLE=$(grep -nE 'rc = lock_(lib|table)_filter\(' "$LOCK" | head -1 | cut -d: -f1)
if [ -z "$ARCH" ] || [ -z "$TABLE" ] || [ "$ARCH" -ge "$TABLE" ]; then
  echo "check-contain-lock: the architecture filter is not loaded before the table's" >&2
  exit 1
fi
if ! grep -q '__NR_io_uring_setup' "$LOCK"; then
  echo "check-contain-lock: the table does not refuse io_uring_setup" >&2
  exit 1
fi

HELPER="$SRCDIR/xwpe-contain.c"
RESTRICT=$(grep -n 'helper_restrict(&lock,' "$HELPER" | head -1 | cut -d: -f1)
FORK=$(grep -nE '= fork\(\)' "$HELPER" | head -1 | cut -d: -f1)
if [ -z "$RESTRICT" ] || [ -z "$FORK" ] || [ "$RESTRICT" -ge "$FORK" ]; then
  echo "check-contain-lock: the helper does not restrict itself before it forks the command" >&2
  exit 1
fi
echo "check-contain-lock: ok"
exit 0
