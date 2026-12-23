#!/usr/bin/env python3
"""check_saved_text.py -- one owner reads what a save key wrote.

A row that sends the save key and reads the file straight after has no
signal that the save finished.  The editor fsyncs, so on a loaded host the
write lands later than the fixed drain after the key, and the row reads the
text from before the save.  The owner is WpeSession.saved_text in
tests/wpe_driver.py: it records the file's identity, sends the save key and
waits (scaled, through wait_until) until the file changed and the editor let
go of it.

Rule SA: in a function (or at module level) of a Python file under tests/,
a read of the saved file that follows a bare save key with no ``saved_text``
or ``save()`` call between them is an offender.  The order is the order of
the source.

  A save key is: a call handed F2 or the F2 escape string (a name bound to
  it at module level, through any chain of names, as str or bytes), Ctrl-S
  (the same ways), ALT.FILE followed by "s", ``X.save(lands=False)`` or
  ``X.saved_text(lands=False)``, and a call of a helper of the same file
  whose body ends on one.

  A read is: ``X.text()`` / ``X.disk()`` with no arguments, ``read_text()``,
  ``read_bytes()``, ``open(...).read()`` (also through a name bound by
  ``with open(...) as fh``), and a call of a helper of the same file whose
  body reads.

  The owner's way, which clears the save key: ``X.save()``,
  ``X.saved_text()`` (no ``lands=False``) and ``X.ended_within()`` (the
  editor is gone, nothing can still write).  After a key the row declares
  refused (``lands=False``), a call of a wait (a name that starts with
  ``wait``: wait_screen, wait_until, a file's own ``_wait_said``) is the
  positive proof that the editor handled it, and clears it too; after a bare key it clears nothing.  A
  read that follows no save key (the file as the row seeded it) is not an
  offender.

A row that expects the editor NOT to write (a refusal, a save that asks a
question) passes ``lands=False``, and proves the key was handled by what it
shows, not by a pause; a bare key it reads after is listed in ALLOW with its
reason.  The list only falls.

  check_saved_text.py [--srcdir DIR] [--selftest] [--list]

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import ast
import os
import sys

SAVE_NAMES = ("F2", "F2_SAVE", "KEY_F2", "SAVE_KEY", "CTRL_S")
# F2, and Ctrl-S, as the driver sends them.
SAVE_ESCAPES = ("\x1bOQ", "\x13")
READ_ATTRS = ("text", "disk")
FILE_READ_ATTRS = ("read_text", "read_bytes")
OWNER = "saved_text"
# EditSession.send(keys) returns only when the editor has answered the keys
# on the model channel, after the save finished: that answer is its signal.
ANSWERED_KEY = "send"
# The editor is gone: a read after it cannot meet a half-done write.
ENDED = "ended_within"
# wpe_driver.py holds the owner.  macos_gui_smoke.py is the standalone Mac
# driver, which cannot use WpeSession: its own wait_saved waits through
# gui_owner.wait_for until the file holds the saved text, and its key
# helpers drive System Events, not the editor's pty.
OWNER_FILES = ("wpe_driver.py", "macos_gui_smoke.py")
# How deep a helper that calls a helper is followed.
HELPER_DEPTH = 4

# "file::function" -> reason.  Only falls; a new line needs a reason.
ALLOW = {}

SAVE, REFUSED, OWNED, PROOF, READ = "save", "refused", "owned", "proof", "read"
# A wait that reads the screen or the trace until the editor SHOWS it
# handled a key.  After a key a row says is refused (lands=False) it is the
# positive proof the key was handled, so a read of the unchanged file is
# sound; after a bare key it proves nothing about the write.
def _is_proof_wait(name):
    """True when a call is made by a name of a wait (wait_screen, wait_until,
    a file's own _wait_said): the editor was read until it showed a state."""
    return name.lstrip("_").startswith("wait")


def _escape_value(node):
    """The str or bytes a constant holds, as str, else None."""
    if isinstance(node, ast.Constant):
        if isinstance(node.value, str):
            return node.value
        if isinstance(node.value, bytes):
            return node.value.decode("latin-1")
    return None


def _save_names(tree):
    """The names that stand for the save key in @tree: the well-known ones
    plus every name bound, at any depth of a chain, to one of them or to the
    escape string (str or bytes), and every import alias of one."""
    names = set(SAVE_NAMES)
    changed = True
    while changed:
        changed = False
        for node in ast.walk(tree):
            if isinstance(node, ast.Assign):
                if _is_save_arg(node.value, names):
                    for tgt in node.targets:
                        if isinstance(tgt, ast.Name) and tgt.id not in names:
                            names.add(tgt.id)
                            changed = True
            elif isinstance(node, ast.ImportFrom):
                for alias in node.names:
                    bound = alias.asname or alias.name
                    if alias.name in names and bound not in names:
                        names.add(bound)
                        changed = True
    return names


def _is_save_arg(node, names):
    """True when @node is the save key: a name for F2 / Ctrl-S or an
    escape string for one."""
    if isinstance(node, ast.Name):
        return node.id in names
    return _escape_value(node) in SAVE_ESCAPES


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
    """True when @call says lands=False: the raw key, no wait."""
    for kw in call.keywords:
        if kw.arg == "lands" and isinstance(kw.value, ast.Constant) \
                and kw.value.value is False:
            return True
    return False


def _call_name(call):
    """The name a call is made by (attribute or plain name), or ''."""
    func = call.func
    if isinstance(func, ast.Attribute):
        return func.attr
    return getattr(func, "id", "")


def _is_save_call(call, names):
    """True when @call sends the save key to a session without waiting."""
    name = _call_name(call)
    if name in ("save", OWNER):
        return _says_no_wait(call)
    if name == ANSWERED_KEY:
        return False
    args = _flat_args(call)
    if any(_is_save_arg(a, names) for a in args):
        return True
    for i, arg in enumerate(args[:-1]):
        nxt = args[i + 1]
        if _is_alt_file(arg) and isinstance(nxt, ast.Constant) \
                and nxt.value == "s":
            return True
    return False


def _is_owner_call(call):
    """True when @call is the owner (saved_text, save) that waits, or the
    end of the editor."""
    name = _call_name(call)
    if name in ("save", OWNER):
        return not _says_no_wait(call)
    return name.lstrip("_") == ENDED


def _open_names(scope):
    """The names bound by ``with open(...) as fh`` or ``fh = open(...)``."""
    out = set()
    for node in ast.walk(scope):
        if isinstance(node, ast.With):
            for item in node.items:
                if _is_open_call(item.context_expr) \
                        and isinstance(item.optional_vars, ast.Name):
                    out.add(item.optional_vars.id)
        elif isinstance(node, ast.Assign) and _is_open_call(node.value):
            for tgt in node.targets:
                if isinstance(tgt, ast.Name):
                    out.add(tgt.id)
    return out


def _is_open_call(node):
    """True when @node is a call of open()."""
    return (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)
            and node.func.id == "open")


def _is_read_call(call, opened):
    """True when @call reads a file: X.text() / X.disk() with no arguments,
    read_text(), read_bytes(), and .read() of an open file."""
    func = call.func
    if not isinstance(func, ast.Attribute):
        return False
    if func.attr in READ_ATTRS:
        return not call.args and not call.keywords
    if func.attr in FILE_READ_ATTRS:
        return True
    if func.attr == "read":
        base = func.value
        return _is_open_call(base) or \
            (isinstance(base, ast.Name) and base.id in opened)
    return False


def _own_nodes(scope):
    """Every Call and every session block (a ``with X(...) as s:``) in
    @scope's own body, not in a nested function, in source order."""
    todo = list(ast.iter_child_nodes(scope))
    found = []
    while todo:
        node = todo.pop()
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef,
                             ast.Lambda)):
            continue
        if isinstance(node, ast.Call) or _is_session_block(node):
            found.append(node)
        todo.extend(ast.iter_child_nodes(node))
    return sorted(found, key=_position)


def _is_session_block(node):
    """True when @node is a ``with X(...) as name:`` that holds a session
    open: when it ends the editor is gone and nothing can still write.  A
    block over a file or a context that only checks (open, raises) is not."""
    if not isinstance(node, ast.With):
        return False
    for item in node.items:
        expr = item.context_expr
        if isinstance(expr, ast.Call) and item.optional_vars is not None \
                and _call_name(expr) not in NOT_SESSION_BLOCKS:
            return True
    return False


# Context managers that are not a session: leaving them ends no editor.
NOT_SESSION_BLOCKS = ("open", "raises", "warns", "patch", "chdir", "ExitStack",
                      "suppress", "TemporaryDirectory", "scandir")


def _position(node):
    """Where a node counts in the source order: a call where it starts, a
    session block where it ends."""
    if isinstance(node, ast.With):
        return (node.end_lineno, 10 ** 6)
    return (node.lineno, node.col_offset)


def _read_target(call, opened):
    """The expression a read call reads: the receiver of X.text() or
    X.read_text(), the first argument of open(...) for .read()."""
    base = call.func.value
    if call.func.attr == "read" and _is_open_call(base):
        return base.args[0] if base.args else base
    return base


def _handed_in(call, opened, scope):
    """True when the read @call reads something @scope was handed (a
    parameter, bare or inside a path expression): a helper that reads the
    file it is given.  A helper that reads a file of its own making is not
    a read of the saved file."""
    params = {a.arg for a in scope.args.args} \
        if isinstance(scope, (ast.FunctionDef, ast.AsyncFunctionDef)) else set()
    target = _read_target(call, opened)
    if isinstance(target, ast.Name) and target.id in opened:
        return True
    todo = [target]
    while todo:
        node = todo.pop()
        if isinstance(node, ast.Attribute):
            continue
        if isinstance(node, ast.Name) and node.id in params:
            return True
        todo.extend(ast.iter_child_nodes(node))
    return False


def _events(scope, names, helpers, depth):
    """The (kind, line) events of @scope in source order: a save key, the
    owner clearing it, or a read.  A call of a helper of the file stands for
    the events of the helper's body, at the call's line; of a helper's
    reads only those of a file it is handed."""
    opened = _open_names(scope)
    out = []
    for call in _own_nodes(scope):
        if isinstance(call, ast.With):
            out.append((OWNED, call.end_lineno))
            continue
        name = _call_name(call)
        if _is_owner_call(call):
            out.append((OWNED, call.lineno))
        elif _is_save_call(call, names):
            kind = REFUSED if _says_no_wait(call) else SAVE
            out.append((kind, call.lineno))
        elif _is_proof_wait(name):
            out.append((PROOF, call.lineno))
        elif _is_read_call(call, opened):
            if depth == 0 or _handed_in(call, opened, scope):
                out.append((READ, call.lineno))
        elif name in helpers and depth < HELPER_DEPTH:
            for kind, _ in _events(helpers[name], names, helpers, depth + 1):
                out.append((kind, call.lineno))
    return out


def _helpers(tree):
    """The functions of the file by name, for the calls that stand for a
    body (a helper that presses the key, or one that reads the file)."""
    out = {}
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            out.setdefault(node.name, node)
    return out


def _offences_in_scope(scope, names, helpers):
    """The (line, text) of every unsettled read in @scope."""
    pending = None
    refused = False
    out = []
    for kind, line in _events(scope, names, helpers, 0):
        if kind == OWNED:
            pending = None
        elif kind in (SAVE, REFUSED):
            pending, refused = line, kind == REFUSED
        elif kind == PROOF and refused:
            pending = None
        elif kind == READ and pending is not None:
            out.append((line, "read of the saved file at line %d, "
                        "save key at line %d, no saved_text between"
                        % (line, pending)))
    return out


# Rule SB: a driver's own save.  A function named save or saved_text that sends
# a key and never reaches the owner's signal that the file was rewritten
# (save_is_done, or await_rewrite_gui which waits for it) leaves its callers
# reading the file from before the save.  X.save() is the owner's way for the
# rule SA above only because this rule holds.
SAVE_DRIVER_NAMES = ("save", "saved_text")
SAVE_KEY_CALLS = ("key", "key_now", "type", "write")
SAVE_SIGNALS = ("save_is_done", "await_rewrite_gui")


def _driver_save_offences(tree):
    """(function, line, message) of every driver save of @tree that sends a
    key and does not reach the owner's save signal."""
    found = []
    methods = [item for cls in ast.walk(tree) if isinstance(cls, ast.ClassDef)
               for item in cls.body]
    for node in methods:
        if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            continue
        if node.name not in SAVE_DRIVER_NAMES:
            continue
        calls = [_call_name(n) for n in ast.walk(node) if isinstance(n, ast.Call)]
        names = {n.id for n in ast.walk(node) if isinstance(n, ast.Name)}
        names |= {n.attr for n in ast.walk(node) if isinstance(n, ast.Attribute)}
        if any(c in SAVE_KEY_CALLS for c in calls) and not names & set(SAVE_SIGNALS):
            found.append((node.name, node.lineno,
                          "a save that sends a key and never waits for the file "
                          "to be rewritten (await_rewrite_gui, save_is_done)"))
    return found


def scan_source(source, name):
    """Offenders of one file: a list of (function, line, message)."""
    tree = ast.parse(source, name)
    names = _save_names(tree)
    helpers = _helpers(tree)
    scopes = [("<module>", tree)]
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            scopes.append((node.name, node))
    found = _driver_save_offences(tree)
    for fname, scope in scopes:
        for line, msg in _offences_in_scope(scope, names, helpers):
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


# Each planted old shape is a canary: the scanner must name it.
OLD_SHAPES = {
    "a driver save with no wait (rule SB)": '''
class Session:
    def save(self, delay=0.6):
        self.key("alt+f", delay=delay)
        self.key("s", delay=delay)
        return self
''',
    "a driver saved_text that sends and reads (rule SB)": '''
class Session:
    def saved_text(self):
        self.key_now("s")
        return open(self.srcfile).read()
''',
    "bare F2 then text": '''
def test_old(s):
    s.key(F2, delay=0.7)
    assert s.text() == "x"
''',
    "save(lands=False) then disk": '''
def test_old_menu(s):
    s.save(lands=False)
    assert s.disk() == b"x"
''',
    "Alt-F s then text": '''
def test_old_alt(s):
    s.key(ALT.FILE, "s")
    return s.text()
''',
    "name bound to the escape": '''
SAVE = "\\033OQ"
def test_old_alias(s):
    s.key(SAVE)
    assert s.text() == "x"
''',
    "chain of names": '''
BASE = "\\033OQ"
MIDDLE = BASE
LAST = MIDDLE
def test_old_chain(s):
    s.key(LAST)
    assert s.text() == "x"
''',
    "bytes escape": '''
SAVE = b"\\033OQ"
def test_old_bytes(s):
    s.key(SAVE)
    assert s.text() == "x"
''',
    "import alias": '''
from keys import F2 as SAVE_IT
def test_old_import(s):
    s.key(SAVE_IT)
    assert s.text() == "x"
''',
    "Ctrl-S": '''
def test_old_ctrl_s(s):
    s.key("\\x13")
    assert s.text() == "x"
''',
    "Ctrl-S by name": '''
CTRL_S = "\\x13"
def test_old_ctrl_s_name(s):
    s.key(CTRL_S)
    assert s.text() == "x"
''',
    "read_text": '''
def test_old_read_text(s, tmp_path):
    s.key(F2)
    assert (tmp_path / "t.c").read_text() == "x"
''',
    "read_bytes": '''
def test_old_read_bytes(s, tmp_path):
    s.key(F2)
    assert (tmp_path / "t.c").read_bytes() == b"x"
''',
    "open().read()": '''
def test_old_open(s, p):
    s.key(F2)
    assert open(p).read() == "x"
''',
    "with open as fh": '''
def test_old_with_open(s, p):
    s.key(F2)
    with open(p) as fh:
        assert fh.read() == "x"
''',
    "helper that reads": '''
def _disk(p):
    return open(p).read()
def test_old_helper(s, p):
    s.key(F2)
    assert _disk(p) == "x"
''',
    "helper that presses": '''
def press_save(s):
    s.key(F2)
def test_old_press(s):
    press_save(s)
    assert s.text() == "x"
''',
    "bare key, screen wait is no proof of the write": '''
def test_old_screen_wait(s):
    s.key(F2)
    assert wait_screen(s, "written")
    assert s.text() == "x"
''',
    "saved_text(lands=False) then text": '''
def test_old_no_wait(s):
    s.saved_text(F2, lands=False)
    s.key("x")
    assert s.text() == "x"
''',
}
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
def test_ended(s):
    s.saved_text(F2, lands=False)
    s.ended_within(12)
    assert s.text() == "x"
def test_refused_with_proof(s):
    s.saved_text(F2, lands=False)
    assert wait_screen(s, "Cannot save")
    assert s.text() == "seed"
def test_helper_owned(s, p):
    s.save()
    assert _disk(p) == "x"
def _disk(p):
    return open(p).read()
'''


NEW_DRIVER_SAVE = '''
class Session:
    def save(self, delay=0.6, lands=True):
        before = file_identity(self.srcfile)
        self.key("alt+f", delay=delay)
        self.key("s", delay=delay)
        if lands:
            await_rewrite_gui(self.proc.pid, before, self.srcfile, 4.0, None)
        return self
'''


def selftest():
    """Every planted old shape must be named, the new shape never."""
    if scan_source(NEW_DRIVER_SAVE, "new_driver"):
        print("check-saved-text: selftest FAIL: a driver save that waits is named")
        return 1
    missed = [what for what, src in OLD_SHAPES.items()
              if not scan_source(src, "old")]
    good = scan_source(NEW_SHAPE, "new")
    if missed or good:
        print("check-saved-text: selftest FAIL: not named: %s; new shape "
              "named %d time(s) (want 0)" % (", ".join(missed) or "none",
                                             len(good)))
        return 1
    print("check-saved-text: selftest ok (%d canaries)" % len(OLD_SHAPES))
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
