#!/usr/bin/env python3
"""check_function_length.py -- a function of the editor fits on a screen.

A maintainer reads a function top to bottom; past sixty lines the reader
loses the thread.  The editor's own sources open a function with a brace at
depth 0 right after the parameters' closing parenthesis, and close it with
the matching brace, so a function is the lines from the one to the other.

Rule FL: a function of a top-folder we_*.c longer than 60 lines (from its
opening brace to its closing brace) must have a line in
tests/function-length.allow (``file function length``), and may not be longer
than that line says.  A new long function fails; a function made longer
fails; a function made shorter, or short enough to leave the list, must have
its line lowered or removed, so the list only falls.  A line whose function
is gone also fails.  No function is split to meet this: the list is
measured on the sources as they are.  Only the length half of the rule is
held; the complexity bound (15) is not measured here.

  check_function_length.py [--srcdir DIR] [--list]

``--list`` prints the lines the allow file should hold.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import glob
import os
import re
import sys

MAX_LINES = 60
ALLOW = os.path.join("tests", "function-length.allow")
NAME_BEFORE_PARAMS = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)\s*$")
NAME_WINDOW = 200  # characters before the parameter list that hold the name


def blank(text):
    """The source with comments, strings and character literals made blank,
    so a brace in one of them is not read."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "/*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append(re.sub(r"[^\n]", " ", text[i:end]))
            i = end
        elif two == "//":
            end = text.find("\n", i)
            end = n if end < 0 else end
            out.append(" " * (end - i))
            i = end
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append(c + " " * (j - i - 1) + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def function_name(text, close_paren):
    """The identifier in front of the parameter list that ends at
    text[close_paren], or "?" when there is none."""
    depth, k = 0, close_paren
    while k >= 0:
        if text[k] == ")":
            depth += 1
        elif text[k] == "(":
            depth -= 1
            if depth == 0:
                break
        k -= 1
    found = NAME_BEFORE_PARAMS.search(text[max(0, k - NAME_WINDOW):k]) if k > 0 else None
    return found.group(1) if found else "?"


def long_functions(text):
    """The (name, start line, length) of each function longer than MAX_LINES.

    A function body is a brace at depth 0 whose previous word character is
    the closing parenthesis of the parameters, wherever the brace stands:
    alone in the first column or at the end of the line of the name."""
    found, depth, line, start, name = [], 0, 1, 0, None
    text = blank(text)
    for i, c in enumerate(text):
        if c == "\n":
            line += 1
        elif c == "{":
            if depth == 0:
                k = i - 1
                while k >= 0 and text[k] in " \t\n":
                    k -= 1
                name = function_name(text, k) if k >= 0 and text[k] == ")" else None
                start = line
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0 and name is not None:
                if line - start > MAX_LINES:
                    found.append((name, start, line - start))
                name = None
    return found


def lengths(srcdir):
    """{(file, function): length} of every long function of the we_*.c."""
    result = {}
    for path in sorted(glob.glob(os.path.join(srcdir, "we_*.c"))):
        with open(path, encoding="utf-8", errors="replace") as fh:
            for name, _start, length in long_functions(fh.read()):
                result[(os.path.basename(path), name)] = length
    return result


def allowed(srcdir):
    """{(file, function): length} the allow file holds."""
    result = {}
    path = os.path.join(srcdir, ALLOW)
    if not os.path.exists(path):
        return result
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if line and not line.startswith("#"):
                name, function, length = line.split()
                result[(name, function)] = int(length)
    return result


CANARY_LONG = "int f(void)\n{\n" + " x();\n" * (MAX_LINES + 1) + "}\n"
CANARY_SHORT = "int f(void)\n{\n" + " x();\n" * (MAX_LINES - 3) + "}\n"
CANARY_INDENTED = "  {\n" + " x();\n" * (MAX_LINES + 5) + "  }\n"
CANARY_SAME_LINE = "int f(void) {\n" + " x();\n" * (MAX_LINES + 1) + "}\n"
CANARY_STRING_BRACE = 'char *s = "{";\nint f(void)\n{\n' + " x();\n" * (MAX_LINES - 3) + "}\n"
CANARY_STRUCT = "struct s {\n" + " int a;\n" * (MAX_LINES + 5) + "};\n"
CANARY_NAMED = "static int\ne_named(char *a, int (*cb)(int))\n{\n" + " x();\n" * (MAX_LINES + 1) + "}\n"


def selftest():
    """A long function is counted wherever its brace stands and is named; a
    short one, an indented block, a brace in a string and a long table are
    not.  The rules the allow file is held to are proved on a made list."""
    bad = False
    for text, want in ((CANARY_LONG, 1), (CANARY_SHORT, 0), (CANARY_INDENTED, 0),
                       (CANARY_SAME_LINE, 1), (CANARY_STRING_BRACE, 0),
                       (CANARY_STRUCT, 0)):
        if len(long_functions(text)) != want:
            print("check-function-length: a canary found %d, wanted %d"
                  % (len(long_functions(text)), want))
            bad = True
    named = [name for name, _s, _n in long_functions(CANARY_NAMED)]
    if named != ["e_named"]:
        print("check-function-length: the canary function was named %r" % (named,))
        bad = True
    have = {("we_a.c", "f"): 70, ("we_a.c", "g"): 80, ("we_a.c", "h"): 90}
    want = {("we_a.c", "f"): 70, ("we_a.c", "g"): 79, ("we_a.c", "i"): 61}
    if sorted(problems(have, want)) != [
            "we_a.c: g is 80 lines, 79 allowed: it grew",
            "we_a.c: h is 90 lines and has no line in " + ALLOW + ": split the new one",
            "we_a.c: i is no longer over %d lines: remove its line from %s"
            % (MAX_LINES, ALLOW)]:
        print("check-function-length: the allow rules did not judge a made list right")
        bad = True
    shorter = problems({("we_a.c", "f"): 65}, {("we_a.c", "f"): 70})
    if len(shorter) != 1 or "lower" not in shorter[0]:
        print("check-function-length: a shorter function did not ask for its line to fall")
        bad = True
    return bad


def problems(have, want):
    """The sentences for every function that is new, longer, shorter than its
    line says, or gone."""
    found = []
    for key in sorted(set(have) | set(want)):
        name, function = key
        if key not in want:
            found.append("%s: %s is %d lines and has no line in %s: split the new one"
                         % (name, function, have[key], ALLOW))
        elif key not in have:
            found.append("%s: %s is no longer over %d lines: remove its line from %s"
                         % (name, function, MAX_LINES, ALLOW))
        elif have[key] > want[key]:
            found.append("%s: %s is %d lines, %d allowed: it grew"
                         % (name, function, have[key], want[key]))
        elif have[key] < want[key]:
            found.append("%s: %s is %d lines, %d allowed: lower its line in %s"
                         % (name, function, have[key], want[key], ALLOW))
    return found


def main(argv):
    srcdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    if "--srcdir" in argv:
        srcdir = argv[argv.index("--srcdir") + 1]
    if selftest():
        return 1
    have, want = lengths(srcdir), allowed(srcdir)
    if "--list" in argv:
        for (name, function), length in sorted(have.items()):
            print("%s %s %d" % (name, function, length))
        return 0
    found = problems(have, want)
    for sentence in found:
        print(sentence)
    if found:
        print("check-function-length: %d problem(s)" % len(found))
        return 1
    print("check-function-length: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
