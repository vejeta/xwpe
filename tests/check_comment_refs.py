#!/usr/bin/env python3
"""check_comment_refs.py -- a comment says what the code gives the user, in words.

A maintainer who reads a function reads its comment for what the user gains
and when.  A comment that points at a finding number, a design or review
file, a workflow document or a fitness script's rule number tells the reader
to go and find a document that is not in the tree they hold, and the number
means nothing when the document is gone.

Rule CR: a C comment of a top-folder we_*.c, we_*.h or edit.h must not hold
  * a finding id (F and three digits, as F251);
  * the name of a design, review, verification, evidence or context file
    (DESIGN-x, REVIEW-x, VERIFY-x, EVIDENCE-x, CONTEXT-x);
  * PROCESS-RULES, DECISIONS, openspec or .delegation;
  * a fitness script followed by a rule number (check-x.sh, rule 11).
Strings and character literals are not read: the product may spell a word
that looks like one (a hexadecimal range in a message).  Product names that
are real file names the editor reads (AGENTS.md, CLAUDE.md) are not on the
list.

  check_comment_refs.py [--srcdir DIR]

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import glob
import os
import re
import sys

REFERENCES = re.compile(
    r"\bF[0-9]{3}\b"
    r"|\b(?:DESIGN|REVIEW|VERIFY|EVIDENCE|CONTEXT)-[A-Za-z0-9]"
    r"|\bPROCESS-RULES\b|\bDECISIONS\b|\bopenspec\b|\.delegation\b"
    r"|\bcheck-[a-z0-9-]+\.sh,? rule [0-9]+")


def comments_of(text):
    """Yield (line number, comment text) for every comment of C source."""
    i, n, line = 0, len(text), 1
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "/*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            yield line, text[i:end]
            line += text.count("\n", i, end)
            i = end
        elif two == "//":
            end = text.find("\n", i)
            end = n if end < 0 else end
            yield line, text[i:end]
            i = end
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            i = j + 1
        else:
            if c == "\n":
                line += 1
            i += 1


def scan_source(text, name):
    """The (name, line, word) of every reference in the comments of @text."""
    found = []
    for line, body in comments_of(text):
        for m in REFERENCES.finditer(body):
            found.append((name, line + body.count("\n", 0, m.start()), m.group(0)))
    return found


def source_files(srcdir):
    names = glob.glob(os.path.join(srcdir, "we_*.c")) + \
        glob.glob(os.path.join(srcdir, "we_*.h")) + [os.path.join(srcdir, "edit.h")]
    return sorted(p for p in names if os.path.exists(p))


def scan_tree(srcdir):
    found = []
    for path in source_files(srcdir):
        with open(path, encoding="utf-8", errors="replace") as fh:
            found += scan_source(fh.read(), os.path.basename(path))
    return found


CANARIES = (
    ("/* the end line (F251) is kept */", 1),
    ("/* see DESIGN-x for why */", 1),
    ("// one owner (tests/check-x.sh, rule 11)", 1),
    ("/* per the PROCESS-RULES */", 1),
    ('const char *s = "no D800-DFFF, F251";', 0),
    ("/* a mask FF00 and a name F1 are not findings */", 0),
    ("/* reads AGENTS.md and CLAUDE.md */", 0),
)


def selftest():
    """The scanner must name each old shape and leave each good one alone."""
    bad = False
    for source, want in CANARIES:
        got = len(scan_source(source, "canary"))
        if got != want:
            print("check-comment-refs: canary %r found %d, wanted %d" % (source, got, want))
            bad = True
    return bad


def main(argv):
    srcdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    if "--srcdir" in argv:
        srcdir = argv[argv.index("--srcdir") + 1]
    if selftest():
        return 1
    found = scan_tree(srcdir)
    for name, line, word in found:
        print("%s:%d: a comment names %r" % (name, line, word))
    if found:
        print("check-comment-refs: %d offender(s); say in the comment what the "
              "user gets, in words" % len(found))
        return 1
    print("check-comment-refs: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
