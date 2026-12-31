"""A command too long for dbx is said and the start goes on, on X11.

dbx keeps the 255-byte command line it always had.  A breakpoint set on a
source whose name makes the command longer than that is not sent to it: the
start used to end there with nothing said, and dbx was never told to run.
The terminal row (tests/test_legacy_debuggers.py) reads the status row; this
one reads what dbx was given, since it is the same decision reached through
the graphical editor's start (a helper script reading a named pipe).  The
debugger is the stub tests/stubs/legacy/legacy-debugger under the name dbx.
The Wayland twin runs this same body.
"""
import atexit
import os
import shutil
import sys
import tempfile

import pytest
from host_tools import needs

from conftest import _sleep
from gui_owner import holds_within

STUB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "stubs",
                    "legacy", "legacy-debugger")
STUB_DIR = tempfile.mkdtemp(prefix="xwpe-dbx-stub-")
atexit.register(shutil.rmtree, STUB_DIR, True)
STUB_LOG = os.path.join(STUB_DIR, "dbx.log")
LONG_NAME = "d" * 250 + ".c"       # `stop at "<name>":8` is over 255 bytes
SOURCE = (
    "#include <stdio.h>\n"
    "int sq(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  int y = sq(x);\n"
    '  printf("OUTMARK %d\\n", y);\n'
    "  return 0;\n"
    "}\n")
BREAK_LINE = 8
DBX_TYPE = 2               # the options file's number for dbx
DEBUGGER_TYPE = {"sdb": 1, "dbx": 2, "xdb": 3}
BACKENDS = tuple(DEBUGGER_TYPE)
RUN_WAIT_S = 40            # a build, the debugger's start and its first lines
SETTLE_S = 1.5


def _install_stub():
    with open(STUB) as fh:
        body = fh.read().split("\n", 1)[1]
    for name in BACKENDS:
        path = os.path.join(STUB_DIR, name)
        with open(path, "w") as fh:
            fh.write("#!%s\n%s" % (sys.executable, body))
        os.chmod(path, 0o755)


_install_stub()
SESSION = {
    "XWPE_TEST_FILE": LONG_NAME,
    "XWPE_TEST_SOURCE": SOURCE,
    "PATH": STUB_DIR + ":" + os.environ.get("PATH", ""),
    "XWPE_STUB_LOG": STUB_LOG,
    "XWPE_STUB_RELEASE": os.path.join(STUB_DIR, "dbx.release"),
    "XWPE_STUB_SOURCE": LONG_NAME,
}


@pytest.fixture
def dbx_chosen(tmp_path):
    """The options file that makes dbx the debugger, written before the
    editor starts (the editor's home is tmp_path)."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Programming]\nDebugger : %d\n" % DBX_TYPE)
    try:
        os.remove(STUB_LOG)
    except OSError:
        pass


def _commands():
    try:
        with open(STUB_LOG) as fh:
            return [l[4:].strip() for l in fh if l.startswith("CMD ")]
    except OSError:
        return []


def _wait(predicate, timeout, event="the debugger stand-in to log the command the row asserts"):
    """True once @predicate holds, False when @timeout (scaled by the owner)
    runs out; the row asserts the state with its own message.  @event names
    what the wait is for, for the owner's timeout message."""
    return holds_within(predicate, event, timeout, poll=0.2)


# @scenario SC-debug-135
@needs("gcc")
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_dbx_is_run_after_a_breakpoint_too_long_to_send(dbx_chosen, xwpe):
    """Ctrl-G R with a breakpoint on line 8 of a source named 252 bytes:
    dbx is not sent the breakpoint (the command is over 255 bytes) and is
    told to run.  The start used to end after the refusal with dbx never
    told to run.

    Limit: the stub proves xwpe's half of the protocol, not a real dbx."""
    _sleep(SETTLE_S)
    for _ in range(BREAK_LINE - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "run" in [c.split(" < ")[0] for c in _commands()],
                 RUN_WAIT_S), \
        "dbx was never told to run; it was sent %r" % (_commands(),)
    _sleep(SETTLE_S)
    assert not any(c.startswith("stop at ") for c in _commands()), \
        "the command that does not fit was sent: %r" % (_commands(),)
    assert xwpe.proc.poll() is None, "xwpe died on the refusal"


# ---- the Stack window and Finish function under sdb, dbx and xdb
#
# The name fits the 255-byte command of dbx, so the breakpoint is sent and
# the program stops, and it is wider than the Stack window, so the frame's
# row wraps.
WRAPPING_NAME = "d" * 238 + ".c"
TRACE = "ui.trace"
STACK_ASKED = {"sdb": "t", "dbx": "where", "xdb": "t"}
STOP_WAIT_S = 20


def _backend_env(backend):
    """The editor's environment for a session under @backend's stand-in."""
    return {
        "XWPE_TEST_FILE": WRAPPING_NAME,
        "XWPE_TEST_SOURCE": SOURCE,
        "PATH": STUB_DIR + ":" + os.environ.get("PATH", ""),
        "XWPE_STUB_LOG": os.path.join(STUB_DIR, backend + ".log"),
        "XWPE_STUB_RELEASE": os.path.join(STUB_DIR, backend + ".release"),
        "XWPE_STUB_SOURCE": WRAPPING_NAME,
        "XWPE_UI_TRACE": TRACE,
    }


BACKEND_SESSIONS = [(backend, _backend_env(backend)) for backend in BACKENDS]


@pytest.fixture
def chosen(request, tmp_path):
    """The options file that makes the parameter's backend the debugger,
    written before the editor starts."""
    backend = request.node.callspec.params["backend"]
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text(
        "[Programming]\nDebugger : %d\n" % DEBUGGER_TYPE[backend])
    try:
        os.remove(os.path.join(STUB_DIR, backend + ".log"))
    except OSError:
        pass


def _sent(backend):
    """The commands the stand-in of @backend was sent, redirect stripped."""
    try:
        with open(os.path.join(STUB_DIR, backend + ".log")) as fh:
            return [l[4:].split(" > ")[0].strip() for l in fh
                    if l.startswith("CMD ")]
    except OSError:
        return []


def _traced(xwpe):
    """The lines of the editor's UI trace, in order."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path) as fh:
            return [line.rstrip("\n") for line in fh]
    except OSError:
        return []


def _stopped_on_the_break_line(backend, xwpe):
    """Breakpoint on BREAK_LINE, Ctrl-G R, and wait for the stop's trace."""
    assert _wait(lambda: any(t.startswith("grid ") for t in _traced(xwpe)),
                 STOP_WAIT_S), "the editor never took its grid: %r" \
        % (_traced(xwpe),)
    for _ in range(BREAK_LINE - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    stop = "stop shown line %d" % BREAK_LINE
    assert _wait(lambda: stop in _traced(xwpe), STOP_WAIT_S), \
        "%s never stopped on line %d; it was sent %r, trace %r" \
        % (backend, BREAK_LINE, _sent(backend), _traced(xwpe))


FOLLOWED = "source shown line %d" % BREAK_LINE
NO_FINISH_WORDS = "debugger said %s has no Finish function command"


# @scenario SC-debug-33
@needs("gcc")
@pytest.mark.parametrize("backend,xwpe", BACKEND_SESSIONS, indirect=["xwpe"],
                         ids=BACKENDS)
def test_enter_follows_a_frame_whose_path_wraps_over_several_lines(
        backend, chosen, xwpe):
    """Ctrl-G K lists the frame, whose file name is wider than the Stack
    window, and Enter on it shows the frame's line in its file."""
    _stopped_on_the_break_line(backend, xwpe)
    xwpe.key("ctrl+g", "k", delay=0.8)
    assert _wait(lambda: STACK_ASKED[backend] in _sent(backend)[-1:],
                 STOP_WAIT_S), \
        "%s should be asked for the stack; it was sent %r" \
        % (backend, _sent(backend))
    xwpe.key("Return", delay=0.8)
    assert _wait(lambda: FOLLOWED in _traced(xwpe), STOP_WAIT_S), \
        "Enter should show line %d of the frame's file: %r" \
        % (BREAK_LINE, [t for t in _traced(xwpe) if "shown" in t])


# @scenario SC-debug-13
@needs("gcc")
@pytest.mark.parametrize("backend,xwpe",
                         [each for each in BACKEND_SESSIONS if each[0] != "dbx"],
                         indirect=["xwpe"],
                         ids=[name for name in BACKENDS if name != "dbx"])
def test_finish_says_the_debugger_has_no_such_command(backend, chosen, xwpe):
    """Finish function (Ctrl-G F) under sdb and xdb says that the debugger has
    no such command, and nothing is sent to it; dbx has "return"."""
    _stopped_on_the_break_line(backend, xwpe)
    before = len(_sent(backend))
    xwpe.key("ctrl+g", "f", delay=0.8)
    words = NO_FINISH_WORDS % backend
    assert _wait(lambda: words in _traced(xwpe), STOP_WAIT_S), \
        "the editor should say %r; it said %r" \
        % (words, [t for t in _traced(xwpe) if "said" in t])
    assert len(_sent(backend)) == before, _sent(backend)[before:]


# The breakpoint rows run under dbx alone: what the editor does with a
# breakpoint changed while the program runs, or refused, is one code under
# sdb, dbx and xdb and under the three displays.  What a display adds is the
# key that reaches it (Ctrl-G chords) and the row that says it, and both are
# read here through the trace.  The watch rows have no display path of their
# own: the list and its window are drawn by the owner every window uses.
LATER_LINE = 9                 # where the stand-in's program is when paused
ARMED_LINE = 11
RUNNING_SESSIONS = [("dbx", dict(_backend_env("dbx"),
                                 XWPE_STUB_CONTINUE_RUNS_ON="1",
                                 XWPE_STUB_INTERRUPT_AT=str(LATER_LINE)))]
REFUSING_SESSIONS = [("dbx", dict(_backend_env("dbx"),
                                  XWPE_STUB_REFUSE_LINE=str(ARMED_LINE)))]


def _move_to_the_armed_line(xwpe):
    for _ in range(ARMED_LINE - BREAK_LINE):
        xwpe.key("Down", delay=0.1)


# @scenario SC-debug-07
@needs("gcc")
@pytest.mark.parametrize("backend,xwpe", RUNNING_SESSIONS,
                         indirect=["xwpe"], ids=["dbx"])
def test_a_breakpoint_removed_while_running_is_told_at_the_next_stop(
        backend, chosen, xwpe):
    """A line unmarked while the program runs is told to the debugger at the
    next stop (Pause here), not before."""
    _stopped_on_the_break_line(backend, xwpe)
    _move_to_the_armed_line(xwpe)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "cont" in _sent(backend), STOP_WAIT_S), \
        "dbx should be told to go on: %r" % (_sent(backend),)
    before = len(_sent(backend))
    xwpe.key("ctrl+g", "b", delay=0.8)
    assert len(_sent(backend)) == before, \
        "nothing should be sent to the busy dbx: %r" % (_sent(backend)[before:],)
    xwpe.key("ctrl+g", "i", delay=0.6)
    stop = "stop shown line %d" % LATER_LINE
    assert _wait(lambda: stop in _traced(xwpe), STOP_WAIT_S), \
        "Pause should stop on line %d: %r" % (LATER_LINE, _traced(xwpe)[-5:])
    assert _wait(lambda: "delete 2" in _sent(backend)[before:], STOP_WAIT_S), \
        "the stop should tell dbx to drop the breakpoint: %r" \
        % (_sent(backend)[before:],)


# @scenario SC-debug-07
@needs("gcc")
@pytest.mark.parametrize("backend,xwpe", REFUSING_SESSIONS,
                         indirect=["xwpe"], ids=["dbx"])
def test_a_refused_breakpoint_says_why(backend, chosen, xwpe):
    """dbx refuses a breakpoint at a stop: the row says the line is not set
    and gives dbx's words."""
    _stopped_on_the_break_line(backend, xwpe)
    _move_to_the_armed_line(xwpe)
    xwpe.key("ctrl+g", "b", delay=0.8)
    words = "breakpoint said Breakpoint at line %d not set: no code at line %d" \
        % (ARMED_LINE, ARMED_LINE)
    assert _wait(lambda: words in _traced(xwpe), STOP_WAIT_S), \
        "the editor should say %r; it said %r" \
        % (words, [t for t in _traced(xwpe) if "said" in t])
