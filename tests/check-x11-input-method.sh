#!/bin/sh
# check-x11-input-method.sh -- the X11 input method has one owner.
#
# A key is decoded into text, and a dead key is combined with its letter, by
# the owner of the input method (we_xim.c).  That holds only while one file
# names the input method's Xlib functions and while the owner is opened once,
# at the start of the window: a second place that opens a context, or a
# context opened on the first key, is how the first dead key of a session lost
# its accent (the key arrived before anything existed to remember it).
#
#   check-x11-input-method.sh [--srcdir DIR] [--selftest]
#
# Rules:
#  1. Every name of the input method's Xlib interface occurs only in
#     we_xim.c and we_xim.h: in code, in a macro, as a type, or as a function
#     pointer.  The names are matched by pattern, not by a list: a name that
#     starts with X, optionally continues with mb, wc or utf8, and holds IM or
#     IC (XIM, XIC, XOpenIM, XCreateIC, XSetICFocus, XmbResetIC,
#     XRegisterIMInstantiateCallback, XIMPreeditNothing, ...), a name that ends
#     in LookupString (XLookupString, XmbLookupString, Xutf8LookupString),
#     XFilterEvent and XSetLocaleModifiers.  The keysym lookups (XLookupKeysym,
#     XkbKeycodeToKeysym) are not this rule's.
#  2. e_XLookupString, the old lookup of we_xterm.c, occurs nowhere.
#  3. e_x_im_open is called once, from WeXterm.c, and is never named without a
#     call (no function pointer, no macro): the owner is opened by the window's
#     start and by nothing else.
#  4. Token pasting that builds an X name (a macro that would hide a banned
#     identifier from rule 1).
#
# Comments and the contents of string and character literals are blanked, so a
# name in prose is not a use; the headers are scanned as well as the .c files.
#
# Canaries (--selftest, and always at the start of a run): an offender per
# rule, a clean use of each; a scanner that does not name every offender, or
# names a clean one, fails the script as blind.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
SELFTEST=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-x11-input-method: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir x11-input-method $BAD

# The scan reads C as bytes (see check-wayland-frame.sh).
LC_ALL=C
export LC_ALL
BLANK_C=$(cat "$(dirname "$0")/blank-c.awk")

# scan FILE... - "file:line: rN token" for each offender, and "file:line:
# opener call" for each call of e_x_im_open that is a call (rule 3 counts
# them).
scan() {
  awk "$BLANK_C"'
    function banned_im(id) {
      if (id ~ /^X(mb|wc|utf8)?[A-Za-z0-9]*(IM|IC)[A-Za-z0-9]*$/) return 1
      if (id ~ /^X[A-Za-z0-9]*LookupString$/) return 1
      return (id == "XFilterEvent" || id == "XSetLocaleModifiers")
    }
    # follow(n, col) - the blanked text from column col of line n and the two
    # lines after it, in one string.
    function follow(n, col) {
      return substr(code[n], col) " " code[n + 1] " " code[n + 2]
    }
    # judge_token(n, col, id) - one identifier of code or of a macro line;
    # col is the column just past it.
    function judge_token(n, col, id,   rest) {
      if (banned_im(id) && !owner) print file ":" n ": r1 " id
      if (id == "e_XLookupString") print file ":" n ": r2 " id
      if (id == "e_x_im_open" && !owner) {
        rest = follow(n, col)
        if (rest !~ /^[ \t]*\(/) print file ":" n ": r3 e_x_im_open-without-call"
        else if (base != "WeXterm.c") print file ":" n ": r3 e_x_im_open-outside-WeXterm.c"
        else print file ":" n ": opener call"
      }
    }
    # scan_line(n) - the identifiers of one blanked line, and token pasting
    # that would build an X name.
    function scan_line(n,   line, rest, id, col) {
      line = code[n]
      if (line ~ /(^|[^A-Za-z0-9_])X[ \t]*##/ || line ~ /##[ \t]*[A-Za-z0-9_]*(IM|IC|LookupString|FilterEvent|LocaleModifiers)/)
        if (!owner) print file ":" n ": r4 ##"
      rest = line; col = 0
      while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
        id = substr(rest, RSTART, RLENGTH)
        col += RSTART + RLENGTH - 1
        judge_token(n, col + 1, id)
        rest = substr(rest, RSTART + RLENGTH)
      }
    }
    function finish(   n) {
      for (n = 1; n <= nl; n++) scan_line(n)
    }
    FNR == 1 {
      if (file != "") finish()
      file = FILENAME; base = file; sub(/^.*\//, "", base)
      owner = (base == "we_xim.c" || base == "we_xim.h")
      delete code; nl = 0; blank_incom = 0
    }
    {
      nl++
      code[nl] = blank_c($0, 0)
    }
    END { if (file != "") finish() }' "$@"
}

# judge FOUND - the offences in the scan's FOUND lines: every line that is not
# an opener call, and the opener calls when they are not exactly one.
judge() {
  printf '%s\n' "$1" | grep -v ': opener call$' | grep -v '^$' | sort
  calls=$(printf '%s\n' "$1" | grep -c ': opener call$')
  if [ "$calls" -ne 1 ]; then
    echo "e_x_im_open is called $calls times from WeXterm.c, it must be exactly once"
  fi
}

planted() {
  mkdir -p "$WORK/plant"
  printf '%s\n' "$3" > "$WORK/plant/$2"
  scan "$WORK/plant/$2"
}

# canary NAME FILE CODE EXPECT - EXPECT is an extended regular expression a
# line of the scan must match, or the word none for a file the scan must not
# name at all.
canary() {
  got=$(planted "$1" "$2" "$3")
  if [ "$4" = none ]; then
    if [ -n "$got" ]; then
      echo "canary $1: a use that is fine was named: $got"
      return 1
    fi
    return 0
  fi
  if ! printf '%s\n' "$got" | grep -Eq "$4"; then
    echo "canary $1: a planted offender was not found (wanted $4, got: $got)"
    return 1
  fi
  return 0
}

blind=0
# rule 1: each kind of name, on one line and split, as a pointer, as a type, in
# a macro, in a header
canary r1-openim c.c 'void f(void) { m = XOpenIM(d, 0, 0, 0); }' ' r1 XOpenIM' || blind=1
canary r1-createic c.c 'void f(void) { c = XCreateIC(m, 0); }' ' r1 XCreateIC' || blind=1
canary r1-seticfocus c.c 'void f(void) { XSetICFocus(c); }' ' r1 XSetICFocus' || blind=1
canary r1-reset c.c 'void f(void) { XmbResetIC(c); }' ' r1 XmbResetIC' || blind=1
canary r1-utf8reset c.c 'void f(void) { Xutf8ResetIC(c); }' ' r1 Xutf8ResetIC' || blind=1
canary r1-register c.c 'void f(void) { XRegisterIMInstantiateCallback(d, 0, 0, 0, cb, 0); }' ' r1 XRegisterIMInstantiateCallback' || blind=1
canary r1-style c.c 'void f(void) { s = XIMPreeditNothing; }' ' r1 XIMPreeditNothing' || blind=1
canary r1-type c.c 'static XIC held;' ' r1 XIC' || blind=1
canary r1-type-im c.c 'struct s { XIM m; };' ' r1 XIM' || blind=1
canary r1-mb c.c 'void f(void) { n = XmbLookupString(c, e, b, 1, k, s); }' ' r1 XmbLookupString' || blind=1
canary r1-utf8 c.c 'void f(void) { n = Xutf8LookupString(c, e, b, 1, k, s); }' ' r1 Xutf8LookupString' || blind=1
canary r1-wc c.c 'void f(void) { n = XwcLookupString(c, e, b, 1, k, s); }' ' r1 XwcLookupString' || blind=1
canary r1-lookup c.c 'void f(void) { n = XLookupString(e, b, 1, k, 0); }' ' r1 XLookupString' || blind=1
canary r1-filter c.c 'void f(void) { if (XFilterEvent(e, w)) return; }' ' r1 XFilterEvent' || blind=1
canary r1-modifiers c.c 'void f(void) { XSetLocaleModifiers(""); }' ' r1 XSetLocaleModifiers' || blind=1
canary r1-split c.c 'void f(void) { XFilterEvent
   (e, w); }' ' r1 XFilterEvent' || blind=1
canary r1-pointer c.c 'int (*g)(void) = XmbLookupString; void f(void) { }' ' r1 XmbLookupString' || blind=1
canary r1-macro c.c '#define LOOK(a) XLookupString(a)
void f(void) { }' ' r1 XLookupString' || blind=1
canary r1-header h.h 'static inline void f(void) { XCreateIC(m, 0); }' ' r1 XCreateIC' || blind=1
canary r1-we-xterm we_xterm.c 'void f(void) { XOpenIM(d, 0, 0, 0); }' ' r1 XOpenIM' || blind=1
# rule 2
canary r2-define c.c 'int e_XLookupString(void) { return 0; }' ' r2 e_XLookupString' || blind=1
canary r2-call c.c 'void f(void) { e_XLookupString(); }' ' r2 e_XLookupString' || blind=1
# rule 3: a call outside WeXterm.c, a pointer, a macro, no call at all
canary r3-outside we_xterm.c 'void f(void) { e_x_im_open(d, w); }' ' r3 e_x_im_open-outside-WeXterm.c' || blind=1
canary r3-pointer WeXterm.c 'void (*g)(void) = e_x_im_open; void f(void) { }' ' r3 e_x_im_open-without-call' || blind=1
canary r3-address WeXterm.c 'void f(void) { use(&e_x_im_open); }' ' r3 e_x_im_open-without-call' || blind=1
canary r3-macro WeXterm.c '#define OPEN e_x_im_open
void f(void) { }' ' r3 e_x_im_open-without-call' || blind=1
canary r3-other-file c.c 'void f(void) { e_x_im_open(d, w); }' ' r3 e_x_im_open-outside-WeXterm.c' || blind=1
canary r3-call-counted WeXterm.c 'void f(void) { e_x_im_open(d, w); }' ' opener call$' || blind=1
canary r3-call-split WeXterm.c 'void f(void) { e_x_im_open
   (d, w); }' ' opener call$' || blind=1
# rule 4
canary r4-paste c.c '#define OP(n) X##n(d)
void f(void) { }' ' r4 ##' || blind=1
canary r4-paste-rhs c.c '#define OP(n) n##IC(d)
void f(void) { }' ' r4 ##' || blind=1
# clean uses: nothing named
canary clean-owner we_xim.c 'void f(void) { XOpenIM(d, 0, 0, 0); XCreateIC(m, 0); XSetICFocus(c); XFilterEvent(e, w); XmbLookupString(c, e, b, 1, k, s); XLookupString(e, b, 1, k, 0); XSetLocaleModifiers(""); XmbResetIC(c); XDestroyIC(c); XCloseIM(m); }' none || blind=1
canary clean-owner-header we_xim.h 'static inline void f(void) { XIC c; XIM m; }' none || blind=1
canary clean-owner-opener we_xim.c 'void e_x_im_open(Display *d, Window w) { }' none || blind=1
canary clean-comment c.c 'void f(void) { /* XOpenIM(d); XLookupString(e); e_XLookupString */ }' none || blind=1
canary clean-line-comment c.c 'void f(void) { // XFilterEvent(e, w);
}' none || blind=1
canary clean-string c.c 'void f(void) { trace("XCreateIC XmbLookupString e_x_im_open"); }' none || blind=1
canary clean-keysym c.c 'void f(void) { XLookupKeysym(e, 0); XkbKeycodeToKeysym(d, k, 0, 0); XDrawImageString(d, w, g, 0, 0, s, 1); XIconifyWindow(d, w, 0); XImage *i; }' none || blind=1
canary clean-names c.c 'void f(void) { my_XOpenIM(a); use(XDG_TOPLEVEL_STATE_MAXIMIZED); e_x_im_lookup(c); e_x_im_reset(); e_x_im_close(); e_x_im_compose_drop(); }' none || blind=1
canary clean-opener-doc WeXterm.c '/* e_x_im_open(d, w) starts it */
void f(void) { }' none || blind=1
if [ $blind -ne 0 ]; then
  echo "check-x11-input-method: the scanner is blind"
  exit $BAD
fi
# the counting of the opener: none, one, two
[ -n "$(judge '')" ] || { echo "canary count: no opener was not named"; blind=1; }
[ -z "$(judge 'WeXterm.c:5: opener call')" ] || { echo "canary count: one opener was named"; blind=1; }
[ -n "$(judge 'WeXterm.c:5: opener call
WeXterm.c:9: opener call')" ] || { echo "canary count: two openers were not named"; blind=1; }
if [ $blind -ne 0 ]; then
  echo "check-x11-input-method: the scanner is blind"
  exit $BAD
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-x11-input-method: canaries ok"
  exit 0
fi

files=$(ls "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null | grep -v -e '-protocol\.[ch]$')
if [ -z "$files" ]; then
  echo "check-x11-input-method: no sources under $SRCDIR" >&2
  exit $BAD
fi
# shellcheck disable=SC2086
found=$(scan $files)
left=$(judge "$found")
if [ -n "$left" ]; then
  echo "check-x11-input-method: a rule is broken (the X11 input method has one owner, we_xim.c, opened once by WeXterm.c):"
  echo "$left"
  exit 1
fi
echo "check-x11-input-method: clean"
exit 0
