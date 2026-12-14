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
#  3. Who stores a state.  An assignment to an element of c_sw has, as its
#     whole right-hand side, a call of e_syntax_state_after( or the name
#     WPE_SYN_START.  Any other call, variable or number on the right, and
#     any arithmetic around either, is a second owner of the state.
#  4. Who compares a state with a number.  c_sw[...] is compared only with
#     WPE_SYN_START or another c_sw[...] (the meaning of a state is the
#     owner's).
#  5. Who else reads a state.  Default-deny: a use of c_sw that is not one of
#     the forms above is "use".  The forms that are allowed: an element passed
#     as an argument to e_syntax_state_after(; the pointer tested against NULL
#     or for truth, set to NULL, freed, declared, or given by e_sc_txt( and the
#     allocators; an element on either side of the comparisons of rule 4.  A
#     mask, a switch, a copy to a variable, a pointer alias or arithmetic on
#     an element is a use.
#     Rule 2 also covers offsetof( of a lexical field.
#  6. A name built out of pieces.  The array is reached by its own name or not
#     at all: every line with a `##`, and the pieces c_, c_s and _sw standing
#     alone (the arguments of a pasting macro), are "paste".  A macro that
#     pastes other names (WPE_ACT_##id) is listed in the allow file.
#  7. A second way to the array.  A function, or a pointer to one, that returns
#     an int pointer (the type of c_sw and of the states array), a typedef of
#     an int pointer, and a function or pointer to one that returns such a
#     typedef (also when its name opens the line below the type) is "getter":
#     a call of it can be indexed and compared with no c_sw in sight, so each
#     one is listed, with its reason, and a new one is a decision.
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
      -v owners="$OWNERS" -v tdnames="$TDNAMES" "$BLANK_C"'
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
    # The text after the parenthesis that closes the first one of s at or
    # after index pos; a marker that matches nothing when it never closes.
    function after_paren(s, pos,    depth, k, n, ch) {
      depth = 0; n = length(s)
      for (k = pos; k <= n; k++) {
        ch = substr(s, k, 1)
        if (ch == "(") depth++
        else if (ch == ")") { depth--; if (depth == 0) return substr(s, k + 1) }
      }
      return "\001open"
    }
    # Whether rhs, the text after an equals sign, is the owner call or the
    # named constant and nothing else before the semicolon.
    function rhs_is_owner(rhs,    tail) {
      if (rhs ~ /^[ \t]*WPE_SYN_START[ \t]*;/) return 1
      if (rhs !~ /^[ \t]*e_syntax_state_after[ \t]*\(/) return 0
      tail = after_paren(rhs, index(rhs, "("))
      return tail ~ /^[ \t]*;/
    }
    # Whether the innermost call that is open at the end of before is name.
    function in_call_of(before, name,    k, n, ch, top, st, head) {
      top = 0; n = length(before)
      for (k = 1; k <= n; k++) {
        ch = substr(before, k, 1)
        if (ch == "(") {
          head = substr(before, 1, k - 1)
          sub(/[ \t]+$/, "", head)
          if (match(head, /[A-Za-z0-9_]+$/)) head = substr(head, RSTART)
          else head = ""
          st[++top] = head
        } else if (ch == ")" && top > 0) top--
      }
      return top > 0 && st[top] == name
    }
    # Rules 3, 4 and 5 for one c_sw[...]: before is the line up to it, after
    # the line from the bracket on.
    function indexed_use(before, after,    tail, rhs) {
      tail = after_bracket(after, index(after, "["))
      if (tail ~ /^[ \t]*=[^=]/) {
        rhs = tail; sub(/^[ \t]*=/, "", rhs)
        if (!rhs_is_owner(rhs)) flag("assign")
      } else if (tail ~ /^[ \t]*[=!]=/) {
        if (tail !~ /^[ \t]*[=!]=[ \t]*(WPE_SYN_START|([A-Za-z_][A-Za-z0-9_]*(->|[.]))*c_sw[ \t]*\[)/) flag("compare")
      } else if (before ~ /[=!]=[ \t]*([A-Za-z_][A-Za-z0-9_]*(->|[.]))*$/) {
        if (before !~ /(WPE_SYN_START|c_sw[ \t]*\[[^;]*\])[ \t]*[=!]=[ \t]*([A-Za-z_][A-Za-z0-9_]*(->|[.]))*$/) flag("compare")
      } else if (!(in_call_of(before, "e_syntax_state_after") &&
                   before ~ /[(,][ \t]*([A-Za-z_][A-Za-z0-9_]*(->|[.]))*$/ &&
                   tail ~ /^[ \t]*[,)]/)) {
        flag("use")
      }
    }
    # Rule 5 for the pointer itself (no bracket after it): head is the line up
    # to it without the object path in front of it, after the line from it on.
    function pointer_is_allowed(head, after) {
      if (head ~ /int[ \t]*\*[ \t]*$/ && after ~ /^[ \t]*[;,)]/) return 1
      if (after ~ /^[ \t]*([=!]=|=)[ \t]*NULL([^A-Za-z0-9_]|$)/) return 1
      if ((head ~ /(if|while)[ \t]*\([ \t]*!?[ \t]*$/ ||
           head ~ /(&&|\|\|)[ \t]*!?[ \t]*$/) &&
          after ~ /^[ \t]*(\)|&&|\|\|)/) return 1
      if (head ~ /FREE[ \t]*\([ \t]*$/ && after ~ /^[ \t]*\)/) return 1
      if (head ~ /(e_sc_txt|REALLOC|buffer_realloc)[ \t]*\([ \t]*$/ &&
          after ~ /^[ \t]*,/) return 1
      if (after ~ /^[ \t]*=[ \t]*(e_sc_txt|REALLOC|MALLOC|buffer_realloc)[ \t]*\(/) return 1
      return 0
    }
    function pointer_use(before, after,    head) {
      head = before
      sub(/([A-Za-z_][A-Za-z0-9_]*(\[[^]]*\])?(->|[.]))*$/, "", head)
      if (!pointer_is_allowed(head, after)) flag("use")
    }
    # Rules 3, 4 and 5: every c_sw on the line, as a whole word.
    function state_uses(    rest, off, pos, before, after) {
      rest = line; off = 0
      while (match(rest, /(^|[^A-Za-z0-9_])c_sw([^A-Za-z0-9_]|$)/)) {
        pos = RSTART
        if (substr(rest, pos, 1) != "c") pos++
        before = substr(line, 1, off + pos - 1)
        after = substr(rest, pos + 4)
        off += pos + 3
        rest = after
        if (after ~ /^[ \t]*\[/) indexed_use(before, after)
        else pointer_use(before, after)
      }
    }
    # Rule 3, the other end: the result of e_sc_txt( is stored into a c_sw and
    # nowhere else, and the result of e_syntax_state_after( is the whole
    # right-hand side of a store into an element of c_sw (rule 3 checks the
    # whole side; this checks that the call is on a store at all, so it is
    # not compared with a number or put through arithmetic).  A declaration
    # (the type before the name) is no call.
    function is_declaration(before) {
      return before ~ /(^|[^A-Za-z0-9_])(int|WpeSynState)[ \t]*[*]?[ \t]*$/
    }
    function scan_scan_call(    rest, off, pos, before) {
      rest = line; off = 0
      while (match(rest, /(^|[^A-Za-z0-9_])e_sc_txt[ \t]*[(]/)) {
        pos = RSTART
        if (substr(rest, pos, 1) != "e") pos++
        before = substr(line, 1, off + pos - 1)
        if (!is_declaration(before) && before !~ /c_sw[ \t]*=[ \t]*$/) flag("assign")
        off += pos + 7
        rest = substr(rest, pos + 8)
      }
    }
    function scan_state_call(    rest, off, pos, before) {
      rest = line; off = 0
      while (match(rest, /(^|[^A-Za-z0-9_])e_syntax_state_after[ \t]*[(]/)) {
        pos = RSTART
        if (substr(rest, pos, 1) != "e") pos++
        before = substr(line, 1, off + pos - 1)
        if (!is_declaration(before) &&
            before !~ /c_sw[ \t]*[[][^;]*[]][ \t]*=[ \t]*$/) flag("assign")
        off += pos + 20
        rest = substr(rest, pos + 21)
      }
    }
    # Rule 6: pieces of the array name, pasted or handed to a pasting macro.
    function scan_paste() {
      if (line ~ /##/ ||
          line ~ /(^|[^A-Za-z0-9_])(c_|c_s|c_sw)[ \t]*##/ ||
          line ~ /##[ \t]*(sw|_sw|c_sw)([^A-Za-z0-9_]|$)/ ||
          line ~ /(^|[^A-Za-z0-9_])(c_|c_s|_sw)([^A-Za-z0-9_]|$)/)
        flag("paste")
    }
    # Whether the line above ends in the type of an int pointer.
    function prev_ends_in_pointer_type() {
      if (prev ~ /(^|[^A-Za-z0-9_])(int|WpeSynState)[ \t]*[*][ \t]*$/) return 1
      if (td_re != "" && prev ~ ("(^|[^A-Za-z0-9_])" td_re "[ \t]*[*]*[ \t]*$")) return 1
      return 0
    }
    # Whether the line is a function or a function pointer whose type is a
    # typedef of an int pointer (td_re lists them, empty when there is none).
    function is_typedef_getter(    name_re) {
      if (td_re == "") return 0
      name_re = "[A-Za-z_][A-Za-z0-9_]*"
      if (line ~ ("(^|[^A-Za-z0-9_])" td_re "[ \t]*[*]*[ \t]*" name_re "[ \t]*[(]")) return 1
      return line ~ ("(^|[^A-Za-z0-9_])" td_re "[ \t]*[(][ \t]*[*]")
    }
    # Whether the line opens a K&R style declaration of a function whose
    # return type ended the line above.
    function is_split_getter(    name_re) {
      name_re = "[A-Za-z_][A-Za-z0-9_]*"
      if (prev_ends_in_pointer_type())
        return line ~ ("^[ \t]*[*]*[ \t]*" name_re "[ \t]*[(]")
      if (prev ~ /(^|[^A-Za-z0-9_])(int|WpeSynState)[ \t]*$/)
        return line ~ ("^[ \t]*[*][ \t]*[*]*[ \t]*" name_re "[ \t]*[(]")
      return 0
    }
    # Rule 7: a function, or a pointer to one, that returns an int pointer,
    # a typedef of an int pointer, and what returns that typedef.
    function scan_getter() {
      if (line ~ /(^|[^A-Za-z0-9_])(int|WpeSynState)[ \t]*[*][ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*[(]/ ||
          line ~ /(^|[^A-Za-z0-9_])(int|WpeSynState)[ \t]*[*][ \t]*[(][ \t]*[*][ \t]*[A-Za-z_][A-Za-z0-9_]*(\[[^]]*\])?[ \t]*[)][ \t]*[(]/ ||
          line ~ /(^|[^A-Za-z0-9_])typedef[ \t]+(const[ \t]+)?(int|WpeSynState)[ \t]*[*]/ ||
          is_typedef_getter() || is_split_getter())
        flag("getter")
    }
    BEGIN { blank_incom = 0; n_owners = split(owners, own, " ")
            is_owner = 0
            for (i = 1; i <= n_owners; i++) if (own[i] == file) is_owner = 1
            retired_re = "(^|[^A-Za-z0-9_])(" retired ")([^A-Za-z0-9_]|$)"
            field_re = "(->|[.])[ \t]*(" fields ")([^A-Za-z0-9_]|$)"
            offsetof_re = "offsetof[ \t]*[(][^)]*,[ \t]*(" fields ")[ \t]*[)]"
            td_re = (tdnames == "") ? "" : "(" tdnames ")"
            prev = "" }
    {
      line = blank_c($0, 0)
      if (line ~ retired_re) flag("retired")
      if (kind == "src") {
        if (!is_owner && fields != "" && (line ~ field_re || line ~ offsetof_re)) flag("fields")
        if (line ~ /c_sw/) state_uses()
        if (line ~ /e_sc_txt/) scan_scan_call()
        if (line ~ /e_syntax_state_after/) scan_state_call()
        scan_paste()
        scan_getter()
      }
      prev = line
    }' "$2"
}

# typedef_names FILE... - the names the files give to a pointer to int or to
# WpeSynState, one per line: a function that returns one is a getter too.
typedef_names() {
  awk "$BLANK_C"'
    BEGIN { blank_incom = 0 }
    {
      line = blank_c($0, 0)
      if (line ~ /(^|[^A-Za-z0-9_])typedef[ \t]+(const[ \t]+)?(int|WpeSynState)[ \t]*[*][ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*;/) {
        name = line
        sub(/[ \t]*;.*$/, "", name)
        sub(/^.*[^A-Za-z0-9_]/, "", name)
        print name
      }
    }' "$@" | sort -u
}

FIELDS=$(fields_of "$SRCDIR/WeProg.h" | tr '\n' '|' | sed 's/|$//')
TDNAMES=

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
  cat > "$WORK/we_canary5.c" <<'EOF'
/* a state read through a mask */
int canary_mask(FENSTER *f, int y) { return (f->c_sw[y] & 0xf) == 4; }
EOF
  cat > "$WORK/we_canary6.c" <<'EOF'
/* a state read by a switch */
int canary_switch(FENSTER *f, int y)
{
 switch (f->c_sw[y]) { case 5: return 1; }
 return 0;
}
EOF
  cat > "$WORK/we_canary7.c" <<'EOF'
/* the states reached through a second name */
void canary_alias(FENSTER *f, int y) { int *states = f->c_sw; states[y] = 4; }
EOF
  cat > "$WORK/we_canary8.c" <<'EOF'
/* a state stored as the constant plus a number */
void canary_sum(FENSTER *f, int y) { f->c_sw[y] = WPE_SYN_START + 5; }
void canary_call_sum(FENSTER *f, int y)
{
 f->c_sw[y] = e_syntax_state_after(f->ed->b, y, f->c_sw[y]) + 1;
}
EOF
  cat > "$WORK/we_canary9.c" <<'EOF'
/* a lexical field read by its offset */
int canary_offset(void) { return offsetof(WpeSyntaxRule, string_constant); }
EOF
  cat > "$WORK/we_canary10.c" <<'EOF'
/* the filled array kept under another name, or thrown away */
void canary_scan_alias(FENSTER *f) { int *states = e_sc_txt(NULL, f->b); (void)states; }
EOF
  cat > "$WORK/we_canary11.c" <<'EOF'
/* the state after a row compared with a number */
int canary_state_compare(BUFFER *b, int y) { return e_syntax_state_after(b, y, 0) == 5; }
EOF
  cat > "$WORK/we_canary12.c" <<'EOF'
/* the array name built by the preprocessor */
#define STATES_OF(f) ((f)->c_ ## sw)
#define PIECE(f, tail) ((f)->c_s ## tail)
#define AFTER(f, head) ((f)->head ## sw)
#define JOIN(a, b) a ## b
int canary_paste_arg(FENSTER *f, int y) { return JOIN(f->c_, sw)[y] == 5; }
EOF
  cat > "$WORK/we_canary13.c" <<'EOF'
/* a function that hands out the array */
int *state_getter(FENSTER *f) { return f->c_sw; }
int canary_getter(FENSTER *f, int y) { return state_getter(f)[y] == 5; }
EOF
  cat > "$WORK/we_canary14.c" <<'EOF'
/* a pointer to a function that hands out the array */
int *(*state_getter)(FENSTER *f);
typedef WpeSynState *(*state_getter_t)(FENSTER *f);
int *(*getters[2])(FENSTER *f);
EOF
  cat > "$WORK/we_canary15.c" <<'EOF'
/* the array name built from three pieces by a macro that pastes */
#define CAT3(a, b, c) a ## b ## c
int canary_cat3(FENSTER *f, int y) { return CAT3(f->c, _s, w)[y] == 5; }
EOF
  cat > "$WORK/we_canary16.c" <<'EOF'
/* a second name for the type of the array, and what returns it */
typedef int *row_states;
row_states
bypass_get(FENSTER *f)
{
 return f->c_sw;
}
static row_states (*bypass_ptr)(FENSTER *f);
row_states other_get(FENSTER *f);
int *
split_plain(FENSTER *f)
{
 return f->c_sw;
}
EOF
  TDNAMES=$(typedef_names "$WORK"/we_canary*.c | tr '\n' '|' | sed 's/|$//')
  cat > "$WORK/we_clean.c" <<'EOF'
/* what the rules allow */
int e_syntax_state_after(const BUFFER *b, int y, int state);
#define NOT_A_GETTER(n) (n * (int) sizeof (int))
int canary_value(int *count, int n) { return *count * n; }
int *unused_name = NULL;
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
void clean_pointer(FENSTER *f, BUFFER *b)
{
 if (f->c_sw && b->covered)
  FREE(f->c_sw);
 f->c_sw = NULL;
 if (!f->ed->f[0]->c_sw)
  f->c_sw = e_sc_txt(NULL, b);
 f->c_sw = REALLOC(f->c_sw, b->mx.y * sizeof(int));
 f->c_sw = e_sc_txt(f->c_sw, b);
}
EOF
  for n in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16; do
    case $n in
      1) want=retired ;; 2) want=fields ;; 3) want=assign ;; 4) want=compare ;;
      5) want=use ;; 6) want=use ;; 7) want=use ;; 8) want=assign ;; 9) want=fields ;;
      10) want=assign ;; 11) want=assign ;; 12) want=paste ;; 13) want=getter ;;
      14) want=getter ;; 15) want=paste ;; 16) want=getter ;;
    esac
    scan src "$WORK/we_canary$n.c" "$fields_all" > "$WORK/canary$n.out"
    grep -q "^$want	" "$WORK/canary$n.out" || {
      echo "check-syntax-row: FAIL (selftest: the scan does not see a $want offence in canary $n)"
      exit $BAD
    }
  done
  [ "$(grep -c '^assign	' "$WORK/canary8.out")" -eq 2 ] || {
    echo "check-syntax-row: FAIL (selftest: a state stored as the constant or the call plus a number is not both seen)"
    exit $BAD
  }
  [ "$(grep -c '^assign	' "$WORK/canary3.out")" -eq 2 ] || {
    echo "check-syntax-row: FAIL (selftest: a state stored from a call or a number is not both seen)"
    exit $BAD
  }
  [ "$(grep -c '^paste	' "$WORK/canary12.out")" -eq 5 ] || {
    echo "check-syntax-row: FAIL (selftest: the four pasting macros and the pasted argument are not all seen)"
    exit $BAD
  }
  [ "$(grep -c '^getter	' "$WORK/canary16.out")" -eq 5 ] || {
    echo "check-syntax-row: FAIL (selftest: a typedef of an int pointer, a split declaration, a function pointer and a prototype of it are not all seen)"
    exit $BAD
  }
  [ "$(grep -c '^getter	' "$WORK/canary14.out")" -eq 3 ] || {
    echo "check-syntax-row: FAIL (selftest: a function pointer, its typedef and an array of them are not all seen)"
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

TDNAMES=$(typedef_names "$SRCDIR"/*.c "$SRCDIR"/*.h | tr '\n' '|' | sed 's/|$//')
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
