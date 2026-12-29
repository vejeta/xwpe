#!/usr/bin/env python3
"""check_test_tmp.py -- a row leaves nothing in TMPDIR.

A pytest row that makes a folder or file in TMPDIR and never removes it leaves
one entry per run; a few hundred runs fill it.  A row asks pytest for its
folder (tmp_path, tmp_path_factory), which the session removes, or uses
tempfile.TemporaryDirectory in a with, or removes what it made in the same
function.

Rule TA: in a Python file under tests/, each of these is an offence unless the
same function (or, at module level, the module) removes THE RESULT of the call:
  - mkdtemp, mkstemp: always need a removal of the result.
  - mktemp: always an offence (it makes no file, and races).
  - TemporaryDirectory outside a `with`: needs a cleanup of the result.
  - NamedTemporaryFile outside a `with`, or with delete=False: needs a
    removal or close of the result.
  - NamedTemporaryFile with delete=False in a with: needs a removal of the
    result (the with only closes it).
A removal is a call of rmtree, remove, unlink, rmdir, cleanup, close or
addfinalizer that names the variable the maker was assigned to, a path built
from that variable, or the maker call itself.  A removal of anything else
(list.remove, os.remove of another path) does not count.  A function that
hands the folder to an owner that removes it elsewhere is named in OWNERS with
who removes it; the key is the file's path under tests/ and the function.  No
other site is allowed.

The files of tests/eval/ and tests/.venv are not scanned.  This file is not
scanned either: it holds the names.

  check_test_tmp.py [--srcdir DIR] [--selftest]

--selftest plants one offence and clean files in a scratch folder and fails
unless the scan names the offence and not the clean files.  With no option the
self-test runs, then the tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import os
import shutil
import sys
import tempfile

MAKERS = ("mkdtemp", "mkstemp")
ALWAYS_BAD = ("mktemp",)
REMOVERS = ("rmtree", "remove", "unlink", "rmdir", "cleanup", "close",
            "addfinalizer")
SKIP_DIRS = (".venv", "eval", "__pycache__")

# A function that makes a folder and hands it to an owner that removes it in
# another function: (path under tests/, function name) -> who removes it.
OWNERS = {
    ("gui_owner.py", "make_runtime_dir"): "_remove_runtime_dirs at the owner's end",
    ("gui_owner.py", "_farm_made"): "_remove_farm at the owner's end",
    ("gui_owner.py", "tool_home"): "_remove_tool_home at the owner's end",
    ("gui_owner.py", "make_cut_now_fifo"): "remove_cut_now_fifo, its pair",
    ("frames_compare.py", "scratch_folder"): "the caller removes it unless --out names one",
    ("harness_tmp.py", "_make_shared"): "renamed into place, or removed there; _drop_if_unused at the last holder",
    ("test_file_manager_copy.py", "_make_other_fs_folder"): "each row removes it in a finally",
    ("test_ai_contain_stage2_editor.py", "outside_marker"): "each row removes the folder it returns",
    ("edit_model/selfcheck.py", "start"): "the model's base folder, removed by its maker",
    ("edit_model/probe.py", "fresh"): "the probe's base folder, removed by its maker",
    ("harness/evidence_overlay_depth.py", "run_case"): "main removes the root it is made under",
    ("macos_gui_smoke.py", "__init__"): "Session.end removes the session's folder",
}


def call_name(node):
    """The plain or attribute name a Call calls, or None."""
    func = node.func
    if isinstance(func, ast.Attribute):
        return func.attr
    if isinstance(func, ast.Name):
        return func.id
    return None


def nodes_in(scope):
    """Every node under @scope, not looking into nested function definitions."""
    found = []
    todo = list(ast.iter_child_nodes(scope))
    while todo:
        node = todo.pop()
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.Lambda)):
            continue
        found.append(node)
        todo.extend(ast.iter_child_nodes(node))
    return found


def is_remover_name(node, allow_close):
    """True for a name that removes: rmtree, unlink, cleanup, ...; close only
    when @allow_close (a delete=False file survives its close)."""
    if isinstance(node, ast.Attribute):
        name = node.attr
    elif isinstance(node, ast.Name):
        name = node.id
    else:
        return False
    if name == "close":
        return allow_close
    return name in REMOVERS


def is_removal_call(node, allow_close):
    """True for a call that removes, or passes a remover on (atexit.register)."""
    if not isinstance(node, ast.Call):
        return False
    if is_remover_name(node.func, allow_close):
        return True
    return any(is_remover_name(arg, allow_close) for arg in node.args)


def target_names(target):
    """The names an assignment target binds (a, self.a, (a, b))."""
    if isinstance(target, ast.Name):
        return {target.id}
    if isinstance(target, ast.Attribute):
        return {target.attr}
    if isinstance(target, (ast.Tuple, ast.List)):
        found = set()
        for item in target.elts:
            found |= target_names(item)
        return found
    return set()


def mentioned_names(node):
    """Every variable or attribute name read anywhere under @node."""
    found = set()
    for sub in ast.walk(node):
        if isinstance(sub, ast.Name):
            found.add(sub.id)
        elif isinstance(sub, ast.Attribute):
            found.add(sub.attr)
    return found


def scope_name(scope):
    """The function's name, or '' for the module."""
    return getattr(scope, "name", "")


def scopes_of(tree):
    """The module and every function of it: where a maker and a remover meet."""
    scopes = [tree]
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            scopes.append(node)
    return scopes


def passes_delete_false(call):
    """True when the call passes delete=False."""
    for kw in call.keywords:
        if kw.arg == "delete" and isinstance(kw.value, ast.Constant) \
                and kw.value.value is False:
            return True
    return False


def is_tempfile_call(call):
    """True for tempfile.<name>(...) or a bare <name>(...); false for another
    object's method of the same name (pytest's tmp_path_factory.mktemp)."""
    func = call.func
    if isinstance(func, ast.Name):
        return True
    return isinstance(func.value, ast.Name) and func.value.id == "tempfile"


def maker_need(call, in_with):
    """What a call of a temp maker needs: 'never' (always an offence), 'removal'
    (the result must be removed) or None (it removes itself)."""
    name = call_name(call)
    if name in ALWAYS_BAD and is_tempfile_call(call):
        return "never"
    if name in MAKERS:
        return "removal"
    if name == "TemporaryDirectory":
        return None if in_with else "removal"
    if name == "NamedTemporaryFile":
        if passes_delete_false(call):
            return "removal"
        return None if in_with else "removal"
    return None


def parent_map(tree):
    """Map each node to its parent."""
    parents = {}
    for node in ast.walk(tree):
        for child in ast.iter_child_nodes(node):
            parents[child] = node
    return parents


def is_with_item_call(call, parents):
    """True when @call is the context expression of a with item."""
    parent = parents.get(call)
    return isinstance(parent, ast.withitem) and parent.context_expr is call


def made_names(call, parents):
    """The names the statement around @call binds its result to."""
    node = call
    while node in parents:
        parent = parents[node]
        if isinstance(parent, ast.withitem) and parent.optional_vars is not None:
            return target_names(parent.optional_vars)
        if isinstance(parent, ast.Assign):
            names = set()
            for target in parent.targets:
                names |= target_names(target)
            return names
        if isinstance(parent, (ast.AnnAssign, ast.AugAssign)):
            return target_names(parent.target)
        if isinstance(parent, (ast.stmt, ast.withitem)):
            return set()
        node = parent
    return set()


def spread_names(names, scope_nodes):
    """Grow @names with every name assigned from an expression that reads one."""
    names = set(names)
    grown = True
    while grown:
        grown = False
        for node in scope_nodes:
            if not isinstance(node, ast.Assign):
                continue
            if mentioned_names(node.value) & names:
                new = set()
                for target in node.targets:
                    new |= target_names(target)
                if not new <= names:
                    names |= new
                    grown = True
    return names


def result_is_removed(call, parents, scope_nodes):
    """True when a removal call in the scope names the result of @call."""
    names = spread_names(made_names(call, parents), scope_nodes)
    allow_close = call_name(call) == "NamedTemporaryFile" \
        and not passes_delete_false(call)
    for node in scope_nodes:
        if not is_removal_call(node, allow_close):
            continue
        if call in set(ast.walk(node)):
            return True
        if names and mentioned_names(node) & names:
            return True
    return False


def scan_source(path, text, relpath=None):
    """The (line, name) of each maker in @text whose result nothing removes."""
    try:
        tree = ast.parse(text, filename=path)
    except SyntaxError:
        return []
    sites = []
    key = (relpath or os.path.basename(path)).replace(os.sep, "/")
    parents = parent_map(tree)
    for scope in scopes_of(tree):
        if (key, scope_name(scope)) in OWNERS:
            continue
        nodes = nodes_in(scope)
        for node in nodes:
            if not isinstance(node, ast.Call):
                continue
            need = maker_need(node, is_with_item_call(node, parents))
            if need is None:
                continue
            if need == "never" or not result_is_removed(node, parents, nodes):
                sites.append((node.lineno, call_name(node)))
    return sorted(sites)


def python_files(testsdir):
    """Every .py file below @testsdir that the rule reads."""
    for base, dirs, files in os.walk(testsdir):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for name in files:
            if name.endswith(".py") and name != os.path.basename(__file__):
                yield os.path.join(base, name)


def scan_tree(testsdir):
    """The offences below @testsdir as 'path:line: name' strings, and the file count."""
    offences = []
    count = 0
    for path in python_files(testsdir):
        count += 1
        with open(path, encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        for line, name in scan_source(path, text, os.path.relpath(path, testsdir)):
            offences.append("%s:%d: %s() whose result nothing removes"
                            % (os.path.relpath(path, testsdir), line, name))
    return offences, count


PLANTED_BAD = (
    "import tempfile\n"
    "def test_leaks():\n"
    "    home = tempfile.mkdtemp()\n"
    "    return home\n"
)
PLANTED_REMOVED = (
    "import shutil, tempfile\n"
    "def test_cleans():\n"
    "    home = tempfile.mkdtemp()\n"
    "    try:\n"
    "        pass\n"
    "    finally:\n"
    "        shutil.rmtree(home)\n"
)
PLANTED_CLEAN = (
    "import tempfile\n"
    "def test_with(tmp_path):\n"
    "    with tempfile.TemporaryDirectory() as d:\n"
    "        return d, tmp_path\n"
)


# Offences the scan must name, one file each.
PLANTED_OFFENCES = {
    "bad.py": PLANTED_BAD,
    "list_remove.py": (
        "import tempfile\n"
        "def test_x(xs, x):\n"
        "    home = tempfile.mkdtemp()\n"
        "    xs.remove(x)\n"
        "    return home\n"
    ),
    "other_remove.py": (
        "import os, tempfile\n"
        "def test_x():\n"
        "    home = tempfile.mkdtemp()\n"
        "    os.remove('/unrelated')\n"
        "    return home\n"
    ),
    "mktemp.py": (
        "import os, tempfile\n"
        "def test_x():\n"
        "    p = tempfile.mktemp()\n"
        "    os.unlink(p)\n"
    ),
    "tmpdir_leak.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    d = tempfile.TemporaryDirectory()\n"
        "    return d.name\n"
    ),
    "named_leak.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    f = tempfile.NamedTemporaryFile(delete=False)\n"
        "    f.close()\n"
    ),
    "named_with_leak.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    with tempfile.NamedTemporaryFile(delete=False) as f:\n"
        "        f.write(b'x')\n"
    ),
    "named_unclosed.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    f = tempfile.NamedTemporaryFile()\n"
        "    return f.name\n"
    ),
}

# Clean files the scan must not name.
PLANTED_CLEAN_FILES = {
    "removed.py": PLANTED_REMOVED,
    "clean.py": PLANTED_CLEAN,
    "derived.py": (
        "import os, shutil, tempfile\n"
        "def test_x():\n"
        "    d = tempfile.mkdtemp()\n"
        "    p = os.path.join(d, 'sub')\n"
        "    shutil.rmtree(p)\n"
    ),
    "tmpdir_cleaned.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    d = tempfile.TemporaryDirectory()\n"
        "    d.cleanup()\n"
    ),
    "named_removed.py": (
        "import os, tempfile\n"
        "def test_x():\n"
        "    f = tempfile.NamedTemporaryFile(delete=False)\n"
        "    f.close()\n"
        "    os.unlink(f.name)\n"
    ),
    "named_closed.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    f = tempfile.NamedTemporaryFile()\n"
        "    f.close()\n"
    ),
    "named_with.py": (
        "import tempfile\n"
        "def test_x():\n"
        "    with tempfile.NamedTemporaryFile() as f:\n"
        "        f.write(b'x')\n"
    ),
    "finalizer.py": (
        "import shutil, tempfile\n"
        "def test_x(request):\n"
        "    d = tempfile.mkdtemp()\n"
        "    request.addfinalizer(lambda: shutil.rmtree(d))\n"
    ),
}


def selftest():
    """Plant offences and clean files; 0 when the scan names exactly the offences."""
    work = tempfile.mkdtemp(prefix="check-test-tmp.")
    try:
        planted = dict(PLANTED_OFFENCES)
        planted.update(PLANTED_CLEAN_FILES)
        for name, body in planted.items():
            with open(os.path.join(work, name), "w") as fh:
                fh.write(body)
        offences, _ = scan_tree(work)
        named = sorted(o.split(":")[0] for o in offences)
        wanted = sorted(PLANTED_OFFENCES)
        if named != wanted:
            print("check-test-tmp: FAIL: canary: the scan named %r, wanted %r"
                  % (named, wanted))
            return 1
        return 0
    finally:
        shutil.rmtree(work)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--srcdir", default=os.path.join(os.path.dirname(__file__), ".."))
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if selftest() != 0:
        return 1
    if args.selftest:
        print("check-test-tmp: selftest ok")
        return 0
    offences, count = scan_tree(os.path.join(args.srcdir, "tests"))
    if count == 0:
        print("check-test-tmp: FAIL: no test file was read (the scan is blind)")
        return 1
    if offences:
        print("check-test-tmp: FAIL: a row leaves a folder in TMPDIR "
              "(use tmp_path or tempfile.TemporaryDirectory):")
        for line in offences:
            print("  " + line)
        return 1
    print("check-test-tmp: ok (%d files)" % count)
    return 0


if __name__ == "__main__":
    sys.exit(main())
