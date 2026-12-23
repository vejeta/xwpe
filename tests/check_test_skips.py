#!/usr/bin/env python3
"""check_test_skips.py -- a row that skips for an environment variable has a way to run.

A row that says `skipif(not os.environ.get("X"))`, or calls pytest.skip under `if not os.environ.get("X")`,
runs only where something sets X.  When nothing in the tree sets it (no script, Makefile, workflow or test), the
row is skipped in every run, the gate's included, and holds nothing while its name says it holds a contract.
This check names such a variable.

Rule K1: for every environment variable named in a skip condition under tests/ (a call of os.environ.get,
os.getenv, os.environ[...] or `"X" in os.environ`, with the name given as a literal or as a module constant),
some file of the tree sets it: a shell script (`X=`, `export X`, `env X=...`), a Makefile or workflow line
(`X=` or `X:`), or Python (`"X":` in a dict, `os.environ["X"] =`, setenv, setdefault).  The reading condition
itself does not count.

A variable set by the user's own shell on purpose (a live engine's key) is listed in tests/test-skips.allow with
the reason, one `NAME reason` per line.

  check_test_skips.py [--srcdir DIR] [--allow FILE] [--selftest]

--selftest plants a skip on a variable nothing sets (it must be named) and one a script sets (it must not).

Exit: 0 clean, 1 an unset variable or a blind scan.
"""
import argparse
import ast
import os
import re
import sys
import tempfile

SKIP_DIRS = {".venv", "__pycache__", ".git", "_host_home"}
SETTER_SUFFIXES = (".sh", ".am", ".yml", ".yaml", ".py", ".mk", ".txt", ".md")


def files_below(root):
    """Every file under @root whose text can set a variable, in a stable order."""
    for folder, dirs, names in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
        for name in sorted(names):
            if name.endswith(SETTER_SUFFIXES):
                yield os.path.join(folder, name)


def read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def module_constants(tree):
    """Names bound at module level to a string literal."""
    out = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and isinstance(node.value, ast.Constant) \
                and isinstance(node.value.value, str):
            for target in node.targets:
                if isinstance(target, ast.Name):
                    out[target.id] = node.value.value
    return out


def literal_name(node, consts):
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value
    if isinstance(node, ast.Name):
        return consts.get(node.id)
    return None


def env_names_in(expr, consts):
    """The environment variables a condition reads: [(name, line)]."""
    found = []
    for node in ast.walk(expr):
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute) and node.args:
            where = ast.unparse(node.func)
            if where in ("os.environ.get", "os.getenv", "environ.get"):
                name = literal_name(node.args[0], consts)
                if name:
                    found.append((name, node.lineno))
        elif isinstance(node, ast.Subscript) and ast.unparse(node.value) in ("os.environ", "environ"):
            name = literal_name(node.slice, consts)
            if name:
                found.append((name, node.lineno))
        elif isinstance(node, ast.Compare) and any(isinstance(op, (ast.In, ast.NotIn)) for op in node.ops):
            if any(ast.unparse(c) in ("os.environ", "environ") for c in node.comparators):
                name = literal_name(node.left, consts)
                if name:
                    found.append((name, node.lineno))
    return found


def skip_conditions(tree):
    """Every expression that decides a skip: a skipif's condition, and the test of an `if` whose body calls pytest.skip."""
    for node in ast.walk(tree):
        if isinstance(node, ast.Call) and ast.unparse(node.func).endswith("skipif") and node.args:
            yield node.args[0]
        elif isinstance(node, ast.If):
            for stmt in ast.walk(ast.Module(body=node.body, type_ignores=[])):
                if isinstance(stmt, ast.Call) and ast.unparse(stmt.func) in ("pytest.skip", "skip"):
                    yield node.test
                    break


def reads(testdir):
    """{name: [(file, line)]} for the skip conditions below @testdir."""
    out = {}
    for path in files_below(testdir):
        if not path.endswith(".py"):
            continue
        try:
            tree = ast.parse(read(path), filename=path)
        except SyntaxError:
            continue
        consts = module_constants(tree)
        for cond in skip_conditions(tree):
            for name, line in env_names_in(cond, consts):
                out.setdefault(name, []).append((path, line))
    return out


def aliases_of(name, root):
    """The module constants of any Python file under @root bound to the literal @name."""
    found = set()
    for path in files_below(root):
        if not path.endswith(".py"):
            continue
        text = read(path)
        if name not in text:
            continue
        try:
            tree = ast.parse(text, filename=path)
        except SyntaxError:
            continue
        found.update(k for k, v in module_constants(tree).items() if v == name)
    return found


def setter_patterns(name, aliases=()):
    n = re.escape(name)
    by_alias = []
    for alias in aliases:
        a = re.escape(alias)
        by_alias += [
            re.compile(r"\[\s*%s\s*\]\s*=[^=]" % a),                  # env[ALIAS] = ...
            re.compile(r"\b%s\s*:\s" % a),                            # {ALIAS: ...}
            re.compile(r"(setenv|setdefault|putenv)\(\s*%s\b" % a),
        ]
    return by_alias + [
        re.compile(r"(^|[\s;&(\"'])%s=" % n, re.M),                  # shell and Makefile: X=1, env X=1
        re.compile(r"\bexport\s+%s\b" % n),
        re.compile(r"[\"']%s[\"']\s*:" % n),                          # a dict of an environment
        re.compile(r"[\"']%s[\"']\s*\]\s*=[^=]" % n),                 # os.environ["X"] = ...
        re.compile(r"(setenv|setdefault|putenv)\(\s*[\"']%s[\"']" % n),
        re.compile(r"^\s*%s\s*:\s*\S" % n, re.M),                     # a workflow's env: block
    ]


def is_set_somewhere(name, root, read_sites):
    """Does a file under @root set @name, other than by the skip condition itself?"""
    aliases = aliases_of(name, root)
    patterns = setter_patterns(name, aliases)
    skip_lines = {(p, ln) for p, ln in read_sites}
    for path in files_below(root):
        text = read(path)
        if name not in text and not any(a in text for a in aliases):
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if (path, number) in skip_lines:
                continue
            if any(p.search(line) for p in patterns):
                return True
    return False


def load_allow(path):
    allowed = {}
    for line in read(path).splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            name, _, reason = line.partition(" ")
            allowed[name] = reason.strip()
    return allowed


def scan(srcdir, allow_path):
    """The problems found under @srcdir: a list of text lines."""
    testdir = os.path.join(srcdir, "tests")
    allowed = load_allow(allow_path)
    problems = []
    found = reads(testdir)
    for name in sorted(found):
        sites = found[name]
        if name in allowed:
            continue
        if not is_set_somewhere(name, srcdir, sites):
            where = ", ".join("%s:%d" % (os.path.relpath(p, srcdir), ln) for p, ln in sites[:3])
            problems.append("K1: %s is read in a skip condition (%s) and nothing in the tree sets it: the rows "
                            "skip in every run" % (name, where))
    for name in sorted(allowed):
        if name not in found:
            problems.append("stale allow line, delete it: %s" % name)
    return problems, found


def selftest():
    """A skip on an unset variable is named, one a script sets is not."""
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(root, "tests", "test_canary.py"), "w") as fh:
            fh.write("import os\nimport pytest\n"
                     "UNSET = 'ZZ_CANARY_UNSET'\n"
                     "@pytest.mark.skipif(not os.environ.get(UNSET), reason='x')\n"
                     "def test_a():\n    pass\n"
                     "@pytest.mark.skipif(not os.environ.get('ZZ_CANARY_SET'), reason='x')\n"
                     "def test_b():\n    pass\n"
                     "def test_c():\n    if not os.getenv('ZZ_CANARY_IF'):\n        pytest.skip('x')\n")
        with open(os.path.join(root, "tests", "run-canary.sh"), "w") as fh:
            fh.write("#!/bin/sh\nZZ_CANARY_SET=1 python -m pytest\n")
        problems, _ = scan(root, os.path.join(root, "none.allow"))
        text = "\n".join(problems)
        blind = []
        if "ZZ_CANARY_UNSET" not in text:
            blind.append("selftest: a skip on a variable nothing sets was not named")
        if "ZZ_CANARY_IF" not in text:
            blind.append("selftest: an `if ... pytest.skip` on a variable nothing sets was not named")
        if "ZZ_CANARY_SET" in text:
            blind.append("selftest: a variable a script sets was named")
        return blind


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--srcdir", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    parser.add_argument("--allow", default=None)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args(argv)
    srcdir = os.path.abspath(args.srcdir)
    allow = args.allow or os.path.join(srcdir, "tests", "test-skips.allow")
    blind = selftest()
    if blind:
        print("check-test-skips: FAIL, the scan is blind")
        for line in blind:
            print(line)
        return 1
    if args.selftest:
        print("check-test-skips: selftest ok")
        return 0
    problems, found = scan(srcdir, allow)
    if problems:
        print("check-test-skips: FAIL")
        for line in problems:
            print(line)
        return 1
    print("check-test-skips: ok, %d variable(s) read in skip conditions, each set somewhere" % len(found))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
