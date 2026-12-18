#!/bin/sh
# check-wayland-input-method.sh -- the native Wayland input method has one
# owner.
#
# A key is turned into text, and a dead key or a Compose sequence into its
# character, by the owner of the input method (we_wlim.c).  That holds only
# while one file names libxkbcommon's Compose interface and reads the text of
# a key, while one decoder of a key press calls the owner, while the owner is
# opened once when the display connects, and while every place that throws
# keys away or loses the keyboard also drops a half typed sequence.  A second
# reader of a key's text is how a dead key was once thrown away unseen; a
# throw that forgets the owner is how an accent typed in another window came
# back glued onto the next letter.
#
#   check-wayland-input-method.sh [--srcdir DIR] [--selftest]
#
# Rules:
#  1. Every name that starts with xkb_compose_ (the Compose table, its state,
#     its feed and its status) occurs only in we_wlim.c and we_wlim.h.
#  2. Every name that starts with xkb_state_key_get_ (the text and the key
#     symbols of a key) occurs only in we_wlim.c: who may read a key's text on
#     Wayland.  The keymap's level lookups (xkb_keymap_key_get_syms_by_level)
#     are not this rule's.
#  3. wpe_wl_im_lookup is called only from wl_key_press, and wl_key_press
#     only from kbd_key and wl_repeat_give_due: the compositor's key event and
#     a held key's repeat are the only presses, and both go through the owner.
#     A name used without a call (a function pointer, a macro) is an offence.
#  4. wpe_wl_im_open is called once, from wl_connect_and_bind, and is never
#     named without a call: the owner is open before the first key, never
#     opened on one.
#  5. kbd_leave calls wpe_wl_im_focus_out; kbd_keymap calls wpe_wl_im_reset;
#     every function that calls wpe_wlkeys_drop_all calls wpe_wl_im_reset too.
#  6. No name that starts with zwp_text_input or zwp_input_method outside
#     we_wlim.c and we_wlim.h: the input method server, when there is one, is
#     the owner's.
#  7. No token pasting (##) next to an xkb or wl_im name: a macro that would
#     build a banned name and hide a use from rules 1 to 6.
#
# Identifiers are matched as whole words.  Comments and the contents of string
# and character literals are blanked, so a name inside text is not a use.  The
# functions are found by brace depth, one line at a time.  A name at the end
# of a line is a call when the next line starts with a parenthesis.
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
    *) echo "check-wayland-input-method: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir wayland-input-method $BAD

LC_ALL=C
export LC_ALL
# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$(dirname "$0")/blank-c.awk")

# WHOLE is 1 for a scan of the whole source folder: the counts and the
# functions that must exist are then judged too.
WHOLE=0

# scan FILE... - "file:line: rN function identifier" for each offender.
scan() {
  awk -v whole="$WHOLE" "$BLANK_C"'
    function note(rule, fn, tok) {
      print file ":" FNR ": " rule " " ((fn == "") ? "-" : fn) " " tok
    }
    function in_owner() { return (base == "we_wlim.c" || base == "we_wlim.h") }
    # funcname(seg) - the name before the last "(" of a definition head.
    function funcname(seg,   name) {
      if (!match(seg, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) return ""
      name = substr(seg, RSTART, RLENGTH)
      sub(/[ \t]*\($/, "", name)
      return name
    }
    # enter(line) - sets curfn when a function starts on the line, and
    # returns the depth after it.
    function enter(line,   before, t, opens, closes) {
      if (depth == 0 && index(line, "{")) {
        before = line
        sub(/\{.*$/, "", before)
        head = head " " before
        curfn = funcname(head)
        head = ""
        f_drop = 0; f_reset = 0; f_focus = 0
      }
      t = line; opens = gsub(/\{/, "", t)
      t = line; closes = gsub(/\}/, "", t)
      return depth + opens - closes
    }
    # end_function() - what the function that just ended had to call.
    function end_function() {
      if (in_owner() || base == "we_wlkeys.c" || base == "we_wlkeys.h") return
      if (curfn == "kbd_leave") { seen_leave = 1; if (!f_focus) note("r5", curfn, "no-wpe_wl_im_focus_out") }
      if (curfn == "kbd_keymap") { seen_keymap = 1; if (!f_reset) note("r5", curfn, "no-wpe_wl_im_reset") }
      if (f_drop && !f_reset) note("r5", curfn, "drops-keys-without-wpe_wl_im_reset")
    }
    function leave(newdepth) {
      depth = newdepth
      if (depth <= 0) {
        if (curfn != "") end_function()
        depth = 0; curfn = ""
      }
    }
    function note_head(line) {
      if (depth != 0 || index(line, "{")) return
      head = head " " line
      if (index(line, ";")) head = ""
    }
    # a_caller(id, fn) - may fn call the guarded function id?
    function a_caller(id, fn) {
      return (fn == id || ((id SUBSEP fn) in callers))
    }
    # guarded(id, called, fn, pp) - rules 3 and 4: where the owner is called.
    function guarded(id, called, fn, pp) {
      if (pp || !called) { note((id == "wpe_wl_im_open") ? "r4" : "r3", fn, id); return }
      if (fn == "") return
      if (id == "wpe_wl_im_open") {
        if (fn == "wl_connect_and_bind") opens++
        else note("r4", fn, id)
        return
      }
      if (!a_caller(id, fn)) note("r3", fn, id)
    }
    function use(id, called, fn, pp) {
      if (id ~ /^xkb_compose_/ && !in_owner()) note("r1", fn, id)
      if (id ~ /^xkb_state_key_get_/ && base != "we_wlim.c") note("r2", fn, id)
      if ((id ~ /^zwp_text_input/ || id ~ /^zwp_input_method/) && !in_owner()) note("r6", fn, id)
      if (id == "wl_key_press" || (id == "wpe_wl_im_lookup" && !in_owner()) ||
          (id == "wpe_wl_im_open" && !in_owner())) guarded(id, called, fn, pp)
      if (fn != "" && called) {
        if (id == "wpe_wlkeys_drop_all") f_drop = 1
        if (id == "wpe_wl_im_reset") f_reset = 1
        if (id == "wpe_wl_im_focus_out") f_focus = 1
      }
    }
    # tokens(line, pp) - every identifier of the line, with whether a
    # parenthesis follows it (on the same line, or at the start of the next).
    function tokens(line, pp,   rest, name, after) {
      if (line !~ /[^ \t]/) return
      if (pend_id != "") {
        use(pend_id, (line ~ /^[ \t]*\(/), pend_fn, pend_pp)
        pend_id = ""
      }
      rest = line
      while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
        name = substr(rest, RSTART, RLENGTH)
        after = substr(rest, RSTART + RLENGTH)
        rest = after
        if (after ~ /^[ \t]*$/) {
          pend_id = name; pend_fn = curfn; pend_pp = pp
          continue
        }
        use(name, (after ~ /^[ \t]*\(/), curfn, pp)
      }
    }
    function finish() {
      if (pend_id != "") use(pend_id, 0, pend_fn, pend_pp)
      pend_id = ""
      if (base == "we_wayland.c" && whole + 0) {
        if (!seen_leave) print file ":0: r5 kbd_leave missing"
        if (!seen_keymap) print file ":0: r5 kbd_keymap missing"
      }
    }
    BEGIN {
      paste_near = "((xkb|wl_im|wpe_wl_im)[A-Za-z0-9_]*[ \t]*##|##[ \t]*[A-Za-z0-9_]*(xkb|wl_im))"
      callers["wpe_wl_im_lookup" SUBSEP "wl_key_press"] = 1
      callers["wl_key_press" SUBSEP "kbd_key"] = 1
      callers["wl_key_press" SUBSEP "wl_repeat_give_due"] = 1
    }
    FNR == 1 {
      if (file != "") finish()
      file = FILENAME; base = file; sub(/^.*\//, "", base)
      blank_incom = 0; depth = 0; head = ""; curfn = ""; pend_id = ""
      f_drop = 0; f_reset = 0; f_focus = 0; seen_leave = 0; seen_keymap = 0
    }
    {
      line = blank_c($0, 0)
      if (line ~ /##/ && line ~ paste_near) note("r7", curfn, "##")
      if (line ~ /^[ \t]*#/) { tokens(line, 1); next }
      note_head(line)
      newdepth = enter(line)
      tokens(line, 0)
      leave(newdepth)
    }
    END {
      if (file != "") finish()
      if ((whole + 0) && opens != 1) print "-:0: r4 wl_connect_and_bind " opens + 0 "-calls-of-wpe_wl_im_open"
    }' "$@"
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

# canary_whole FILE CODE EXPECT - the same, judged as a whole source folder.
canary_whole() {
  WHOLE=1
  canary "$@"
  status=$?
  WHOLE=0
  return $status
}

OWNER_OK='#include <xkbcommon/xkbcommon-compose.h>
static struct xkb_compose_state *state;
int wpe_wl_im_lookup(struct xkb_state *s, xkb_keycode_t code)
{
 xkb_compose_state_feed(state, xkb_state_key_get_one_sym(s, code));
 return xkb_state_key_get_utf8(s, code, 0, 0);
}'
OWNER_HEADER='void wpe_wl_im_open(struct xkb_context *ctx);
int wpe_wl_im_lookup(struct xkb_state *state, xkb_keycode_t code);
#define WPE_WL_IM_TEXT_MAX 64'
WAYLAND_OK='static int wl_key_press(xkb_keycode_t code);
static int wl_key_press(xkb_keycode_t code)
{
 return wpe_wl_im_lookup(state, code, text, 8, &sym)
        + wpe_wl_im_lookup
   (state, code, text, 8, &sym);
}
static void kbd_key(void) { wl_key_press(1); }
static void wl_repeat_give_due(void)
{
 given = wl_key_press
   (key);
}
static int wl_connect_and_bind(void)
{
 ctx = xkb_context_new(0);
 wpe_wl_im_open(ctx);
 return 0;
}
static void kbd_leave(void)
{
 wpe_wlkeys_drop_all();
 wpe_wl_im_focus_out();
 wpe_wl_im_reset("leave");
}
static void kbd_keymap(void)
{
 wpe_wl_im_reset("keymap");
}
static int e_w_type_ahead_drop(int *pasted)
{
 dropped = wpe_wlkeys_drop_all();
 wpe_wl_im_reset("type-ahead dropped");
 return dropped;
}
static void wl_drop_unapplied_input(void) { wpe_wl_im_reset("lost"); wpe_wlkeys_drop_all(); }'

blind=0
# rule 1: Compose names outside the owner
canary we_wayland.c 'static void f(void) { xkb_compose_state_feed(s, k); }' ' r1 f xkb_compose_state_feed' || blind=1
canary we_wayland.c 'static struct xkb_compose_table *table;' ' r1 - xkb_compose_table' || blind=1
canary c.c 'static void f(void) { xkb_compose_state_get_status
   (s); }' ' r1 f xkb_compose_state_get_status' || blind=1
canary c.c 'static void *g = xkb_compose_table_new_from_locale;' ' r1 - xkb_compose_table_new_from_locale' || blind=1
canary c.c '#define FEED xkb_compose_state_feed' ' r1 - xkb_compose_state_feed' || blind=1
# rule 2: the text of a key read outside the owner
canary we_wayland.c 'static void f(void) { xkb_state_key_get_utf8(s, c, b, 4); }' ' r2 f xkb_state_key_get_utf8' || blind=1
canary we_wayland.c 'static int f(void) { return xkb_state_key_get_one_sym(s, c); }' ' r2 f xkb_state_key_get_one_sym' || blind=1
canary c.c 'static int f(void) { return xkb_state_key_get_syms(s, c, &p); }' ' r2 f xkb_state_key_get_syms' || blind=1
canary we_wlim.h 'static int f(void) { return xkb_state_key_get_utf8(s, c, b, 4); }' ' r2 f xkb_state_key_get_utf8' || blind=1
# rule 3: the owner called from a place that is not the one decoder
canary we_wayland.c 'static void other(void) { wpe_wl_im_lookup(s, 1, b, 8, &k); }' ' r3 other wpe_wl_im_lookup' || blind=1
canary we_wayland.c 'static void kbd_key(void) { wpe_wl_im_lookup(s, 1, b, 8, &k); }' ' r3 kbd_key wpe_wl_im_lookup' || blind=1
canary we_wayland.c 'static void other(void) { wl_key_press(1); }' ' r3 other wl_key_press' || blind=1
canary we_wayland.c 'static void wl_repeat_fire(int fd) { wl_key_press
   (1); }' ' r3 wl_repeat_fire wl_key_press' || blind=1
canary we_wayland.c 'static void other(void) { wpe_wl_im_lookup
   (s, 1, b, 8, &k); }' ' r3 other wpe_wl_im_lookup' || blind=1
canary we_wayland.c 'static int (*g)(xkb_keycode_t) = wl_key_press;' ' r3 - wl_key_press' || blind=1
canary we_wayland.c 'static void kbd_key(void) { int (*g)(xkb_keycode_t) = wl_key_press; g(1); }' ' r3 kbd_key wl_key_press' || blind=1
canary c.c '#define PRESS wl_key_press' ' r3 - wl_key_press' || blind=1
canary c.c '#define LOOK() wpe_wl_im_lookup(0, 1, 0, 0, 0)' ' r3 - wpe_wl_im_lookup' || blind=1
# rule 4: the owner opened anywhere but the connect, or named without a call
canary we_wayland.c 'static int wl_key_press(xkb_keycode_t code) { wpe_wl_im_open(ctx); return 0; }' ' r4 wl_key_press wpe_wl_im_open' || blind=1
canary we_wayland.c 'static void kbd_keymap(void) { wpe_wl_im_open
   (ctx); }' ' r4 kbd_keymap wpe_wl_im_open' || blind=1
canary we_wayland.c 'static void (*g)(struct xkb_context *) = wpe_wl_im_open;' ' r4 - wpe_wl_im_open' || blind=1
canary c.c '#define OPEN wpe_wl_im_open' ' r4 - wpe_wl_im_open' || blind=1
canary_whole we_wayland.c 'static int wl_connect_and_bind(void)
{
 wpe_wl_im_open(ctx);
 wpe_wl_im_open(ctx);
 return 0;
}
static void kbd_leave(void) { wpe_wl_im_focus_out(); }
static void kbd_keymap(void) { wpe_wl_im_reset("k"); }' ' r4 wl_connect_and_bind 2-calls-of-wpe_wl_im_open' || blind=1
canary_whole we_wayland.c 'static int wl_connect_and_bind(void)
{
 return 0;
}
static void kbd_leave(void) { wpe_wl_im_focus_out(); }
static void kbd_keymap(void) { wpe_wl_im_reset("k"); }' ' r4 wl_connect_and_bind 0-calls-of-wpe_wl_im_open' || blind=1
# rule 5: a throw of keys or a loss of the keyboard that forgets the owner
canary we_wayland.c 'static void kbd_leave(void)
{
 wpe_wl_im_reset("leave");
}' ' r5 kbd_leave no-wpe_wl_im_focus_out' || blind=1
canary we_wayland.c 'static void kbd_keymap(void)
{
 wpe_wl_im_focus_out();
}' ' r5 kbd_keymap no-wpe_wl_im_reset' || blind=1
canary we_wayland.c 'static int drop_it(void)
{
 return wpe_wlkeys_drop_all();
}' ' r5 drop_it drops-keys-without-wpe_wl_im_reset' || blind=1
canary we_wayland.c 'static int drop_it(void) { return wpe_wlkeys_drop_all(); }' ' r5 drop_it drops-keys-without-wpe_wl_im_reset' || blind=1
canary_whole we_wayland.c 'static int wl_connect_and_bind(void) { wpe_wl_im_open(c); return 0; }
static void kbd_keymap(void) { wpe_wl_im_reset("k"); }' ' r5 kbd_leave missing' || blind=1
canary_whole we_wayland.c 'static int wl_connect_and_bind(void) { wpe_wl_im_open(c); return 0; }
static void kbd_leave(void) { wpe_wl_im_focus_out(); }' ' r5 kbd_keymap missing' || blind=1
# rule 6: the input method server outside the owner
canary we_wayland.c 'static struct zwp_text_input_manager_v3 *manager;' ' r6 - zwp_text_input_manager_v3' || blind=1
canary c.c 'static void f(void) { zwp_input_method_v2_destroy(m); }' ' r6 f zwp_input_method_v2_destroy' || blind=1
canary c.c '#define IM zwp_text_input_v3_enable' ' r6 - zwp_text_input_v3_enable' || blind=1
# rule 7: a name built by token pasting
canary we_wayland.c '#define FEED(x) xkb_compose_##x
static void f(void) { }' ' r7 - ##' || blind=1
canary c.c '#define PICK(x) x##xkb_state_key_get_utf8
static void f(void) { }' ' r7 - ##' || blind=1
canary c.c '#define LOOK(x) wpe_wl_im_##x
static void f(void) { }' ' r7 - ##' || blind=1
# clean uses: nothing named
canary we_wlim.c "$OWNER_OK" none || blind=1
canary we_wlim.h "$OWNER_HEADER" none || blind=1
canary we_wayland.c "$WAYLAND_OK" none || blind=1
canary_whole we_wayland.c "$WAYLAND_OK" none || blind=1
canary c.c 'void f(void) { /* xkb_compose_state_feed xkb_state_key_get_utf8 zwp_text_input_v3 */ }' none || blind=1
canary c.c 'void f(void) { trace("xkb_compose_state_feed wpe_wl_im_lookup wl_key_press"); }' none || blind=1
canary c.c 'void f(void) { my_xkb_compose_x(); xkb_keymap_key_get_syms_by_level(k, c, 0, 0, &p); xkb_state_update_mask(s, 0, 0, 0, 0, 0, 0); }' none || blind=1
canary c.c 'void f(void) { wpe_wl_im_reset("x"); wpe_wl_im_focus_out(); wpe_wl_im_close(); wl_key_press_other(); }' none || blind=1
canary c.c '#define JOIN(a, b) a##b
#include "we_wlim.h"
static void f(void) { }' none || blind=1
if [ $blind -ne 0 ]; then
  echo "check-wayland-input-method: the scanner is blind"
  exit $BAD
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-wayland-input-method: canaries ok"
  exit 0
fi

files=$(ls "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null | grep -v -e '-protocol\.[ch]$')
if [ -z "$files" ]; then
  echo "check-wayland-input-method: no sources under $SRCDIR" >&2
  exit $BAD
fi
if [ ! -f "$SRCDIR/we_wlim.c" ]; then
  echo "check-wayland-input-method: the owner we_wlim.c is not under $SRCDIR" >&2
  exit $BAD
fi
WHOLE=1
# shellcheck disable=SC2086
found=$(scan $files)
if [ -n "$found" ]; then
  echo "check-wayland-input-method: the input method is used outside its owner:"
  printf '%s\n' "$found"
  exit 1
fi
echo "check-wayland-input-method: clean"
exit 0
