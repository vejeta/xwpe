#!/bin/sh
# check-wayland-keys.sh -- the Wayland keys the compositor delivered have one
# owner.
#
# A key typed faster than the editor reads it is kept only while one piece of
# code (we_wlkeys.c) holds the queue, grows it, and counts the key it cannot
# keep.  A second reader of the old ring, or a second place that throws a key
# away, is how 63 keys once became the most the editor could take, with no
# word to the user.
#
#   check-wayland-keys.sh [--srcdir DIR] [--selftest]
#
# Rules:
#  1. The ring's old fields (key_q, key_char_q, key_head, key_tail) and the
#     owner's own static names (every identifier that starts with wlkeys_)
#     occur only in we_wlkeys.c and we_wlkeys.h.
#  2. wpe_wlkeys_add is called only from wl_key_press, the one decoder of a
#     key press (the compositor's key event and a held key's repeat both
#     call it, so both go through the input method), and wl_queue_text, which
#     queues the characters of a text one key each; wl_queue_text is called
#     only from wl_key_press.  The repeat timer's own callback only notes the
#     expiry, so a release already sent ends the repeat first.
#  3. In we_wlkeys.c, wpe_wlkeys_add has at most two return statements (a
#     code of 0, the refusal) and calls the one refusal function
#     wlkeys_refuse exactly once; wlkeys_refuse is named only there and in
#     its own definition; and the count of refusals (n_refused) is written
#     only by that function, read by the three that report it.
#  4. wpe_wlkeys_next and wpe_wlkeys_take are called only from the reader's
#     own faces: e_w_getch, e_w_take_next and wl_key_take.
#  5. The owner's test entries (wpe_wlkeys_*_for_test) occur only in
#     we_wlkeys.c and we_wlkeys.h: no editor source calls them.  They are
#     compiled into tests/test_wlkeys.c's program alone.
#  6. No token pasting (##) next to a wl or key name: a macro that would
#     build a banned name (wpe_wlkeys_##x) and hide a reader from rules 1
#     to 5.
#
# Identifiers are matched as whole words.  Comments and the contents of string
# and character literals are blanked, so a name inside text is not a use.  The
# functions are found by brace depth, one line at a time.
#
# Canaries (--selftest, and always at the start of a run): an offender per
# rule and a clean use of each; a scanner that does not name every offender,
# or names a clean one, fails the script as blind.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
SELFTEST=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-wayland-keys: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir wayland-keys $BAD

LC_ALL=C
export LC_ALL
# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$(dirname "$0")/blank-c.awk")

# scan FILE... - "file:line: rN function identifier" for each offender.
scan() {
  awk "$BLANK_C"'
    function note(rule, fn, tok) {
      print file ":" FNR ": " rule " " ((fn == "") ? "-" : fn) " " tok
    }
    # funcname(seg) - the name before the last "(" of a definition head.
    function funcname(seg,   name) {
      if (!match(seg, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) return ""
      name = substr(seg, RSTART, RLENGTH)
      sub(/[ \t]*\($/, "", name)
      return name
    }
    # what_line(line) - what a line does to the function being read: sets
    # curfn when a function starts on it, and returns the depth after it.
    function enter(line,   before, t, opens, closes) {
      if (depth == 0 && index(line, "{")) {
        before = line
        sub(/\{.*$/, "", before)
        head = head " " before
        curfn = funcname(head)
        head = ""
      }
      t = line; opens = gsub(/\{/, "", t)
      t = line; closes = gsub(/\}/, "", t)
      return depth + opens - closes
    }
    function leave(newdepth) {
      depth = newdepth
      if (depth <= 0) { depth = 0; curfn = "" }
    }
    function note_head(line) {
      if (depth != 0 || index(line, "{")) return
      head = head " " line
      if (index(line, ";")) head = ""
    }
    function in_owner() { return (base == "we_wlkeys.c" || base == "we_wlkeys.h") }
    function check(id) {
      if (!in_owner()) {
        if (id in ring || id ~ /^wlkeys_/) note("r1", curfn, id)
        if (id ~ /^wpe_wlkeys_.*_for_test$/) note("r5", curfn, id)
        if (id == "wpe_wlkeys_add" && curfn != "wl_key_press" && curfn != "wl_queue_text") note("r2", curfn, id)
        if (id == "wl_queue_text" && curfn != "" && curfn != "wl_key_press") note("r2", curfn, id)
        if ((id == "wpe_wlkeys_next" || id == "wpe_wlkeys_take") && !(curfn in faces)) note("r4", curfn, id)
        return
      }
      if (base != "we_wlkeys.c") return
      if (curfn == "wpe_wlkeys_add" && id == "return") returns++
      if (curfn == "wpe_wlkeys_add" && id == "wlkeys_refuse") refuse_calls++
      if (id == "wlkeys_refuse") refuse_names++
      if (id == "n_refused" && curfn != "" && !(curfn in may_count)) note("r3", curfn, "n_refused-outside-the-refusal")
    }
    function tokens(line,   t, n, parts, k) {
      if (!(index(line, "key_") || index(line, "wlkeys_") || index(line, "return") || index(line, "n_refused") || index(line, "wl_queue_text"))) return
      t = line
      gsub(/[^A-Za-z0-9_]+/, " ", t)
      n = split(t, parts, " ")
      for (k = 1; k <= n; k++) check(parts[k])
    }
    function finish() {
      if (base != "we_wlkeys.c") return
      if (returns > 2) print file ":0: r3 wpe_wlkeys_add " returns "-returns"
      if (refuse_calls != 1) print file ":0: r3 wpe_wlkeys_add " refuse_calls "-calls-of-wlkeys_refuse"
      if (refuse_names != 2) print file ":0: r3 wlkeys_refuse " refuse_names "-names-wanted-2"
    }
    BEGIN {
      paste_near = "(wl[A-Za-z0-9_]*|key[A-Za-z0-9_]*)[ \t]*##|##[ \t]*[A-Za-z0-9_]*(wl|key)"
      split("key_q key_char_q key_head key_tail", l, " ")
      for (k in l) ring[l[k]] = 1
      split("e_w_getch e_w_take_next wl_key_take", f, " ")
      for (k in f) faces[f[k]] = 1
      split("wlkeys_refuse wpe_wlkeys_refused_take wpe_wlkeys_counts wpe_wlkeys_end", m, " ")
      for (k in m) may_count[m[k]] = 1
    }
    FNR == 1 {
      if (file != "") finish()
      file = FILENAME; base = file; sub(/^.*\//, "", base)
      blank_incom = 0; depth = 0; head = ""; curfn = ""
      returns = 0; refuse_calls = 0; refuse_names = 0
    }
    {
      line = blank_c($0, 0)
      if (line ~ /##/ && line ~ paste_near) note("r6", curfn, "##")
      if (line ~ /^[ \t]*#/) { tokens(line); next }
      note_head(line)
      newdepth = enter(line)
      tokens(line)
      leave(newdepth)
    }
    END { if (file != "") finish() }' "$@"
}

# planted NAME CODE - the scan of CODE in a file called NAME.
planted() {
  mkdir -p "$WORK/plant"
  printf '%s\n' "$2" > "$WORK/plant/$1"
  scan "$WORK/plant/$1"
}

# canary FILE CODE EXPECT - EXPECT is a pattern a line of the scan must
# match, or none for code the scan must not name at all.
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

OWNER_OK='static void wlkeys_refuse(void)
{
 n_refused++;
}
void wpe_wlkeys_add(int code)
{
 if (code == 0)
  return;
 if (count == capacity && !wlkeys_grow())
 {
  wlkeys_refuse();
  return;
 }
 keys[count++].code = code;
}
int wpe_wlkeys_refused_take(void)
{
 return n_refused - told;
}'

blind=0
# rule 1: an old field or a static name of the owner, in the old reader's file
canary we_wayland.c 'static void f(void) { WpeWl.key_head = 0; }' ' r1 f key_head' || blind=1
canary we_wayland.c 'static int f(void) { return WpeWl
   .key_q[0]; }' ' r1 f key_q' || blind=1
canary we_wayland.c 'static void f(void) { key_char_q[0] = 1; key_tail++; }' ' r1 f key_char_q' || blind=1
canary c.c 'static void f(void) { wlkeys_grow(); }' ' r1 f wlkeys_grow' || blind=1
# rule 2: an add from a function that does not decode a key
canary we_wayland.c 'static void other(void) { wpe_wlkeys_add(1); }' ' r2 other wpe_wlkeys_add' || blind=1
canary we_wayland.c 'static void wl_repeat_fire(int fd, void *data) { wpe_wlkeys_add(2); }' ' r2 wl_repeat_fire wpe_wlkeys_add' || blind=1
canary we_wayland.c 'static void kbd_key(void) { wpe_wlkeys_add(1); }' ' r2 kbd_key wpe_wlkeys_add' || blind=1
canary we_wayland.c 'static void wl_repeat_give_due(void) { wpe_wlkeys_add(2); }' ' r2 wl_repeat_give_due wpe_wlkeys_add' || blind=1
canary we_wayland.c 'static void other(void) { wl_queue_text("ab", 2); }' ' r2 other wl_queue_text' || blind=1
canary we_wayland.c 'static void kbd_key(void) { wl_queue_text
   ("ab", 2); }' ' r2 kbd_key wl_queue_text' || blind=1
canary c.c 'int (*g)(void) = wpe_wlkeys_add;' ' r2 - wpe_wlkeys_add' || blind=1
# rule 3: the owner's add and its one refusal
canary we_wlkeys.c 'void wpe_wlkeys_add(int code)
{
 if (code == 0)
  return;
 if (full)
  return;
 if (!wlkeys_grow())
 {
  wlkeys_refuse();
  return;
 }
}
static void wlkeys_refuse(void)
{
 n_refused++;
}' ' r3 wpe_wlkeys_add 3-returns' || blind=1
canary we_wlkeys.c 'void wpe_wlkeys_add(int code)
{
 if (code == 0)
  return;
 if (full)
  wlkeys_refuse();
 wlkeys_refuse();
}
static void wlkeys_refuse(void)
{
 n_refused++;
}' ' r3 wpe_wlkeys_add 2-calls-of-wlkeys_refuse' || blind=1
canary we_wlkeys.c 'void wpe_wlkeys_add(int code)
{
 if (code == 0)
  return;
 n_refused++;
}
static void wlkeys_refuse(void)
{
 n_refused++;
}' ' r3 wpe_wlkeys_add n_refused-outside-the-refusal' || blind=1
canary we_wlkeys.c 'void wpe_wlkeys_add(int code)
{
 if (code == 0)
  return;
}
static void wlkeys_refuse(void)
{
 n_refused++;
}' ' r3 wpe_wlkeys_add 0-calls-of-wlkeys_refuse' || blind=1
canary we_wlkeys.c 'void wpe_wlkeys_add(int code)
{
 if (code == 0)
  return;
 wlkeys_refuse();
}
static void wlkeys_refuse(void)
{
 n_refused++;
}
static void wlkeys_refuse_again(void)
{
 wlkeys_refuse();
}' ' r3 wlkeys_refuse 3-names-wanted-2' || blind=1
# rule 4: a reader outside the reader's faces
canary we_wayland.c 'static int other(void) { return wpe_wlkeys_next(); }' ' r4 other wpe_wlkeys_next' || blind=1
canary we_wayland.c 'static int other(void) { return wpe_wlkeys_take(is_it,
   &want); }' ' r4 other wpe_wlkeys_take' || blind=1
# rule 5: a test entry called from the editor, on one line and split
canary we_wayland.c 'static void f(void) { wpe_wlkeys_refuse_growths_from_for_test(2); }' ' r5 f wpe_wlkeys_refuse_growths_from_for_test' || blind=1
canary c.c 'static void f(void) { wpe_wlkeys_other_for_test
   (1); }' ' r5 f wpe_wlkeys_other_for_test' || blind=1
# rule 6: a reader built by token pasting
canary we_wayland.c '#define READ(x) wpe_wlkeys_##x(0)
static void f(void) { }' ' r6 - ##' || blind=1
canary c.c '#define RING(x) key_##x
static void f(void) { }' ' r6 - ##' || blind=1
canary c.c '#define PICK(x) x##keys_next
static void f(void) { }' ' r6 - ##' || blind=1
# a macro alias of a reader is named like the reader
canary we_wayland.c '#define TAKE() wpe_wlkeys_next()
static void f(void) { }' ' r4 - wpe_wlkeys_next' || blind=1
# clean uses: nothing named
canary we_wlkeys.c "$OWNER_OK" none || blind=1
canary we_wlkeys.h '#ifdef WPE_WLKEYS_TEST_ENTRY
void wpe_wlkeys_refuse_growths_from_for_test(int nth);
#endif' none || blind=1
canary c.c '#define JOIN(a, b) a##b
#include "we_wlkeys.h"
static void f(void) { }' none || blind=1
canary we_wayland.c 'static void wl_queue_text(const char *text, int length);
static void wl_queue_text(const char *text, int length)
{
 wpe_wlkeys_add(1);
}
static int wl_key_press(int code)
{
 wl_queue_text("ab", 2);
 wpe_wlkeys_add(2);
 return 0;
}
static int e_w_getch(void) { return wpe_wlkeys_next(); }
static int e_w_take_next(int *key) { return wpe_wlkeys_next(); }
static int wl_key_take(int w) { return wpe_wlkeys_take(is_it, &w); }' none || blind=1
canary c.c 'void f(void) { /* key_head wlkeys_grow wpe_wlkeys_add(1) */ }' none || blind=1
canary c.c 'void f(void) { trace("key_head wlkeys_grow wpe_wlkeys_next"); }' none || blind=1
canary c.c 'void f(void) { int my_key_head = 0; my_key_q(); wpe_wlkeys_waiting(); wpe_wlkeys_drop_all(); }' none || blind=1
canary c.c 'void f(void) { monkey_tail = 1; }' none || blind=1
if [ $blind -ne 0 ]; then
  echo "check-wayland-keys: the scanner is blind"
  exit $BAD
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-wayland-keys: canaries ok"
  exit 0
fi

files=$(ls "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null | grep -v -e '-protocol\.[ch]$')
if [ -z "$files" ]; then
  echo "check-wayland-keys: no sources under $SRCDIR" >&2
  exit $BAD
fi
if [ ! -f "$SRCDIR/we_wlkeys.c" ]; then
  echo "check-wayland-keys: the owner we_wlkeys.c is not under $SRCDIR" >&2
  exit $BAD
fi
# shellcheck disable=SC2086
found=$(scan $files)
if [ -n "$found" ]; then
  echo "check-wayland-keys: a key is read, added or refused outside its owner:"
  printf '%s\n' "$found"
  exit 1
fi
echo "check-wayland-keys: clean"
exit 0
