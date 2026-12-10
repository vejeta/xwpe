#!/usr/bin/env python3
"""check_x11_resize_owner.py -- the X11 key reader is the one place a live
window size is taken, and only inside its own Xlib calls.

Under libx11-compat the hook that hands the editor a new size runs inside
whichever Xlib call pumped the platform's events.  Taking the size there is
safe only at the key reader's own calls, where the editor is at the point it
would take the size at its next statement anyway.  Anywhere else (a paint's
flush, the desk repaint's pointer poll, a hold, a callback) the size is only
noted.  The flag e_x_at_take_point says which, so it must be written by two
functions and bracket exactly one Xlib call.

Rules (we_xterm.c; comments and the contents of strings are blanked first):
 1. e_x_at_take_point is assigned only in e_x_take_point_enter and
    e_x_take_point_leave; its address is never taken, and it is never
    incremented, decremented or changed by an operator-assign.
 2. e_x_take_point_enter and e_x_take_point_leave are named only in their
    own definitions and as calls inside e_x_getch and e_x_wait_for_event.  A
    function pointer, a macro or a call anywhere else fails.
 3. In those two functions each enter is followed by exactly one statement,
    a call of XPending, XFlush or XCheckIfEvent, and then by the leave: no
    return, goto, break or continue between them.  The enter and the leave of
    the wait sit under the test wake_on == E_X_WAKE_ON_ANY_EVENT.  After each
    bracket of e_x_getch the very next statement tests e_x_live_took_take (the
    size taken inside the call is handed on before any key); in the wait the
    next two statements hold a test of e_x_live_took_pending (a take counts
    as found, the wait does not sleep).
 4. e_x_apply_pending_resize is called only from e_x_getch,
    e_x_take_noted_resize and e_x_take_live_size; e_x_apply_size only from
    e_x_apply_configure and e_x_apply_pending_resize; wpe_layout_screen_resized
    only from e_x_apply_pending_resize and e_x_getch (the reader's
    ConfigureNotify).
 5. XPending and XNextEvent are called only in e_x_getch, and no call of the
    pump family (XPending, XEventsQueued, XFlush, XQueryPointer, XPeekEvent,
    XIfEvent, XMaskEvent, XWindowEvent, XCheck*) in e_x_getch or e_x_wait_for_event
    stands outside a bracket, except XNextEvent in e_x_getch and the wait's
    two calls (which the brackets of rule 3 cover as the wait's own).
 6. libx11CompatRegisterLiveResizeReflow is given e_x_live_resize_reflow and
    nothing else.
 7. e_x_take_live_size is called only from e_x_live_resize_reflow, and there
    only as the call of `if (e_x_live_take_allowed())`.
 8. e_x_at_take_point is named in no #define (an alias rule 1 cannot follow).

A canary of each rule (a planted offender the scan must name, a clean
variant it must not) runs at the start of every run, not only with
--selftest: a scanner that has gone blind fails the build.

  check_x11_resize_owner.py [--srcdir DIR] [--selftest]

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import os
import re
import sys

ENTER = "e_x_take_point_enter"
LEAVE = "e_x_take_point_leave"
FLAG = "e_x_at_take_point"
READER = "e_x_getch"
WAIT = "e_x_wait_for_event"
BRACKET_CALLS = ("XPending", "XFlush", "XCheckIfEvent")
PUMP = re.compile(r"\b(XPending|XEventsQueued|XFlush|XQueryPointer|XPeekEvent|"
                  r"XIfEvent|XMaskEvent|XWindowEvent|XCheck\w+)\s*\(")
JUMPS = re.compile(r"\b(return|goto|break|continue)\b")
WAIT_TEST = "wake_on==E_X_WAKE_ON_ANY_EVENT"
HOOK = "e_x_live_resize_reflow"
REGISTER = "libx11CompatRegisterLiveResizeReflow"

CALLERS = {
    "e_x_apply_pending_resize": {READER, "e_x_take_noted_resize", "e_x_take_live_size"},
    "e_x_apply_size": {"e_x_apply_configure", "e_x_apply_pending_resize"},
    "wpe_layout_screen_resized": {"e_x_apply_pending_resize", READER},
    "e_x_take_live_size": {HOOK},
}
TAKE_LIVE = "e_x_take_live_size"
TAKE_GUARD = "if(e_x_live_take_allowed())"
IDENT = re.compile(r"[A-Za-z_]\w*")


def blank(text):
    """The C text with comments removed and the inside of string and
    character literals blanked, newlines kept so a line number stays true."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif two == "//":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j]) + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def functions(code):
    """Every function body of the blanked text: a list of (name, start, body)
    where start is the offset of the opening brace and body the text inside.
    The head before the brace names the function (its last identifier before
    a parenthesis)."""
    found = []
    depth = 0
    head_start = 0
    i = 0
    n = len(code)
    while i < n:
        c = code[i]
        if c == "{":
            if depth == 0:
                head = code[head_start:i]
                names = re.findall(r"([A-Za-z_]\w*)\s*\(", head)
                name = names[0] if names else ""
                # The first name before a parenthesis is the function; an
                # initialiser list (= {) has none and is skipped.
                start = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                if name and "=" not in head.split("(")[0]:
                    found.append((name, start, code[start + 1:i]))
                head_start = i + 1
        elif c == ";" and depth == 0:
            head_start = i + 1
        i += 1
    return found


def statements(body):
    """The statements of a body, whitespace squeezed out, split at ; { and }.
    `if (x) call();` is one statement, as the test and its call share no
    separator."""
    return [re.sub(r"\s+", "", s) for s in re.split(r"[;{}]", body)
            if s.strip()]


def line_of(code, offset):
    return code.count("\n", 0, offset) + 1


def owner_of(spans, offset):
    for name, start, end in spans:
        if start <= offset < end:
            return name
    return "-"


def spans_of(code, funcs):
    return [(name, start, start + len(body) + 2) for name, start, body in funcs]


def rule1(code, spans):
    found = []
    for m in re.finditer(r"\b%s\b" % FLAG, code):
        owner = owner_of(spans, m.start())
        before = code[max(0, m.start() - 3):m.start()].replace(" ", "")
        after = code[m.end():m.end() + 4].replace(" ", "")
        where = "%d: rule 1: %s in %s" % (line_of(code, m.start()), FLAG, owner)
        if before.endswith("&") and not before.endswith("&&"):
            found.append(where + " has its address taken")
        elif before.endswith(("++", "--")) or after.startswith(("++", "--")):
            found.append(where + " is counted")
        elif re.match(r"([-+*/|&^%]|<<|>>)=", after):
            found.append(where + " is changed by an operator-assign")
        elif re.match(r"=[^=]", after + " ") and owner not in (ENTER, LEAVE):
            found.append(where + " is assigned outside the two owners")
    return found


def rule2(code, spans):
    found = []
    for name in (ENTER, LEAVE):
        for m in re.finditer(r"\b%s\b" % name, code):
            owner = owner_of(spans, m.start())
            after = code[m.end():].lstrip()[:1]
            where = "%d: rule 2: %s in %s" % (line_of(code, m.start()), name, owner)
            if owner == "-":
                continue        # a forward declaration or the definition head
            if owner == name:
                found.append(where + " names itself in its body")
            elif owner not in (READER, WAIT) or after != "(":
                found.append(where + " is not a call of the two readers")
    return found


def bracket_statements(body):
    return statements(body)


def check_bracket(owner, stmts):
    """The bracket rule of one function: a list of offences."""
    found = []
    enters = [i for i, s in enumerate(stmts) if s.endswith(ENTER + "()")]
    leaves = [i for i, s in enumerate(stmts) if s.endswith(LEAVE + "()")]
    if len(enters) != len(leaves):
        found.append("rule 3: %s has %d enters and %d leaves" %
                     (owner, len(enters), len(leaves)))
    inside = set()
    for i in enters:
        call = stmts[i + 1] if i + 1 < len(stmts) else ""
        leave = stmts[i + 2] if i + 2 < len(stmts) else ""
        wrapped = re.match(r"^(\w+=)?(%s)\(" % "|".join(BRACKET_CALLS), call)
        if not wrapped or JUMPS.search(call):
            found.append("rule 3: %s: the enter is not followed by one call of "
                         "XPending, XFlush or XCheckIfEvent: %r" % (owner, call))
            continue
        inside.add(i + 1)
        if not leave.endswith(LEAVE + "()"):
            found.append("rule 3: %s: the call is not followed by the leave" % owner)
        if owner == WAIT:
            if not (stmts[i].startswith("if(" + WAIT_TEST + ")") and
                    leave.startswith("if(" + WAIT_TEST + ")")):
                found.append("rule 3: the wait's enter and leave are not under "
                             "wake_on == E_X_WAKE_ON_ANY_EVENT")
            near = " ".join(stmts[i + 3:i + 5])
            if "e_x_live_took_pending()" not in near:
                found.append("rule 3: the wait does not test e_x_live_took_pending "
                             "after a bracket")
        else:
            after = stmts[i + 3] if i + 3 < len(stmts) else ""
            if not after.startswith("if(e_x_live_took_take())"):
                found.append("rule 3: %s: the statement after the bracket is not "
                             "the test of e_x_live_took_take" % owner)
    for i, s in enumerate(stmts):
        m = PUMP.search(s)
        if m and i not in inside:
            found.append("rule 5: %s calls %s outside a bracket" % (owner, m.group(1)))
    return found


def rule4(code, funcs):
    found = []
    for callee, allowed in CALLERS.items():
        for name, start, body in funcs:
            for m in re.finditer(r"\b%s\s*\(" % callee, body):
                if name not in allowed:
                    found.append("%d: rule 4: %s calls %s" %
                                 (line_of(code, start + 1 + m.start()), name, callee))
    return found


def rule7(code, funcs):
    """The live take is made only by the hook, and only when it is allowed
    (at a take point, and not under a take already running)."""
    found = []
    for name, start, body in funcs:
        if name != HOOK:
            continue
        for stmt in statements(body):
            if TAKE_LIVE + "(" in stmt and not stmt.startswith(TAKE_GUARD):
                found.append("%d: rule 7: %s takes the live size without %s" %
                             (line_of(code, start), HOOK, TAKE_GUARD))
    return found


def rule8(code):
    """A macro that names the flag is an alias that rule 1 cannot follow."""
    return ["%d: rule 1: %s is named in a #define (an alias)" %
            (line_of(code, m.start()), FLAG)
            for m in re.finditer(r"^[ \t]*#[ \t]*define\b[^\n]*\b%s\b" % FLAG,
                                 code, re.M)]


def rule5(code, funcs):
    found = []
    for name, start, body in funcs:
        for call in ("XPending", "XNextEvent"):
            if name != READER and re.search(r"\b%s\s*\(" % call, body):
                found.append("rule 5: %s calls %s, only %s may" % (name, call, READER))
    return found


def rule6(code):
    found = []
    for m in re.finditer(r"\b%s\s*\(([^)]*)\)" % REGISTER, code):
        if re.search(r"\bvoid\s*$", code[:m.start()]):
            continue            # the weak declaration, not a call
        if m.group(1).strip() != HOOK:
            found.append("%d: rule 6: %s is given %r, not %s" %
                         (line_of(code, m.start()), REGISTER, m.group(1).strip(), HOOK))
    return found


def scan(text):
    """Every offence of the six rules in one file's text, one line each."""
    code = blank(text)
    funcs = functions(code)
    spans = spans_of(code, funcs)
    found = rule1(code, spans) + rule2(code, spans) + rule4(code, funcs)
    found += rule5(code, funcs) + rule6(code) + rule7(code, funcs) + rule8(code)
    present = {name: body for name, _, body in funcs}
    for owner in (READER, WAIT):
        if owner in present:
            found += check_bracket(owner, statements(present[owner]))
    return found


CLEAN = """
static int e_x_at_take_point;
static void e_x_take_point_enter(void)
{
 e_x_at_take_point = 1;
}
static void e_x_take_point_leave(void)
{
 e_x_at_take_point = 0;
}
static int e_x_apply_pending_resize(void)
{
 e_x_apply_size(1, 2);
 wpe_layout_screen_resized(1, 2);
 return 1;
}
static int e_x_apply_configure(void)
{
 return e_x_apply_size(3, 4);
}
static int e_x_take_noted_resize(void)
{
 return e_x_apply_pending_resize();
}
static void e_x_take_live_size(void)
{
 e_x_apply_pending_resize();
}
static void e_x_live_resize_reflow(int w, int h)
{
 note(w, h);
 if (e_x_live_take_allowed())
  e_x_take_live_size();
}
void e_x_register_live_resize(void)
{
 if (libx11CompatRegisterLiveResizeReflow)
  libx11CompatRegisterLiveResizeReflow(e_x_live_resize_reflow);
}
static void e_x_wait_for_event(int bound_ms, int wake_on)
{
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_enter();
 XFlush(d);
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_leave();
 if (lost)
  return;
 if (e_x_live_took_pending())
  return;
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_enter();
 XCheckIfEvent(d, &ev, probe, 0);
 if (wake_on == E_X_WAKE_ON_ANY_EVENT)
  e_x_take_point_leave();
 if (found || e_x_live_took_pending())
  return;
 hold_wait();
}
int e_x_getch()
{
 if (e_x_apply_pending_resize())
  return WPE_RESIZE;
 while (1)
 {
  if (e_x_apply_pending_resize())
   return WPE_RESIZE;
  e_x_take_point_enter();
  queued = XPending(d);
  e_x_take_point_leave();
  if (e_x_live_took_take())
   return WPE_RESIZE;
  if (!queued)
   e_x_wait_for_event(1, 1);
  e_x_take_point_enter();
  queued = XPending(d);
  e_x_take_point_leave();
  if (e_x_live_took_take())
   return WPE_RESIZE;
  XNextEvent(d, &report);
  wpe_layout_screen_resized(1, 2);
 }
}
"""

# (name, text replaced, replacement, expected fragment of an offence)
CANARIES = [
    ("rule 1 assigned elsewhere", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n e_x_at_take_point = 1;", "rule 1"),
    ("rule 1 address", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n int *p = &e_x_at_take_point;", "address"),
    ("rule 1 counted", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n e_x_at_take_point++;", "counted"),
    ("rule 1 operator-assign", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n e_x_at_take_point |= 1;", "operator-assign"),
    ("rule 2 function pointer", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n void (*f)(void) = e_x_take_point_enter;", "rule 2"),
    ("rule 2 call elsewhere", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n e_x_take_point_enter();", "rule 2"),
    ("rule 3 two calls", "  e_x_take_point_enter();\n  queued = XPending(d);\n  e_x_take_point_leave();\n  if (e_x_live_took_take())\n   return WPE_RESIZE;\n  if (!queued)",
     "  e_x_take_point_enter();\n  paint();\n  queued = XPending(d);\n  e_x_take_point_leave();\n  if (e_x_live_took_take())\n   return WPE_RESIZE;\n  if (!queued)", "rule 3"),
    ("rule 3 jump in bracket", "  e_x_take_point_enter();\n  queued = XPending(d);\n  e_x_take_point_leave();\n  if (e_x_live_took_take())\n   return WPE_RESIZE;\n  if (!queued)",
     "  e_x_take_point_enter();\n  if (lost) return 0;\n  queued = XPending(d);\n  e_x_take_point_leave();\n  if (e_x_live_took_take())\n   return WPE_RESIZE;\n  if (!queued)", "rule 3"),
    ("rule 3 no hand-off", "  e_x_take_point_leave();\n  if (e_x_live_took_take())\n   return WPE_RESIZE;\n  if (!queued)",
     "  e_x_take_point_leave();\n  if (!queued)", "rule 3"),
    ("rule 3 wait unconditional", " if (wake_on == E_X_WAKE_ON_ANY_EVENT)\n  e_x_take_point_enter();\n XFlush(d);",
     " e_x_take_point_enter();\n XFlush(d);", "rule 3"),
    ("rule 3 wait no found test", " if (found || e_x_live_took_pending())\n  return;", " if (found)\n  return;", "rule 3"),
    ("rule 4 apply elsewhere", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n e_x_apply_pending_resize();", "rule 4"),
    ("rule 4 layout walk elsewhere", "static void e_x_take_live_size(void)\n{\n e_x_apply_pending_resize();",
     "static void e_x_take_live_size(void)\n{\n wpe_layout_screen_resized(1, 2);", "rule 4"),
    ("rule 5 pump outside bracket", "  XNextEvent(d, &report);", "  XFlush(d);\n  XNextEvent(d, &report);", "rule 5"),
    ("rule 5 XPending elsewhere", "static void e_x_live_resize_reflow(int w, int h)\n{\n note(w, h);",
     "static void e_x_live_resize_reflow(int w, int h)\n{\n XPending(d);", "rule 5"),
    ("rule 4 live take from the display server", "void e_x_register_live_resize(void)\n{",
     "static void e_x_serve_display(void)\n{\n e_x_take_live_size();\n}\n"
     "void e_x_register_live_resize(void)\n{", "rule 4"),
    ("rule 7 take without the guard", " if (e_x_live_take_allowed())\n  e_x_take_live_size();",
     " e_x_take_live_size();", "rule 7"),
    ("rule 7 take under another test", " if (e_x_live_take_allowed())\n  e_x_take_live_size();",
     " if (other())\n  e_x_take_live_size();", "rule 7"),
    ("rule 1 alias of the flag", "static int e_x_at_take_point;",
     "static int e_x_at_take_point;\n#define AT_POINT e_x_at_take_point", "alias"),
    ("rule 6 other hook", "libx11CompatRegisterLiveResizeReflow(e_x_live_resize_reflow);",
     "libx11CompatRegisterLiveResizeReflow(other_hook);", "rule 6"),
]


def selftest():
    """Plant each offender in the clean text; fail unless the scan names it,
    and fail if it names the clean text."""
    clean = scan(CLEAN)
    problems = []
    if clean:
        problems.append("the clean text was named: %s" % clean)
    for name, old, new, want in CANARIES:
        if old not in CLEAN:
            problems.append("canary %r: its anchor is not in the clean text" % name)
            continue
        got = scan(CLEAN.replace(old, new, 1))
        if not any(want in line for line in got):
            problems.append("canary %r: not named (wanted %r, got %s)" % (name, want, got))
    return problems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--srcdir", default=os.environ.get("srcdir", "."))
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    blind = selftest()
    if blind:
        print("check-x11-resize-owner: the scanner is blind")
        for line in blind:
            print("  " + line)
        return 1
    if args.selftest:
        print("check-x11-resize-owner: canaries ok")
        return 0
    path = os.path.join(args.srcdir, "we_xterm.c")
    with open(path, encoding="latin-1") as fh:
        found = scan(fh.read())
    if found:
        print("check-x11-resize-owner: a live size is taken outside the key "
              "reader's own Xlib calls, or the bracket is off:")
        for line in found:
            print("  we_xterm.c:" + line)
        return 1
    print("check-x11-resize-owner: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
