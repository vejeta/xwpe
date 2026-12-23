#!/usr/bin/env python3
"""check_language_docs.py -- every language xwpe compiles is in the documents.

The languages and their file extensions are read from the entries we_prog.c
makes at start-up (e_prog.comp[N]->language and ->filepostfix[M]).  Then:

  * README.md has a row of the compiler table for each, with every extension,
    and says the right number of languages;
  * docs/chapters/compiling.texi has a row of its table for each, with every
    extension;
  * docs/chapters/intro.texi and xwpe.1 name each one.

  check_language_docs.py [--srcdir DIR]

Exit: 0 clean, 1 something missing or a blind check.
"""
import os
import re
import sys

LANGUAGE = re.compile(r'comp\[(\d+)\]->language = WpeStrdup\("([^"]+)"\)')
EXTENSION = re.compile(r'comp\[(\d+)\]->filepostfix\[\d+\] = WpeStrdup\("([^"]+)"\)')
COUNT = re.compile(r"\b(\d+) languages\b")
# The names the documents write in another way than the editor's own entry.
WRITTEN = {"Algol68": "Algol 68"}


def languages_of(source):
    """{language as the documents write it: [extensions]} from we_prog.c."""
    names = {}
    for number, name in LANGUAGE.findall(source):
        names[number] = WRITTEN.get(name, name)
    result = {name: [] for name in names.values()}
    for number, extension in EXTENSION.findall(source):
        result[names[number]].append(extension)
    return result


def plain(text):
    """The text of a chapter with the one marked language name unmarked."""
    return text.replace("@LaTeX{}", "LaTeX")


def readme_row(text, name):
    row = re.search(r"^\|[^|\n]*\|\s*%s\s*\|.*\|\s*$" % re.escape(name), text, re.M)
    return row.group(0) if row else None


def manual_row(text, name):
    row = re.search(r"^@item %s @tab.*$" % re.escape(name), text, re.M)
    return row.group(0) if row else None


def names_it(text, name):
    """True when @name stands in @text as a word: C is not found in C++."""
    return re.search(r"(?<![\w+])%s(?![\w+])" % re.escape(name), text) is not None


def missing_extensions(row, extensions):
    words = re.split(r"[\s|`]+", row)
    return [e for e in extensions if e not in words]


def problems_of(source, readme, manual, intro, page):
    """What the documents lack, one sentence each."""
    languages = languages_of(source)
    found = []
    table = readme.split("## Compiler support", 1)[-1].split("\n## ", 1)[0]
    for name, extensions in languages.items():
        for where, row in (("README.md", readme_row(table, name)),
                           ("compiling.texi", manual_row(plain(manual), name))):
            if row is None:
                found.append("%s: no row for %s" % (where, name))
                continue
            for extension in missing_extensions(row, extensions):
                found.append("%s: the row of %s lacks %s" % (where, name, extension))
        for where, text in (("intro.texi", plain(intro)), ("xwpe.1", page)):
            if not names_it(text, name):
                found.append("%s: %s is not named" % (where, name))
    for count in COUNT.findall(readme):
        if int(count) != len(languages):
            found.append("README.md: says %s languages, there are %d" % (count, len(languages)))
    return found


SOURCE = ('comp[0]->language = WpeStrdup("C");\ncomp[0]->filepostfix[0] = WpeStrdup(".c");\n'
          'comp[1]->language = WpeStrdup("Algol68");\ncomp[1]->filepostfix[0] = WpeStrdup(".a68");\n')
README = "2 languages\n## Compiler support\n| gcc | C | `.c` |\n| a68g | Algol 68 | `.a68` |\n## Next\n"
MANUAL = "@item C @tab gcc @tab .c @tab x\n@item Algol 68 @tab a68g @tab .a68 @tab x\n"
NAMES = "C and Algol 68."


def selftest():
    """The check must find each thing taken away, and nothing in the whole texts."""
    cases = (
        ((SOURCE, README, MANUAL, NAMES, NAMES), 0),
        ((SOURCE, README.replace("| gcc | C | `.c` |\n", ""), MANUAL, NAMES, NAMES), 1),
        ((SOURCE, README.replace("`.a68`", "`.alg`"), MANUAL, NAMES, NAMES), 1),
        ((SOURCE, README.replace("2 lang", "3 lang"), MANUAL, NAMES, NAMES), 1),
        ((SOURCE, README, MANUAL.replace("@item C @tab", "@item D @tab"), NAMES, NAMES), 1),
        ((SOURCE, README, MANUAL, "C++ and Algol 68.", NAMES), 1),
        ((SOURCE, README, MANUAL, NAMES, "C only."), 1),
    )
    bad = False
    for number, (texts, want) in enumerate(cases):
        got = len(problems_of(*texts))
        if got != want:
            print("check-language-docs: canary %d found %d, wanted %d" % (number, got, want))
            bad = True
    return bad


def read(srcdir, *parts):
    with open(os.path.join(srcdir, *parts), encoding="utf-8", errors="replace") as fh:
        return fh.read()


def main(argv):
    srcdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    if "--srcdir" in argv:
        srcdir = argv[argv.index("--srcdir") + 1]
    if selftest():
        return 1
    source = read(srcdir, "we_prog.c")
    if not languages_of(source):
        print("check-language-docs: found no language in we_prog.c")
        return 1
    found = problems_of(source, read(srcdir, "README.md"),
                        read(srcdir, "docs", "chapters", "compiling.texi"),
                        read(srcdir, "docs", "chapters", "intro.texi"),
                        read(srcdir, "xwpe.1"))
    for problem in found:
        print(problem)
    if found:
        print("check-language-docs: %d problem(s)" % len(found))
        return 1
    print("check-language-docs: OK, %d languages" % len(languages_of(source)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
