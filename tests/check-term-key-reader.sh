#!/bin/sh
# check-term-key-reader.sh -- the terminal's keyboard has one reader, one
# feeder and no timed read.
#
# we_term.c takes a byte or a curses key code off the keyboard in one
# function (e_t_next_byte), gives it to the decoder in one function
# (e_t_feed_token), asks the decoder for its deadline in three, and answers
# "no key came" in one place (e_t_read_turn).  The decoder itself (we_keydec.c)
# never reads, never waits and has no clock.  A second reader, a second feeder
# or a wait with a number of milliseconds in it is how a half arrived letter
# or arrow came to be typed as text.
#
#   check-term-key-reader.sh [--srcdir DIR] [--term FILE] [--selftest]
#
# --term names another we_term.c to scan (a file, or /dev/stdin to scan an
# older version piped in), so a rule can be shown red on the tree it is meant
# to refuse.
#
#  R1 one byte source.  A call of getch, wgetch, mvgetch, get_wch, wget_wch,
#     fk_getch or ungetch in we_term.c is in e_t_next_byte only (and in the
#     termcap build's own reader, e_t_getch and e_find_key, which no system
#     with curses compiles).
#  R2 one feeder.  e_t_next_byte(, wpe_keydec_feed( and wpe_keydec_feed_passing(
#     are called only in e_t_feed_token.
#  R3 no timed read.  timeout( appears only in e_t_next_byte, and no call of
#     e_t_next_byte has a number or a name with _MS in it for its argument.
#  R4 gone for good: the names listed in GONE appear nowhere in we_term.c, and
#     set_escdelay( has the argument 0.
#  R5 the decoder is pure.  we_keydec.c includes only we_keydec.h,
#     we_keycode.h, we_keymap.h, keys.h and the two standard headers
#     stddef.h and string.h, and calls nothing that reads, waits or tells
#     the time.
#  R6 the deadline has few users: wpe_keydec_deadline( is called only in
#     e_t_keydec_timer_sync, e_t_hold_bound_ms, e_t_next_byte,
#     e_t_input_deadline (which joins it with the note of a silent paste) and
#     e_t_half_key_ms (which tells the turn how long a half key may take).
#  R7 a turn answers 0 in one place: "return(0)" appears once in e_t_read_turn.
#  R9 the resets.  e_t_keydec_reset( is called in e_t_terminal_hand_over,
#     e_t_terminal_take_back and e_t_terminal_release, and wpe_keydec_reset(
#     is called only in e_t_keydec_reset.
#
# Without --selftest the script scans the sources and then runs the canaries:
# a clean fixture that must pass, and one fixture per rule that must be named
# by it, so a scan gone blind fails.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

HERE=$(cd "$(dirname "$0")" && pwd)
SRCDIR=${srcdir:-$HERE/..}
SELFTEST_ONLY=
TERM_C=
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --term) shift; TERM_C=$1 ;;
    --selftest) SELFTEST_ONLY=1 ;;
    -*) echo "check-term-key-reader: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir term-key-reader 2
BLANK_C=$(cat "$HERE/blank-c.awk")

GONE="INPUT_POLL_MS INPUT_NO_WAIT_MS ESC_ALT_DELAY_MS E_T_WAIT_BLOCK ungetch e_t_push_back e_t_utf8_assemble e_t_key_read_wait_ms wpe_keydec_feed_alt_lead e_t_read_raw e_t_decode_key e_t_getch_poll e_t_hold_poll e_t_take_unread_key"
KEYDEC_INCLUDES="we_keydec.h we_keycode.h we_keymap.h keys.h stddef.h string.h"
KEYDEC_FORBIDDEN='getch|read|write|poll|select|usleep|sleep|nanosleep|clock_gettime|gettimeofday|time|ioctl'

# stripped FILE: each line as "function<TAB>header<TAB>text", comments and the
# contents of strings blanked.  header is 1 for the line that opens a function.
stripped() {
  awk "$BLANK_C"'
    BEGIN { blank_incom = 0; fn = "-" }
    {
      t = blank_c($0, 0)
      hdr = 0
      if ($0 ~ /^[A-Za-z_]/ && $0 ~ /\(/ && $0 !~ /;[ \t]*$/) {
        h = t; sub(/[ \t]*\(.*/, "", h); sub(/.*[ \t*]/, "", h)
        fn = h; hdr = 1
      }
      printf "%s\t%d\t%s\n", fn, hdr, t
    }' "$1"
}

# calls TABLE REGEX OWNERS: the lines (not headers) that match REGEX in a
# function that is not one of OWNERS (space separated), as "function: text".
calls() {
  awk -F '\t' -v re="$2" -v owners=" $3 " '
    $2 == 0 && $3 ~ re && index(owners, " " $1 " ") == 0 { print $1 ": " $3 }' "$1"
}

# in_function TABLE FUNCTION REGEX: how many lines of FUNCTION match REGEX.
in_function() {
  awk -F '\t' -v f="$2" -v re="$3" '
    $2 == 0 && $1 == f && $3 ~ re { n++ } END { print n + 0 }' "$1"
}

call_re() {
  printf '(^|[^A-Za-z0-9_])(%s)[ \t]*[(]' "$1"
}

# scan TERM_C KEYDEC_C KEYDEC_H: print one line per offence, "Rn: ...".
scan() {
  tab=$WORK/scan.table
  stripped "$1" > "$tab"
  calls "$tab" "$(call_re 'fk_getch|getch|wgetch|mvgetch|get_wch|wget_wch|ungetch')" "e_t_next_byte e_t_getch e_find_key" |
    sed 's/^/R1: a read of the keyboard outside e_t_next_byte, in /'
  for f in e_t_next_byte wpe_keydec_feed wpe_keydec_feed_passing; do
    calls "$tab" "$(call_re "$f")" "e_t_feed_token" |
      sed 's/^/R2: a second feeder, in /'
  done
  calls "$tab" "$(call_re 'timeout')" "e_t_next_byte" |
    sed 's/^/R3: a timed read outside e_t_next_byte, in /'
  calls "$tab" "$(call_re 'e_t_next_byte')" "-" |
    awk -F ': ' '
      {
        s = $0
        if (match(s, /e_t_next_byte[ \t]*[(][^)]*[)]/)) {
          arg = substr(s, RSTART, RLENGTH); sub(/^[^(]*[(]/, "", arg); sub(/[)]$/, "", arg)
          if (arg !~ /^[A-Za-z_]+$/ || arg ~ /_MS/ || arg == "")
            print "R3: e_t_next_byte is asked for a number of milliseconds: " $0
        }
      }'
  for name in $GONE; do
    if awk -F '\t' -v n="$name" '$3 ~ ("(^|[^A-Za-z0-9_])" n "([^A-Za-z0-9_]|$)") { found = 1 } END { exit !found }' "$tab"; then
      echo "R4: $name is back in we_term.c"
    fi
  done
  calls "$tab" "(^|[^A-Za-z0-9_])set_escdelay[ \t]*[(][ \t]*[^0 \t)]" "-" |
    sed 's/^/R4: curses is given a wait of its own for Esc, in /'
  kd=$WORK/scan.keydec
  stripped "$2" > "$kd"
  awk -v ok=" $KEYDEC_INCLUDES " '
    /^[ \t]*#[ \t]*include/ {
      h = $0; sub(/^[^<"]*[<"]/, "", h); sub(/[>"].*/, "", h)
      if (index(ok, " " h " ") == 0) print "R5: we_keydec.c includes " h
    }' "$2"
  calls "$kd" "$(call_re "$KEYDEC_FORBIDDEN")" "-" |
    sed 's/^/R5: the decoder reads, waits or tells the time, in /'
  calls "$tab" "$(call_re 'wpe_keydec_deadline')" "e_t_keydec_timer_sync e_t_hold_bound_ms e_t_next_byte e_t_input_deadline e_t_half_key_ms" |
    sed 's/^/R6: a user of the deadline outside its owners, in /'
  n=$(in_function "$tab" e_t_read_turn '(^|[^A-Za-z0-9_])return[ \t]*[(][ \t]*0[ \t]*[)]')
  [ "$n" -eq 1 ] || echo "R7: e_t_read_turn answers 0 in $n places, not one"
  for f in e_t_terminal_hand_over e_t_terminal_take_back e_t_terminal_release; do
    n=$(in_function "$tab" "$f" '(^|[^A-Za-z0-9_])e_t_keydec_reset[ \t]*[(]')
    [ "$n" -ge 1 ] || echo "R9: $f does not reset the decoder"
  done
  calls "$tab" "$(call_re 'wpe_keydec_reset')" "e_t_keydec_reset" |
    sed 's/^/R9: a reset of the decoder outside e_t_keydec_reset, in /'
}

problems=$WORK/problems
: > "$problems"
problem() { echo "$*" >> "$problems"; }

# ---- the canaries ------------------------------------------------------------

FIX=$WORK/fixture
mkdir -p "$FIX"

cat > "$FIX/clean.c" <<'EOF'
static void e_t_keydec_reset(void)
{
 wpe_keydec_reset(&d, 1);
}
static int e_t_next_byte(int mode)
{
 long deadline = wpe_keydec_deadline(&d);
 timeout(0);
 c = getch();
 timeout(-1);
 return(c);
}
static int e_t_feed_token(int mode)
{
 c = e_t_next_byte(mode);
 wpe_keydec_feed(&d, c, 0);
 wpe_keydec_feed_passing(&d, c);
 return(0);
}
static int e_t_keydec_timer_sync(void)
{
 long deadline = wpe_keydec_deadline(&d);
 return(0);
}
static int e_t_hold_bound_ms(void)
{
 long deadline = wpe_keydec_deadline(&d);
 return(0);
}
static int e_t_read_turn(int mode, int *ev)
{
 for (;;)
 {
  if (e_t_feed_token(mode))
   continue;
  break;
 }
 return(0);
}
static void e_t_terminal_hand_over(void)
{
 e_t_keydec_reset();
}
static void e_t_terminal_take_back(void)
{
 e_t_keydec_reset();
}
static void e_t_terminal_release(void)
{
 e_t_keydec_reset();
}
static void e_t_initscr(void)
{
 set_escdelay(0);
 /* getch( in a comment, and "timeout(" in a string, are no call */
 puts("getch(");
}
EOF

cat > "$FIX/keydec.c" <<'EOF'
#include <stddef.h>
#include <string.h>

#include "we_keydec.h"
#include "we_keycode.h"
#include "we_keymap.h"
#include "keys.h"

void keydec_feed(void)
{
 memset(&x, 0, 1);
}
EOF

# expect FIXTURE_TERM FIXTURE_KEYDEC RULE: the fixture must be named by RULE;
# with RULE "none" it must be clean.
expect() {
  out=$(scan "$1" "$2")
  if [ "$3" = none ]; then
    [ -z "$out" ] || problem "canary: the clean fixture is named: $out"
    return
  fi
  case $out in
    *"$3:"*) ;;
    *) problem "canary: no $3 for its fixture (the rule is blind): $out" ;;
  esac
}

# make NAME SCRIPT...: a variant of the clean fixture, by an awk program.
variant() {
  name=$1; shift
  awk "$@" "$FIX/clean.c" > "$FIX/$name.c"
}

canaries() {
  expect "$FIX/clean.c" "$FIX/keydec.c" none

  variant r1 '{ print } END { print "static void e_other(void)"; print "{"; print " c = getch();"; print "}" }'
  expect "$FIX/r1.c" "$FIX/keydec.c" R1
  variant r1u '{ print } END { print "static void e_other(void)"; print "{"; print " ungetch(c);"; print "}" }'
  expect "$FIX/r1u.c" "$FIX/keydec.c" R1

  variant r2 '{ print } END { print "static void e_other(void)"; print "{"; print " wpe_keydec_feed(&d, c, 0);"; print "}" }'
  expect "$FIX/r2.c" "$FIX/keydec.c" R2
  variant r2b '{ print } END { print "static void e_other(void)"; print "{"; print " c = e_t_next_byte(mode);"; print "}" }'
  expect "$FIX/r2b.c" "$FIX/keydec.c" R2

  variant r3 '{ print } END { print "static void e_other(void)"; print "{"; print " timeout(50);"; print "}" }'
  expect "$FIX/r3.c" "$FIX/keydec.c" R3
  variant r3b '{ sub(/e_t_next_byte[(]mode[)]/, "e_t_next_byte(50)"); print }'
  expect "$FIX/r3b.c" "$FIX/keydec.c" R3
  variant r3c '{ sub(/e_t_next_byte[(]mode[)]/, "e_t_next_byte(POLL_MS)"); print }'
  expect "$FIX/r3c.c" "$FIX/keydec.c" R3

  variant r4 '{ print } END { print "static void e_other(void)"; print "{"; print " e_t_push_back(c);"; print "}" }'
  expect "$FIX/r4.c" "$FIX/keydec.c" R4
  variant r4b '{ sub(/set_escdelay[(]0[)]/, "set_escdelay(25)"); print }'
  expect "$FIX/r4b.c" "$FIX/keydec.c" R4

  awk '{ print } END { print "#include <curses.h>" }' "$FIX/keydec.c" > "$FIX/keydec-r5.c"
  expect "$FIX/clean.c" "$FIX/keydec-r5.c" R5
  awk '{ print } END { print "void keydec_wait(void)"; print "{"; print " poll(0, 0, 25);"; print "}" }' "$FIX/keydec.c" > "$FIX/keydec-r5b.c"
  expect "$FIX/clean.c" "$FIX/keydec-r5b.c" R5

  variant r6 '{ print } END { print "static void e_other(void)"; print "{"; print " x = wpe_keydec_deadline(&d);"; print "}" }'
  expect "$FIX/r6.c" "$FIX/keydec.c" R6

  variant r7 '/^static int e_t_read_turn/ { inf = 1 } inf && /^ +break;/ { print; print " return(0);"; next } /^}/ { inf = 0 } { print }'
  expect "$FIX/r7.c" "$FIX/keydec.c" R7

  for f in e_t_terminal_hand_over e_t_terminal_take_back e_t_terminal_release; do
    variant "r9-$f" -v fn="$f" '$0 ~ ("^static void " fn "[(]") { inf = 1 } inf && /e_t_keydec_reset[(][)]/ { next } /^}/ { inf = 0 } { print }'
    expect "$FIX/r9-$f.c" "$FIX/keydec.c" R9
  done
  variant r9x '{ print } END { print "static void e_other(void)"; print "{"; print " wpe_keydec_reset(&d, 1);"; print "}" }'
  expect "$FIX/r9x.c" "$FIX/keydec.c" R9
}

canaries

if [ -z "$SELFTEST_ONLY" ]; then
  [ -n "$TERM_C" ] || TERM_C=$SRCDIR/we_term.c
  found=$(scan "$TERM_C" "$SRCDIR/we_keydec.c")
  [ -z "$found" ] || problem "$found"
fi

if [ -s "$problems" ]; then
  echo "check-term-key-reader: FAIL"
  cat "$problems"
  exit $BAD
fi
echo "check-term-key-reader: ok"
exit 0
