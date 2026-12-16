#!/bin/sh
# check-contain-env-names.sh -- the variables a lane may not set come from the
# table the sandbox sets them from.
#
# The sandbox gives its command its own TMPDIR, caches and git switches
# (contain_sandbox_env in we_contain.c).  A lane that names one of them would
# replace the sandbox's value with a place that is not there inside it.  A
# second, hand-kept list of those names drifts: GOCACHE and XDG_CACHE_HOME were
# once missing from it.  The refusal reads the table itself.
#
#   check-contain-env-names.sh [--srcdir DIR]
#
# Rule 1: contain_lane_owns_name reads contain_sandbox_env.
# Rule 2: wpe_contain_env_name_refused asks contain_lane_owns_name.
# Rule 3: no name set by contain_sandbox_env is spelled again as a quoted name
# in the lane's built-names list.
#
# Canaries: a planted copy that keeps its own list must fail each rule; the
# real shape must pass; a scan that fails either is wrong and fails the script.
#
# Exit: 0 clean, 1 offender or a wrong scanner.
#
# @scenario SC-ai-contain-face-env

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-contain-env-names: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

# body FILE FUNCTION: the lines of a function, from its name line to the closing brace.
body() {
  awk -v fn="$2" '
    $0 ~ "^(static )?[a-z ]*[a-z_]+ \\*?" fn "\\(" { on = 1 }
    on { print }
    on && /^}/ { exit }' "$1"
}

# names FILE: the names contain_sandbox_env sets, one per line.
names() {
  awk '/contain_sandbox_env\[\] = \{/ { on = 1; next }
       on && /NULL/ { print; exit }
       on { print }' "$1" | grep -oE '"[A-Za-z_][A-Za-z0-9_]*=' | tr -d '"=' 
}

# check FILE: prints one problem per line.
check() {
  f=$1
  body "$f" contain_lane_owns_name | grep -q 'contain_entries_set_name(contain_sandbox_env' ||
    echo "contain_lane_owns_name does not read contain_sandbox_env"
  body "$f" wpe_contain_env_name_refused | grep -q 'contain_lane_owns_name(' ||
    echo "wpe_contain_env_name_refused does not ask contain_lane_owns_name"
  list=$(grep -E 'contain_lane_built_names\[\] *=' "$f")
  for n in $(names "$f"); do
    case $list in
      *\"$n\"*) echo "$n is set by contain_sandbox_env and spelled again in the built names" ;;
    esac
  done
}

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-env-names 1
TMP=$WORK

cat > "$TMP/good.c" <<'EOF'
static const char *const contain_sandbox_env[] = {
 "TMPDIR=/tmp", "GOCACHE=/tmp/go-build", NULL
};
static const char *const contain_lane_built_names[] = { "PATH", "HOME", "TERM", NULL };
static int contain_lane_owns_name(const char *name)
{
 return contain_entries_set_name(contain_sandbox_env, name);
}
int wpe_contain_env_name_refused(const char *name)
{
 return contain_lane_owns_name(name);
}
EOF
cat > "$TMP/hand_list.c" <<'EOF'
static const char *const contain_sandbox_env[] = {
 "TMPDIR=/tmp", "GOCACHE=/tmp/go-build", NULL
};
static const char *const contain_lane_built_names[] = { "PATH", "HOME", "TMPDIR", "TERM", NULL };
static int contain_lane_owns_name(const char *name)
{
 return contain_in_array(contain_lane_built_names, name);
}
int wpe_contain_env_name_refused(const char *name)
{
 return contain_lane_owns_name(name);
}
EOF
cat > "$TMP/bypass.c" <<'EOF'
static const char *const contain_sandbox_env[] = {
 "TMPDIR=/tmp", NULL
};
static int contain_lane_owns_name(const char *name)
{
 return contain_entries_set_name(contain_sandbox_env, name);
}
int wpe_contain_env_name_refused(const char *name)
{
 return contain_in_array(contain_injection_names, name);
}
EOF
if [ -n "$(check "$TMP/good.c")" ]; then
  echo "check-contain-env-names: the scan names a well-formed file: $(check "$TMP/good.c")" >&2
  exit 1
fi
for bad in hand_list bypass; do
  if [ -z "$(check "$TMP/$bad.c")" ]; then
    echo "check-contain-env-names: the scan does not see a planted offender (blind): $bad" >&2
    exit 1
  fi
done
if [ "$(names "$TMP/good.c" | tr '\n' ' ')" != "TMPDIR GOCACHE " ]; then
  echo "check-contain-env-names: the table reader does not read the planted table" >&2
  exit 1
fi

SRC="$SRCDIR/we_contain.c"
if [ ! -f "$SRC" ]; then
  echo "check-contain-env-names: we_contain.c is missing" >&2
  exit 1
fi
if [ -z "$(names "$SRC")" ]; then
  echo "check-contain-env-names: no name read from contain_sandbox_env in we_contain.c" >&2
  exit 1
fi
FOUND=$(check "$SRC")
if [ -n "$FOUND" ]; then
  echo "check-contain-env-names: a second list of the sandbox's own variables:" >&2
  echo "$FOUND" >&2
  exit 1
fi
echo "check-contain-env-names: ok"
exit 0
