#!/usr/bin/env python3
"""check_walk_reads_no_key.py -- the layout walk reads no key.

After a resize the layout owner lays the desk and every box out again (the
walk).  Under libx11-compat the walk can run inside an Xlib call that the
platform's modal loop holds, so a key read there would wait for ever and
freeze the window.  What the walk could not draw (no memory) is therefore
noted and said by the key reader's top (wpe_layout_say_pending).

The scan builds the call graph of the top-level sources by name (a call
resolves to the definition in the caller's own file when there is one) and
starts from the walk: wpe_layout_screen_resized, every callback of the desk
the layout owner is given (we_layout_desk.c), every box draw and refresh hook
(any `.draw =`, `->draw =`, `.refresh =` or `->refresh =` assignment) and the
three backends' repaint after a resize.  It fails when one of these reaches,
directly, a call of e_error, e_message, e_ask*, a hold's wait, or any name
ending in getch, kbhit, take_key or key_take (a poll for a key is a read).  The counted
exceptions are lines of tests/walk-reads-no-key.allow
("file|function|sink|count|reason"): the count may only fall, and a line that
matches nothing is an error.

Limits, said plainly: names only (a call through a pointer the scan does not
know is not seen), the first arm of a conditional only (the #else arm is
dropped so the braces balance), and nothing about what a function does with
its arguments.  A canary of each case runs first, always.

  check_walk_reads_no_key.py [--srcdir DIR] [--allow FILE] [--selftest]

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import collections
import glob
import os
import re
import sys

ROOTS = [("we_layout.c", "wpe_layout_screen_resized"),
         ("we_xterm.c", "e_x_repaint_resized"),
         ("we_term.c", "e_t_repaint_resized"),
         ("we_wayland.c", "e_w_repaint_resized")]
DESK_FILE = "we_layout_desk.c"
DESK_SAYER = "e_layout_say_no_memory"   # said at a reader's top, not by the walk
SINK = re.compile(r"getch$|^e_error$|^e_message$|^e_ask\w*$|^e_fd_hold_wait$|"
                  r"^e_hold_wait$|wait_for_event$|kbhit$|take_key$|key_take$")
KEYWORDS = {"if", "while", "for", "switch", "return", "sizeof", "else", "do", "case"}
DEF = re.compile(r"^(?:[A-Za-z_]\w*[ \t\*]+)*([A-Za-z_]\w*)[ \t]*\(([^;{}]*)\)[ \t]*"
                 r"(?:\n[^;{}]*;[ \t]*)*\n?[ \t]*\{", re.M)
CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\)?\s*\(")
# A box hook the walk calls: its draw hook and its refresh hook (the walk calls
# box->refresh(box), we_layout.c).
DRAW = re.compile(r"(?:\.|->)(?:draw|refresh)\s*=\s*([A-Za-z_]\w*)")


def blank(text):
    """Comments removed, string and character literals blanked."""
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r'"(\\.|[^"\\\n])*"', '""', text)


def first_arm(text):
    """The text without preprocessor lines and without the #else and #elif
    arms of a conditional, so the braces of alternative arms balance."""
    out = []
    stack = []          # per open conditional: True while its first arm
    keep = True
    for line in text.split("\n"):
        word = re.match(r"\s*#\s*(\w+)", line)
        if word:
            w = word.group(1)
            if w in ("if", "ifdef", "ifndef"):
                stack.append(keep)
            elif w in ("else", "elif"):
                keep = False
            elif w == "endif" and stack:
                keep = stack.pop()
            out.append("")
            continue
        out.append(line if keep else "")
    return "\n".join(out)


def read_sources(files):
    """{file: blanked text} for the files."""
    sources = {}
    for path in files:
        with open(path, encoding="latin-1") as fh:
            sources[os.path.basename(path)] = first_arm(blank(fh.read()))
    return sources


def definitions(sources):
    """({(file, name): body}, {name: [files]})."""
    defs = {}
    by_name = collections.defaultdict(list)
    for base, text in sources.items():
        for m in DEF.finditer(text):
            name = m.group(1)
            if name in KEYWORDS:
                continue
            depth = 0
            i = m.end() - 1
            start = i
            while i < len(text):
                if text[i] == "{":
                    depth += 1
                elif text[i] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                i += 1
            defs[(base, name)] = text[start:i]
            by_name[name].append(base)
    return defs, by_name


def roots_of(sources, defs):
    roots = [r for r in ROOTS if r in defs]
    roots += [(DESK_FILE, n) for (f, n) in defs if f == DESK_FILE and n != DESK_SAYER]
    for base, text in sources.items():
        for m in DRAW.finditer(text):
            for f in [base] + [b for (b, n) in defs if n == m.group(1)]:
                if (f, m.group(1)) in defs:
                    roots.append((f, m.group(1)))
                    break
    return list(dict.fromkeys(roots))


def reached(roots, defs, by_name):
    """The functions the roots reach, by name."""
    seen = set(roots)
    queue = collections.deque(roots)
    while queue:
        base, name = queue.popleft()
        if SINK.search(name):
            continue        # a key read is the end of the path, not a way on
        for m in CALL.finditer(defs.get((base, name), "")):
            callee = m.group(1)
            if callee in KEYWORDS:
                continue
            if (base, callee) in defs:
                targets = [(base, callee)]
            else:
                targets = [(f, callee) for f in by_name.get(callee, [])]
            for target in targets:
                if target not in seen:
                    seen.add(target)
                    queue.append(target)
    return seen


def direct_sinks(seen, defs):
    """{(file, function, sink): count} of the sink calls inside reached functions."""
    found = collections.Counter()
    for base, name in seen:
        for m in CALL.finditer(defs.get((base, name), "")):
            if SINK.search(m.group(1)) and m.group(1) not in KEYWORDS:
                found[(base, name, m.group(1))] += 1
    return found


def judge(found, allow):
    """The problems left once the allowed counts are taken off."""
    problems = []
    for key, count in sorted(found.items()):
        allowed = allow.get(key, 0)
        if count > allowed:
            problems.append("the walk reaches a key read: %s:%s calls %s (%d, allowed %d)" %
                            (key + (count, allowed)))
        elif count < allowed:
            problems.append("lower the allow line: %s:%s calls %s %d times, the line says %d" %
                            (key + (count, allowed)))
    for key in sorted(allow):
        if key not in found:
            problems.append("stale allow line, delete it: %s|%s|%s" % key)
    return problems


def read_allow(path):
    allow = {}
    if not os.path.exists(path):
        return allow
    with open(path) as fh:
        for line in fh:
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.rstrip("\n").split("|")
            if len(parts) < 5 or not parts[3].isdigit() or not parts[4].strip():
                raise SystemExit("check-walk-reads-no-key: bad allow line: %r" % line)
            allow[(parts[0], parts[1], parts[2])] = int(parts[3])
    return allow


def scan(sources, allow):
    defs, by_name = definitions(sources)
    roots = roots_of(sources, defs)
    if not roots:
        return ["the scan found no root of the walk (it is blind)"]
    return judge(direct_sinks(reached(roots, defs, by_name), defs), allow)


CLEAN = {
    "we_layout.c": "void wpe_layout_screen_resized(int a)\n{\n paint(a);\n}\n"
                   "void wpe_layout_say_pending(void)\n{\n say_it();\n}\n",
    "we_layout_desk.c": "static void e_layout_say_no_memory(const char *w)\n{\n e_error(w, 0, 0);\n}\n"
                        "static void e_layout_repaint_desk(void)\n{\n draw();\n}\n",
    "we_wind.c": "void paint(int a)\n{\n draw();\n}\nvoid draw(void)\n{\n}\n"
                 "void say_it(void)\n{\n e_error(1, 2, 3);\n}\n",
}
CANARIES = [
    ("a helper of the walk opens a box", "we_wind.c",
     "void draw(void)\n{\n}\n", "void draw(void)\n{\n e_error(1, 2, 3);\n}\n"),
    ("a helper of the walk reads a key", "we_wind.c",
     "void draw(void)\n{\n}\n", "void draw(void)\n{\n c = e_u_getch();\n}\n"),
    ("a desk callback reads a key", "we_layout_desk.c",
     " draw();\n", " fk_getch();\n"),
    ("a draw hook is a root", "we_wind.c",
     "void say_it(void)\n{\n e_error(1, 2, 3);\n}\n",
     "void say_it(void)\n{\n}\nvoid open_it(WpeBox *b)\n{\n b->draw = hook_draw;\n}\n"
     "void hook_draw(void)\n{\n e_message(1);\n}\n"),
    ("a refresh hook is a root", "we_wind.c",
     "void say_it(void)\n{\n e_error(1, 2, 3);\n}\n",
     "void say_it(void)\n{\n}\nvoid open_it(WpeBox *b)\n{\n b->refresh = hook_refresh;\n}\n"
     "void hook_refresh(void)\n{\n e_error(1, 2, 3);\n}\n"),
    ("a helper of the walk polls the keyboard", "we_wind.c",
     "void draw(void)\n{\n}\n", "void draw(void)\n{\n e_u_kbhit();\n}\n"),
    ("a helper of the walk takes a key", "we_wind.c",
     "void draw(void)\n{\n}\n", "void draw(void)\n{\n e_x_key_take(1);\n}\n"),
    ("a hold's wait", "we_wind.c",
     "void draw(void)\n{\n}\n", "void draw(void)\n{\n e_fd_hold_wait(1, 2);\n}\n"),
]


def selftest():
    """Each planted offender must be named, the clean text and an allowed use
    must not be, and a stale or too-high allow line must be."""
    problems = []
    clean = {k: first_arm(blank(v)) for k, v in CLEAN.items()}
    if scan(clean, {}):
        problems.append("the clean text was named: %s" % scan(clean, {}))
    for name, base, old, new in CANARIES:
        planted = dict(CLEAN)
        if old not in planted[base]:
            problems.append("canary %r: anchor missing" % name)
            continue
        planted[base] = planted[base].replace(old, new, 1)
        got = scan({k: first_arm(blank(v)) for k, v in planted.items()}, {})
        if not any("reaches a key read" in line for line in got):
            problems.append("canary %r: not named (%s)" % (name, got))
    planted = dict(CLEAN)
    planted["we_wind.c"] = planted["we_wind.c"].replace(
        "void draw(void)\n{\n}\n", "void draw(void)\n{\n e_error(1, 2, 3);\n}\n", 1)
    srcs = {k: first_arm(blank(v)) for k, v in planted.items()}
    if scan(srcs, {("we_wind.c", "draw", "e_error"): 1}):
        problems.append("an allowed use was named")
    if not scan(srcs, {("we_wind.c", "draw", "e_error"): 2}):
        problems.append("an allow count above the uses was not named")
    if not scan(srcs, {("we_wind.c", "draw", "e_error"): 1, ("a.c", "f", "e_error"): 1}):
        problems.append("a stale allow line was not named")
    arms = first_arm("#ifdef X\nint a;\n#else\nint b;\n#endif\nint c;\n")
    if "int b" in arms or "int a" not in arms or "int c" not in arms:
        problems.append("the arms of a conditional are not read as the scan says")
    return problems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--srcdir", default=os.environ.get("srcdir", "."))
    ap.add_argument("--allow")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    blind = selftest()
    if blind:
        print("check-walk-reads-no-key: the scanner is blind")
        for line in blind:
            print("  " + line)
        return 1
    if args.selftest:
        print("check-walk-reads-no-key: canaries ok")
        return 0
    allow_path = args.allow or os.path.join(args.srcdir, "tests", "walk-reads-no-key.allow")
    files = [f for f in glob.glob(os.path.join(args.srcdir, "*.c"))
             if not f.endswith("-protocol.c")]
    problems = scan(read_sources(files), read_allow(allow_path))
    if problems:
        print("check-walk-reads-no-key: the layout walk can read a key:")
        for line in problems:
            print("  " + line)
        return 1
    print("check-walk-reads-no-key: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
