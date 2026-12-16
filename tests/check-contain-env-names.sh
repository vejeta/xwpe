#!/bin/sh
# check-contain-env-names.sh -- the variables a lane may not set come from the
# names the sandbox sets, kept in one place, and the sandbox writes each name once.
#
# The sandbox gives its command its own TMPDIR, caches and git switches (the
# fixed tables in we_contain.c).  A lane that names one of them would replace
# the sandbox's value.  A second, hand-kept list of those names drifts: GOCACHE
# and XDG_CACHE_HOME were once missing from it, and the git tables were never
# in it.  The refusal reads the tables themselves, plus the families the sandbox
# owns whole (GIT_*), and the writer keeps one entry per name.
#
#   check-contain-env-names.sh [--srcdir DIR]
#
# Rule 1: a table whose initializer holds "NAME=value" entries is named with
#         "env" (contain_*env*), so the registry rule can find it.
# Rule 2: every such table is listed in contain_owned_env_tables.
# Rule 3: contain_sandbox_owns_name reads the registry (through
#         contain_tables_set_name), the built names, the owned prefixes and the
#         identity exception; contain_tables_set_name iterates the registry.
# Rule 4: wpe_contain_env_name_refused asks contain_sandbox_owns_name.
# Rule 5: every `#define X "NAME=..."` names a variable that is in the built
#         names, in a registered table or under an owned prefix (the endpoint's
#         own two entries are exempt: a lane is never given the endpoint).
# Rule 6: no name set by a registered table is spelled again in the built names.
# Rule 7: the writer: contain_env_build and the functions it calls give the
#         child an entry only through contain_env_set, which replaces an entry
#         of the same name; the one direct contain_env_append is the inherited
#         loop, and contain_env_set itself.  A table handed to the list writer
#         or returned by contain_git_view_env is in the registry.
# Rule 8: every exported profile of we_contain.c is in the sweep row of
#         tests/test_ai_contain.c.
# Rule 9: contain_owned_env_prefixes names at least one family.
#
# What this scan does NOT see: a table that is not a `static const char *const
# NAME[]` of quoted "NAME=" entries (a struct table plus a format, a macro made
# of two names, a name list plus a format).  Those are covered by the sweep row
# of tests/test_ai_contain.c, which builds every exported profile's vector from
# an empty environment and asks the judge about every name in it.
#
# Canaries: a planted copy that breaks one rule must fail it; the real shape
# must pass; a scan that fails either is wrong and fails the script.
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

# body FILE FUNCTION: the lines of a function definition, from its name line to the closing brace.
# A prototype (a line that ends in ; before any brace) is not a definition.
body() {
  awk -v fn="$2" '
    !on && $0 ~ "^[a-z][^;=]*[ *]" fn "\\(" { on = 1; buf = ""; brace = 0 }
    on { buf = buf $0 "\n"; if ($0 ~ /{/) brace = 1
         if (!brace && $0 ~ /;[ \t]*$/) { on = 0; next }
         if ($0 ~ /^}/) { printf "%s", buf; exit } }' "$1"
}

# initializer FILE NAME: the lines of the `NAME[] = {` initializer, up to the line that closes it.
initializer() {
  awk -v nm="$2" '
    !on && $0 ~ ("[ *]" nm "\\[\\] *= *\\{") { on = 1 }
    on { print }
    on && /};/ { exit }' "$1"
}

# env_tables FILE: the name of every `static const char *const NAME[]` whose initializer holds a quoted NAME= entry.
env_tables() {
  awk '
    /^static const char \*const [A-Za-z_0-9]+\[\] *= *\{/ {
      on = 1; text = ""; nm = $0; sub(/^static const char \*const /, "", nm); sub(/\[\].*/, "", nm) }
    on { text = text $0 "\n" }
    on && /};/ { if (text ~ /"[A-Za-z_][A-Za-z0-9_]*=/) print nm; on = 0 }' "$1"
}

# names FILE TABLE: the variable names a table sets, one per line.
names() {
  initializer "$1" "$2" | grep -oE '"[A-Za-z_][A-Za-z0-9_]*=' | tr -d '"='
}

# registry FILE: the tables listed in contain_owned_env_tables, one per line.
registry() {
  initializer "$1" contain_owned_env_tables | tail -n +2 | grep -oE 'contain_[A-Za-z0-9_]+'
}

# in_list WORD LIST...: is WORD one of the LIST words?
in_list() {
  w=$1; shift
  for x in "$@"; do [ "$x" = "$w" ] && return 0; done
  return 1
}

# profiles FILE: the exported profiles, one per line.
profiles() {
  grep -oE '^const WpeContainProfile wpe_contain_[a-z_0-9]+ =' "$1" | sed 's/^const WpeContainProfile //; s/ =$//'
}

# check FILE: prints one problem per line.
check() {
  f=$1
  reg=$(registry "$f" | tr '\n' ' ')
  built=$(initializer "$f" contain_lane_built_names)
  prefixes=$(initializer "$f" contain_owned_env_prefixes | grep -oE '"[A-Z_]+"' | tr -d '"')

  [ -n "$prefixes" ] || echo "contain_owned_env_prefixes names no family, so no GIT_ name is owned by the sandbox"

  for t in $(env_tables "$f"); do
    case $t in
      contain_*env*) ;;
      *) echo "$t holds NAME= entries but its name does not say env, so the registry rule cannot see it" ;;
    esac
    in_list "$t" $reg || echo "$t holds NAME= entries and is not listed in contain_owned_env_tables"
  done

  owner=$(body "$f" contain_sandbox_owns_name)
  for w in contain_tables_set_name contain_lane_built_names wpe_contain_env_in_owned_family; do
    case $owner in
      *"$w"*) ;;
      *) echo "contain_sandbox_owns_name does not read $w" ;;
    esac
  done
  family=$(body "$f" wpe_contain_env_in_owned_family)
  for w in contain_owned_env_prefixes contain_is_git_identity; do
    case $family in
      *"$w"*) ;;
      *) echo "wpe_contain_env_in_owned_family does not read $w" ;;
    esac
  done
  case $(body "$f" contain_tables_set_name) in
    *contain_owned_env_tables*) ;;
    *) echo "contain_tables_set_name does not iterate contain_owned_env_tables" ;;
  esac
  body "$f" wpe_contain_env_name_refused | grep -q 'contain_sandbox_owns_name(' ||
    echo "wpe_contain_env_name_refused does not ask contain_sandbox_owns_name"

  for t in $reg; do
    for n in $(names "$f" "$t"); do
      case $built in
        *\"$n\"*) echo "$n is set by $t and spelled again in the built names" ;;
      esac
    done
  done

  for n in $(grep -E '^#define +[A-Za-z_0-9]+ +"[A-Z_][A-Z0-9_]*=' "$f" | sed -E 's/^#define +([A-Za-z_0-9]+) +"([A-Z_][A-Z0-9_]*)=.*/\1:\2/'); do
    def=${n%%:*}; var=${n#*:}
    case $def in CONTAIN_OLLAMA_BASE_FMT|CONTAIN_OLLAMA_KEY) continue ;; esac
    case $built in *\"$var\"*) continue ;; esac
    ok=0
    for t in $reg; do names "$f" "$t" | grep -qx "$var" && ok=1; done
    for p in $prefixes; do case $var in "$p"*) ok=1 ;; esac; done
    [ $ok = 1 ] || echo "$def gives $var, which no registry table, built name or owned prefix covers"
  done

  writer=""
  for fn in contain_env_build contain_env_add_path contain_env_append_list contain_env_append_format \
            contain_env_add_repo contain_env_add_extras; do
    writer="$writer$(body "$f" $fn)
"
  done
  direct=$(printf '%s' "$writer" | grep 'contain_env_append(' | grep -vc 'from\[i\]')
  [ "$direct" = 0 ] || echo "the writer appends an entry without contain_env_set ($direct place(s) besides the inherited loop)"
  body "$f" contain_env_set | grep -q 'contain_env_replace(' ||
    echo "contain_env_set does not replace an entry of the same name"
  used=$( { printf '%s' "$(body "$f" contain_env_add_extras)"; printf '%s' "$(body "$f" contain_git_view_env)"; } |
    grep -oE 'contain_[a-z_]*env[a-z_]*[^a-zA-Z_(]' | sed 's/.$//' | sort -u)
  for t in $used; do
    in_list "$t" $reg || echo "$t is handed to the writer but is not listed in contain_owned_env_tables"
  done
}

# profiles_missing SRC TEST: the exported profiles that the sweep row does not name.
profiles_missing() {
  for p in $(profiles "$1"); do
    grep -q "&$p[,;)]" "$2" || echo "$p is exported but the sweep row does not name it"
  done
}

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-env-names 1
TMP=$WORK

cat > "$TMP/good.c" <<'EOF'
static const char *const contain_sandbox_env[] = {
 "TMPDIR=/tmp", "GOCACHE=/tmp/go-build", NULL
};
static const char *const contain_git_env[] = {
 "GIT_CONFIG_COUNT=1",
 "GIT_NO_REPLACE_OBJECTS=1", NULL
};
static const char *const contain_lane_built_names[] = {
 "PATH", "HOME", "TERM", "GIT_DIR", NULL
};
static const char *const *const contain_owned_env_tables[] = {
 contain_sandbox_env, contain_git_env, NULL
};
static const char *const contain_owned_env_prefixes[] = { "GIT_", NULL };
#define CONTAIN_TERM_VALUE "TERM=dumb"
#define CONTAIN_GIT_DIR_ENTRY "GIT_DIR=%s"
const WpeContainProfile wpe_contain_tool = {
};
static int contain_tables_set_name(const char *name)
{
 int i;

 for (i = 0; contain_owned_env_tables[i]; i++)
  if (contain_entries_set_name(contain_owned_env_tables[i], name))
   return 1;
 return 0;
}
int wpe_contain_env_in_owned_family(const char *name)
{
 return contain_has_prefix_in(contain_owned_env_prefixes, name) && !contain_is_git_identity(name);
}
static int contain_sandbox_owns_name(const char *name)
{
 if (contain_in_array(contain_lane_built_names, name) || contain_tables_set_name(name))
  return 3;
 if (wpe_contain_env_in_owned_family(name))
  return 4;
 return 0;
}
int wpe_contain_env_name_refused(const char *name)
{
 return contain_sandbox_owns_name(name);
}
static int contain_env_set(char **vec, size_t *n, const char *entry)
{
 int replaced = contain_env_replace(vec, n, entry);

 if (replaced)
  return 0;
 return contain_env_append(vec, n, entry);
}
static const char *const *contain_git_view_env(const WpeContainProfile *p)
{
 return contain_git_env;
}
static int contain_env_add_extras(char **vec, size_t *n)
{
 return contain_env_append_list(vec, n, contain_git_view_env(p));
}
static int contain_env_append_list(char **vec, size_t *n, const char *const *entries)
{
 return contain_env_set(vec, n, entries[0]);
}
static int contain_env_add_path(char **vec, size_t *n)
{
 return contain_env_set(vec, n, "PATH=/bin");
}
static char **contain_env_build(const WpeContainProfile *p, char *const *from)
{
 size_t i, n = 0;

 for (i = 0; from && from[i]; i++) {
  if (contain_keeps(p, name) && contain_env_append(vec, &n, from[i]) != 0)
   goto fail;
 }
 contain_env_set(vec, &n, CONTAIN_TERM_VALUE);
 return vec;
}
EOF
# Each canary is the good file with one thing changed; the scan must name it.
plant() { # plant NAME OLD NEW: a copy of good.c with the one line OLD replaced by NEW (whole lines)
  awk -v old="$2" -v new="$3" '$0 == old { print new; next } { print }' "$TMP/good.c" > "$TMP/$1.c"
  cmp -s "$TMP/good.c" "$TMP/$1.c" && { echo "check-contain-env-names: canary $1 changed nothing" >&2; exit 1; }
}
plant hand_list ' "PATH", "HOME", "TERM", "GIT_DIR", NULL' ' "PATH", "HOME", "TMPDIR", "TERM", "GIT_DIR", NULL'
plant unregistered ' contain_sandbox_env, contain_git_env, NULL' ' contain_sandbox_env, NULL'
plant off_rule 'static const char *const contain_git_env[] = {' 'static const char *const contain_cache_entries[] = {
 "FOO_CACHE=/tmp", NULL
};
static const char *const contain_git_env[] = {'
plant no_prefix ' return contain_has_prefix_in(contain_owned_env_prefixes, name) && !contain_is_git_identity(name);' ' return 0;'
plant no_tables ' if (contain_in_array(contain_lane_built_names, name) || contain_tables_set_name(name))' ' if (contain_in_array(contain_lane_built_names, name))'
plant bypass ' return contain_sandbox_owns_name(name);' ' return contain_in_array(contain_injection_names, name);'
plant format '#define CONTAIN_TERM_VALUE "TERM=dumb"' '#define CONTAIN_X_VALUE "XWPE_X=1"'
plant direct_append ' contain_env_set(vec, &n, CONTAIN_TERM_VALUE);' ' contain_env_append(vec, &n, CONTAIN_TERM_VALUE);'
plant no_replace ' int replaced = contain_env_replace(vec, n, entry);' ' int replaced = 0;'
plant empty_prefixes 'static const char *const contain_owned_env_prefixes[] = { "GIT_", NULL };' 'static const char *const contain_owned_env_prefixes[] = { NULL };'
plant hidden_table ' return contain_git_env;' ' return contain_hidden_env;'

if [ -n "$(check "$TMP/good.c")" ]; then
  echo "check-contain-env-names: the scan names a well-formed file: $(check "$TMP/good.c")" >&2
  exit 1
fi
for bad in hand_list unregistered off_rule no_prefix no_tables bypass format direct_append no_replace hidden_table empty_prefixes; do
  if [ -z "$(check "$TMP/$bad.c")" ]; then
    echo "check-contain-env-names: the scan does not see a planted offender (blind): $bad" >&2
    exit 1
  fi
done
if [ "$(names "$TMP/good.c" contain_sandbox_env | tr '\n' ' ')" != "TMPDIR GOCACHE " ]; then
  echo "check-contain-env-names: the table reader does not read the planted table" >&2
  exit 1
fi
printf 'const WpeContainProfile wpe_contain_tool = {\nconst WpeContainProfile wpe_contain_hook = {\n' > "$TMP/two.c"
printf 'static const WpeContainProfile *const every[] = { &wpe_contain_tool, NULL };\n' > "$TMP/sweep.c"
if [ "$(profiles_missing "$TMP/two.c" "$TMP/sweep.c")" != "wpe_contain_hook is exported but the sweep row does not name it" ]; then
  echo "check-contain-env-names: the profile scan does not see a profile the sweep row lacks (blind)" >&2
  exit 1
fi

SRC="$SRCDIR/we_contain.c"
SWEEP="$SRCDIR/tests/test_ai_contain.c"
if [ ! -f "$SRC" ] || [ ! -f "$SWEEP" ]; then
  echo "check-contain-env-names: we_contain.c or tests/test_ai_contain.c is missing" >&2
  exit 1
fi
if [ -z "$(names "$SRC" contain_sandbox_env)" ] || [ -z "$(registry "$SRC")" ] || [ -z "$(profiles "$SRC")" ]; then
  echo "check-contain-env-names: no table, registry or profile read from we_contain.c" >&2
  exit 1
fi
FOUND="$(check "$SRC")
$(profiles_missing "$SRC" "$SWEEP")"
FOUND=$(printf '%s' "$FOUND" | grep -v '^$')
if [ -n "$FOUND" ]; then
  echo "check-contain-env-names: the sandbox's own variables are not kept in one place:" >&2
  echo "$FOUND" >&2
  exit 1
fi
echo "check-contain-env-names: ok"
exit 0
