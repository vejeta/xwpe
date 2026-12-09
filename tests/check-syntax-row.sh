#!/bin/sh
# check-syntax-row.sh -- what a row of source text is inside of has one owner.
#
# The colours of a window are one state per row: whether the row starts inside
# a string, a character constant, a block comment or a directive.  Two lexers
# once decided how a row changes that state (the painter and the scan that
# handed the state to the row below) and they disagreed, so the rows under an
# odd line were painted from the wrong start.  Now the walk of we_synrow.c is
# the only code that has a transition, and the painter and every reader of the
# next row's state go through it.  This script fails the build when a second
# lexer, or a second place that stores or reads a state, comes back.
#
#   check-syntax-row.sh [--allow FILE] [--srcdir DIR] [--list] [--selftest]
#
# Rules (the top-level .c and .h files of the editor):
#  1. Retired names.  e_mk_col, e_scfbol, e_syntax_row_leaves,
#     e_syntax_row_continues, mcsw, svmsw and bssw appear in no source file,
#     the tests' C files included.
#  2. Who reads the lexical fields of a language's rule.  Every member of
#     struct wpeSyntaxRule in WeProg.h (found by this script, so a new field
#     is covered without editing it) but the three word lists is read only in
#     we_synrow.c and WeSyntax.c (the parser).  Code that cannot read the
#     delimiters cannot compute a row's state.  WeProg.h declares them and the
#     tests' C files build rules by hand: both are outside the rule.
#  3. Who stores a state.  An assignment to an element of c_sw takes its value
#     only from e_syntax_state_after( or from WPE_SYN_START.  Any other call,
#     variable or number on the right is a second owner of the state.
#  4. Who compares a state with a number.  c_sw[...] is never compared with a
#     literal (the meaning of a state is the owner's).
#
# tests/syntax-row.allow lists what stays, "rule|file|count|why".  The count is
# the number of lines the scan finds in that file for that rule: it may only
# fall, and a line that matches nothing, or a count that is not the scan's, is
# stale.  --list prints the lines the tree needs.
#
# --selftest plants one offence per rule and a clean file in a work folder and
# fails unless the scan names each offence and nothing in the clean file (a
# scanner that sees nothing is not a check).
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
ALLOW=
LIST=0
SELFTEST=0
BAD=1
RETIRED="e_mk_col|e_scfbol|e_syntax_row_leaves|e_syntax_row_continues|mcsw|svmsw|bssw"
WORDLISTS="reserved_word long_operator single_operator"
OWNERS="we_synrow.c WeSyntax.c WeProg.h"

while [ $# -gt 0 ]; do
  case $1 in
    --allow) shift; ALLOW=$1 ;;
    --srcdir) shift; SRCDIR=$1 ;;
    --list) LIST=1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-syntax-row: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/syntax-row.allow

BLANK_C=$(cat "$HERE/blank-c.awk")
. "$HERE/workdir.sh"
work_dir syntax-row $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

# fields_of FILE - the names of the members of struct wpeSyntaxRule in FILE
# (WeProg.h), one per line, without the word lists.
fields_of() {
  awk "$BLANK_C"'
    BEGIN { blank_incom = 0 }
    { line = blank_c($0, 0) }
    line ~ /typedef[ \t]+struct[ \t]+wpeSyntaxRule[ \t]*[{]/ { inside = 1; next }
    inside && line ~ /[}][ \t]*WpeSyntaxRule/ { inside = 0 }
    inside && line ~ /;/ {
      name = line
      sub(/[ \t]*;.*$/, "", name)
      sub(/^.*[^A-Za-z0-9_]/, "", name)
      if (name != "") print name
    }' "$1" | grep -v -x -e reserved_word -e long_operator -e single_operator
}

# scan KIND FILE FIELDS - "rule<TAB>file<TAB>line<TAB>text" for each offence of
# the rules that apply to FILE.  KIND is "src" (rules 1 to 4, with rule 2
# skipped in the owners) or "test" (rule 1 only).  FIELDS is the alternation
# of lexical field names.
scan() {
  awk -v kind="$1" -v file="$(basename "$2")" -v fields="$3" -v retired="$RETIRED" \
      -v owners="$OWNERS" "$BLANK_C"'
    # The text after the bracket that closes the one at index pos of s.
    function after_bracket(s, pos,    depth, k, n, ch) {
      depth = 0; n = length(s)
      for (k = pos; k <= n; k++) {
        ch = substr(s, k, 1)
        if (ch == "[") depth++
        else if (ch == "]") { depth--; if (depth == 0) return substr(s, k + 1) }
      }
      return ""
    }
    function flag(rule) { print rule "\t" file "\t" FNR "\t" line }
    # Rules 3 and 4: every c_sw[...] on the line.
    function state_uses(    rest, off, tail, rhs, before) {
      rest = line; off = 0
      while (match(rest, /c_sw[ \t]*\[/)) {
        before = substr(line, 1, off + RSTART - 1)
        tail = after_bracket(rest, RSTART + RLENGTH - 1)
        off += RSTART + RLENGTH - 1
        rest = substr(rest, RSTART + RLENGTH)
        if (tail ~ /^[ \t]*=[^=]/) {
          rhs = tail; sub(/^[ \t]*=/, "", rhs)
          if (rhs !~ /e_syntax_state_after[ \t]*\(/ && rhs !~ /WPE_SYN_START/) flag("assign")
        } else if (tail ~ /^[ \t]*[=!]=[ \t]*-?[0-9]/ ||
                   before ~ /[0-9][ \t]*[=!]=[ \t]*[A-Za-z_>.-]*$/) {
          flag("compare")
        }
      }
    }
    BEGIN { blank_incom = 0; n_owners = split(owners, own, " ")
            is_owner = 0
            for (i = 1; i <= n_owners; i++) if (own[i] == file) is_owner = 1
            retired_re = "(^|[^A-Za-z0-9_])(" retired ")([^A-Za-z0-9_]|$)"
            field_re = "(->|[.])[ \t]*(" fields ")([^A-Za-z0-9_]|$)" }
    {
      line = blank_c($0, 0)
      if (line ~ retired_re) flag("retired")
      if (kind == "src") {
        if (!is_owner && fields != "" && line ~ field_re) flag("fields")
        if (line ~ /c_sw/) state_uses()
      }
    }' "$2"
}

FIELDS=$(fields_of "$SRCDIR/WeProg.h" | tr '\n' '|' | sed 's/|$//')

# --selftest: one offence per rule, and a clean file.
if [ $SELFTEST -eq 1 ]; then
  fields_all=$(printf '%s\n' "string_constant" "special_column" | tr '\n' '|' | sed 's/|$//')
  cat > "$WORK/we_canary1.c" <<'EOF'
/* retired lexer names */
void canary_retired(void) { int mcsw = 0; e_mk_col(a, b); }
EOF
  cat > "$WORK/we_canary2.c" <<'EOF'
/* a second reader of the delimiters */
int canary_fields(WpeSyntaxRule *cs, int c) { return c == cs->string_constant; }
EOF
  cat > "$WORK/we_canary3.c" <<'EOF'
/* a second place that stores a state */
void canary_assign(FENSTER *f, int y) { f->c_sw[y] = 5; }
void canary_assign_call(FENSTER *f, int y) { f->c_sw[y + 1] = other_scan(f, y); }
EOF
  cat > "$WORK/we_canary4.c" <<'EOF'
/* a state compared with a number */
int canary_compare(FENSTER *f, int y) { return f->c_sw[y] == 5; }
EOF
  cat > "$WORK/we_clean.c" <<'EOF'
/* what the rules allow */
#define COMMENT_NOTE "a string_constant in a literal is no read"
/* c_sw[y] = 5; in a comment is no store, cs->string_constant either */
void clean_rows(FENSTER *f, BUFFER *b, int *c_sw, int i)
{
 c_sw[0] = WPE_SYN_START;
 c_sw[i + 1] = e_syntax_state_after(b, i, c_sw[i]);
 f->c_sw[i] = e_syntax_state_after(b, i - 1, f->c_sw[i - 1]);
 if (f->c_sw[i] == WPE_SYN_START)
  f->c_sw[i + 1] = WPE_SYN_START;
 if (f->c_sw[i] == f->c_sw[i + 1])
  return;
}
EOF
  for n in 1 2 3 4; do
    case $n in 1) want=retired ;; 2) want=fields ;; 3) want=assign ;; 4) want=compare ;; esac
    scan src "$WORK/we_canary$n.c" "$fields_all" > "$WORK/canary$n.out"
    grep -q "^$want	" "$WORK/canary$n.out" || {
      echo "check-syntax-row: FAIL (selftest: the scan does not see a $want offence)"
      exit $BAD
    }
  done
  [ "$(grep -c '^assign	' "$WORK/canary3.out")" -eq 2 ] || {
    echo "check-syntax-row: FAIL (selftest: a state stored from a call or a number is not both seen)"
    exit $BAD
  }
  scan src "$WORK/we_clean.c" "$fields_all" > "$WORK/clean.out"
  [ ! -s "$WORK/clean.out" ] || {
    echo "check-syntax-row: FAIL (selftest: the scan names the clean file)"
    cat "$WORK/clean.out"
    exit $BAD
  }
  scan test "$WORK/we_canary2.c" "$fields_all" > "$WORK/test.out"
  [ ! -s "$WORK/test.out" ] || {
    echo "check-syntax-row: FAIL (selftest: a test file is held to rule 2)"
    exit $BAD
  }
  cp "$WORK/we_canary2.c" "$WORK/we_synrow.c"
  scan src "$WORK/we_synrow.c" "$fields_all" > "$WORK/owner.out"
  [ ! -s "$WORK/owner.out" ] || {
    echo "check-syntax-row: FAIL (selftest: the owner is held to rule 2)"
    exit $BAD
  }
  echo "check-syntax-row: selftest ok"
  exit 0
fi

# The field list must hold what the owner reads: an empty or short list is a
# blind rule 2.
for want in string_constant char_constant begin_comment special_column continue_column; do
  printf '%s\n' "$FIELDS" | tr '|' '\n' | grep -q -x "$want" ||
    problem "canary: $want is not among the fields found in $SRCDIR/WeProg.h"
done
for word in $WORDLISTS; do
  printf '%s\n' "$FIELDS" | tr '|' '\n' | grep -q -x "$word" &&
    problem "canary: the word list $word is among the fields"
done
sh "$0" --selftest > /dev/null 2>&1 ||
  problem "canary: the scan misses an offence (run $0 --selftest)"

: > "$WORK/scan"
for f in "$SRCDIR"/*.c "$SRCDIR"/*.h; do
  [ -f "$f" ] || continue
  scan src "$f" "$FIELDS" >> "$WORK/scan"
done
for f in "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.h; do
  [ -f "$f" ] || continue
  scan test "$f" "$FIELDS" >> "$WORK/scan"
done
# "rule file count"
awk -F'\t' '{ n[$1 " " $2]++ } END { for (k in n) print k, n[k] }' "$WORK/scan" |
  sort > "$WORK/found"

if [ $LIST -eq 1 ]; then
  awk '{ print $1 "|" $2 "|" $3 "|reason" }' "$WORK/found"
  exit 0
fi

: > "$WORK/allowed"
if [ -f "$ALLOW" ]; then
  awk -F'|' '
    /^[ \t]*(#|$)/ { next }
    {
      if (NF < 4 || $3 !~ /^[0-9]+$/ || $4 == "") { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1; next }
      key = $1 " " $2
      if (key in seen) { print "duplicate allow line for " key > "/dev/stderr"; bad = 1; next }
      seen[key] = 1
      print $1, $2, $3, $4
    }
    END { exit bad }' "$ALLOW" > "$WORK/allowed" ||
    problem "the allow file $ALLOW has malformed or duplicate lines"
else
  problem "no allow file at $ALLOW"
fi

awk '
  FILENAME == ARGV[1] { al[$1 " " $2] = $3; why[$1 " " $2] = $4; next }
  {
    key = $1 " " $2; got[key] = 1
    if (!(key in al)) {
      print "offender: " $2 " breaks the " $1 " rule (" $3 " line(s)): use the walk of we_synrow.c, or list it with its reason"; bad = 1
    } else if ($3 + 0 > al[key] + 0) {
      print "more than allowed: " $2 " has " $3 " " $1 " line(s), the allow file says " al[key] " (" why[key] ")"; bad = 1
    } else if ($3 + 0 < al[key] + 0) {
      print "fewer than the allow file says: " $2 " has " $3 " " $1 " line(s), lower the line from " al[key] " (" why[key] ")"; bad = 1
    }
  }
  END {
    for (k in al) if (!(k in got)) { print "stale entry, delete it: " k " (" why[k] ")"; bad = 1 }
    exit bad
  }' "$WORK/allowed" "$WORK/found" > "$WORK/report"
status=$?

if [ -s "$WORK/problems" ] || [ $status -ne 0 ]; then
  echo "check-syntax-row: FAIL"
  cat "$WORK/problems" "$WORK/report"
  exit $BAD
fi
echo "check-syntax-row: ok ($(awk '{ n += $3 } END { print n + 0 }' "$WORK/found") line(s) kept on purpose)"
exit 0
