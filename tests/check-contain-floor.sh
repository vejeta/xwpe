#!/bin/sh
# check-contain-floor.sh -- who decides that a step holds its floor.
#
# A command runs in the step without bubblewrap only if the helper held every
# hold of that step's floor in that start (we_contain_proto.h: one table, one
# judge).  Three places could let that slip, and each is held here:
#
#   Rule 1: the editor (we_contain.c) never reads a Landlock version to decide
#           anything.  A version number is an input of the table and nobody
#           else's: no `lock_abi` but the seam's cap (`lock_abi_cap`, which only
#           passes a number on), no WPE_LOCK_ABI_* constant, and no reading of
#           the version text the helper printed as a number (strtol, atoi,
#           sscanf on a lock_landlock field).  A rename of the field does not
#           get round it: the field that carries the text is named in the scan.
#   Rule 2: the floor is written once.  `wpe_contain_floor(` is defined in
#           we_contain_proto.h and no other source spells the table; the
#           enforcer (we_contain_lock.c) asks the judge before it answers 0.
#   Rule 3: the helper refuses on the channel with a status no command can
#           have, never with the exit number a command can choose: no
#           `code << HELPER_STATUS_SHIFT` in xwpe-contain.c.
#
#   check-contain-floor.sh [--srcdir DIR]
#
# Canaries: the scans run over planted offenders first and must name each, and
# must not name a planted comment or the seam's cap; a scan that fails either
# is wrong and fails the script.
#
# Exit: 0 clean, 1 offender or a wrong scanner.

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-contain-floor: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

# Rule 1: a version read by the editor.
VERSION='(lock_abi([^_a-z]|$)|WPE_LOCK_ABI_|(strtol|atoi|sscanf)[^;]*lock_landlock|lock_landlock[^;]*(strtol|atoi|sscanf))'

# Prints "file:line: text" for each offending line of the files given.
scan_version() {
  grep -HnE "$VERSION" "$@" 2>/dev/null |
    grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|\*|//)'
}

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-floor 1
TMP=$WORK
for canary in ' if (sys->lock_abi >= 6)' \
              ' x = WPE_LOCK_ABI_SCOPE;' \
              ' n = (int)strtol(sys->lock_landlock, NULL, 10);' \
              ' int v = atoi(s->lock_landlock);'; do
  printf '%s\n' "$canary" > "$TMP/canary.c"
  if [ -z "$(scan_version "$TMP/canary.c")" ]; then
    echo "check-contain-floor: the version scan does not see a planted offender (blind): $canary" >&2
    exit 1
  fi
done
for quiet in ' * the lock_abi of the seam is a cap' \
             ' v->lock_abi_cap = sys->lock_start_cap;' \
             ' strcmp(sys->lock_landlock, CONTAIN_NO_LANDLOCK) == 0' \
             '/* WPE_LOCK_ABI_SCOPE is in the table */'; do
  printf '%s\n' "$quiet" > "$TMP/quiet.c"
  if [ -n "$(scan_version "$TMP/quiet.c")" ]; then
    echo "check-contain-floor: the version scan names a line that reads no version: $quiet" >&2
    exit 1
  fi
done

EDITOR_SRC="$SRCDIR/we_contain.c"
for f in "$EDITOR_SRC" "$SRCDIR/we_contain_proto.h" "$SRCDIR/we_contain_lock.c" "$SRCDIR/xwpe-contain.c"; do
  if [ ! -f "$f" ]; then
    echo "check-contain-floor: $f is missing" >&2
    exit 1
  fi
done

FOUND=$(scan_version "$EDITOR_SRC")
if [ -n "$FOUND" ]; then
  echo "check-contain-floor: the editor reads a Landlock version (it is the table's input, nobody else's):" >&2
  echo "$FOUND" >&2
  exit 1
fi

# Rule 2: one table.
if ! grep -q 'static inline unsigned wpe_contain_floor(int step)' "$SRCDIR/we_contain_proto.h"; then
  echo "check-contain-floor: the floor's table is not in we_contain_proto.h" >&2
  exit 1
fi
OTHER=$(cd "$SRCDIR" && grep -lE 'floor_of\[|WPE_HOLD_FILTER[[:space:]]*\|[[:space:]]*WPE_HOLD_NNP' *.c 2>/dev/null)
if [ -n "$OTHER" ]; then
  echo "check-contain-floor: a second statement of the floor outside we_contain_proto.h: $OTHER" >&2
  exit 1
fi
if ! grep -q 'wpe_contain_floor_missing(' "$SRCDIR/we_contain_lock.c"; then
  echo "check-contain-floor: the enforcer does not ask the judge" >&2
  exit 1
fi
if ! grep -q 'contain_floor_missing(' "$EDITOR_SRC"; then
  echo "check-contain-floor: the editor does not ask the judge" >&2
  exit 1
fi

# Rule 3: a refusal is not an exit number.
if grep -nE 'code[[:space:]]*<<[[:space:]]*HELPER_STATUS_SHIFT|helper_give_up\(WPE_CONTAIN_HELPER_LOCK_FAILED\)' "$SRCDIR/xwpe-contain.c" >/dev/null; then
  echo "check-contain-floor: the helper refuses with an exit number a command could choose" >&2
  exit 1
fi
if ! grep -q 'WPE_CONTAIN_REFUSED_FLAG' "$SRCDIR/xwpe-contain.c"; then
  echo "check-contain-floor: the helper does not tell a refusal on the channel" >&2
  exit 1
fi
echo "check-contain-floor: ok"
exit 0
