#!/bin/sh
# check-key-space.sh -- text and keys never share a number.
#
# A key reader returns one int.  The editor's keys live above Unicode
# (we_keycode.h: WPE_KEY(n) is 0x200000 + n), so no character a user types
# has the number of a key.  That holds only while nobody writes a key number
# by hand, so the build fails on the code that would put a key back among the
# letters.
#
#   check-key-space.sh [--srcdir DIR] [--allow FILE] [--selftest]
#
# Rules:
#  r1. Every numeric constant of keys.h and unixkeys.h is a key of the key
#      space (WPE_KEY(n)), a control or a small number (0 to 127), or a
#      pointer code (below 0), or it is named in the allow file with its
#      reason.  A constant between 128 and 0x1fffff is a number a typed
#      letter can have.
#  r2. The flag that said "the last code was a typed character" is gone:
#      e_input_was_char, was_char, is_char and the copies the readers kept
#      (g_wl_last_was_char, e_t_unread_was_char, g_repeat_was_char) occur
#      nowhere.  The number of a code says what it is.
#  r5. In the three display readers (we_term.c, we_xterm.c, we_wayland.c) a
#      character decoded from bytes (e_utf8_to_codepoint) is given to
#      wpe_text_code on the line it is decoded, so it is text or U+FFFD and
#      never a number a key has.  A place that checks the decode first is in
#      the allow file.  The terminal's own decoder, we_keydec.c, gives every
#      character it joins to wpe_text_code before it is an event.
#  r3. No reader tells text from a key by size: the limits that said "below
#      this a code is text, from here up only when the reader says so"
#      (E_KEY_TEXT_LIMIT, E_FIELD_TEXT_LIMIT, E_PTY_TEXT_KEY_LIMIT,
#      AI_PRINTABLE_END, and the bounds E_KEY_FIRST_PRINTABLE and
#      E_PTY_FIRST_TEXT_KEY that went with them) occur nowhere.  A code is text
#      when wpe_code_is_text says so.  Rule r4 below catches the same test
#      written with a bare number.
#  r4. No we_*.c, We*.c or header compares a key variable (c, c2, key, code
#      or sw) with an integer literal from 128 to 0x10ffff, adds one to it,
#      subtracts one from it, or uses one as a case label.  After the key
#      space such a literal can only ever match a typed letter.  A line that
#      must keep one is in the allow file.
#  r6. No ctype function (isalpha, isdigit, isalnum, isprint, isspace,
#      isupper, islower, ispunct, isgraph, iscntrl, isxdigit, toupper,
#      tolower) is called on a bare key variable: the argument of a ctype
#      function must be a byte, and a key is no byte.  A text scanner whose
#      variable is a byte is in the allow file.
#
#  r7. No key variable (c, c2, key, code or sw) is masked or reduced with & or
#      % by a number from 256 up or by WPE_KEY_SHIFT_OFFSET or
#      WPE_KEY_CTRL_OFFSET, and no wpe_key_number() result is reduced with %,
#      &, / or >>.  A key's plain form comes from wpe_key_unshifted, which
#      answers -1 for a typed letter; a mask on the code itself reads a letter
#      whose code point lies near a key number as that key.  A flag word that
#      is no key is in the allow file.
#
# The allow file holds one line per place: FILE | RULE | CODE | REASON.  CODE
# is the line of code with its white space squeezed to single blanks (the name
# of the constant for r1).  An allowed place that the scan no longer finds
# fails the check: the file shrinks as the debts go.
#
# Comments and the contents of string and character literals are blanked
# before r4 and r6 read a line.
#
# Canaries (--selftest, and always at the start of a run): an offender per
# rule and a clean use of each; a scanner that does not name every offender,
# or names a clean one, fails the check as blind.
#
# Exit: 0 clean, 1 offenders, a stale allow line or a blind scanner.

SRCDIR=${srcdir:-.}
ALLOW=
SELFTEST=0
BAD=1
HERE=$(dirname "$0")

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-key-space: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/check-key-space.allow
# The compiled sample sits in the work folder and names the headers by path:
# a relative srcdir (make check gives ../..) would not find them from there.
SRCDIR=$(cd "$SRCDIR" && pwd)

. "$HERE/workdir.sh"
work_dir key-space $BAD

LC_ALL=C
export LC_ALL
BLANK_C=$(cat "$HERE/blank-c.awk")
. "$HERE/compiler.sh"

# constants HEADER... - "header NAME" for each macro of the headers whose
# body is a number, a parenthesised number, a macro or an arithmetic of them
# (a string, a character, a function-like macro or a macro of two words is
# not).
constants() {
  for h in "$@"; do
    awk -v file="$(basename "$h")" '
      /^#define[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]+/ {
        name = $2
        body = $0
        sub(/^#define[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]+/, "", body)
        sub(/\/\*.*$/, "", body)
        sub(/[ \t]+$/, "", body)
        if (body == "" || body ~ /^["\047]/) next
        if (body ~ /[A-Za-z_0-9)][ \t]+[A-Za-z_"0-9(]/ && body !~ /[-+*|&][ \t]*[A-Za-z_0-9(]/) next
        print file " " name
      }' "$h"
  done
}

# measure DIR HEADER... - "header NAME value" for each constant, from a
# program that includes the headers and prints what the compiler makes of
# them.
measure() {
  dir=$1
  shift
  list=$(constants "$@")
  {
    echo '#include <stdio.h>'
    for h in "$@"; do echo "#include \"$h\""; done
    echo 'int main(void) {'
    printf '%s\n' "$list" | awk 'NF == 2 {
      printf "printf(\"%s %s %%ld\\n\", (long)(%s));\n", $1, $2, $2 }'
    echo 'return 0; }'
  } > "$dir/measure.c"
  test_cc -I"$SRCDIR" -I"$dir" -w -o "$dir/measure" "$dir/measure.c" 2> "$dir/measure.err" ||
    { cat "$dir/measure.err"; return 1; }
  "$dir/measure"
}

# key_space_offenders MEASURED - "header: r1 NAME value" for each constant that
# is none of a key of the space, a number from 0 to 127 or a pointer code.
key_space_offenders() {
  awk '
    function in_space(v) { return v >= 2097152 && v <= 2162687 }
    NF == 3 {
      v = $3 + 0
      if (in_space(v) || v < 128) next
      print $1 ": r1 " $2
    }' "$1"
}

# scan FILE... - "file:line: rN code" for each offender of r4 and r6.
scan() {
  awk "$BLANK_C"'
    function hexval(s,   i, n, d, c, len) {
      s = tolower(substr(s, 3)); n = 0; len = length(s)
      for (i = 1; i <= len; i++) {
        c = substr(s, i, 1)
        d = index("0123456789abcdef", c) - 1
        n = n * 16 + d
      }
      return n
    }
    function litval(s) { return (s ~ /^0[xX]/) ? hexval(s) : s + 0 }
    function squeeze(s) {
      gsub(/[ \t]+/, " ", s); sub(/^ /, "", s); sub(/ $/, "", s)
      return s
    }
    # a literal is a key number when a typed letter can have it
    function text_number(s,   v) {
      v = litval(s)
      return (v >= 128 && v <= 1114111)
    }
    # the files that turn bytes of a display into a code
    function decoder_file(f) {
      return (f == "we_term.c" || f == "we_xterm.c" || f == "we_wayland.c")
    }
    # r7: a key variable masked or reduced by a number from 256 up or by a
    # Shift or Ctrl offset, or a wpe_key_number result reduced at all
    function key_reduced(line,   big, op) {
      big = "(25[6-9]|2[6-9][0-9]|[3-9][0-9][0-9]|[0-9][0-9][0-9][0-9]+|0[xX]0*[1-9a-fA-F][0-9a-fA-F][0-9a-fA-F]+|WPE_KEY_SHIFT_OFFSET|WPE_KEY_CTRL_OFFSET)([^A-Za-z0-9_]|$)"
      op = "[ \t]*(%|&)=?[ \t]*\\(?[ \t]*"
      if (line ~ ("(^|[^A-Za-z0-9_>.])(c|c2|key|code|sw)" op big)) return 1
      if (line ~ /wpe_key_number[ \t]*\(.*\)[ \t]*([%\/]|&[^&]|>>)/) return 1
      return 0
    }
    function note(rule, line) {
      print file ":" FNR ": " rule " " squeeze(line)
    }
    # r4: the literal @lit, with @before and @after around it
    function key_literal_use(before, after) {
      if (before ~ /(^|[^A-Za-z0-9_>.])(c|c2|key|code|sw)[ \t]*(==|!=|<=|>=|<|>|\+|-)[ \t]*\(?[ \t]*$/) return 1
      if (after ~ /^[uUlL]*[ \t]*\)?[ \t]*(==|!=|<=|>=|<|>|\+)[ \t]*(c|c2|key|code|sw)([^A-Za-z0-9_]|$)/) return 1
      if (before ~ /(^|[^A-Za-z0-9_])case[ \t]+$/) return 1
      return 0
    }
    function scan_literals(line,   rest, off, pre, lit, post, before, after, bad) {
      rest = line; off = 0; bad = 0
      while (match(rest, /0[xX][0-9a-fA-F]+|[0-9]+/)) {
        pre = substr(rest, 1, RSTART - 1)
        lit = substr(rest, RSTART, RLENGTH)
        post = substr(rest, RSTART + RLENGTH)
        before = substr(line, 1, off + RSTART - 1)
        after = post
        if (!(before ~ /[A-Za-z0-9_.]$/) && !(after ~ /^[A-Za-z_.]/ && after !~ /^[uUlL]+[^A-Za-z0-9_.]/) &&
            text_number(lit) && key_literal_use(before, after)) bad = 1
        rest = post
        off = off + RSTART + RLENGTH - 1
      }
      return bad
    }
    FNR == 1 { file = FILENAME; sub(/^.*\//, "", file); blank_incom = 0 }
    {
      line = blank_c($0, 0)
      if (line ~ /^[ \t]*#[ \t]*include/) next
      if (scan_literals(line)) note("r4", line)
      if (line ~ /(^|[^A-Za-z0-9_])(e_input_was_char|was_char|g_wl_last_was_char|e_t_unread_was_char|g_repeat_was_char|is_char)([^A-Za-z0-9_]|$)/) note("r2", line)
      if (decoder_file(file) && line !~ /^[ \t]*(static |extern )?(int|unsigned) e_utf8_to_codepoint[ \t]*\(/ &&
          line ~ /(^|[^A-Za-z0-9_])e_utf8_to_codepoint[ \t]*\(/ &&
          line !~ /wpe_text_code[ \t]*\([^;]*e_utf8_to_codepoint/) note("r5", line)
      if (line ~ /(^|[^A-Za-z0-9_])(E_KEY_TEXT_LIMIT|E_FIELD_TEXT_LIMIT|E_PTY_TEXT_KEY_LIMIT|AI_PRINTABLE_END|E_KEY_FIRST_PRINTABLE|E_PTY_FIRST_TEXT_KEY)([^A-Za-z0-9_]|$)/) note("r3", line)
      if (line ~ /(^|[^A-Za-z0-9_])(isalpha|isdigit|isalnum|isprint|isspace|isupper|islower|ispunct|isgraph|iscntrl|isxdigit|toupper|tolower)[ \t]*\([ \t]*(c|c2|key|code|sw)[ \t]*\)/) note("r6", line)
      if (file != "we_keycode.h" && key_reduced(line)) note("r7", line)
    }' "$@"
}

# planted NAME CODE - the scan of CODE in a file called NAME.
planted() {
  mkdir -p "$WORK/plant"
  printf '%s\n' "$2" > "$WORK/plant/$1"
  scan "$WORK/plant/$1"
}

# canary NAME CODE EXPECT - EXPECT is a pattern a line of the scan must match,
# or none for code the scan must not name at all.
canary() {
  got=$(planted "$1" "$2")
  if [ "$3" = none ]; then
    if [ -n "$got" ]; then
      echo "canary $1: a use that is fine was named: $got"
      return 1
    fi
    return 0
  fi
  if ! printf '%s\n' "$got" | grep -Eq "$3"; then
    echo "canary $1: a planted offender was not found (wanted $3, got: $got)"
    return 1
  fi
  return 0
}

# r1_canary EXPECT BODY - the constants of a planted header.
r1_canary() {
  mkdir -p "$WORK/r1"
  cp "$SRCDIR/we_keycode.h" "$WORK/r1/we_keycode.h"
  printf '#include "we_keycode.h"\n%s\n' "$2" > "$WORK/r1/p.h"
  mkdir -p "$WORK/r1/out"
  got=$(measure "$WORK/r1/out" "$WORK/r1/p.h" > "$WORK/r1/measured" 2> "$WORK/r1/err" &&
        key_space_offenders "$WORK/r1/measured")
  if [ "$1" = none ]; then
    if [ -n "$got" ]; then
      echo "r1 canary: a constant that is fine was named: $got"
      return 1
    fi
    return 0
  fi
  if ! printf '%s\n' "$got" | grep -Eq "$1"; then
    echo "r1 canary: a planted offender was not found (wanted $1, got: $got)"
    cat "$WORK/r1/err" "$WORK/r1/measured"
    return 1
  fi
  return 0
}

blind=0
# r1: a key number among the letters
r1_canary 'p.h: r1 BadKey' '#define BadKey 314' || blind=1
r1_canary 'p.h: r1 BadSum' '#define BadKey 20
#define BadSum (BadKey + 512)' || blind=1
r1_canary none '#define GoodKey WPE_KEY(314)
#define GoodShift (GoodKey + WPE_KEY_SHIFT_OFFSET)
#define Ctl 7
#define Pointer -100
#define Alias GoodKey
#define Text "a string"
#define Chr 0x41' || blind=1
# r4: a literal a typed letter can have, beside a key variable
canary we_x.c 'static int f(int c) { return c == 332; }' ' r4 ' || blind=1
canary we_x.c 'static int f(int sw) { return(sw + 375); }' ' r4 ' || blind=1
canary we_x.c 'static int f(int c) { if (c >= 1000 && c < 1256) return 1; return 0; }' ' r4 ' || blind=1
canary we_x.c 'static int f(int c) { switch (c) { case 1100: return 1; } return 0; }' ' r4 ' || blind=1
canary we_x.c 'static int f(int code) { return 0x400 <= code; }' ' r4 ' || blind=1
canary we_x.c 'static int f(int code) { return(code - 1014); }' ' r4 ' || blind=1
canary we_x.c 'static int f(int key) { return key != 0x10ffff; }' ' r4 ' || blind=1
# r2: the flag that said "the last code was a typed character"
canary we_x.c 'extern int e_input_was_char;' ' r2 ' || blind=1
canary we_x.c 'static void f(WpeTypedKey *k) { k->was_char = 1; }' ' r2 ' || blind=1
canary we_wlkeys.c 'void wpe_wlkeys_add(int code, int is_char) { }' ' r2 ' || blind=1
canary we_x.c 'static int g_wl_last_was_char;' ' r2 ' || blind=1
canary we_x.c 'static int buffer_record_is_char(int k) { return k; } static int is_char_start(void) { return 0; }' none || blind=1
# r5: a decoded character returned as a code without wpe_text_code
canary we_xterm.c 'static int f(unsigned char *b, int n) { return e_utf8_to_codepoint(b, n); }' ' r5 ' || blind=1
canary we_xterm.c 'static int f(unsigned char *b, int n) { return wpe_text_code(e_utf8_to_codepoint(b, n)); }' none || blind=1
canary we_xterm.c 'static int e_utf8_to_codepoint(unsigned char *b, int n)
{
 return n;
}' none || blind=1
canary we_edit.c 'static int f(unsigned char *b, int n) { return e_utf8_to_codepoint(b, n); }' none || blind=1
# r3: a size limit that tells text from a key
canary we_x.c 'static int f(int c) { return c < E_KEY_TEXT_LIMIT; }' ' r3 ' || blind=1
canary we_x.c '#define AI_PRINTABLE_END 255' ' r3 ' || blind=1
canary we_x.c 'static int f(int c) { return c >= E_FIELD_TEXT_LIMIT && x; }' ' r3 ' || blind=1
canary we_x.c 'static int f(int c) { return wpe_code_is_text(c) && MY_E_KEY_TEXT_LIMIT_X; }' none || blind=1
# r6: a ctype function on a key
canary we_x.c 'static int f(int c) { return isalpha(c); }' ' r6 ' || blind=1
canary we_x.c 'static int f(int key) { return toupper( key ); }' ' r6 ' || blind=1
# r7: a key reduced by a mask or a modulus from 256 up, or a key number reduced
canary we_x.c 'static int f(int c) { int key = c & 511; return key; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int code) { return code & 0x1ff; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int key) { return key % 512; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return c%WPE_KEY_SHIFT_OFFSET; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return c & WPE_KEY_CTRL_OFFSET; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return wpe_key_number(c) % WPE_KEY_SHIFT_OFFSET; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return wpe_key_number(c) & 255; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return wpe_key_number(c) >> 4; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return wpe_key_number(c) / 2; }' ' r7 ' || blind=1
canary we_x.c 'static int f(int c) { return c & 127; }' none || blind=1
canary we_x.c 'static int f(int c) { return c >> 4; }' none || blind=1
canary we_x.c 'static int f(int c) { return c && 1024; }' none || blind=1
canary we_x.c 'static int f(int c) { return wpe_key_unshifted(c); }' none || blind=1
canary we_x.c 'static int f(int c) { return wpe_key_number(c) == 314; }' none || blind=1
canary we_x.c 'static int f(int n) { return n & 512; }' none || blind=1
canary we_keycode.h 'static int f(int c) { return (c - WPE_KEY_BASE) % WPE_KEY_SHIFT_OFFSET; }' none || blind=1
# clean uses
canary we_x.c 'static int f(int c) { return c == CRI || c == 27 || c > 127 || c < 100; }' none || blind=1
canary we_x.c 'static char b[1024]; static int f(int n) { return n + 375; }' none || blind=1
canary we_x.c 'static int f(int c) { char buf[512]; return c < sizeof buf; }' none || blind=1
canary we_x.c 'static int f(int c) { return isalpha((unsigned char)c) + toupper(buf[0]); }' none || blind=1
canary we_x.c '/* c == 332 and isalpha(c) in a comment */ static void f(void) { say("c == 332 isalpha(c)"); }' none || blind=1
canary we_x.c 'static int f(int c) { return c == 0x7f || c + 100 > 5 || c == 0x80000000 / 2; }' none || blind=1
canary we_x.c 'static int f(int c) { return wc == 1100 || mycode == 1100; }' none || blind=1
if [ $blind -ne 0 ]; then
  echo "check-key-space: the scanner is blind"
  exit $BAD
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-key-space: canaries ok"
  exit 0
fi

if [ ! -f "$SRCDIR/keys.h" ] || [ ! -f "$SRCDIR/we_keycode.h" ]; then
  echo "check-key-space: keys.h or we_keycode.h is not under $SRCDIR" >&2
  exit $BAD
fi
if [ ! -f "$ALLOW" ]; then
  echo "check-key-space: no allow file $ALLOW" >&2
  exit $BAD
fi

mkdir -p "$WORK/real"
if ! measure "$WORK/real" "$SRCDIR/keys.h" "$SRCDIR/unixkeys.h" > "$WORK/measured"; then
  echo "check-key-space: the key headers do not compile"
  exit $BAD
fi
if [ ! -s "$WORK/measured" ]; then
  echo "check-key-space: no constant read from keys.h and unixkeys.h"
  exit $BAD
fi
key_space_offenders "$WORK/measured" > "$WORK/found.r1"

files=$(cd "$SRCDIR" && ls we_*.c We*.c *.h 2>/dev/null | grep -v -e '-protocol\.h$')
if [ -z "$files" ]; then
  echo "check-key-space: no sources under $SRCDIR" >&2
  exit $BAD
fi
# shellcheck disable=SC2086
(cd "$SRCDIR" && scan $files) > "$WORK/found.scan"

# One "FILE | RULE | CODE" key per finding, to compare with the allow file.
cat "$WORK/found.r1" "$WORK/found.scan" > "$WORK/found.all"
awk '
  / r1 / { n = split($0, p, " "); file = p[1]; sub(/:$/, "", file); print file " | r1 | " p[3]; next }
  {
    line = $0
    sub(/^[^:]*:[0-9]+: /, "", line)
    file = $0; sub(/:[0-9]+: .*$/, "", file)
    rule = line; sub(/ .*$/, "", rule)
    code = line; sub(/^[^ ]+ /, "", code)
    print file " | " rule " | " code
  }' "$WORK/found.all" | sort > "$WORK/keyed"

# the allow file as the same keys, without its reasons
awk -F' [|] ' '
  /^#/ || NF < 4 { next }
  { print $1 " | " $2 " | " $3 }' "$ALLOW" | sort > "$WORK/allowed"

# every allow line needs its reason
bad_reason=$(awk -F' [|] ' '!/^#/ && NF > 0 && (NF < 4 || $4 == "") { print }' "$ALLOW")

sort -u "$WORK/keyed" > "$WORK/keyed.u"
sort -u "$WORK/allowed" > "$WORK/allowed.u"
new=$(comm -23 "$WORK/keyed.u" "$WORK/allowed.u")
stale=$(comm -13 "$WORK/keyed.u" "$WORK/allowed.u")

status=0
if [ -n "$new" ]; then
  echo "check-key-space: a key is spelled as a number a typed letter can have, or a ctype function takes a key:"
  printf '%s\n' "$new"
  status=1
fi
if [ -n "$stale" ]; then
  echo "check-key-space: allow lines that match nothing now (remove them):"
  printf '%s\n' "$stale"
  status=1
fi
if [ -n "$bad_reason" ]; then
  echo "check-key-space: allow lines with no reason:"
  printf '%s\n' "$bad_reason"
  status=1
fi
if [ $status -eq 0 ]; then
  echo "check-key-space: ok"
fi
exit $status
