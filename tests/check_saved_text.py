#!/usr/bin/env python3
"""check_saved_text.py -- one owner reads what a save key wrote.

A row that sends the save key and reads the file straight after has no
signal that the save finished.  The editor fsyncs, so on a loaded host the
write lands later than the fixed drain after the key, and the row reads the
text from before the save.  The owner is WpeSession.saved_text in
tests/wpe_driver.py: it records the file's identity, sends the save key and
waits (scaled, through wait_until) until the file changed.

Rule SA: in a function (or at module level) of a Python file under tests/,
a read of the saved file (``X.text()`` or ``X.disk()`` with no arguments)
that follows a bare save key (a call handed F2 or the F2 escape string,
ALT.FILE followed by "s", or ``X.save(lands=False)``) with no ``saved_text``
or ``save()`` call between them is an offender.  The order is the order of
the source.  ``X.save()`` and ``X.saved_text()`` wait for the write, so they
are the owner's way; a read that follows no save key (the file as the row
seeded it) is not an offender.

A row that expects the editor NOT to write (a refusal, a save that asks a
question, an unmodified buffer) passes ``lands=False``, and reads the file as
it is; a bare key it reads after is listed in ALLOW with its reason.  The list
only falls.

  check_saved_text.py [--srcdir DIR] [--selftest] [--list]

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import ast
import os
import sys

SAVE_NAMES = ("F2", "F2_SAVE", "KEY_F2", "SAVE_KEY")
SAVE_ESCAPES = ("\x1bOQ",)
READ_ATTRS = ("text", "disk")
OWNER = "saved_text"
# EditSession.send(keys) returns only when the editor has answered the keys
# on the model channel, after the save finished: that answer is its signal.
ANSWERED_KEY = "send"
OWNER_FILES = ("wpe_driver.py",)

# "file::function" -> reason.  Only falls; a new line needs a reason.
ALLOW = {}


def _is_save_arg(node):
    """True when @node is the save key: F2 or its escape string."""
    if isinstance(node, ast.Name):
        return node.id in SAVE_NAMES
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value in SAVE_ESCAPES
    return False


def _is_alt_file(node):
    """True when @node is ALT.FILE."""
    return (isinstance(node, ast.Attribute) and node.attr == "FILE"
            and isinstance(node.value, ast.Name) and node.value.id == "ALT")


def _flat_args(call):
    """The call's positional arguments, with a list or tuple opened."""
    out = []
    for arg in call.args:
        if isinstance(arg, (ast.List, ast.Tuple)):
            out.extend(arg.elts)
        else:
            out.append(arg)
    return out


def _says_no_wait(call):
    """True when @call is save(lands=False): the raw key, no wait."""
    for kw in call.keywords:
        if kw.arg == "lands" and isinstance(kw.value, ast.Constant) \
                and kw.value.value is False:
            return True
    return False


def _is_save_call(call):
    """True when @call sends the save key to a session."""
    func = call.func
    if isinstance(func, ast.Attribute) and func.attr == "save":
        return _says_no_wait(call)
    if isinstance(func, ast.Attribute) and func.attr in (OWNER, ANSWERED_KEY):
        return False
    args = _flat_args(call)
    if any(_is_save_arg(a) for a in args):
        return True
    for i, arg in enumerate(args[:-1]):
        nxt = args[i + 1]
        if _is_alt_file(arg) and isinstance(nxt, ast.Constant) \
                and nxt.value == "s":
            return True
    return False


def _is_owner_call(call):
    """True when @call is the owner (saved_text) or a row helper named so."""
    func = call.func
    name = func.attr if isinstance(func, ast.Attribute) else \
        getattr(func, "id", "")
    if name == "save":
        return not _says_no_wait(call)
    return name == OWNER


def _is_read_call(call):
    """True when @call reads the saved file: X.text() / X.disk()."""
    func = call.func
    return (isinstance(func, ast.Attribute) and func.attr in READ_ATTRS
            and not call.args and not call.keywords)


def _own_calls(scope):
    """Every Call in @scope's own body, not in a nested function."""
    todo = list(ast.iter_child_nodes(scope))
    found = []
    while todo:
        node = todo.pop()
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef,
                             ast.Lambda)):
            continue
        if isinstance(node, ast.Call):
            found.append(node)
        todo.extend(ast.iter_child_nodes(node))
    return sorted(found, key=lambda c: (c.lineno, c.col_offset))


def _offences_in_scope(scope):
    """The (line, text) of every unsettled read in @scope."""
    pending = None
    out = []
    for call in _own_calls(scope):
        if _is_owner_call(call):
            pending = None
        elif _is_save_call(call):
            pending = call.lineno
        elif _is_read_call(call) and pending is not None:
            out.append((call.lineno, "read of the saved file at line %d, "
                        "save key at line %d, no saved_text between"
                        % (call.lineno, pending)))
    return out


def scan_source(source, name):
    """Offenders of one file: a list of (function, line, message)."""
    tree = ast.parse(source, name)
    scopes = [("<module>", tree)]
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            scopes.append((node.name, node))
    found = []
    for fname, scope in scopes:
        for line, msg in _offences_in_scope(scope):
            found.append((fname, line, msg))
    return found


def test_files(srcdir):
    """The Python files under tests/ the rule reads."""
    root = os.path.join(srcdir, "tests")
    out = []
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if not d.startswith(".")
                   and d != "__pycache__"]
        for f in files:
            if f.endswith(".py") and f not in OWNER_FILES:
                out.append(os.path.join(base, f))
    return sorted(out)


def scan_tree(srcdir):
    """Every offender of the tree, allow list applied: (file, fn, line, msg)."""
    out = []
    for path in test_files(srcdir):
        rel = os.path.relpath(path, srcdir)
        with open(path, encoding="utf-8") as fh:
            src = fh.read()
        for fname, line, msg in scan_source(src, rel):
            if "%s::%s" % (rel, fname) in ALLOW:
                continue
            out.append((rel, fname, line, msg))
    return out


OLD_SHAPE = '''
def test_old(s):
    s.key(F2, delay=0.7)
    assert s.text() == "x"
def test_old_menu(s):
    s.save(lands=False)
    assert s.disk() == b"x"
def test_old_alt(s):
    s.key(ALT.FILE, "s")
    return s.text()
'''
NEW_SHAPE = '''
def test_new(s):
    assert s.saved_text() == "x"
def test_seed(s):
    assert s.text() == "seed"
def test_menu_save(s):
    s.save()
    assert s.text() == "x"
def test_msg(s):
    assert s.saved_text() == "x", "got %r" % s.text()
'''


def selftest():
    """The planted old shape must be named three times, the new shape never."""
    bad = scan_source(OLD_SHAPE, "old")
    good = scan_source(NEW_SHAPE, "new")
    if len(bad) != 3 or good:
        print("check-saved-text: selftest FAIL: old shape %d (want 3), "
              "new shape %d (want 0)" % (len(bad), len(good)))
        return 1
    print("check-saved-text: selftest ok")
    return 0


def main(argv):
    """Entry point."""
    srcdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    if "--srcdir" in argv:
        srcdir = argv[argv.index("--srcdir") + 1]
    if selftest():
        return 1
    found = scan_tree(srcdir)
    for rel, fname, line, msg in found:
        print("%s:%d: %s: %s" % (rel, line, fname, msg))
    if "--list" in argv:
        return 0
    if found:
        print("check-saved-text: %d offender(s); read the saved file "
              "through WpeSession.saved_text" % len(found))
        return 1
    print("check-saved-text: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
