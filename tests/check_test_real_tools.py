#!/usr/bin/env python3
"""check_test_real_tools.py -- no test row reaches a tool of the machine by a
door the tool farm does not cover.

tests/gui_owner.py (Owner.launch) gives every process it starts the PATH of a
tool farm (tests/engine_guard.py), so a program that is not in the baseline is
not found.  That holds only for processes the owner starts.  This check scans
every Python file below tests/ and fails on the doors around it.

Rule T1: a subprocess, os.system, os.exec* or pty.spawn call outside
tests/gui_owner.py whose program is not a literal name of ALLOWED_PROGRAMS
(or sys.executable).  A shell, or a program given by a variable, cannot be
judged: it is counted in the allow file with its reason.
Rule T2: the editor binary (WPE_BIN or XWPE_BIN) started outside the owner:
it would run with the machine's whole environment and PATH.
Rule T3: REAL_ENGINE_VAR (the live opt-out) or an API key name in an
`inherit=` argument, in a file that is not a live file (test_*_live*.py).
Rule T4: shutil.which() of a known engine name, or a literal absolute path
of a known engine, or an AIHostCommand line with a literal absolute program:
the guard cannot see an absolute path.  KNOWN_ENGINE_NAMES is advisory here;
the farm itself does not depend on it.
Rule T5: a live file (test_*_live*.py, and tests/live_ai.py) whose first
statement after its docstring and its imports is not a call of
require_live_gate().  That call is the gate that does not depend on conftest:
without it a run with --noconftest imports the file and reaches the engine.
Rule T6: a program that inspects a binary (strings, ldd, otool, nm, objdump,
readelf) started with the editor (WPE_BIN or XWPE_BIN) among its arguments,
or the editor opened as a file: a private probe of what the build contains.
tests/build_config.py asks the editor's own `--version` line, and its
requires() is the one way a row learns what was built in.  The allow file
holds no T6 line, and the check refuses one.

Rule T7: the user's git is started through tests/host_git.py only, which keeps
git's own upkeep inside the call (a commit leaves no detached process behind).
In every scanned file it is an offence to start the literal program git (bare
or a path that ends in /git, also as the first word of one command string:
os.system("git status"), subprocess.run("git log", shell=True)), to write a
list or tuple whose first item gives git wherever it is used afterwards (the
string "git", one item is enough for ["git"] + words; a call of
host_git.real_path outside tests/test_host_git.py, whose premise row starts
the machine's git without the owner on purpose; shutil.which("git"); or a
name the file binds to one of these, GIT = "git"), to write one headed by a
wrapper of check_ci_tools.WRAPPERS with git as a later item (env -C dir
git), and to call shutil.which on "git".  Not an offence: an argument of
parametrize, needs or unmet, a two-item tuple of the fact table (("git",
Fact(...))), and a list assigned to a name the file uses only as an argument
of parametrize; a parametrize whose parameter the file runs as a program
([prog, "init"]) loses that.  Limits: a git inside a longer shell line, a
command string split at run time (shlex.split("git log")) and a command
line built from a parameter or another variable are not seen by T7; rule T1
counts them when a start call runs them.  The allow file holds no T7 line,
and the check refuses one.

The sites that remain are counted per file and rule in
tests/test-real-tools.allow (`file rule count reason`); a count may only
fall, and a line above the measurement is stale and fails.  tests/eval/ is
not scanned.  The owner files and this file are not scanned either.

  check_test_real_tools.py [--srcdir DIR] [--allow FILE] [--selftest]

--selftest plants one offence per rule and a clean file in a scratch folder
and fails unless the scan names the offences and not the clean file.  With no
option the self-test runs, then the tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import os
import re
import shlex
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import check_ci_tools  # noqa: E402
import engine_guard  # noqa: E402

RULE_PROGRAM = "T1"
RULE_EDITOR = "T2"
RULE_OPT_OUT = "T3"
RULE_ABSOLUTE = "T4"
RULE_GATE = "T5"
RULE_PROBE = "T6"
RULE_GIT = "T7"
RULES = (RULE_PROGRAM, RULE_EDITOR, RULE_OPT_OUT, RULE_ABSOLUTE, RULE_GATE,
         RULE_PROBE, RULE_GIT)
# The rules whose every site has moved onto its owner: the allow file holds
# no line of them, so a new site is refused and cannot be counted in.
CLOSED_RULES = (RULE_PROBE, RULE_GIT)
RULE_ADVICE = {
    RULE_PROBE: "ask what the build contains through build_config.requires",
    RULE_GIT: "run git through tests/host_git.py (run, argv, real_path)",
}
DEFAULT_ADVICE = ("start the program through tests/gui_owner.py (run_tool, "
                  "Terminal.start) or name the site, with its reason, in the "
                  "allow file")
# The program the rule of the user's git is about, and the call that hands
# the machine's git to a stand-in.
GIT_PROGRAM = "git"
REAL_PATH_CALL = "host_git.real_path"
FACT_CALL = "Fact"
# Calls whose arguments may name git without starting it.
NAMING_CALLS = ("parametrize", "needs", "unmet")
PARAMETRIZE_CALL = "parametrize"
# The one file that may start the machine's git without the owner.
HOST_GIT_TEST_FILE = os.path.join("tests", "test_host_git.py")
# Programs that read a binary to learn what it holds.
INSPECT_PROGRAMS = ("strings", "ldd", "otool", "nm", "objdump", "readelf")
GATE_CALL = "require_live_gate"
# Not a test_*_live*.py name, but it reaches the local Ollama at import.
GATE_EXTRA_FILES = (os.path.join("tests", "live_ai.py"),)
OWNER_FILES = (os.path.join("tests", "gui_owner.py"),
               os.path.join("tests", "engine_guard.py"),
               os.path.join("tests", "live_ai.py"),
               os.path.join("tests", "host_git.py"),
               os.path.join("tests", "check_test_real_tools.py"))
SKIPPED_FOLDERS = ("eval", ".venv", "__pycache__")

# Programs a row may run by name outside the owner: none of them runs a model
# or acts on an account.  A row that needs another declares it here, with the
# reason in the commit that adds it.  git is not here: rule T7 owns it.
ALLOWED_PROGRAMS = ("strings", "ldd", "openssl", "gcc", "cc", "sleep",
                    "true", "false", "xdotool", "python3", "gdb", "jdb",
                    "tput", "infocmp", "tic", "locale", "scalac", "ps", "stat")
SUBPROCESS_CALLS = ("run", "Popen", "call", "check_call", "check_output",
                    "getoutput", "getstatusoutput")
OS_CALLS = ("system", "popen", "execv", "execve", "execl", "execle", "execlp",
            "execlpe", "execvp", "execvpe", "spawnv", "spawnve", "spawnl",
            "spawnle", "spawnlp", "spawnlpe", "spawnvp", "spawnvpe",
            "posix_spawn", "posix_spawnp")
ASYNCIO_PREFIX = "create_subprocess_"
EDITOR_NAMES = ("WPE_BIN", "XWPE_BIN")
INHERIT_KEYWORD = "inherit"
KEY_CONSTANTS = ("KEY_INHERIT", "OPENAI_KEY_INHERIT")
ENGINE_PATH = re.compile(r"/(%s)(\s|$|['\"])"
                         % "|".join(re.escape(n) for n in
                                    engine_guard.KNOWN_ENGINE_NAMES))
HOST_COMMAND_PATH = re.compile(r"AIHostCommand\W{0,3}\s*/")

# One offence per rule and a clean file, planted by the self-test.  The text
# is a string, so this file holds no offence itself.
CANARIES = {
    "program_var.py": ('import subprocess\n'
                       'subprocess.run(args)\n', RULE_PROGRAM),
    "program_name.py": ('import subprocess\n'
                        'subprocess.run(["claude", "-p"])\n', RULE_PROGRAM),
    "program_os.py": ('import os\nos.system("newengine --go")\n', RULE_PROGRAM),
    "editor.py": ('import subprocess\n'
                  'subprocess.Popen([WPE_BIN, "a.c"])\n', RULE_EDITOR),
    "opt_out.py": ('env = {"XWPE_TEST_REAL_ENGINE": "1"}\n', RULE_OPT_OUT),
    "inherit_key.py": ('WpeSession(w, s, inherit=("ANTHROPIC_API_KEY",))\n',
                       RULE_OPT_OUT),
    "from_import.py": ('from subprocess import run\nrun(["claude", "-p"])\n',
                       RULE_PROGRAM),
    "from_import_as.py": ('from subprocess import Popen as P\nP(args)\n',
                          RULE_PROGRAM),
    "module_alias.py": ('import subprocess as sp\nsp.run(args)\n',
                        RULE_PROGRAM),
    "asyncio_exec.py": ('import asyncio\n'
                        'async def f():\n'
                        '    await asyncio.create_subprocess_exec("claude")\n',
                        RULE_PROGRAM),
    "asyncio_shell.py": ('import asyncio\n'
                         'async def f():\n'
                         '    await asyncio.create_subprocess_shell(cmd)\n',
                         RULE_PROGRAM),
    "posix_spawn.py": ('import os\nos.posix_spawn("/x/claude", ["claude"], {})\n',
                       RULE_PROGRAM),
    "pexpect_spawn.py": ('import pexpect\npexpect.spawn("claude")\n',
                         RULE_PROGRAM),
    "pexpect_from.py": ('from pexpect import run\nrun("newengine")\n',
                        RULE_PROGRAM),
    "probe_strings.py": ('import subprocess, os\n'
                         'subprocess.run(["strings", os.path.abspath(WPE_BIN)])\n',
                         RULE_PROBE),
    "probe_ldd_gui.py": ('import subprocess\n'
                         'subprocess.run(["ldd", XWPE_BIN])\n', RULE_PROBE),
    "probe_list.py": ('for cmd in (["otool", "-L", XWPE_BIN], ["ldd", XWPE_BIN]):\n'
                      '    pass\n', RULE_PROBE),
    "probe_open.py":('data = open(WPE_BIN, "rb").read()\n', RULE_PROBE),
    "which.py": ('import shutil\nshutil.which("claude")\n', RULE_ABSOLUTE),
    "path.py": ('CMD = "/home/x/.local/bin/claude -p"\n', RULE_ABSOLUTE),
    "host.py": ('TEXT = "AIHostCommand=/opt/x/engine"\n', RULE_ABSOLUTE),
    "git_run.py": ('import subprocess\n'
                   'subprocess.run(["git", "status"])\n', RULE_GIT),
    "git_path.py": ('import subprocess\n'
                    'subprocess.run(["/usr/bin/git", "status"])\n', RULE_GIT),
    "git_list.py": ('CMD = ["git", "-c", "a=b"]\n', RULE_GIT),
    "git_star.py": ('run_tool(["git", *words], 5)\n', RULE_GIT),
    "git_which.py": ('import shutil\nshutil.which("git")\n', RULE_GIT),
    "git_from_import.py": ('from subprocess import run\n'
                           'run(["git", "log"])\n', RULE_GIT),
    "git_string.py": ('import os\nos.system("git status")\n', RULE_GIT),
    "git_shell_true.py": ('import subprocess\n'
                          'subprocess.run("git log", shell=True)\n', RULE_GIT),
    "git_tool_list.py": ('run_tool(["git", "init"], 5)\n', RULE_GIT),
    "git_real_path_list.py": ('run_tool([host_git.real_path(), "log"], 5)\n',
                              RULE_GIT),
    "git_only_item.py": ('import subprocess\n'
                         'subprocess.run(["git"])\n', RULE_GIT),
    "git_multiline.py": ('import subprocess\n'
                         'subprocess.run(\n'
                         '    ["git",\n'
                         '     "log"])\n', RULE_GIT),
    "git_list_plus.py": ('run_tool(["git"] + words, 5)\n', RULE_GIT),
    "git_tuple_plus.py": ('run_tool(("git",) + words, 5)\n', RULE_GIT),
    "git_base_star.py": ('BASE = ["git"]\n'
                         'run_tool([*BASE, "status"], 5)\n', RULE_GIT),
    "git_env.py": ('run_tool(["env", "-C", folder, "git", "commit"], 5)\n',
                   RULE_GIT),
    "git_env_path.py": ('run_tool(("/usr/bin/env", "git", "log"), 5)\n',
                        RULE_GIT),
    "git_name.py": ('GIT = "git"\nrun_tool([GIT, "log"], 5)\n', RULE_GIT),
    "git_name_start.py": ('import subprocess\nGIT = "/usr/bin/git"\n'
                          'subprocess.run([GIT, "log"])\n', RULE_GIT),
    "git_which_name.py": ('import shutil\nGIT = shutil.which("git")\n'
                          'run_tool([GIT, "log"], 5)\n', RULE_GIT),
    "git_real_path_name.py": ('import host_git\n'
                              'REAL = host_git.real_path()\n'
                              'run_tool([REAL, "log"], 5)\n', RULE_GIT),
    "git_param_run.py": ('import pytest\n'
                         '@pytest.mark.parametrize("prog", ["git", "hg"])\n'
                         'def test_a(prog):\n'
                         '    run_tool([prog, "init"], 5)\n', RULE_GIT),
    "git_param_name_run.py": ('import pytest\n'
                              'TOOLS = ["git", "hg"]\n'
                              '@pytest.mark.parametrize("tool", TOOLS)\n'
                              'def test_a(tool):\n'
                              '    run_tool([tool, "init"], 5)\n', RULE_GIT),
    # The owner is never scanned, and the premise row's file may start the
    # machine's git without it.
    "host_git.py": ('import shutil, subprocess\n'
                    'subprocess.run(["git", "status"])\n'
                    'shutil.which("git")\n', None),
    "test_host_git.py": ('run_tool([host_git.real_path(), "log"], 5)\n', None),
    "git_clean.py": ('"""git status and ["git", "log"] in a docstring."""\n'
                     'import pytest\n'
                     'needs("git")\n'
                     'needs("git", "fact:namespaces")\n'
                     '@pytest.mark.parametrize("mode", ["git", "snapshot"])\n'
                     'def test_a(mode):\n'
                     '    pass\n'
                     'MODES = ["git", "snapshot"]\n'
                     '@pytest.mark.parametrize("mode", MODES)\n'
                     'def test_b(mode):\n'
                     '    _workspace(mode)\n'
                     'def _workspace(mode):\n'
                     '    return mode == "git"\n'
                     '@pytest.mark.parametrize("git", [True, False],\n'
                     '                         ids=["git", "snapshot"])\n'
                     'def test_c(git):\n'
                     '    pass\n'
                     'FACTS = [("git", Fact(f))]\n'
                     'owner.unmet(("git", "fact:namespaces"))\n'
                     'NAME = "git"\n'
                     'print(NAME, ["status", "git"])\n', None),
    "test_a_live_b.py": ('"""doc"""\n'
                         'import os\n'
                         'from live_gate import require_live_gate\n'
                         'require_live_gate()\n'
                         'env = {"XWPE_TEST_REAL_ENGINE": "1"}\n', None),
    "test_no_gate_live.py": ('import os\nX = 1\n', RULE_GATE),
    "test_late_gate_live.py": ('import os\nX = 1\n'
                               'require_live_gate()\n', RULE_GATE),
    "test_empty_live.py": ('"""only a docstring"""\n', RULE_GATE),
    "clean.py": ('"""subprocess.run(args) and claude in a docstring."""\n'
                 'import subprocess, sys\n'
                 '# subprocess.run(args) in a comment\n'
                 'subprocess.run(["strings", "x"])\n'
                 'subprocess.run([sys.executable, "-c", "pass"])\n'
                 'NAME = "claude"\n', None),
}


def import_aliases(tree):
    """{local name: dotted target} for the imports of @tree: `import
    subprocess as sp` gives sp -> subprocess, and `from subprocess import
    run as r` gives r -> subprocess.run."""
    aliases = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for item in node.names:
                aliases[item.asname or item.name.split(".")[0]] = \
                    item.name if item.asname else item.name.split(".")[0]
        elif isinstance(node, ast.ImportFrom) and node.module:
            for item in node.names:
                aliases[item.asname or item.name] = \
                    "%s.%s" % (node.module, item.name)
    return aliases


def _dotted(node):
    """The dotted text of a Name or an Attribute chain, or ''."""
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        head = _dotted(node.value)
        return "%s.%s" % (head, node.attr) if head else ""
    return ""


def _call_name(node, aliases=None):
    """The dotted name of the function a Call calls, with its first part
    resolved through the file's import aliases, or ''."""
    name = _dotted(node.func)
    head, _, rest = name.partition(".")
    target = (aliases or {}).get(head)
    if target:
        return "%s.%s" % (target, rest) if rest else target
    return name


def _is_start_call(name):
    """True for a call that starts a program."""
    module, _, attr = name.rpartition(".")
    if module == "subprocess":
        return attr in SUBPROCESS_CALLS
    if module == "os":
        return attr in OS_CALLS
    if module == "asyncio":
        return attr.startswith(ASYNCIO_PREFIX)
    if name == "pty.spawn" or name.split(".")[0] == "pexpect":
        return True
    return name == "Popen"


def _program_node(call, aliases):
    """The expression that holds the program of a start call, or None."""
    name = _call_name(call, aliases)
    if name.startswith("os.exec") or name.startswith("os.spawn"):
        index = 1 if name.startswith("os.spawn") else 0
        return call.args[index] if len(call.args) > index else None
    first = call.args[0] if call.args else None
    if first is None:
        for keyword in call.keywords:
            if keyword.arg == "args":
                first = keyword.value
    if isinstance(first, (ast.List, ast.Tuple)):
        return first.elts[0] if first.elts else None
    return first


def _mentions_editor(node):
    """True when @node names WPE_BIN or XWPE_BIN anywhere inside."""
    for sub in ast.walk(node):
        if isinstance(sub, ast.Name) and sub.id in EDITOR_NAMES:
            return True
        if isinstance(sub, ast.Attribute) and sub.attr in EDITOR_NAMES:
            return True
    return False


def _literal_program(node):
    """The program name of a string constant (the first word, when the whole
    command line is one string), or None."""
    if not (isinstance(node, ast.Constant) and isinstance(node.value, str)):
        return None
    try:
        words = shlex.split(node.value)
    except ValueError:
        words = node.value.split()
    return words[0] if words else ""


def _is_sys_executable(node):
    """True for sys.executable."""
    return (isinstance(node, ast.Attribute) and node.attr == "executable"
            and isinstance(node.value, ast.Name) and node.value.id == "sys")


def _is_git_word(text):
    """True for the program git: the bare name or a path that ends in /git."""
    return os.path.basename(text) == GIT_PROGRAM


def _program_rule(call, aliases, git_names=frozenset()):
    """T1, T2 or T7 when the start call @call is an offence, else None.  A
    program held in one of @git_names (a name the file binds to git) is T7."""
    program = _program_node(call, aliases)
    if program is None:
        return RULE_PROGRAM
    if _mentions_editor(program):
        return RULE_EDITOR
    if _is_sys_executable(program):
        return None
    if isinstance(program, ast.Name) and program.id in git_names:
        return RULE_GIT
    name = _literal_program(program)
    if name is None:
        return RULE_PROGRAM
    if name in ALLOWED_PROGRAMS:
        return None
    if _is_git_word(name):
        return RULE_GIT
    return RULE_PROGRAM


def _is_call_of(node, aliases, suffix):
    """True when @node is a call whose resolved dotted name ends in @suffix."""
    if not isinstance(node, ast.Call):
        return False
    name = _call_name(node, aliases)
    return name == suffix or name.endswith("." + suffix)


def _last_name(node):
    """The last name of a call's function (parametrize for
    pytest.mark.parametrize), or ''."""
    func = node.func
    if isinstance(func, ast.Attribute):
        return func.attr
    return getattr(func, "id", "")


def _call_arguments(call):
    """Every argument expression of @call, positional and keyword."""
    return list(call.args) + [k.value for k in call.keywords]


def _parametrize_argnames(call):
    """The parameter names a parametrize @call gives its rows ("a, b" or a
    list of strings), as a set."""
    first = call.args[0] if call.args else None
    if isinstance(first, ast.Constant) and isinstance(first.value, str):
        return {n.strip() for n in first.value.split(",")}
    if isinstance(first, (ast.List, ast.Tuple)):
        return {e.value for e in first.elts
                if isinstance(e, ast.Constant) and isinstance(e.value, str)}
    return set()


def _command_heads(tree, aliases):
    """The names the file uses as the program of a command line: the first
    item of a list or tuple, or the program of a start call."""
    heads = set()
    for node in ast.walk(tree):
        head = None
        if isinstance(node, (ast.List, ast.Tuple)) and node.elts:
            head = node.elts[0]
        elif isinstance(node, ast.Call) \
                and _is_start_call(_call_name(node, aliases)):
            head = _program_node(node, aliases)
        if isinstance(head, ast.Name):
            heads.add(head.id)
    return heads


def _naming_calls(tree, aliases):
    """The calls whose arguments only name git: needs, unmet, and a
    parametrize whose parameters the file never runs as a program (a
    parametrize that hands git to a command line names nothing)."""
    heads = _command_heads(tree, aliases)
    calls = []
    for node in ast.walk(tree):
        if not isinstance(node, ast.Call) or _last_name(node) not in NAMING_CALLS:
            continue
        if _last_name(node) == PARAMETRIZE_CALL \
                and _parametrize_argnames(node) & heads:
            continue
        calls.append(node)
    return calls


def _parametrize_only_names(tree, calls):
    """The names the file assigns a list or tuple and then uses only as an
    argument of a parametrize of @calls (MODES = ["git", "snapshot"])."""
    in_parametrize = set()
    for node in calls:
        if _last_name(node) == PARAMETRIZE_CALL:
            in_parametrize.update(id(a) for a in _call_arguments(node))
    uses = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Load):
            uses.setdefault(node.id, []).append(id(node) in in_parametrize)
    return {name for name, flags in uses.items() if all(flags)}


def _naming_lists(tree, aliases):
    """The ids of the lists and tuples that name git without starting it: an
    argument of parametrize, needs or unmet, and the value of a name the file
    uses only as an argument of parametrize; never when the parametrize's
    parameter is run as a program."""
    exempt = set()
    calls = _naming_calls(tree, aliases)
    for node in calls:
        exempt.update(id(a) for a in _call_arguments(node))
    names = _parametrize_only_names(tree, calls)
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) \
                and isinstance(node.value, (ast.List, ast.Tuple)) \
                and any(isinstance(t, ast.Name) and t.id in names
                        for t in node.targets):
            exempt.add(id(node.value))
    return exempt


def _is_fact_row(node):
    """True for a two-item tuple whose second item is a Fact(...) call."""
    return (isinstance(node, ast.Tuple) and len(node.elts) == 2
            and isinstance(node.elts[1], ast.Call)
            and _last_name(node.elts[1]) == FACT_CALL)


def _is_git_constant(node):
    """True for the string git, bare or a path that ends in /git."""
    return isinstance(node, ast.Constant) and isinstance(node.value, str) \
        and _is_git_word(node.value)


def _is_git_value(node, aliases, name, git_names):
    """True when @node gives the program git: the string, a name of
    @git_names, shutil.which("git"), or a call of host_git.real_path outside
    the premise row's file @name."""
    if _is_git_constant(node):
        return True
    if isinstance(node, ast.Name):
        return node.id in git_names
    if _git_which_line(node, aliases) is not None:
        return True
    return name != HOST_GIT_TEST_FILE \
        and _is_call_of(node, aliases, REAL_PATH_CALL)


def _git_names(tree, aliases, name):
    """The names the file binds to the program git (GIT = "git",
    REAL = host_git.real_path(), GIT = shutil.which("git")), so a command
    line headed by one of them is seen as git's."""
    names = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) \
                and _is_git_value(node.value, aliases, name, frozenset()):
            names.update(t.id for t in node.targets
                         if isinstance(t, ast.Name))
    return frozenset(names)


def _git_list_line(node, aliases, exempt, name, git_names=frozenset()):
    """The line of a list or tuple that is a command line of the user's git,
    else None: its first item gives git (_is_git_value), or its first item is
    a wrapper that runs the command it is given (check_ci_tools.WRAPPERS:
    env -C dir git, nice git) and a later item is git.  A one-item ["git"]
    counts too, for ["git"] + words and [*BASE, ...]."""
    if not isinstance(node, (ast.List, ast.Tuple)) or not node.elts:
        return None
    if id(node) in exempt or _is_fact_row(node):
        return None
    first = node.elts[0]
    if _is_git_value(first, aliases, name, git_names):
        return first.lineno
    if not (isinstance(first, ast.Constant) and isinstance(first.value, str)
            and os.path.basename(first.value) in check_ci_tools.WRAPPERS):
        return None
    for item in node.elts[1:]:
        if _is_git_constant(item) \
                or (isinstance(item, ast.Name) and item.id in git_names):
            return item.lineno
    return None


def _git_which_line(node, aliases):
    """The line of shutil.which("git"), else None."""
    if not _is_call_of(node, aliases, "shutil.which") or not node.args:
        return None
    first = node.args[0]
    if isinstance(first, ast.Constant) and first.value == GIT_PROGRAM:
        return node.lineno
    return None


def _probe_hit(call, aliases):
    """True when @call inspects the editor binary: a program of
    INSPECT_PROGRAMS started with the editor among its arguments, or the
    editor opened as a file."""
    name = _call_name(call, aliases)
    if name == "open":
        return bool(call.args) and _mentions_editor(call.args[0])
    if not _is_start_call(name):
        return False
    program = _literal_program(_program_node(call, aliases))
    if program is None or os.path.basename(program) not in INSPECT_PROGRAMS:
        return False
    return any(_mentions_editor(arg) for arg in call.args)


def _probe_command(node):
    """True for a command line written as a list that runs a program of
    INSPECT_PROGRAMS on the editor, wherever the list is used afterwards."""
    if not isinstance(node, (ast.List, ast.Tuple)) or not node.elts:
        return False
    head = node.elts[0]
    if not (isinstance(head, ast.Constant) and isinstance(head.value, str)):
        return False
    return (os.path.basename(head.value) in INSPECT_PROGRAMS
            and any(_mentions_editor(item) for item in node.elts[1:]))


def _docstring_nodes(tree):
    """The ids of the string nodes that are docstrings."""
    ids = set()
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.FunctionDef,
                             ast.AsyncFunctionDef, ast.ClassDef)):
            body = node.body
            if (body and isinstance(body[0], ast.Expr)
                    and isinstance(body[0].value, ast.Constant)
                    and isinstance(body[0].value.value, str)):
                ids.add(id(body[0].value))
    return ids


def _inherits_a_key(call):
    """True when the call's inherit= argument names an API key."""
    for keyword in call.keywords:
        if keyword.arg != INHERIT_KEYWORD:
            continue
        for sub in ast.walk(keyword.value):
            if isinstance(sub, ast.Constant) and sub.value in engine_guard.API_KEY_NAMES:
                return True
            if isinstance(sub, ast.Name) and sub.id in KEY_CONSTANTS:
                return True
            if isinstance(sub, ast.Attribute) and sub.attr in KEY_CONSTANTS:
                return True
    return False


def _opt_out_hit(node):
    """True for the opt-out variable's name as a string, or an inherited key."""
    if isinstance(node, ast.Constant) and node.value == engine_guard.REAL_ENGINE_VAR:
        return True
    return isinstance(node, ast.Call) and _inherits_a_key(node)


def _absolute_hit(node, docstrings, aliases):
    """True for shutil.which of an engine name, a literal absolute path of an
    engine, or an AIHostCommand line with a literal absolute program."""
    if isinstance(node, ast.Call) \
            and _call_name(node, aliases) == "shutil.which":
        first = node.args[0] if node.args else None
        return (isinstance(first, ast.Constant)
                and first.value in engine_guard.KNOWN_ENGINE_NAMES)
    if isinstance(node, ast.Constant) and isinstance(node.value, str) \
            and id(node) not in docstrings:
        return bool(ENGINE_PATH.search(node.value)
                    or HOST_COMMAND_PATH.search(node.value))
    return False


def offences(source, name="<source>", live=False):
    """{rule: [line, ...]} for the Python @source.  A live file may use the
    opt-out and reach engines by their paths."""
    tree = ast.parse(source, filename=name)
    docstrings = _docstring_nodes(tree)
    aliases = import_aliases(tree)
    found = {rule: [] for rule in RULES}
    naming = _naming_lists(tree, aliases)
    git_names = _git_names(tree, aliases, name)
    for node in ast.walk(tree):
        line = getattr(node, "lineno", None)
        if line is None:
            continue
        if isinstance(node, ast.Call) \
                and _is_start_call(_call_name(node, aliases)):
            rule = _program_rule(node, aliases, git_names)
            if rule == RULE_GIT:
                found[rule].append(_program_node(node, aliases).lineno)
            elif rule:
                found[rule].append(line)
        git_line = _git_list_line(node, aliases, naming, name, git_names)
        if git_line is None and isinstance(node, ast.Call):
            git_line = _git_which_line(node, aliases)
        if git_line is not None:
            found[RULE_GIT].append(git_line)
        if (isinstance(node, ast.Call) and _probe_hit(node, aliases)) \
                or _probe_command(node):
            found[RULE_PROBE].append(line)
        if live:
            continue
        if _opt_out_hit(node):
            found[RULE_OPT_OUT].append(line)
        if _absolute_hit(node, docstrings, aliases):
            found[RULE_ABSOLUTE].append(line)
    return found


def _python_files(root):
    """Every .py file below @root/tests, skipping SKIPPED_FOLDERS, as paths
    relative to @root."""
    base = os.path.join(root, "tests")
    for folder, names, files in os.walk(base):
        names[:] = [n for n in names if n not in SKIPPED_FOLDERS]
        for name in files:
            if name.endswith(".py"):
                yield os.path.relpath(os.path.join(folder, name), root)


def gate_offence(source, name="<source>"):
    """The line of the first statement of @source, after its docstring and its
    imports, when that statement is not a call of require_live_gate(); the
    line 1 when there is no statement at all.  None when the gate is there."""
    tree = ast.parse(source, filename=name)
    body = list(tree.body)
    if body and isinstance(body[0], ast.Expr) \
            and isinstance(body[0].value, ast.Constant) \
            and isinstance(body[0].value.value, str):
        body = body[1:]
    for node in body:
        if isinstance(node, (ast.Import, ast.ImportFrom)):
            continue
        call = node.value if isinstance(node, ast.Expr) else None
        if isinstance(call, ast.Call) and _dotted(call.func).split(".")[-1] \
                == GATE_CALL:
            return None
        return node.lineno
    return 1


def _gate_files(root, rel):
    """True when @rel is a file whose import must open with the gate."""
    return engine_guard.is_live_file(rel) or rel in GATE_EXTRA_FILES


def scan(root):
    """{(file, rule): [line, ...]} of the offences."""
    found = {}
    for rel in sorted(_python_files(root)):
        with open(os.path.join(root, rel), encoding="utf-8",
                  errors="replace") as fh:
            source = fh.read()
        if _gate_files(root, rel):
            line = gate_offence(source, rel)
            if line is not None:
                found[(rel, RULE_GATE)] = [line]
        if rel in OWNER_FILES:
            continue
        hits = offences(source, rel, engine_guard.is_live_file(rel))
        for rule, lines in hits.items():
            if lines:
                found[(rel, rule)] = sorted(set(lines))
    return found


def read_allow(path):
    """{(file, rule): count} from the allow file; comments and blanks
    skipped."""
    allowed = {}
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            words = line.split(None, 3)
            allowed[(words[0], words[1])] = int(words[2])
    return allowed


def _allowance(allowed, rel, rule):
    """How many offences of @rule the allow file grants @rel; none for a
    closed rule, whatever a line says, so a site of it can never be
    counted in instead of moved onto its owner."""
    if rule in CLOSED_RULES:
        return 0
    return allowed.get((rel, rule), 0)


def judge(found, allowed):
    """The messages that fail the check: a file with more offences than the
    allow file counts, an allow line the tree no longer needs, and any allow
    line of a closed rule."""
    problems = []
    for (rel, rule), count in sorted(allowed.items()):
        if rule in CLOSED_RULES:
            problems.append("%s: %s: the allow file holds no %s line; %s"
                            % (rel, rule, rule,
                               RULE_ADVICE.get(rule, DEFAULT_ADVICE)))
    for (rel, rule), lines in sorted(found.items()):
        allowance = _allowance(allowed, rel, rule)
        if len(lines) > allowance:
            problems.append(
                "%s: %s: %d offence(s) at line(s) %s, allowed %d; %s"
                % (rel, rule, len(lines),
                   ", ".join(str(n) for n in lines), allowance,
                   RULE_ADVICE.get(rule, DEFAULT_ADVICE)))
    for (rel, rule), count in sorted(allowed.items()):
        have = len(found.get((rel, rule), []))
        if rule in RULES and have < count:
            problems.append("%s: %s: allowed %d but the tree has %d; lower "
                            "the count in the allow file"
                            % (rel, rule, count, have))
    return problems


def selftest():
    """Plant the canaries; the scan must name each offence under its rule and
    spare the clean files.  Returns the messages of a blind scanner."""
    blind = []
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        for name, (text, _rule) in CANARIES.items():
            with open(os.path.join(root, "tests", name), "w") as fh:
                fh.write(text)
        found = scan(root)
    for name, (_text, rule) in CANARIES.items():
        rel = os.path.join("tests", name)
        if rule is None:
            if any(key[0] == rel for key in found):
                blind.append("selftest: the scan named the clean file %s"
                             % name)
        elif (rel, rule) not in found:
            blind.append("selftest: the scan did not name %s under %s"
                         % (name, rule))
    blind.extend(_closed_rule_blindness())
    return blind


def _closed_rule_blindness():
    """The messages of a judge that lets an allow line count in a site of a
    closed rule: the site must still fail, and so must the line alone."""
    blind = []
    rel = os.path.join("tests", "counted_in.py")
    # Named here and not read from CLOSED_RULES, so emptying that tuple is
    # caught too.
    for rule in (RULE_PROBE, RULE_GIT):
        if not judge({(rel, rule): [3]}, {(rel, rule): 1}):
            blind.append("selftest: an allow line counted in a %s site"
                         % rule)
        if not judge({}, {(rel, rule): 1}):
            blind.append("selftest: the judge took a %s allow line" % rule)
    return blind


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--srcdir", default=os.environ.get("srcdir", "."))
    parser.add_argument("--allow", default=None)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args(argv)
    blind = selftest()
    for message in blind:
        print("check-test-real-tools: FAIL " + message)
    if blind or args.selftest:
        if not blind:
            print("check-test-real-tools: selftest ok")
        return 1 if blind else 0
    allow = args.allow or os.path.join(args.srcdir, "tests",
                                       "test-real-tools.allow")
    problems = judge(scan(args.srcdir), read_allow(allow))
    for message in problems:
        print("check-test-real-tools: FAIL " + message)
    if problems:
        return 1
    print("check-test-real-tools: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
