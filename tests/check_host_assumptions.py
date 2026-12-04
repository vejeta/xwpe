#!/usr/bin/env python3
"""check_host_assumptions.py -- a row asks the machine through its owner, and a
probe it runs cannot die of what the machine refuses.

The owner of the host's facts is tests/host_tools.py.  This check carries the
rules that guard it:

Rule H2: a probe program (tests/contain*_probe.py) that reaches the system
outside its guard.  A call that can raise OSError (socket.socket, open,
mmap.mmap, any os call but the pure queries SAFE_OS_CALLS) must sit inside the
action handed to the file's guard (`attempt`, `guarded`), inside a function
only such an action calls, or inside a try block that catches OSError.  Under
a filter that refuses the call the probe would otherwise die with a traceback
that prints nothing, and the row reads a KeyError instead of the answer.
ctypes and libc.syscall return an error number and are not offences.
Rule H5: a workflow or a CI script (.github/workflows/*.yml, tests/ci-*.sh)
that asks the machine itself: `unshare -Ur`, a `bwrap --unshare` line, a read
of the user-namespace switches, or an inline read of the signal sets of
/proc/self/status.  The step runs `python3 tests/host_tools.py --facts`
instead, so there is one copy of each question.

Rules 1 (a system tool copied under another name), 3 (git identity has one
source), 4 (a host fact asked outside the owner) and 6 (only declarable facts
are declared) of the design belong to the passes that move those sites
(P3, P4, P1); they are added here when their pass lands, with their own
canaries.

The sites that remain are counted per file and rule in
tests/host-assumptions.allow (`file rule count reason`); a count may only
fall, and a line above the measurement is stale and fails.

  check_host_assumptions.py [--srcdir DIR] [--allow FILE] [--selftest]

--selftest plants one offence per rule, in the shape HEAD had, and a clean
file of each kind, and fails unless the scan names the offences and spares
the clean files.  With no option the self-test runs, then the tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import glob
import os
import re
import sys
import tempfile

RULE_PROBE = "H2"
RULE_WORKFLOW = "H5"
RULES = (RULE_PROBE, RULE_WORKFLOW)
NAME = "check-host-assumptions"

PROBE_GLOB = os.path.join("tests", "contain*_probe.py")
GUARD_NAMES = ("attempt", "guarded")
CATCHING = ("OSError", "Exception", "BaseException", "IOError", "EnvironmentError")
RISKY_CALLS = ("socket.socket", "open", "mmap.mmap")
SAFE_OS_CALLS = ("getpid", "getppid", "_exit", "getuid", "getgid", "strerror")

WORKFLOW_GLOBS = (os.path.join(".github", "workflows", "*.yml"),
                  os.path.join(".github", "workflows", "*.yaml"),
                  os.path.join("tests", "ci-*.sh"))
WORKFLOW_PATTERNS = (
    re.compile(r"\bunshare\s+-\S*U"),
    re.compile(r"\bbwrap\b.*--unshare"),
    re.compile(r"unprivileged_userns_clone|apparmor_restrict_unprivileged_userns"
               r"|max_user_namespaces"),
    re.compile(r"(SigIgn|SigBlk|SigCgt).*/proc/self/status|/proc/self/status.*Sig(Ign|Blk|Cgt)"),
)

# The shapes of HEAD, planted by the self-test.  The text is a string, so this
# file holds no offence itself.
PROBE_CANARIES = {
    "contain_bare_probe.py": ('import socket\n'
                              'def probe_unix(path):\n'
                              '    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)\n'
                              '    sock.connect(path)\n', True),
    "contain_open_probe.py": ('def first_line(path):\n'
                              '    with open(path) as fh:\n'
                              '        return fh.readline()\n'
                              'def probe_read(path):\n'
                              '    print(first_line(path))\n', True),
    "contain_os_probe.py": ('import os\n'
                            'def probe_fork():\n'
                            '    os.fork()\n', True),
    "contain_guarded_probe.py": ('import socket\n'
                                 'def attempt(kind, action):\n'
                                 '    try:\n'
                                 '        action()\n'
                                 '    except OSError:\n'
                                 '        pass\n'
                                 'def connect(address):\n'
                                 '    socket.socket().connect(address)\n'
                                 'def probe_unix(path):\n'
                                 '    attempt("unix", lambda: connect(path))\n'
                                 'def probe_kill(pid):\n'
                                 '    attempt("kill", lambda: os.kill(pid, 0))\n'
                                 'def probe_try(path):\n'
                                 '    try:\n'
                                 '        open(path)\n'
                                 '    except OSError:\n'
                                 '        pass\n'
                                 'def probe_pid():\n'
                                 '    print(os.getpid(), os.path.join("a", "b"))\n', False),
}
WORKFLOW_CANARIES = {
    "inline_sandbox.yml": ('steps:\n'
                           '  - run: |\n'
                           '      if unshare -Ur true 2>/dev/null; then echo ok; fi\n', True),
    "inline_bwrap.yml": ('steps:\n'
                         '  - run: |\n'
                         '      /usr/bin/bwrap --unshare-user --unshare-pid --ro-bind /usr /usr /usr/bin/true\n',
                         True),
    "inline_sysctl.yml": ('steps:\n'
                          '  - run: |\n'
                          '      for f in kernel/unprivileged_userns_clone user/max_user_namespaces; do\n'
                          '        cat "/proc/sys/$f"\n'
                          '      done\n', True),
    "inline_signals.yml": ('steps:\n'
                           '  - run: |\n'
                           "      grep -E '^(SigBlk|SigIgn|SigCgt)' /proc/self/status\n", True),
    "owner.yml": ('steps:\n'
                  '  # unshare -Ur and /proc/self/status are named in a comment only\n'
                  '  - run: python3 tests/host_tools.py --facts\n', False),
}


def _dotted(node):
    """The dotted text of a Name or an Attribute chain, or ''."""
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        head = _dotted(node.value)
        return "%s.%s" % (head, node.attr) if head else ""
    return ""


def is_risky(call):
    """True for a call that can raise OSError: the system refusing it."""
    name = _dotted(call.func)
    if name in RISKY_CALLS:
        return True
    if name.startswith("os.path.") or name.startswith("os.environ"):
        return False
    return name.startswith("os.") and name.split(".")[1] not in SAFE_OS_CALLS


def _names_in(nodes):
    """Every plain name used inside @nodes."""
    found = set()
    for top in nodes:
        for sub in ast.walk(top):
            if isinstance(sub, ast.Name):
                found.add(sub.id)
    return found


def _is_guard_call(node):
    return isinstance(node, ast.Call) and _dotted(node.func) in GUARD_NAMES


def guarded_functions(tree):
    """The names of the functions only a guard's action reaches: those a guard
    call names or calls in its arguments, and those they call in turn."""
    defined = {n.name: n for n in ast.walk(tree) if isinstance(n, ast.FunctionDef)}
    seeds = set()
    for node in ast.walk(tree):
        if _is_guard_call(node):
            seeds |= _names_in(list(node.args) + [k.value for k in node.keywords])
    closure = {name for name in seeds if name in defined and name not in GUARD_NAMES}
    grew = True
    while grew:
        grew = False
        for name in sorted(closure):
            for used in _names_in(defined[name].body):
                if used in defined and used not in closure and used not in GUARD_NAMES:
                    closure.add(used)
                    grew = True
    return closure


def _catches_os_error(handler):
    """True when the except clause @handler catches OSError or wider."""
    if handler.type is None:
        return True
    kinds = handler.type.elts if isinstance(handler.type, ast.Tuple) else [handler.type]
    return any(_dotted(kind) in CATCHING for kind in kinds)


def _walk(node, safe, closure, found):
    """Visit @node; @safe says a refusal is caught by what encloses it."""
    if isinstance(node, ast.FunctionDef):
        safe = node.name in closure or node.name in GUARD_NAMES
    elif isinstance(node, ast.Try):
        caught = any(_catches_os_error(h) for h in node.handlers)
        for child in node.body:
            _walk(child, safe or caught, closure, found)
        for child in node.handlers + node.orelse + node.finalbody:
            _walk(child, safe, closure, found)
        return
    elif _is_guard_call(node):
        for child in node.args + [k.value for k in node.keywords]:
            _walk(child, True, closure, found)
        return
    if isinstance(node, ast.Call) and is_risky(node) and not safe:
        found.append(node.lineno)
    for child in ast.iter_child_nodes(node):
        _walk(child, safe, closure, found)


def probe_offences(source, name="<source>"):
    """The lines of @source, a probe, where the system is reached outside its guard."""
    tree = ast.parse(source, filename=name)
    found = []
    _walk(tree, False, guarded_functions(tree), found)
    return sorted(set(found))


def workflow_offences(text):
    """The lines of the workflow or CI script @text that ask the machine themselves."""
    found = []
    for number, line in enumerate(text.splitlines(), 1):
        if line.strip().startswith("#"):
            continue
        if any(pattern.search(line) for pattern in WORKFLOW_PATTERNS):
            found.append(number)
    return found


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as fh:
        return fh.read()


def scan(root):
    """{(file, rule): [line, ...]} of the offences below @root."""
    found = {}
    for path in sorted(glob.glob(os.path.join(root, PROBE_GLOB))):
        rel = os.path.relpath(path, root)
        lines = probe_offences(_read(path), rel)
        if lines:
            found[(rel, RULE_PROBE)] = lines
    for pattern in WORKFLOW_GLOBS:
        for path in sorted(glob.glob(os.path.join(root, pattern))):
            rel = os.path.relpath(path, root)
            lines = workflow_offences(_read(path))
            if lines:
                found[(rel, RULE_WORKFLOW)] = lines
    return found


def read_allow(path):
    """{(file, rule): count} from the allow file; comments and blanks skipped."""
    allowed = {}
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if line and not line.startswith("#"):
                words = line.split(None, 3)
                allowed[(words[0], words[1])] = int(words[2])
    return allowed


def judge(found, allowed):
    """The messages that fail the check: a file with more offences than the
    allow file counts, and an allow line the tree no longer needs."""
    problems = []
    for (rel, rule), lines in sorted(found.items()):
        allowance = allowed.get((rel, rule), 0)
        if len(lines) > allowance:
            problems.append("%s: %s: %d offence(s) at line(s) %s, allowed %d; ask the "
                            "machine through tests/host_tools.py (a probe: inside its "
                            "guard) or name the site, with its reason, in the allow file"
                            % (rel, rule, len(lines), ", ".join(str(n) for n in lines),
                               allowance))
    for (rel, rule), count in sorted(allowed.items()):
        have = len(found.get((rel, rule), []))
        if rule in RULES and have < count:
            problems.append("%s: %s: allowed %d but the tree has %d; lower the count "
                            "in the allow file" % (rel, rule, count, have))
    return problems


def _plant(root, folder, canaries):
    os.makedirs(os.path.join(root, folder), exist_ok=True)
    for name, (text, _bad) in canaries.items():
        with open(os.path.join(root, folder, name), "w") as fh:
            fh.write(text)


def selftest():
    """Plant the canaries; the scan must name each offence and spare the clean
    files, and the judge must fail a stale allow line.  Returns the messages
    of a blind scanner."""
    blind = []
    with tempfile.TemporaryDirectory() as root:
        _plant(root, "tests", PROBE_CANARIES)
        _plant(root, os.path.join(".github", "workflows"), WORKFLOW_CANARIES)
        found = scan(root)
    plan = ((os.path.join("tests"), PROBE_CANARIES, RULE_PROBE),
            (os.path.join(".github", "workflows"), WORKFLOW_CANARIES, RULE_WORKFLOW))
    for folder, canaries, rule in plan:
        for name, (_text, bad) in canaries.items():
            rel = os.path.join(folder, name)
            named = (rel, rule) in found
            if bad and not named:
                blind.append("selftest: the scan did not name %s under %s" % (name, rule))
            if not bad and named:
                blind.append("selftest: the scan named the clean file %s" % name)
    if not judge({}, {("tests/gone.py", RULE_PROBE): 1}):
        blind.append("selftest: a stale allow line did not fail")
    if not judge({("tests/new.py", RULE_PROBE): [3]}, {}):
        blind.append("selftest: an offence with no allow line did not fail")
    return blind


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--srcdir", default=os.environ.get("srcdir", "."))
    parser.add_argument("--allow", default=None)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args(argv)
    blind = selftest()
    for message in blind:
        print("%s: FAIL %s" % (NAME, message))
    if blind or args.selftest:
        if not blind:
            print("%s: selftest ok" % NAME)
        return 1 if blind else 0
    allow = args.allow or os.path.join(args.srcdir, "tests", "host-assumptions.allow")
    problems = judge(scan(args.srcdir), read_allow(allow))
    for message in problems:
        print("%s: FAIL %s" % (NAME, message))
    if problems:
        return 1
    print("%s: ok" % NAME)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
