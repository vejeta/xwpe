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
#  5. The window selects focus events: the XSelectInput of WeXterm.c names
#     FocusChangeMask.  Without it the input context never learns that the
#     window lost the keyboard.
#  6. Every function of we_xterm.c that takes events off the X queue
#     (XNextEvent, XCheckIfEvent, XCheckMaskEvent, XCheckTypedEvent,
#     XCheckTypedWindowEvent and the rest of the family) is a line of
#     tests/x11-queue-readers.txt with its class: it hands focus events to
#     e_x_im_focus_event, or it cannot match one (a mask or type that is not a
#     focus event, or a named predicate with no FocusIn or FocusOut in it), or
#     it takes what a predicate says that leaves out the served events (which
#     name both focus events).  A reader missing from the manifest, a manifest
#     line with no reader, and a queue reader in another file are offences.
#     A no-focus reader whose body names FocusIn, FocusOut, FocusChangeMask or
#     AllEventsMask is one too.  The manifest's fourth word says what the reader
#     does with a KeyRelease: a reader that takes them must call
#     e_x_note_key_release, so no Alt key is left held in the editor's mind.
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
      if (reader_name(id) && base != "we_xterm.c")
        print file ":" n ": r6 " id "-outside-we_xterm.c"
      if (id == "XSelectInput" && base == "WeXterm.c") {
        rest = follow(n, col)
        sub(/;.*$/, "", rest)
        if (rest ~ /FocusChangeMask/) print file ":" n ": selectinput ok"
        else print file ":" n ": r5 XSelectInput-without-FocusChangeMask"
      }
    }
    # reader_name(id) - an Xlib call that takes events off the queue.
    function reader_name(id) {
      return (id == "XNextEvent" || id == "XCheckIfEvent" ||
              id == "XCheckMaskEvent" || id == "XCheckTypedEvent" ||
              id == "XCheckTypedWindowEvent" || id == "XCheckWindowEvent" ||
              id == "XWindowEvent" || id == "XMaskEvent" || id == "XIfEvent" ||
              id == "XPeekEvent" || id == "XPeekIfEvent")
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
  printf '%s\n' "$1" | grep -v ': opener call$' | grep -v ': selectinput ok$' |
    grep -v '^$' | sort
  calls=$(printf '%s\n' "$1" | grep -c ': opener call$')
  if [ "$calls" -ne 1 ]; then
    echo "e_x_im_open is called $calls times from WeXterm.c, it must be exactly once"
  fi
  selects=$(printf '%s\n' "$1" | grep -c ': selectinput ok$')
  if [ "$selects" -lt 1 ]; then
    echo "no XSelectInput of WeXterm.c names FocusChangeMask"
  fi
}

# facts FILE - what the queue-reader rules need to know of we_xterm.c, one
# line each: "reader FN CALL" for every call that takes events off the queue,
# "focuscall FN" for every mention of e_x_im_focus_event, "focusword FN" for
# every FocusIn or FocusOut, "uses FN ID" for every identifier of FN's body
# and "defined FN" for every function.  Identifiers are those of code only
# (comments and literals are blanked).
facts() {
  awk "$BLANK_C"'
    function reader_name(id) {
      return (id == "XNextEvent" || id == "XCheckIfEvent" ||
              id == "XCheckMaskEvent" || id == "XCheckTypedEvent" ||
              id == "XCheckTypedWindowEvent" || id == "XCheckWindowEvent" ||
              id == "XWindowEvent" || id == "XMaskEvent" || id == "XIfEvent" ||
              id == "XPeekEvent" || id == "XPeekIfEvent")
    }
    function funcname(h) {
      if (match(h, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) {
        h = substr(h, RSTART, RLENGTH)
        sub(/[ \t]*\($/, "", h)
        return h
      }
      return ""
    }
    function note(id) {
      if (depth <= 0 || curfn == "") return
      print "uses " curfn " " id
      if (reader_name(id)) print "reader " curfn " " id
      if (id == "e_x_im_focus_event") print "focuscall " curfn
      if (id == "FocusIn" || id == "FocusOut" || id == "FocusChangeMask" ||
          id == "AllEventsMask") print "focusword " curfn
    }
    function code_line(line,   len, i, j, c, id) {
      len = length(line); i = 1
      while (i <= len) {
        c = substr(line, i, 1)
        if (c ~ /[A-Za-z_]/) {
          j = i
          while (j <= len && substr(line, j, 1) ~ /[A-Za-z0-9_]/) j++
          id = substr(line, i, j - i)
          note(id)
          head = head id
          i = j
          continue
        }
        if (c == "{") {
          if (depth == 0) { curfn = funcname(head); if (curfn != "") print "defined " curfn }
          depth++
        } else if (c == "}") {
          depth--
          if (depth == 0) head = ""
        } else if (c == ";" && depth == 0) head = ""
        else if (depth == 0) head = head c
        i++
      }
      if (depth == 0) head = head " "
    }
    FNR == 1 { depth = 0; head = ""; curfn = ""; blank_incom = 0; inmacro = 0 }
    {
      line = blank_c($0, 0)
      ismacro = (inmacro || line ~ /^[ \t]*#/)
      if (ismacro) inmacro = ($0 ~ /\\[ \t]*$/)
      else code_line(line)
    }' "$@" | sort -u
}

# SAFE_TOKENS - the masks and event types a no-focus reader may be limited to:
# none of them matches a FocusIn or FocusOut.
SAFE_TOKENS=" ExposureMask StructureNotifyMask KeyPressMask KeyReleaseMask ButtonPressMask Expose ConfigureNotify PropertyNotify SelectionNotify ClientMessage "

# judge_readers FACTS MANIFEST - the offences of the queue-reader rules.
#
# Every function that takes events off the queue is a line of MANIFEST
# ("function|class|tokens") and every line names one: a reader that is not
# listed, and a stale line, are offences.  The class says how the reader
# treats a focus event:
#   focus-owner   it hands focus events to e_x_im_focus_event (the call is in
#                 its body, or in that of e_x_focus_changed, which it calls
#                 and which has no return before its end);
#   no-focus      it cannot match one: each token is a mask or event type of
#                 SAFE_TOKENS used in its body, or a named predicate that is
#                 defined, used in its body and holds no FocusIn or FocusOut;
#   focus-served  it takes what a named predicate says, and that predicate
#                 leaves out what a served predicate (e_x_hold_serves) holds,
#                 which names both focus events.
judge_readers() {
  awk -v manifest="$2" -v safe="$SAFE_TOKENS" '
    BEGIN {
      while ((getline line < manifest) > 0) {
        if (line ~ /^[ \t]*(#|$)/) continue
        n = split(line, f, "|")
        if (n < 4 || f[2] == "" || f[3] == "" || (f[4] != "follows" && f[4] != "-")) { print "bad line in the manifest: " line; continue }
        if (f[1] in cls) { print "duplicate manifest line for " f[1]; continue }
        cls[f[1]] = f[2]; toks[f[1]] = f[3]; rel[f[1]] = f[4]
      }
    }
    $1 == "reader"    { reads[$2] = 1 }
    $1 == "focuscall" { fcall[$2] = 1 }
    $1 == "focusword" { fword[$2] = 1 }
    $1 == "uses"      { uses[$2, $3] = 1 }
    $1 == "defined"   { defd[$2] = 1 }
    END {
      for (r in reads) if (!(r in cls)) print "queue reader not in the manifest: " r
      for (r in cls) if (!(r in reads)) print "stale manifest line, delete it: " r
      for (r in cls) {
        if (!(r in reads)) continue
        takes = ((r, "KeyReleaseMask") in uses) || ((r, "KeyRelease") in uses)
        if (takes && rel[r] != "follows") print r ": takes KeyRelease but the manifest does not say it follows them"
        if (rel[r] == "follows" && !takes) print r ": says it follows KeyRelease but takes none"
        if (rel[r] == "follows" && !((r, "e_x_note_key_release") in uses)) print r ": takes KeyRelease and does not call e_x_note_key_release"
        if (cls[r] == "focus-owner") {
          through = ((r, "e_x_focus_changed") in uses) && ("e_x_focus_changed" in fcall) &&
                    !(("e_x_focus_changed", "return") in uses)
          if (!(r in fcall) && !through) print r ": a focus-owner reader does not hand focus events to e_x_im_focus_event"
        } else if (cls[r] == "no-focus") {
          if (r in fword) print r ": a no-focus reader names a focus event or a mask that selects them"
          nt = split(toks[r], t, ",")
          for (i = 1; i <= nt; i++) check_no_focus(r, t[i])
        } else if (cls[r] == "focus-served") {
          p = toks[r]
          if (!(p in defd) || !((r, p) in uses)) print r ": predicate " p " is not defined or not used"
          else if (!((p, "e_x_hold_serves") in uses)) print r ": predicate " p " does not leave out the served events"
          else if (!("e_x_hold_serves" in fword)) print r ": e_x_hold_serves does not name the focus events"
        } else print r ": unknown class " cls[r]
      }
    }
    function check_no_focus(r, tok) {
      if (index(safe, " " tok " ")) {
        if (!((r, tok) in uses)) print r ": token " tok " is not used in its body"
      } else if (tok in defd) {
        if (!((r, tok) in uses)) print r ": predicate " tok " is not used in its body"
        else if (tok in fword) print r ": predicate " tok " names a focus event"
      } else print r ": token " tok " is neither a safe mask or type nor a defined predicate"
    }' "$1" | sort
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
canary clean-names c.c 'void f(void) { my_XOpenIM(a); use(XDG_TOPLEVEL_STATE_MAXIMIZED); e_x_im_lookup(c); e_x_im_reset(); e_x_im_close(); e_x_im_option_hint_armed(); }' none || blind=1
canary clean-opener-doc WeXterm.c '/* e_x_im_open(d, w) starts it */
void f(void) { }' none || blind=1
if [ $blind -ne 0 ]; then
  echo "check-x11-input-method: the scanner is blind"
  exit $BAD
fi
# the counting of the opener: none, one, two
[ -n "$(judge '')" ] || { echo "canary count: no opener was not named"; blind=1; }
[ -z "$(judge 'WeXterm.c:5: opener call
WeXterm.c:7: selectinput ok')" ] || { echo "canary count: one opener was named"; blind=1; }
[ -n "$(judge 'WeXterm.c:5: opener call')" ] || { echo "canary count: no focus mask was not named"; blind=1; }
[ -n "$(judge 'WeXterm.c:5: opener call
WeXterm.c:9: opener call
WeXterm.c:7: selectinput ok')" ] || { echo "canary count: two openers were not named"; blind=1; }
# rule 5: the window selects focus events
canary r5-missing WeXterm.c 'void f(void) { XSelectInput(d, w, ExposureMask |
   KeyPressMask); }' ' r5 XSelectInput-without-FocusChangeMask' || blind=1
canary r5-present WeXterm.c 'void f(void) { XSelectInput(d, w, ExposureMask |
   KeyPressMask | FocusChangeMask); }' ' selectinput ok$' || blind=1
canary r5-next-call WeXterm.c 'void f(void) { XSelectInput(d, w, ExposureMask);
   g(FocusChangeMask); }' ' r5 XSelectInput-without-FocusChangeMask' || blind=1
# rule 6: a queue reader outside we_xterm.c
canary r6-outside WeXterm.c 'void f(void) { XNextEvent(d, &e); }' ' r6 XNextEvent-outside-we_xterm.c' || blind=1
canary r6-outside-xim we_xim.c 'void f(void) { XCheckIfEvent(d, &e, p, 0); }' ' r6 XCheckIfEvent-outside-we_xterm.c' || blind=1
canary r6-inside we_xterm.c 'void f(void) { XNextEvent(d, &e); }' none || blind=1

# rule 6: the readers of we_xterm.c and how each treats a focus event
# readers_canary NAME CODE MANIFEST EXPECT - the code is we_xterm.c, EXPECT a
# regular expression a line of the verdict must match, or none for no line.
readers_canary() {
  mkdir -p "$WORK/rplant"
  printf '%s\n' "$2" > "$WORK/rplant/we_xterm.c"
  # A canary line of three words takes no KeyRelease: the fourth is "-".
  printf '%s\n' "$3" | awk -F'|' 'NF == 3 { print $0 "|-"; next } { print }' \
    > "$WORK/rplant/manifest"
  facts "$WORK/rplant/we_xterm.c" > "$WORK/rplant/facts"
  got=$(judge_readers "$WORK/rplant/facts" "$WORK/rplant/manifest")
  if [ "$4" = none ]; then
    if [ -n "$got" ]; then
      echo "canary $1: a clean reader set was named: $got"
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
OWNER_FN='void own(void) { XNextEvent(d, &e); switch (e.type) { case FocusIn: e_x_im_focus_event(&e.xfocus); break; } }'
MASK_FN='void mask(void) { XCheckMaskEvent(d, ExposureMask, &e); }'
PRED_FN='static Bool pred(Display *d, XEvent *e, XPointer a) { return e->type == KeyPress; }
void viap(void) { XCheckIfEvent(d, &e, pred, 0); }'
SERVES_FN='static Bool e_x_hold_serves(Display *d, XEvent *e, XPointer a) { return e->type == Expose || e->type == FocusIn || e->type == FocusOut; }
static Bool takes(Display *d, XEvent *e, XPointer a) { return !e_x_hold_serves(d, e, a); }
void taker(void) { XCheckIfEvent(d, &e, takes, 0); }'
readers_canary clean "$OWNER_FN
$MASK_FN
$PRED_FN
$SERVES_FN" 'own|focus-owner|e_x_im_focus_event
mask|no-focus|ExposureMask
viap|no-focus|pred
taker|focus-served|takes' none || blind=1
readers_canary unlisted "$OWNER_FN
$MASK_FN" 'own|focus-owner|e_x_im_focus_event' 'queue reader not in the manifest: mask' || blind=1
readers_canary stale "$OWNER_FN" 'own|focus-owner|e_x_im_focus_event
gone|no-focus|ExposureMask' 'stale manifest line, delete it: gone' || blind=1
readers_canary no-hand-over 'void own(void) { XNextEvent(d, &e); switch (e.type) { case Expose: break; } }' 'own|focus-owner|e_x_im_focus_event' 'does not hand focus events' || blind=1
THROUGH_FN='void own(void) { XNextEvent(d, &e); if (e.type == FocusIn) e_x_focus_changed(&e.xfocus); }'
readers_canary hand-over-through "$THROUGH_FN
static void e_x_focus_changed(const XFocusChangeEvent *ev) { e_x_im_focus_event(ev); }" 'own|focus-owner|e_x_im_focus_event' none || blind=1
readers_canary through-and-lost "$THROUGH_FN
static void e_x_focus_changed(const XFocusChangeEvent *ev) { came(ev); }" 'own|focus-owner|e_x_im_focus_event' 'does not hand focus events' || blind=1
readers_canary through-and-left-early "$THROUGH_FN
static void e_x_focus_changed(const XFocusChangeEvent *ev) { if (ev->type == FocusOut) return; e_x_im_focus_event(ev); }" 'own|focus-owner|e_x_im_focus_event' 'does not hand focus events' || blind=1
readers_canary unsafe-mask 'void mask(void) { XCheckMaskEvent(d, FocusChangeMask, &e); }' 'mask|no-focus|FocusChangeMask' 'neither a safe mask or type' || blind=1
readers_canary mask-adds-focus 'void mask(void) { XCheckMaskEvent(d, ExposureMask | FocusChangeMask, &e); }' 'mask|no-focus|ExposureMask' 'names a focus event or a mask' || blind=1
readers_canary mask-adds-all 'void mask(void) { XCheckMaskEvent(d, ExposureMask | AllEventsMask, &e); }' 'mask|no-focus|ExposureMask' 'names a focus event or a mask' || blind=1
readers_canary body-names-focusin 'void mask(void) { XCheckMaskEvent(d, ExposureMask, &e); if (e.type == FocusIn) x(); }' 'mask|no-focus|ExposureMask' 'names a focus event or a mask' || blind=1
REL_FN='void rel(void) { XCheckMaskEvent(d, KeyReleaseMask, &e); e_x_note_key_release(&e.xkey); }'
readers_canary release-followed "$REL_FN" 'rel|no-focus|KeyReleaseMask|follows' none || blind=1
readers_canary release-not-said 'void rel(void) { XCheckMaskEvent(d, KeyReleaseMask, &e); e_x_note_key_release(&e.xkey); }' 'rel|no-focus|KeyReleaseMask|-' 'does not say it follows them' || blind=1
readers_canary release-not-followed 'void rel(void) { XCheckMaskEvent(d, KeyReleaseMask, &e); }' 'rel|no-focus|KeyReleaseMask|follows' 'does not call e_x_note_key_release' || blind=1
readers_canary release-taken-by-type 'void rel(void) { XNextEvent(d, &e); if (e.type == KeyRelease) x(); }' 'rel|focus-owner|e_x_im_focus_event|-' 'does not say it follows them' || blind=1
readers_canary release-said-but-none "$MASK_FN" 'mask|no-focus|ExposureMask|follows' 'follows KeyRelease but takes none' || blind=1
readers_canary unused-token "$MASK_FN" 'mask|no-focus|KeyPressMask' 'token KeyPressMask is not used' || blind=1
readers_canary predicate-names-focus 'static Bool pred(Display *d, XEvent *e, XPointer a) { return e->type == KeyPress || e->type == FocusIn; }
void viap(void) { XCheckIfEvent(d, &e, pred, 0); }' 'viap|no-focus|pred' 'predicate pred names a focus event' || blind=1
readers_canary predicate-unused 'static Bool pred(Display *d, XEvent *e, XPointer a) { return 0; }
void viap(void) { XCheckIfEvent(d, &e, other, 0); }' 'viap|no-focus|pred' 'predicate pred is not used' || blind=1
readers_canary served-without-focus "$PRED_FN
static Bool e_x_hold_serves(Display *d, XEvent *e, XPointer a) { return e->type == Expose; }
static Bool takes(Display *d, XEvent *e, XPointer a) { return !e_x_hold_serves(d, e, a); }
void taker(void) { XCheckIfEvent(d, &e, takes, 0); }" 'viap|no-focus|pred
taker|focus-served|takes' 'does not name the focus events' || blind=1
readers_canary served-ignores-serves 'static Bool e_x_hold_serves(Display *d, XEvent *e, XPointer a) { return e->type == FocusIn || e->type == FocusOut; }
static Bool takes(Display *d, XEvent *e, XPointer a) { return 1; }
void taker(void) { XCheckIfEvent(d, &e, takes, 0); }' 'taker|focus-served|takes' 'does not leave out the served events' || blind=1
readers_canary comment-is-not-a-call 'void own(void) { /* XNextEvent(d, &e); */ }' '# none' none || blind=1
readers_canary pump-family 'void peek(void) { XPeekEvent(d, &e); }' '# none' 'queue reader not in the manifest: peek' || blind=1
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
READERS=$SRCDIR/tests/x11-queue-readers.txt
if [ ! -f "$READERS" ]; then
  echo "check-x11-input-method: no queue-reader manifest at $READERS" >&2
  exit $BAD
fi
facts "$SRCDIR/we_xterm.c" > "$WORK/facts"
readers_left=$(judge_readers "$WORK/facts" "$READERS")
if [ -n "$readers_left" ]; then
  left="$left
$readers_left"
fi
if [ -n "$left" ]; then
  echo "check-x11-input-method: a rule is broken (the X11 input method has one owner, we_xim.c, opened once by WeXterm.c):"
  echo "$left"
  exit 1
fi
echo "check-x11-input-method: clean"
exit 0
