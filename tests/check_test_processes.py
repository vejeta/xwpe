#!/usr/bin/env python3
"""check_test_processes.py -- a test learns about a process through procinfo.

A row that wants to know whether a child is "the program P", how much CPU a
process used or what state it is in asks tests/procinfo.py, which reads
/proc where it exists and ps(1) elsewhere and has one rule for naming a
program (Program.runs).  A row that runs ps(1) itself, or decides by a
process name it computed, decides by whatever column or string it happened
to get, which is how a row passes on Linux and means something else on
macOS.

Rule HA: no ps(1) argument vector outside tests/procinfo.py.  A ps argv is a
list or tuple literal whose first element is the string "ps".  Another
vector that merely holds "-E" (python -E, cc -E) is not one.

Rule HB: no name rule.  Outside tests/procinfo.py no file names the old
helpers that decided a child by a name (children_named, _live_and_named,
_ps_command_run, RUN_NAMES, _python3_run_name, processes_in, children_in),
reads basename(sys.executable) or the launcher variable of the framework
Python, or calls command_run (a report of what a process is, never a
decision).  An identifier, an attribute, an import, a definition or a string
literal counts; comments and docstrings do not.

Rule HP: no /proc path outside tests/procinfo.py.  A string literal of code
(not a docstring, not a comment) that holds "/proc" is a row reading the
process table by hand: it works on Linux and finds nothing on macOS or a BSD.
The owner reads /proc where the system has it and asks the system's own tool
elsewhere, so a row asks the owner.  Rule HA saw only a ps argv, which is how
a row could read /proc/<pid>/stat beside an owner that already had the ps
fallback.  The sites that remain are counted in the allow file.

Rule HC: a nested pytest of a graphical suite names its root.  An argument
vector that starts `-m pytest` and names a file of tests/x11 or tests/wayland
(an element whose text holds "x11", "wayland" or the name `suite`) must also
hold "--rootdir".  Started from a folder outside the repository without it,
pytest takes the suite's own folder as its root and never loads
tests/conftest.py, so the nested session loses the row's begin, the owner's
session fixture, the row clock and the engine guard's verdict.  Only
tests/test_gui_owner.py runs a graphical suite from outside the repository.

Rule HD: no signal to a group, to all, or to a number parsed from outside.
Outside tests/procinfo.py (end_group, end_pid) no .py file calls os.killpg;
calls kill with the literal 0, a negative first argument, an argument parsed
on the spot (int(...), a read, a split), or a name the same function assigned
from a negation or such a parse on an earlier line; or runs subprocess or
os.system with a kill command whose target is 0, negative or after "--"; no
.sh file runs `kill -<sig> -<n>`, `kill -- -<n>` or `kill -<sig> 0`; no .c or
.h file calls kill(-x, ...) without a `> 1` test in the three lines before.
A number a process wrote may be one from another PID namespace, and 1 there is
a group of its own.  NOT caught: a pid that reaches kill through a name bound
in another way (a tuple, a regexp group, a parameter, an attribute) or a kill
built in a string for a shell; those need a reviewer, and the owner's
refusal of 0, 1 and the caller's own group is the last line.

Rule HS: no child made without a Popen.  Outside tests/gui_owner.py a call of
os.fork, os.forkpty, pty.fork, os.posix_spawn, os.posix_spawnp or one of the
os.spawn* family (also by an import alias) makes a child of pytest that the
owner's registry of Popen objects cannot see: when it ends and leaves its
session, nobody owes it a wait and the sweep cannot tell it from a stray.  A
Popen start needs no count (the registry covers it, with start_new_session,
process_group or preexec_fn, and os.popen and asyncio's subprocesses are
Popen starts).  multiprocessing and ProcessPoolExecutor are refused in every
test file by rule TA of tests/check_test_threads.py.  A count in the allow
file says why the row forks, and may only fall.

Rule HO: no Popen outside tests/gui_owner.py.  A process a row starts with
subprocess.Popen (by any import spelling) is started with the machine's
environment, ended by whatever the row remembers to do, and unknown to the
owner's ledger.  The owner's launch, run_tool, run_nested and Terminal.start
start it, bound it and end it on every exit path.  A count in the allow file
says why the row holds the process itself (a stand-in whose parent must be
pytest, a sandbox helper under test, a program that is not a tool of the
farm), and may only fall.

Rule HT: no run without a deadline.  A call of subprocess.run, call,
check_call or check_output carries a timeout= keyword, or takes its keywords
as ** from a caller that gives one.  A tool that hangs hangs the row, then
the job.  The owner's run_tool bounds a tool by a scaled deadline of its own.

Rule HE: no copy of the machine's environment.  os.environ.copy(),
dict(os.environ, ...), {**os.environ, ...} and env=os.environ hand every
variable of the machine (the display, the bus, the keys) to a process the
owner never saw.  tool_env and the owner's launchers build the environment
from an allow-list, and a row that needs one more variable names it.

The sites that remain are counted per file and rule in
tests/test-processes.allow (`file rule count pass`); a count may only fall,
and a line above the measurement is stale and fails.  The files of
tests/eval/ are not scanned: that folder holds experiments of another
session.  This file is not scanned either: it holds the names.

  check_test_processes.py [--srcdir DIR] [--allow FILE] [--selftest]

--selftest plants one offence per rule and a clean file in a scratch folder
and fails unless the scan names the offences and not the clean file (a
scanner that sees nothing is not a check).  With no option the self-test
runs, then the tree.

Exit: 0 clean, 1 offenders or a blind scanner.
"""
import argparse
import ast
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import check_test_real_tools  # noqa: E402

RULE_PS_ARGV = "HA"
RULE_NAME_RULE = "HB"
RULE_NESTED_ROOT = "HC"
RULE_SIGNAL = "HD"
RULE_PROC_PATH = "HP"
RULE_FORK = "HS"
RULE_POPEN = "HO"
RULE_NO_TIMEOUT = "HT"
RULE_ENV_COPY = "HE"
RULES = (RULE_PS_ARGV, RULE_NAME_RULE, RULE_NESTED_ROOT, RULE_SIGNAL,
         RULE_PROC_PATH, RULE_FORK, RULE_POPEN, RULE_NO_TIMEOUT,
         RULE_ENV_COPY)
# The calls that wait for a process and so need a deadline of their own.
BOUNDED_CALLS = ("subprocess.run", "subprocess.call", "subprocess.check_call",
                 "subprocess.check_output")
POPEN_CALL = "subprocess.Popen"
ENVIRON_NAME = "os.environ"
TIMEOUT_KEYWORD = "timeout"
ENVIRON_COPY_CALL = "os.environ.copy"
# Calls that make a child of this process without a Popen.  The os.spawn*
# family forks in Python (os._spawnvef) and leaves a P_NOWAIT child to the
# caller.  multiprocessing and ProcessPoolExecutor are refused by rule TA of
# tests/check_test_threads.py in every test file.
FORK_CALLS = ("os.fork", "os.forkpty", "pty.fork", "os.posix_spawn",
              "os.posix_spawnp", "os.spawnv", "os.spawnve", "os.spawnvp",
              "os.spawnvpe", "os.spawnl", "os.spawnle", "os.spawnlp",
              "os.spawnlpe")
# The one file whose registry covers every other start.
FORK_OWNER_FILE = os.path.join("tests", "gui_owner.py")
RULE_ADVICE = {
    RULE_POPEN: "start it through tests/gui_owner.py (launch, run_tool, "
                "run_nested, Terminal.start) so it is on the ledger and ended "
                "on every exit path, or count the site, with its reason, in "
                "the allow file",
    RULE_NO_TIMEOUT: "give the call a timeout=, or run the tool through "
                     "gui_owner.run_tool, which bounds it by a scaled deadline",
    RULE_ENV_COPY: "build the environment with gui_owner.tool_env (or give "
                   "run_tool extra_env=) and name any variable of the machine "
                   "the row needs in inherit=",
    RULE_FORK: "start the child with subprocess.Popen so the owner's registry "
               "sees it, or count the site, with its reason, in the allow file",
    RULE_SIGNAL: "end it through procinfo.end_group or procinfo.end_pid, "
                 "which refuse pid 1, the caller's own group and a process "
                 "this run did not start",
    RULE_PS_ARGV: "ask tests/procinfo.py (Program.runs, run_state, "
                  "cpu_seconds, child_facts) instead",
    RULE_PROC_PATH: "ask tests/procinfo.py (cpu_ticks, run_state, "
                    "descriptor_targets, inet_sockets, ...): it reads /proc "
                    "where the system has one and the system's own tool "
                    "elsewhere",
    RULE_NESTED_ROOT: "add --rootdir <repository root> so the nested session "
                      "loads tests/conftest.py",
}
GRAPHICAL_WORDS = ("x11", "wayland", "suite")
ROOTDIR_FLAG = "--rootdir"
PS_PROGRAM = "ps"
OWNER_FILE = os.path.join("tests", "procinfo.py")
SELF_FILE = os.path.join("tests", "check_test_processes.py")
SKIPPED_FOLDERS = ("eval", ".venv", "__pycache__")

NAME_RULE_WORDS = ("children_named", "_live_and_named", "_ps_command_run",
                   "RUN_NAMES", "_python3_run_name", "processes_in",
                   "children_in", "command_run")
LAUNCHER_WORD = "__PYVENV_LAUNCHER__"
COMMAND_CALLS = ("run", "call", "Popen", "check_call", "check_output", "system")
PARSING_CALLS = ("int", "read", "read_text", "split", "strip", "readline",
                 "loads", "load")
PROC_WORD = "/proc"

# One offence per rule and a clean file, planted by the self-test.  The text
# is a string, so this file holds no offence itself.
CANARIES = {
    "ps_list.py": ('import subprocess\n'
                   'subprocess.run(["ps", "-o", "comm=", "-p", "1"])\n',
                   RULE_PS_ARGV),
    "ps_tuple.py": ('ARGV = ("ps", "-A")\n', RULE_PS_ARGV),
    "name_call.py": ('import procinfo\n'
                     'procinfo.children_named(1, "gdb")\n', RULE_NAME_RULE),
    "name_def.py": ('RUN_NAMES = {}\n', RULE_NAME_RULE),
    "name_string.py": ('monkeypatch.setattr(procinfo, "_live_and_named", f)\n',
                       RULE_NAME_RULE),
    "name_report.py": ('x = procinfo.command_run(1)\n', RULE_NAME_RULE),
    "name_launcher.py": ('V = "__PYVENV_LAUNCHER__"\n', RULE_NAME_RULE),
    "name_exe.py": ('import os, sys\n'
                    'n = os.path.basename(sys.executable)\n', RULE_NAME_RULE),
    "nested_join.py": ('import os, sys\n'
                       'ARGV = [sys.executable, "-m", "pytest", "-q",\n'
                       '        os.path.join(HERE, suite, "t.py")]\n',
                       RULE_NESTED_ROOT),
    "nested_literal.py": ('import sys\n'
                          'ARGV = [sys.executable, "-m", "pytest", "tests/x11/t.py"]\n',
                          RULE_NESTED_ROOT),
    "nested_clean.py": ('import os, sys\n'
                        'ARGV = [sys.executable, "-m", "pytest", "--rootdir", R,\n'
                        '        os.path.join(HERE, suite, "t.py")]\n'
                        'PLAIN = [sys.executable, "-m", "pytest", "tests/t.py"]\n',
                        None),
    "signal_killpg.py": ('import os\n'
                         'os.killpg(pgid, 9)\n', RULE_SIGNAL),
    "signal_negative.py": ('import os\n'
                           'os.kill(-pgid, 9)\n', RULE_SIGNAL),
    "signal_minus_one.py": ('import os\n'
                            'os.kill(-1, 9)\n', RULE_SIGNAL),
    "signal_parsed.py": ('import os\n'
                         'os.kill(int(open(f).read()), 9)\n', RULE_SIGNAL),
    "signal_assigned.py": ('import os\n'
                           'def end():\n'
                           '    pid = int(open(f).read())\n'
                           '    os.kill(pid, 9)\n', RULE_SIGNAL),
    "signal_zero.py": ('import os\n'
                       'os.kill(0, 9)\n', RULE_SIGNAL),
    "signal_negated_name.py": ('import os\n'
                               'def end(pid):\n'
                               '    g = -pid\n'
                               '    os.kill(g, 9)\n', RULE_SIGNAL),
    "signal_lambda.py": ('import os\n'
                         'go = lambda pid: os.kill(int(pid), 9)\n', RULE_SIGNAL),
    "signal_argv.py": ('import subprocess\n'
                       'subprocess.run(["kill", "-9", "-1"])\n', RULE_SIGNAL),
    "signal_argv_dashes.py": ('import subprocess\n'
                              'subprocess.call(["kill", "--", "-1"])\n', RULE_SIGNAL),
    "signal_argv_zero.py": ('import subprocess\n'
                            'subprocess.Popen(["kill", "-TERM", "0"])\n', RULE_SIGNAL),
    "signal_system.py": ('import os\n'
                         'os.system("kill -9 -1")\n', RULE_SIGNAL),
    "signal_shell.sh": ('#!/bin/sh\n'
                        'kill -9 -1\n', RULE_SIGNAL),
    "signal_shell_dashes.sh": ('#!/bin/sh\n'
                               'echo x; kill -- -1\n', RULE_SIGNAL),
    "signal_shell_zero.sh": ('#!/bin/sh\n'
                             'kill -TERM 0\n', RULE_SIGNAL),
    "signal_c.c": ('#include <signal.h>\n'
                   'static void f(int id)\n'
                   '{\n'
                   ' kill(-id, SIGKILL);\n'
                   '}\n', RULE_SIGNAL),
    "signal_c_clean.c": ('#include <signal.h>\n'
                         '/* kill(-1, SIGKILL) in a comment */\n'
                         'static const char *s = "kill(-1, 9)";\n'
                         'static void f(int id)\n'
                         '{\n'
                         ' if (id > 1)\n'
                         '  kill(-id, SIGKILL);\n'
                         '}\n', None),
    "signal_shell_clean.sh": ('#!/bin/sh\n'
                              '# kill -9 -1 in a comment\n'
                              'kill -9 $pid\n'
                              'kill -1 123\n'
                              'kill -TERM "$pid"\n', None),
    "signal_argv_clean.py": ('import os, subprocess\n'
                             'subprocess.run(["kill", "-9", str(pid)], timeout=5)\n'
                             'subprocess.run(["kill", "-TERM", "123"], timeout=5)\n'
                             'os.system("kill -1 123")\n'
                             'def end(proc):\n'
                             '    pid = proc.pid\n'
                             '    os.kill(pid, 9)\n', None),
    "procinfo.py": ('import os\n'
                    'os.killpg(pgid, 9)\n'
                    'os.kill(int(pid), 9)\n', None),
    "signal_clean.py": ('import os\n'
                        'os.kill(proc.pid, 15)\n'
                        'os.kill(os.getpid(), 11)\n'
                        'proc.kill()\n'
                        '"""os.killpg(1, 9) in a docstring"""\n'
                        'x = "os.kill(-1, 9)"\n'
                        'os.kill = lambda *a: None\n', None),
    "proc_open.py": ('def ticks(pid):\n'
                     '    return open("/proc/%d/stat" % pid).read()\n',
                     RULE_PROC_PATH),
    "proc_fstring.py": ('def fds(pid):\n'
                        '    return f"/proc/{pid}/fd"\n', RULE_PROC_PATH),
    "fork_call.py": ('import os\npid = os.fork()\n', RULE_FORK),
    "pty_fork.py": ('import pty\npid, fd = pty.fork()\n', RULE_FORK),
    "forkpty.py": ('import os\npid, fd = os.forkpty()\n', RULE_FORK),
    "fork_from_import.py": ('from os import fork as f\npid = f()\n', RULE_FORK),
    "fork_spawn.py": ('import os\n'
                      'os.posix_spawn("/bin/true", ["true"], {})\n', RULE_FORK),
    "fork_spawnp.py": ('import os\n'
                       'os.posix_spawnp("true", ["true"], {})\n', RULE_FORK),
    "fork_spawnv.py": ('import os\n'
                       'os.spawnv(os.P_NOWAIT, "/bin/sleep", ["sleep", "9"])\n',
                       RULE_FORK),
    "fork_spawnlp.py": ('from os import spawnlp\n'
                        'spawnlp(os.P_NOWAIT, "sleep", "sleep", "9")\n',
                        RULE_FORK),
    "popen_plain.py": ('import subprocess\n'
                       'subprocess.Popen(["sleep", "9"])\n', RULE_POPEN),
    "popen_from.py": ('from subprocess import Popen\n'
                      'Popen(["sleep", "9"])\n', RULE_POPEN),
    "popen_alias.py": ('import subprocess as sp\n'
                       'sp.Popen(["sleep", "9"])\n', RULE_POPEN),
    "popen_from_as.py": ('from subprocess import Popen as P\n'
                         'P(["sleep", "9"])\n', RULE_POPEN),
    "timeout_run.py": ('import subprocess\n'
                       'subprocess.run(["true"])\n', RULE_NO_TIMEOUT),
    "timeout_call.py": ('import subprocess\n'
                        'subprocess.call(["true"])\n', RULE_NO_TIMEOUT),
    "timeout_check_call.py": ('import subprocess\n'
                              'subprocess.check_call(["true"])\n',
                              RULE_NO_TIMEOUT),
    "timeout_check_output.py": ('import subprocess\n'
                                'subprocess.check_output(["true"])\n',
                                RULE_NO_TIMEOUT),
    "timeout_from.py": ('from subprocess import run\n'
                        'run(["true"], check=True)\n', RULE_NO_TIMEOUT),
    "timeout_alias.py": ('import subprocess as sp\n'
                         'sp.run(["true"], capture_output=True)\n',
                         RULE_NO_TIMEOUT),
    "environ_copy.py": ('import os\n'
                        'env = os.environ.copy()\n', RULE_ENV_COPY),
    "environ_dict.py": ('import os\n'
                        'env = dict(os.environ, A="1")\n', RULE_ENV_COPY),
    "environ_star.py": ('import os\n'
                        'env = {**os.environ, "A": "1"}\n', RULE_ENV_COPY),
    "environ_keyword.py": ('import os\n'
                           'run(["true"], env=os.environ)\n', RULE_ENV_COPY),
    "environ_from.py": ('from os import environ\n'
                        'env = dict(environ)\n', RULE_ENV_COPY),
    "environ_from_copy.py": ('from os import environ as e\n'
                             'env = e.copy()\n', RULE_ENV_COPY),
    "owned_clean.py": ('import os, subprocess\n'
                       'import gui_owner\n'
                       '"""subprocess.Popen(x) and os.environ.copy() in a '
                       'docstring."""\n'
                       '# subprocess.run(x) and dict(os.environ) in a comment\n'
                       'NAME = "subprocess.Popen"\n'
                       'subprocess.run(["true"], timeout=5)\n'
                       'subprocess.check_output(["true"], timeout=T)\n'
                       'subprocess.run(["true"], **how)\n'
                       'home = os.environ.get("HOME")\n'
                       'key = os.environ["PATH"]\n'
                       'gui_owner.run_tool(["true"], 5)\n'
                       'env = gui_owner.tool_env(extra_env={"A": "1"})\n',
                       None),
    "gui_owner.py": ('import os\npid = os.fork()\n', None),
    "fork_clean.py": ('"""os.fork() in a docstring."""\n'
                      'import os, subprocess\n'
                      '# os.fork() in a comment\n'
                      'subprocess.Popen(["sleep", "1"], start_new_session=True)\n'
                      'subprocess.Popen(["sleep", "1"], process_group=0)\n'
                      'subprocess.Popen(["sleep", "1"], preexec_fn=os.setsid)\n'
                      'NAME = "os.fork"\n', RULE_POPEN),
    "proc_clean.py": ('"""Reads /proc on Linux."""\n'
                      '# the /proc folder of the process\n'
                      'x = 1\n', None),
    "clean.py": ('"""children_named and ps -o comm= in a docstring."""\n'
                 'import sys\n'
                 '# children_named in a comment\n'
                 'ARGV = [sys.executable, "-E", "-c", "pass"]\n'
                 'CC = ["cc", "-E", "x.c"]\n'
                 'ok = procinfo.children_running(1, prog)\n', None),
}


# A canary that is an offence of one rule and must stay silent for another: a
# Popen that makes its own session or group is a start of rule HO, never a
# child made without a Popen (rule HS).
SILENT_RULES = {"fork_clean.py": RULE_FORK}


def _is_ps_argv(node):
    """True for a list or tuple literal whose first element is "ps"."""
    if not isinstance(node, (ast.List, ast.Tuple)) or not node.elts:
        return False
    first = node.elts[0]
    return isinstance(first, ast.Constant) and first.value == PS_PROGRAM


def _is_pytest_argv(node):
    """True for a list literal that holds the strings "-m" and "pytest" one
    after the other."""
    if not isinstance(node, ast.List):
        return False
    words = [e.value if isinstance(e, ast.Constant) else None for e in node.elts]
    return any(words[i] == "-m" and words[i + 1] == "pytest"
               for i in range(len(words) - 1))


def _nested_root_hit(node):
    """True for a `-m pytest` argv that names a graphical suite and holds no
    --rootdir."""
    if not _is_pytest_argv(node):
        return False
    words = [e.value for e in node.elts
             if isinstance(e, ast.Constant) and isinstance(e.value, str)]
    if ROOTDIR_FLAG in words:
        return False
    named = [ast.unparse(e) for e in node.elts if not isinstance(e, ast.Constant)]
    named += [w for w in words if w not in ("-m", "pytest")]
    return any(word in text for text in named for word in GRAPHICAL_WORDS)


def _called_name(node):
    """The name a Call calls (kill for os.kill and for kill), or ''."""
    func = node.func
    if isinstance(func, ast.Attribute):
        return func.attr
    return getattr(func, "id", "")


def _is_parsed_number(node):
    """True when @node holds a negation or a call that parses a number on
    the spot (int, a read, a split)."""
    for part in ast.walk(node):
        if isinstance(part, ast.UnaryOp) and isinstance(part.op, ast.USub):
            return True
        if isinstance(part, ast.Call) and _called_name(part) in PARSING_CALLS:
            return True
    return False


def _own_nodes(scope):
    """Every node of @scope (a module or a function) that is not inside a
    function nested in it."""
    pending = list(ast.iter_child_nodes(scope))
    while pending:
        node = pending.pop()
        yield node
        if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            pending.extend(ast.iter_child_nodes(node))


def _tainted_names(scope):
    """{name: first line} of the names @scope assigns a negation or a number
    parsed on the spot (pid = int(...), g = -pid)."""
    tainted = {}
    for node in _own_nodes(scope):
        if isinstance(node, ast.Assign) and _is_parsed_number(node.value):
            targets = node.targets
        elif isinstance(node, (ast.AnnAssign, ast.AugAssign)) and \
                node.value is not None and _is_parsed_number(node.value):
            targets = [node.target]
        else:
            continue
        for target in targets:
            if isinstance(target, ast.Name):
                tainted[target.id] = min(node.lineno, tainted.get(target.id, node.lineno))
    return tainted


def _is_group_number(node, tainted, line):
    """True when @node, the first argument of a kill, is zero (the caller's own
    group), negative, parsed on the spot, or a name assigned so on an earlier
    line."""
    if isinstance(node, ast.Constant) and node.value == 0 and not isinstance(node.value, bool):
        return True
    if isinstance(node, ast.Name):
        return node.id in tainted and tainted[node.id] < line
    return _is_parsed_number(node)


def _kill_words(node):
    """The words of a command that @node holds as a list of strings or a
    string ([] when it is neither): argv of subprocess, or os.system's text."""
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value.split()
    if isinstance(node, (ast.List, ast.Tuple)):
        return [e.value if isinstance(e, ast.Constant) and isinstance(e.value, str)
                else None for e in node.elts]
    return []


def _words_kill_everything(words):
    """True for the words of a kill command whose target is zero, negative or
    follows "--": `kill -9 -1`, `kill -- -1`, `kill -TERM 0`."""
    if not words or words[0] not in ("kill", "/bin/kill", "/usr/bin/kill"):
        return False
    rest = [w for w in words[1:] if w is not None]
    if rest[:1] == ["-s"]:
        rest = rest[2:]
    elif rest and rest[0].startswith("-") and rest[0] != "--":
        rest = rest[1:]
    return any(w == "--" or w == "0" or (w.startswith("-") and w[1:].isdigit())
               for w in rest)


def _kill_command_hit(node):
    """True for subprocess.run/call/Popen/... or os.system of a kill command
    that targets zero or a negative number."""
    if not isinstance(node, ast.Call) or not node.args:
        return False
    if _called_name(node) not in COMMAND_CALLS:
        return False
    return _words_kill_everything(_kill_words(node.args[0]))


def _signal_hit(node, tainted=None, line=0):
    """True for os.killpg(...) and for kill(x, ...) where x is zero, negative,
    parsed on the spot or a name assigned so on an earlier line of the same
    function.  kill() with no argument (proc.kill()) is a method of a process
    object and is not a hit."""
    if not isinstance(node, ast.Call):
        return False
    name = _called_name(node)
    if name == "killpg":
        return True
    if name == "kill" and node.args:
        return _is_group_number(node.args[0], tainted or {}, line)
    return _kill_command_hit(node)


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


def _proc_path_hit(node, docstrings):
    """True for a string literal of code that names /proc: a row reading the
    process table by hand.  A docstring does not count, and a comment is not
    in the tree."""
    return (isinstance(node, ast.Constant) and isinstance(node.value, str)
            and id(node) not in docstrings and PROC_WORD in node.value)


def _is_executable_basename(node):
    """True for basename(sys.executable), by either spelling of basename."""
    if not isinstance(node, ast.Call) or len(node.args) != 1:
        return False
    func = node.func
    name = func.attr if isinstance(func, ast.Attribute) else getattr(func, "id", "")
    arg = node.args[0]
    return (name == "basename" and isinstance(arg, ast.Attribute)
            and arg.attr == "executable"
            and isinstance(arg.value, ast.Name) and arg.value.id == "sys")


def _name_rule_hit(node, docstrings):
    """True when @node names a helper of the name rule, reads the launcher
    variable or takes the basename of sys.executable."""
    if isinstance(node, ast.Name):
        return node.id in NAME_RULE_WORDS
    if isinstance(node, ast.Attribute):
        return node.attr in NAME_RULE_WORDS
    if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
        return node.name in NAME_RULE_WORDS
    if isinstance(node, ast.alias):
        return node.name in NAME_RULE_WORDS
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        if id(node) in docstrings:
            return False
        return node.value in NAME_RULE_WORDS or LAUNCHER_WORD in node.value
    return _is_executable_basename(node)


def _fork_hit(node, aliases):
    """True for a call that makes a child of this process without a Popen
    (os.fork, os.forkpty, pty.fork, os.posix_spawn, os.posix_spawnp), by any
    import spelling."""
    return (isinstance(node, ast.Call)
            and check_test_real_tools._call_name(node, aliases) in FORK_CALLS)


def _is_environ(node, aliases):
    """True for os.environ, by either import spelling."""
    name = check_test_real_tools._dotted(node)
    head, _, rest = name.partition(".")
    target = aliases.get(head)
    if target:
        name = "%s.%s" % (target, rest) if rest else target
    return name == ENVIRON_NAME


def _environ_copy_hit(node, aliases):
    """True for a copy of the machine's environment: os.environ.copy(),
    dict(os.environ, ...), {**os.environ, ...}, or os.environ given as the
    env= of a call."""
    if isinstance(node, ast.Dict):
        return any(key is None and _is_environ(value, aliases)
                   for key, value in zip(node.keys, node.values))
    if not isinstance(node, ast.Call):
        return False
    if check_test_real_tools._call_name(node, aliases) == ENVIRON_COPY_CALL:
        return True
    if _called_name(node) == "dict" and node.args:
        return _is_environ(node.args[0], aliases)
    return any(kw.arg == "env" and _is_environ(kw.value, aliases)
               for kw in node.keywords)


def _unbounded_call_hit(node, aliases):
    """True for subprocess.run/call/check_call/check_output with no timeout=
    and no ** that could carry one."""
    if not isinstance(node, ast.Call):
        return False
    if check_test_real_tools._call_name(node, aliases) not in BOUNDED_CALLS:
        return False
    return all(kw.arg is not None and kw.arg != TIMEOUT_KEYWORD
               for kw in node.keywords)


def _popen_hit(node, aliases):
    """True for a call of subprocess.Popen, by any import spelling."""
    return (isinstance(node, ast.Call)
            and check_test_real_tools._call_name(node, aliases) == POPEN_CALL)


def offences(source, name="<source>"):
    """{rule: [line, ...]} for the Python @source."""
    tree = ast.parse(source, filename=name)
    docstrings = _docstring_nodes(tree)
    aliases = check_test_real_tools.import_aliases(tree)
    found = {rule: [] for rule in RULES}
    for node in ast.walk(tree):
        line = getattr(node, "lineno", None)
        if line is None:
            continue
        if name != FORK_OWNER_FILE and _fork_hit(node, aliases):
            found[RULE_FORK].append(line)
        if name != FORK_OWNER_FILE:
            if _popen_hit(node, aliases):
                found[RULE_POPEN].append(line)
            if _unbounded_call_hit(node, aliases):
                found[RULE_NO_TIMEOUT].append(line)
            if _environ_copy_hit(node, aliases):
                found[RULE_ENV_COPY].append(line)
        if _is_ps_argv(node):
            found[RULE_PS_ARGV].append(line)
        if _name_rule_hit(node, docstrings):
            found[RULE_NAME_RULE].append(line)
        if _nested_root_hit(node):
            found[RULE_NESTED_ROOT].append(line)
        if _proc_path_hit(node, docstrings):
            found[RULE_PROC_PATH].append(line)
    found[RULE_SIGNAL] = _signal_lines(tree)
    return found


def _signal_lines(tree):
    """The lines of the signal offences of rule HD, scope by scope, so that a
    name assigned from a parse or a negation is followed to its kill."""
    lines = set()
    scopes = [tree] + [n for n in ast.walk(tree)
                       if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef))]
    for scope in scopes:
        tainted = _tainted_names(scope)
        for node in _own_nodes(scope):
            if isinstance(node, ast.Call) and _signal_hit(node, tainted, node.lineno):
                lines.add(node.lineno)
    return sorted(lines)


SCANNED_SUFFIXES = (".py", ".sh", ".c", ".h")
SHELL_KILL_ALL_AFTER_SIGNAL = re.compile(
    r"(?:^|[;&|(`]|\s)kill\s+(?:-[A-Za-z0-9]+|-s\s+\S+)\s+(?:--\s+)?(?:-[0-9]+|0)(?:\s|$|[;&|)])")
SHELL_KILL_DASHDASH = re.compile(r"(?:^|[;&|(`]|\s)kill\s+--\s+-[0-9]+")
C_KILL_NEGATIVE = re.compile(r"\bkill\s*\(\s*-")
C_GUARD_LOOKBACK = 3
C_GUARD = re.compile(r">\s*1\b")


def shell_offences(text):
    """The lines of a shell file that send a signal to a group or to all
    (`kill -9 -1`, `kill -- -1`, `kill -TERM 0`).  A signal option alone is
    not a hit: `kill -1 123` sends HUP to 123.  Comment lines are skipped."""
    lines = []
    for number, line in enumerate(text.splitlines(), 1):
        if line.lstrip().startswith("#"):
            continue
        if SHELL_KILL_DASHDASH.search(line) or SHELL_KILL_ALL_AFTER_SIGNAL.search(line):
            lines.append(number)
    return lines


def c_offences(text):
    """The lines of a C file with kill(-x, ...) that no `> 1` test guards
    within the C_GUARD_LOOKBACK lines before it.  Comments and strings are
    not read."""
    lines = []
    rows = text.splitlines()
    for number, line in enumerate(rows, 1):
        code = line.split("//", 1)[0]
        hit = C_KILL_NEGATIVE.search(code)
        if code.lstrip().startswith(("*", "/*")) or hit is None:
            continue
        if code[:hit.start()].count('"') % 2 == 1:     # inside a string
            continue
        before = rows[max(0, number - 1 - C_GUARD_LOOKBACK):number]
        if not any(C_GUARD.search(r) for r in before):
            lines.append(number)
    return lines


def _scanned_files(root):
    """Every .py, .sh, .c and .h file below @root/tests, skipping the folders
    of SKIPPED_FOLDERS, as paths relative to @root."""
    base = os.path.join(root, "tests")
    for folder, names, files in os.walk(base):
        names[:] = [n for n in names if n not in SKIPPED_FOLDERS]
        for name in files:
            if name.endswith(SCANNED_SUFFIXES):
                yield os.path.relpath(os.path.join(folder, name), root)


def _file_offences(rel, text):
    """{rule: [line, ...]} for one file, by its suffix."""
    if rel.endswith(".py"):
        return offences(text, rel)
    if rel.endswith(".sh"):
        return {RULE_SIGNAL: shell_offences(text)}
    return {RULE_SIGNAL: c_offences(text)}


def scan(root):
    """{(file, rule): [line, ...]} of the offences outside the owner."""
    found = {}
    for rel in sorted(_scanned_files(root)):
        if rel in (OWNER_FILE, SELF_FILE):
            continue
        with open(os.path.join(root, rel), encoding="utf-8",
                  errors="replace") as fh:
            hits = _file_offences(rel, fh.read())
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


def judge(found, allowed):
    """The messages that fail the check: a file with more offences than the
    allow file counts, and an allow line the tree no longer needs."""
    problems = []
    for (rel, rule), lines in sorted(found.items()):
        allowance = allowed.get((rel, rule), 0)
        if len(lines) > allowance:
            problems.append(
                "%s: %s: %d offence(s) at line(s) %s, allowed %d; %s"
                % (rel, rule, len(lines),
                   ", ".join(str(n) for n in lines), allowance,
                   RULE_ADVICE.get(rule, RULE_ADVICE[RULE_PS_ARGV])))
    for (rel, rule), count in sorted(allowed.items()):
        have = len(found.get((rel, rule), []))
        if rule in RULES and have < count:
            problems.append("%s: %s: allowed %d but the tree has %d; lower "
                            "the count in the allow file"
                            % (rel, rule, count, have))
    return problems


def selftest():
    """Plant the canaries; the scan must name each offence under its rule and
    spare the clean file.  Returns the messages of a blind scanner."""
    blind = []
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        for name, (text, _rule) in CANARIES.items():
            with open(os.path.join(root, "tests", name), "w") as fh:
                fh.write(text)
        found = scan(root)
    for name, rule in SILENT_RULES.items():
        if (os.path.join("tests", name), rule) in found:
            blind.append("selftest: the scan named %s under %s, which a "
                         "start with its own session or group is not" % (name, rule))
    for name, (_text, rule) in CANARIES.items():
        rel = os.path.join("tests", name)
        if rule is None:
            if any(key[0] == rel for key in found):
                blind.append("selftest: the scan named the clean file %s"
                             % name)
        elif (rel, rule) not in found:
            blind.append("selftest: the scan did not name %s under %s"
                         % (name, rule))
    return blind


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--srcdir", default=os.environ.get("srcdir", "."))
    parser.add_argument("--allow", default=None)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args(argv)
    blind = selftest()
    for message in blind:
        print("check-test-processes: FAIL " + message)
    if blind or args.selftest:
        if not blind:
            print("check-test-processes: selftest ok")
        return 1 if blind else 0
    allow = args.allow or os.path.join(args.srcdir, "tests",
                                       "test-processes.allow")
    problems = judge(scan(args.srcdir), read_allow(allow))
    for message in problems:
        print("check-test-processes: FAIL " + message)
    if problems:
        return 1
    print("check-test-processes: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
