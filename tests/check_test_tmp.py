#!/usr/bin/env python3
"""check_test_tmp.py -- a row leaves nothing in TMPDIR.

A pytest row that makes a folder or file with tempfile.mkdtemp() or
tempfile.mkstemp() and never removes it leaves one entry in the user's TMPDIR
per run; a few hundred runs fill it.  A row asks pytest for its folder
(tmp_path, tmp_path_factory), which the session removes, or uses
tempfile.TemporaryDirectory in a with, or removes what it made in the same
function.

Rule TA: in a Python file under tests/, a call of mkdtemp or mkstemp must sit
in a function (or, at module level, a module) that also removes: a call of
rmtree, remove, unlink, rmdir, cleanup or addfinalizer.  A call of
NamedTemporaryFile or TemporaryDirectory outside a `with` and with no removal
in the same function is the same offence when it passes delete=False (a
TemporaryDirectory removes itself).  A function that hands the folder to an
owner that removes it elsewhere is named in OWNERS with who removes it.  Not
swept: no other site is allowed.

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
REMOVERS = ("rmtree", "remove", "unlink", "rmdir", "cleanup", "addfinalizer")
SKIP_DIRS = (".venv", "eval", "__pycache__")

# A function that makes a folder and hands it to an owner that removes it in
# another function: (file name, function name) -> who removes it.
OWNERS = {
    ("gui_owner.py", "make_runtime_dir"): "_remove_runtime_dirs at the owner's end",
    ("gui_owner.py", "_farm_made"): "_remove_farm at the owner's end",
    ("gui_owner.py", "tool_home"): "_remove_tool_home at the owner's end",
    ("gui_owner.py", "make_cut_now_fifo"): "remove_cut_now_fifo, its pair",
    ("frames_compare.py", "scratch_folder"): "the caller removes it unless --out names one",
    ("test_file_manager_copy.py", "_make_other_fs_folder"): "each row removes it in a finally",
    ("test_ai_contain_stage2_editor.py", "outside_marker"): "each row removes the folder it returns",
    ("selfcheck.py", "start"): "the model's base folder, removed by its maker",
    ("probe.py", "fresh"): "the probe's base folder, removed by its maker",
    ("evidence_overlay_depth.py", "run_case"): "main removes the root it is made under",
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


def names_removal(node):
    """True for a name that removes: a call, or atexit.register(shutil.rmtree, ...)."""
    if isinstance(node, ast.Attribute):
        return node.attr in REMOVERS
    if isinstance(node, ast.Name):
        return node.id in REMOVERS
    return False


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


def is_unremoved_maker(call):
    """True for a call that makes a path nothing removes by itself."""
    name = call_name(call)
    if name in MAKERS:
        return True
    if name == "NamedTemporaryFile":
        for kw in call.keywords:
            if kw.arg == "delete" and isinstance(kw.value, ast.Constant) \
                    and kw.value.value is False:
                return True
    return False


def scan_source(path, text):
    """The (line, name) of each maker in @text with no remover in its scope."""
    try:
        tree = ast.parse(text, filename=path)
    except SyntaxError:
        return []
    sites = []
    base = os.path.basename(path)
    for scope in scopes_of(tree):
        nodes = nodes_in(scope)
        if any(names_removal(n) for n in nodes):
            continue
        if (base, scope_name(scope)) in OWNERS:
            continue
        for node in nodes:
            if isinstance(node, ast.Call) and is_unremoved_maker(node):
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
        for line, name in scan_source(path, text):
            offences.append("%s:%d: %s() with no removal in its function"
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


def selftest():
    """Plant an offence and two clean files; 0 when the scan names only the offence."""
    work = tempfile.mkdtemp(prefix="check-test-tmp.")
    try:
        for name, body in (("bad.py", PLANTED_BAD), ("removed.py", PLANTED_REMOVED),
                           ("clean.py", PLANTED_CLEAN)):
            with open(os.path.join(work, name), "w") as fh:
                fh.write(body)
        offences, _ = scan_tree(work)
        named = sorted(o.split(":")[0] for o in offences)
        if named != ["bad.py"]:
            print("check-test-tmp: FAIL: canary: the scan named %r, wanted ['bad.py']"
                  % named)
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
