"""A file name in a command to a debugger reaches the debugger whole.

A debugger reads the place of a breakpoint (file:line) with its own reader,
and each splits a name somewhere: gdb at a colon, a comma or a blank before
a keyword, pdb at a comma (read as the start of a condition) and at ";;"
(read as the next command), the legacy debuggers at a blank.  The editor
writes every such place through one function (e_d_cmd_place), which writes
the place in the form that debugger keeps whole, or refuses it with a
sentence naming the file.  Each row below is a file name that was set in the
wrong place, or not at all, or sent as it was, before that.

Rows on gdb and pdb run the real debugger; rows on xdb, sdb and dbx run the
stand-in that logs every command it is sent, so "nothing was sent" is read
from the log.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q
tests/test_debugger_command_path.py
"""
import os
import re
import shutil

import pytest

import gui_owner
import test_legacy_debuggers as legacy
from host_tools import gdb_program, gdb_running, require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
DOWN = "\033OB"
F7 = "\033[18~"
ALT_X = "\033x"

START_TIMEOUT_S = 20
STEP_TIMEOUT_S = 8
REFUSAL_SAID_S = 12
GDB_INTERFACE_ENV = "XWPE_GDB_INTERFACE"
GDB_INTERFACES = ("cli", "mi")

C_PROG = legacy.C_PROG
C_BREAK_LINE = legacy.C_BREAK_LINE          # int x = 3;
C_CURSOR_LINE = legacy.C_CURSOR_LINE        # x = y + 1;

PY_PROG = (
    "def sq(v):\n"
    "    return v * v\n"
    "\n"
    "x = 3\n"
    "y = sq(x)\n"
    "print('OUTMARK', y)\n"
    "x = y + 1\n"
)
PY_BREAK_LINE = 4

# The sentence the editor says when a debugger cannot be given a name is
# "<debugger> cannot be told a file name with <what>: <name>".
REFUSED_SAYING = "cannot be told a file name with"
TRACE_ENV = "XWPE_UI_TRACE"
TRACE_FILE = "ui.trace"

# Names gdb reads whole only in the right form.  The first two are kept as
# controls: they worked before the owner and must go on working.
GDB_NAMES_THAT_STOP = ("a b.c", 'q"x.c', "a,b.c", "a:b.c", "a if b.c")
# A name gdb cannot be given in any form: a quote with a comma.
GDB_NAME_REFUSED = 'a,"b.c'


def _need(*tools):
    """Skip the row naming the first tool that is missing."""
    require(*tools)


def _screen(w):
    return "\n".join(w.display(drain=0))


def _wait_for(w, predicate, timeout):
    """Drain the editor until predicate() holds or the scaled timeout ends."""
    return wait_until(w, predicate, timeout) or predicate()


def _trace_env(tmp_path):
    """The environment that has the editor write the whole sentences it says
    to a file: the status row crops a long one at its left."""
    return {TRACE_ENV: str(tmp_path / TRACE_FILE)}


def _tee_debugger(tmp_path, tool):
    """Put a stand-in called @tool first on PATH that passes everything the
    editor sends through to the real @tool and writes each line to a log, so
    a row can read what the debugger was sent.  Returns the environment to
    add, with the log's path under "LOG"."""
    program = gdb_program() if tool == "gdb" else tool
    real = shutil.which(program)
    bindir = tmp_path / "teebin"
    bindir.mkdir(exist_ok=True)
    log = tmp_path / (tool + ".sent")
    log.write_text("")
    stand_in = bindir / program
    stand_in.write_text(
        "#!/bin/sh\ntee -a '%s' | exec '%s' \"$@\"\n" % (log, real))
    stand_in.chmod(0o755)
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
            "LOG": str(log)}


def _sent_lines(env):
    """The lines the editor sent through the stand-in of _tee_debugger."""
    with open(env["LOG"], errors="replace") as log:
        return log.read().splitlines()


BREAK_VERB_RE = re.compile(r"^(-break-insert|tbreak|break|b|clear)\b")


def _place_command_sent(env, name_tail):
    """Was a breakpoint or clear command naming @name_tail sent?  A refused
    place must be sent as no command at all."""
    return any(BREAK_VERB_RE.match(l) and name_tail in l
               for l in _sent_lines(env))


def _refusal_said(tmp_path, name_tail):
    """Did the editor say, whole, that the debugger cannot be told a name
    that ends in @name_tail?"""
    try:
        said = (tmp_path / TRACE_FILE).read_text().splitlines()
    except OSError:
        return False
    return any(REFUSED_SAYING in l and l.endswith(name_tail) for l in said)


def _refusal_said_by_debugger(tmp_path, name_tail):
    """As _refusal_said, for a sentence the editor says to the user as the
    debugger's ("debugger said ...": a Go to cursor that was not sent)."""
    try:
        said = (tmp_path / TRACE_FILE).read_text().splitlines()
    except OSError:
        return False
    return any(l.startswith("debugger said ") and REFUSED_SAYING in l and
               l.endswith(name_tail) for l in said)


def _move_down(w, lines):
    for _ in range(lines):
        w.key(DOWN, delay=0.1)


def _gdb_session(tmp_path, name, interface, extra=None):
    """A C source called @name, gdb over @interface; @extra is more
    environment (the stand-in that logs what is sent)."""
    env = _trace_env(tmp_path)
    env[GDB_INTERFACE_ENV] = interface
    if extra:
        env["PATH"] = extra["PATH"]
    return WpeSession(str(tmp_path), C_PROG, filename=name, wait=1.5,
                      env_extra=env)


def _break_and_run(w):
    """A breakpoint on C_BREAK_LINE, then Ctrl-G R."""
    _move_down(w, C_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)


@pytest.mark.parametrize("interface", GDB_INTERFACES)
@pytest.mark.parametrize("name", GDB_NAMES_THAT_STOP)
def test_gdb_stops_on_the_line_of_a_file_whose_name_it_would_split(
        tmp_path, name, interface):
    """The breakpoint is on line 8 of a file called @name: gdb stops there,
    and not on the run's end because it read the name as two words."""
    _need("gcc", "gdb")
    with _gdb_session(tmp_path, name, interface) as w:
        _break_and_run(w)
        assert _wait_for(w, lambda: w.mark_line() == C_BREAK_LINE,
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop gdb (%s) on line %d of %r:\n%s" \
            % (interface, C_BREAK_LINE, name, _screen(w))
        w.key(ALT_X, delay=0.5)


@pytest.mark.parametrize("interface", GDB_INTERFACES)
def test_gdb_is_told_when_a_name_has_no_form_it_keeps_whole(tmp_path,
                                                           interface):
    """A name that holds a quote and a comma cannot be given to gdb in any
    form: the status row says which file and that gdb cannot be told it."""
    _need("gcc", "gdb")
    sent = _tee_debugger(tmp_path, "gdb")
    with _gdb_session(tmp_path, GDB_NAME_REFUSED, interface, sent) as w:
        _break_and_run(w)
        assert _wait_for(w, lambda: _refusal_said(tmp_path,
                                                  GDB_NAME_REFUSED),
                         REFUSAL_SAID_S), \
            "the editor should say gdb (%s) cannot be told the name:\n%s" \
            % (interface, _screen(w))
        assert w.mark_line() != C_BREAK_LINE
        assert _sent_lines(sent), "the stand-in saw nothing: the row is blind"
        assert not _place_command_sent(sent, "b.c"), \
            "no breakpoint command may name the refused file:\n%s" \
            % "\n".join(_sent_lines(sent))


@pytest.mark.parametrize("interface", GDB_INTERFACES)
def test_go_to_cursor_runs_to_the_line_in_a_name_with_a_quote(tmp_path,
                                                             interface):
    """Ctrl-G U in a file called q"x.c runs to the cursor's line: the
    command names the file in the form gdb keeps whole."""
    _need("gcc", "gdb")
    with _gdb_session(tmp_path, 'q"x.c', interface) as w:
        w.key(F7, delay=1.0)
        assert _wait_for(w, lambda: w.mark_line() == C_BREAK_LINE,
                         START_TIMEOUT_S), \
            "F7 should start the session on line %d:\n%s" \
            % (C_BREAK_LINE, _screen(w))
        _move_down(w, C_CURSOR_LINE - C_BREAK_LINE)
        w.key(CTRL_G, "u", delay=0.3)
        assert _wait_for(w, lambda: w.mark_line() == C_CURSOR_LINE,
                         STEP_TIMEOUT_S), \
            "Ctrl-G U should stop on line %d:\n%s" \
            % (C_CURSOR_LINE, _screen(w))
        w.key(ALT_X, delay=0.5)


@pytest.mark.parametrize("interface", GDB_INTERFACES)
def test_go_to_cursor_in_a_name_gdb_cannot_be_told_leaves_the_program_stopped(
        tmp_path, interface):
    """Ctrl-G U in a file called a,"b.c: gdb cannot be told the place, so the
    editor says so and the program stays where it is stopped: it is not
    resumed and run on past the cursor."""
    _need("gcc", "gdb")
    with _gdb_session(tmp_path, GDB_NAME_REFUSED, interface) as w:
        w.key(F7, delay=1.0)
        assert _wait_for(w, lambda: w.mark_line() == C_BREAK_LINE,
                         START_TIMEOUT_S), \
            "F7 should start the session on line %d:\n%s" \
            % (C_BREAK_LINE, _screen(w))
        _move_down(w, C_CURSOR_LINE - C_BREAK_LINE)
        w.key(CTRL_G, "u", delay=0.3)
        assert _wait_for(w, lambda: _refusal_said_by_debugger(
            tmp_path, GDB_NAME_REFUSED), REFUSAL_SAID_S), \
            "the editor should say gdb cannot be told the name:\n%s" \
            % _screen(w)
        assert w.mark_line() == C_BREAK_LINE, \
            "the program must stay stopped on line %d (mark on %s):\n%s" \
            % (C_BREAK_LINE, w.mark_line(), _screen(w))
        assert gdb_running(w), "gdb should still run the session"
        w.key(ALT_X, delay=0.5)


def _py_session(tmp_path, folder, extra=None, name="p.py"):
    """A Python source @name in @folder, which is made; @extra is more
    environment (the stand-in that logs what is sent)."""
    (tmp_path / folder).mkdir()
    env = _trace_env(tmp_path)
    if extra:
        env["PATH"] = extra["PATH"]
    return WpeSession(str(tmp_path), PY_PROG, filename=folder + "/" + name,
                      wait=1.5, env_extra=env)


def _py_break_and_run(w):
    """A breakpoint on PY_BREAK_LINE, then Ctrl-G R."""
    _move_down(w, PY_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)


def test_pdb_stops_on_the_line_of_a_file_in_a_folder_with_a_blank(tmp_path):
    """pdb is given the path as it is: a blank in the folder is no problem
    for it, and quoting the path would break it (control)."""
    _need("python3")
    with _py_session(tmp_path, "a b") as w:
        _py_break_and_run(w)
        assert _wait_for(w, lambda: w.mark_line() == PY_BREAK_LINE,
                         START_TIMEOUT_S), \
            "pdb should stop on line %d:\n%s" % (PY_BREAK_LINE, _screen(w))
        w.key(ALT_X, delay=0.5)


def test_pdb_stops_in_a_folder_with_a_comma_and_is_not_sent_the_folder(tmp_path):
    """pdb reads a comma in the path as the start of a condition, so it is
    given the path from the script's folder, which has none."""
    _need("python3")
    sent = _tee_debugger(tmp_path, "python3")
    with _py_session(tmp_path, "a,b", sent) as w:
        _py_break_and_run(w)
        assert _wait_for(w, lambda: w.mark_line() == PY_BREAK_LINE,
                         START_TIMEOUT_S), \
            "pdb should stop on line %d:\n%s" % (PY_BREAK_LINE, _screen(w))
        assert "b p.py:%d" % PY_BREAK_LINE in _sent_lines(sent), \
            "\n".join(_sent_lines(sent))


def test_pdb_is_told_when_the_files_own_name_holds_a_comma(tmp_path):
    """No form of "b" can express a comma in the file's own name: the editor
    refuses the place and says so."""
    _need("python3")
    sent = _tee_debugger(tmp_path, "python3")
    with _py_session(tmp_path, "sub", sent, name="a,b.py") as w:
        _py_break_and_run(w)
        assert _wait_for(w, lambda: _refusal_said(tmp_path, "a,b.py"),
                         REFUSAL_SAID_S), \
            "the editor should say pdb cannot be told the file:\n%s" \
            % _screen(w)
        assert w.mark_line() != PY_BREAK_LINE
        assert _sent_lines(sent), "the stand-in saw nothing: the row is blind"
        assert not _place_command_sent(sent, "a,b"), \
            "no breakpoint command may name the refused file:\n%s" \
            % "\n".join(_sent_lines(sent))


def _separator_said(tmp_path):
    """Did the editor say a file name with ";;" in it was not sent?  The key
    that sets the breakpoint says it before the owner is asked."""
    try:
        said = (tmp_path / TRACE_FILE).read_text()
    except OSError:
        return False
    return "a file name with ;; in it" in said


def test_pdb_does_not_run_the_rest_of_a_folder_name_as_a_command(tmp_path):
    """pdb reads ";;" as the next command, so a folder "c;;d" would have the
    rest of the path run as Python in the program's own interpreter.  It is
    refused and said, and the session does not stop on the line (a control:
    the key that sets the breakpoint already refused it before the owner
    existed; the owner repeats it for a name that reaches a command by
    another way)."""
    _need("python3")
    with _py_session(tmp_path, "c;;d") as w:
        _py_break_and_run(w)
        assert _wait_for(w, lambda: _separator_said(tmp_path),
                         REFUSAL_SAID_S), \
            "the editor should say the name was not sent:\n%s" % _screen(w)
        assert w.mark_line() != PY_BREAK_LINE


def _legacy_session(tmp_path, backend, name):
    """A C source called @name under the stand-in for @backend."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text(
        "[Programming]\nDebugger : %d\n" % legacy.DEBUGGER_TYPE[backend])
    env = legacy._stub_env(tmp_path, backend)
    env["XWPE_STUB_SOURCE"] = name
    env.update(_trace_env(tmp_path))
    return WpeSession(str(tmp_path), C_PROG, filename=name, wait=1.5,
                      env_extra=env)


def _run_is_sent(tmp_path, backend):
    """Has the stand-in been told to run?"""
    return legacy.START_RUN_COMMAND[backend] in legacy._sent(tmp_path, backend)


# What a breakpoint on a line is sent, by the name's own spelling: the place
# of a refused entry must appear in none of these.
PLACE_COMMAND_RE = {
    "xdb": re.compile(r"^b .*:\d+$"),
    "sdb": re.compile(r"^(e .+|\d+ b)$"),
    "dbx": re.compile(r"^stop at .*:\d+$"),
}
LEGACY_REFUSED_ROWS = (("xdb", "a b.c"), ("sdb", "a b.c"), ("dbx", 'a"b.c'))


@pytest.mark.parametrize("backend,name", LEGACY_REFUSED_ROWS)
def test_a_legacy_debugger_is_not_sent_a_name_it_would_split(tmp_path, backend,
                                                             name):
    """xdb and sdb read a blank as the end of the name, dbx a quote: the
    editor says so, sends no breakpoint (and for sdb no "e file" either, which
    would put the breakpoint in sdb's current file) and still runs."""
    _need("gcc")
    with _legacy_session(tmp_path, backend, name) as w:
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _run_is_sent(tmp_path, backend),
                         START_TIMEOUT_S), \
            "%s should be told to run; it was sent %r:\n%s" \
            % (backend, legacy._sent(tmp_path, backend), _screen(w))
        sent = legacy._sent(tmp_path, backend)
        placed = [c for c in sent if PLACE_COMMAND_RE[backend].match(c)]
        assert not placed, \
            "%s must not be sent a place in %r; it was sent %r" \
            % (backend, name, placed)
        assert _wait_for(w, lambda: _refusal_said(tmp_path, name),
                         REFUSAL_SAID_S), \
            "the editor should say %s cannot be told %r:\n%s" \
            % (backend, name, _screen(w))
        w.key(ALT_X, delay=0.5)


F3 = "\033OR"                   # the File Manager
JDB_START_TIMEOUT_S = 25        # javac and the VM under jdb, before scaling
JDB_STUB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            "stubs", "jdb")
JDB_STUB_LOG = "jdb-stub.log"
# A program that waits for a line of input, so it is running while the
# breakpoint is set.
JDB_READ_PROG = (
    "import java.io.*;\n"
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        System.out.println(\"READY\");\n"
    "        BufferedReader in = new BufferedReader(\n"
    "            new InputStreamReader(System.in));\n"
    "        System.out.println(\"GOT:\" + in.readLine());\n"
    "        int x = 3;\n"
    "    }\n"
    "}\n"
)
JDB_READ_BREAK_LINE = 8
JDB_BLANK_SOURCE = "a b.java"       # the class a file with a blank would name
JDB_BLANK_TEXT = "// no class yet\nint v = 1;\n"   # so only the file's name is left to go by
JDB_BLANK_LINE = 2
JDB_NAMED_TEXT = "class Other {\n    int v = 1;\n}\n"


def _jdb_commands(tmp_path):
    """Every command the stand-in for jdb was sent."""
    try:
        text = (tmp_path / JDB_STUB_LOG).read_text()
    except OSError:
        return []
    return [l[4:] for l in text.splitlines() if l.startswith("CMD ")]


def _break_in_a_second_file_while_java_runs(tmp_path, text, said):
    """Set a breakpoint in "a b.java" with @text while P waits for its input,
    wait until @said holds, and return the "stop at" commands sent since."""
    _need("jdb", "javac")
    (tmp_path / JDB_BLANK_SOURCE).write_text(text)
    env = _trace_env(tmp_path)
    env.update({"PATH": JDB_STUB_DIR + ":" + os.environ.get("PATH", ""),
                "XWPE_STUB_REAL_JDB": __import__("shutil").which("jdb") or "",
                "XWPE_STUB_STALL": "no command starts with this"})
    with WpeSession(str(tmp_path), JDB_READ_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        _move_down(w, JDB_READ_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: any(line.startswith("xREADY")
                                        for line in w.display()),
                         JDB_START_TIMEOUT_S), \
            "the program should run and wait for its input:\n%s" % _screen(w)
        w.key(F3, delay=0.5)
        w.key(JDB_BLANK_SOURCE, delay=0.6)
        w.key("\r", delay=1.2)
        _move_down(w, JDB_BLANK_LINE - 1)
        w.key(CTRL_G, "b", delay=1.0)
        assert _wait_for(w, lambda: said(tmp_path), REFUSAL_SAID_S), \
            "the editor did not answer the breakpoint as it should:\n%s" \
            % _screen(w)
        return [c for c in _jdb_commands(tmp_path)
                if c.startswith("stop at ") and not c.startswith("stop at P:")]


def test_jdb_is_not_sent_a_class_a_blank_would_split_while_the_program_runs(
        tmp_path):
    """A breakpoint set in a file that names no class, and whose own name
    holds a blank, while the program runs, is refused with the sentence and
    no "stop at" is sent for it."""
    sent = _break_in_a_second_file_while_java_runs(
        tmp_path, JDB_BLANK_TEXT, lambda folder: _refusal_said(folder, "a b"))
    assert not sent, "jdb must not be sent a place in 'a b': %r" % sent


def test_jdb_is_sent_the_class_in_a_file_with_a_blank_in_its_name(tmp_path):
    """The class the file holds is what jdb is told, not the file's name."""
    place = "stop at Other:%d" % JDB_BLANK_LINE
    sent = _break_in_a_second_file_while_java_runs(
        tmp_path, JDB_NAMED_TEXT, lambda folder: place in _jdb_commands(folder))
    assert sent == [place], sent


# --- the contract with the real debuggers --------------------------------
# A small program prints the place the owner writes for a name; the real gdb
# (line and MI) and the real pdb are given that place and must put the
# breakpoint in that file.  A debugger whose reader changes fails here, not
# in a user's session.

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
SOURCE_DIR = os.path.dirname(TESTS_DIR)
PLACE_PROGRAM_SOURCES = ("tests/debpath_place.c", "we_debpath.c", "we_fmt.c", "we_fdloop.c")
CONTRACT_LINE = 3
CONTRACT_TIMEOUT_S = 60
# Names the owner writes in one of its forms: gdb must keep each whole.
CONTRACT_GDB_NAMES = ("p.c", "a b.c", 'q"x.c', "q'x.c", "a,b.c", "a:b.c",
                      "a if b.c", "-x.c", "a thread 1.c")
CONTRACT_GDB_REFUSED = ('a,"b.c', "q'a b.c")
# Folders pdb keeps whole as part of the path, and folders it cannot be told.
CONTRACT_PDB_FOLDERS = ("a b", "a:b", 'a"b', "a'b", "ab")
CONTRACT_PDB_REFUSED = ("a,b", "c;;d")
GDB_PROBE = "int main(void)\n{\n  volatile int x = 3;\n  return x;\n}\n"


def _run(argv, stdin=None, cwd=None):
    """Run a tool to completion through the harness's one door for tools:
    (exit status, what it printed, what it said as an error)."""
    if isinstance(stdin, str):
        stdin = stdin.encode()
    done = gui_owner.run_tool(argv, CONTRACT_TIMEOUT_S, input=stdin, cwd=cwd)
    return (done.returncode, _text_of(done.stdout), _text_of(done.stderr))


def _text_of(data):
    """@data as text, whatever a tool printed."""
    if isinstance(data, bytes):
        return data.decode("utf-8", "replace")
    return data or ""


@pytest.fixture
def place_program(tmp_path):
    """The helper that prints the owner's place, built from the sources."""
    _need("gcc")
    out = tmp_path / "debpath_place"
    cmd = ["gcc", "-std=gnu99", "-I" + SOURCE_DIR, "-o", str(out)]
    cmd += [os.path.join(SOURCE_DIR, s) for s in PLACE_PROGRAM_SOURCES]
    code, _, errors = _run(cmd)
    assert code == 0, errors
    return str(out)


def _owner_place(program, syntax, name, line=CONTRACT_LINE):
    """(place, None) as the owner writes it, or (None, sentence)."""
    code, out, _ = _run([program, syntax, name, str(line)])
    text = out.rstrip("\n")
    if code == 0:
        return text, None
    return None, text


def _c_escaped(name):
    """@name as the inside of a C string literal."""
    return name.replace("\\", "\\\\").replace('"', '\\"')


def _probe_program(tmp_path, name):
    """A program whose debug info says its source is called @name."""
    src = tmp_path / "probe.c"
    src.write_text('#line 1 "%s"\n%s' % (_c_escaped(name), GDB_PROBE))
    exe = tmp_path / "probe"
    code, _, errors = _run(["gcc", "-g", "-O0", "-o", str(exe), str(src)])
    assert code == 0, errors
    return str(exe)


def _gdb_run(args, stdin=None):
    """What gdb said, on both its outputs, to @args and @stdin."""
    _, out, errors = _run(["gdb", "-nx", "-q"] + args, stdin=stdin)
    return out + errors


@pytest.mark.parametrize("name", CONTRACT_GDB_NAMES)
def test_contract_gdb_line_keeps_the_place_whole(tmp_path, place_program,
                                                 name):
    """The place the owner writes for gdb's line interface sets a breakpoint
    on line 3 of the file called @name."""
    _need("gcc", "gdb")
    place, why = _owner_place(place_program, "gdb", name)
    assert place, "the owner should write a place for %r: %s" % (name, why)
    exe = _probe_program(tmp_path, name)
    said = _gdb_run(["-batch", "-ex", "b " + place, exe])
    assert re.search(r"Breakpoint 1 at 0x[0-9a-f]+: file .*, line %d\."
                     % CONTRACT_LINE, said), \
        "gdb should set the breakpoint from %r:\n%s" % (place, said)


@pytest.mark.parametrize("name", CONTRACT_GDB_NAMES)
def test_contract_gdb_mi_keeps_the_place_whole(tmp_path, place_program,
                                               name):
    """The place the owner writes for gdb over MI, inside the string of
    -break-insert, sets a breakpoint on line 3 of the file @name."""
    _need("gcc", "gdb")
    place, why = _owner_place(place_program, "gdbmi", name)
    assert place, "the owner should write a place for %r: %s" % (name, why)
    exe = _probe_program(tmp_path, name)
    said = _gdb_run(["--interpreter=mi2", exe],
                    '-break-insert "%s"\n-gdb-exit\n' % place)
    assert re.search(r'\^done,bkpt=.*line="%d"' % CONTRACT_LINE, said), \
        "gdb (MI) should set the breakpoint from %r:\n%s" % (place, said)


@pytest.mark.parametrize("name", CONTRACT_GDB_REFUSED)
def test_contract_gdb_names_the_owner_refuses_are_ones_gdb_would_split(
        tmp_path, place_program, name):
    """The owner refuses a name with no form gdb keeps whole, with a
    sentence naming it; gdb is not asked."""
    place, why = _owner_place(place_program, "gdb", name)
    assert place is None
    assert REFUSED_SAYING in why and why.endswith(name), why


@pytest.mark.parametrize("folder", CONTRACT_PDB_FOLDERS)
def test_contract_pdb_keeps_the_place_whole(tmp_path, place_program, folder):
    """The place the owner writes for pdb sets a breakpoint on line 4 of
    the file in @folder."""
    _need("python3")
    (tmp_path / folder).mkdir()
    prog = tmp_path / folder / "p.py"
    prog.write_text(PY_PROG)
    place, why = _owner_place(place_program, "pdb", str(prog),
                              PY_BREAK_LINE)
    assert place, "the owner should write a place for %r: %s" % (folder, why)
    _, out, errors = _run(["python3", "-m", "pdb", str(prog)],
                          stdin="b %s\nq\n" % place, cwd=str(tmp_path))
    said = out + errors
    assert re.search(r"Breakpoint 1 at .*p\.py:%d" % PY_BREAK_LINE, said), \
        "pdb should set the breakpoint from %r:\n%s" % (place, said)


@pytest.mark.parametrize("folder", CONTRACT_PDB_REFUSED)
def test_contract_pdb_refuses_a_path_it_would_split(tmp_path, place_program,
                                                    folder):
    """A comma or ";;" in the path has no form pdb keeps whole: the owner
    refuses it and says so."""
    place, why = _owner_place(place_program, "pdb", "/x/%s/p.py" % folder)
    assert place is None
    assert REFUSED_SAYING in why, why
