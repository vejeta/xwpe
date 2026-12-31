#!/usr/bin/env python3
"""check_test_names.py -- a test file defines or imports every name it reads.

A name that nothing defines stops a row with NameError only when its line
runs.  A line that only one system reaches (a commit without a sandbox, on
macOS) therefore passes every run here and fails there, hours later.

Rule TN: a global name a file under tests/ reads is assigned, defined or
imported at the top of that file, declared global and assigned in one of its
functions, or a builtin.  A file that takes names it does not write itself
is not read: `from x import *`, and a Wayland twin, whose names
run_x11_module puts there.

Residual: a name defined later than it is read, or only on one branch, is
accepted; so is an attribute of a module that does not exist.

  check_test_names.py [--srcdir DIR] [--selftest]

--selftest plants an undefined name and clean files and fails unless the scan
names the one and not the others.  With no option the self-test runs, then the
tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import builtins
import os
import symtable
import sys

KNOWN = set(dir(builtins)) | {"__file__", "__name__", "__doc__", "__path__", "__spec__"}
TWIN_CALL = "run_x11_module"
SKIPPED_FOLDERS = (".venv", "__pycache__")

PLANTED = (
    ("a name nothing defines", "def f():\n    return wait_box(1)\n", ["wait_box"]),
    ("a name of the class body", "class A:\n    B = 1\n    def f(self):\n        return B\n", ["B"]),
    ("an import", "from x import wait_box\ndef f():\n    return wait_box(1)\n", []),
    ("a global set in a function", "def f():\n    global g\n    g = 1\ndef h():\n    return g\n", []),
    ("a local and a builtin", "def f(a):\n    b = [c for c in a]\n    return len(b)\n", []),
    ("a star import", "from x import *\nprint(wait_box)\n", []),
    ("a twin", "from conftest import run_x11_module\nrun_x11_module(__name__, 'a')\nprint(wait_box)\n", []),
)


def _tables(table):
    yield table
    for child in table.get_children():
        yield from _tables(child)


def _takes_names_unseen(tree):
    """True when the file is given names that its own text does not show."""
    for node in ast.walk(tree):
        if isinstance(node, ast.ImportFrom) and node.names[0].name == "*":
            return True
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == TWIN_CALL:
            return True
    return False


def undefined_names(text, path):
    """The global names the file reads and nothing defines, sorted."""
    if _takes_names_unseen(ast.parse(text, path)):
        return []
    top = symtable.symtable(text, path, "exec")
    defined = {s.get_name() for s in top.get_symbols() if s.is_assigned() or s.is_imported() or s.is_namespace()}
    read = set()
    for table in _tables(top):
        for symbol in table.get_symbols():
            if symbol.is_declared_global() and symbol.is_assigned():
                defined.add(symbol.get_name())
            if symbol.is_referenced() and (table is top or symbol.is_global()):
                read.add(symbol.get_name())
    return sorted(read - defined - KNOWN)


def _test_files(srcdir):
    for root, folders, files in os.walk(os.path.join(srcdir, "tests")):
        folders[:] = sorted(f for f in folders if f not in SKIPPED_FOLDERS)
        for name in sorted(files):
            if name.endswith(".py"):
                yield os.path.join(root, name)


def selftest():
    bad = 0
    for what, text, want in PLANTED:
        got = undefined_names(text, "planted")
        if got != want:
            print("check-test-names: self-test, %s: named %s, not %s" % (what, got, want))
            bad += 1
    return bad


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--srcdir", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if selftest():
        return 1
    if args.selftest:
        return 0
    bad = seen = 0
    for path in _test_files(args.srcdir):
        seen += 1
        with open(path, encoding="utf-8") as f:
            text = f.read()
        for name in undefined_names(text, path):
            print("%s: TN: nothing defines %s" % (os.path.relpath(path, args.srcdir), name))
            bad += 1
    if not seen:
        print("check-test-names: no test file found under %s" % args.srcdir)
        return 1
    print("check-test-names: %d files, %d undefined names" % (seen, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
