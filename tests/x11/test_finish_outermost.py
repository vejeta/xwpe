"""Finish function in main says there is no caller, under gdb (X11).

gdb's line interface and its machine interface both stopped in main, and
Ctrl-G F there sent "finish" at once: the program ran on into the C library
and the editor said nothing.  It asks for the frames first now, and says
"Finish function: not meaningful in the outermost frame." as the other
debuggers do.  The editor's words are read from the trace line "finish
said ...".  The terminal rows are in tests/test_debugger_integration.py;
the Wayland twin (tests/wayland/test_finish_outermost.py) runs this body.
"""
import os

import pytest
from host_tools import needs

from gui_owner import holds_within

TRACE = "ui.trace"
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
    '  printf("%d\\n", y);\n'
    "  return 0;\n"
    "}\n")
BREAK_LINE = 8
IN_SQ_LINE = 4                    # return v * v;
CALL_LINE = 9                     # int y = sq(x);
STOP_WAIT_S = 40
SAID = "finish said Finish function: not meaningful in the outermost frame."
SESSIONS = [
    {"XWPE_TEST_SOURCE": SOURCE, "XWPE_UI_TRACE": TRACE,
     "XWPE_GDB_INTERFACE": interface}
    for interface in ("cli", "mi")
]


def _traced(xwpe):
    """The lines of the editor's UI trace, in order."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path) as fh:
            return [line.rstrip("\n") for line in fh]
    except OSError:
        return []


def _wait(predicate, event):
    return holds_within(predicate, event, STOP_WAIT_S, poll=0.2)


# @scenario SC-debug-34
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", SESSIONS, indirect=True, ids=["cli", "mi"])
def test_finish_in_main_says_there_is_no_caller(xwpe):
    """Stopped on a line of main, Ctrl-G F says the frame is the outermost
    one and the session stays stopped there."""
    for _ in range(BREAK_LINE - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    stop = "stop shown line %d" % BREAK_LINE
    assert _wait(lambda: stop in _traced(xwpe), "gdb to stop in main"), \
        "gdb never stopped on line %d: %r" % (BREAK_LINE, _traced(xwpe))
    xwpe.key("ctrl+g", "f", delay=0.8)
    assert _wait(lambda: SAID in _traced(xwpe),
                 "the editor to say Finish has no caller"), \
        "the editor should say the frame is the outermost one: %r" \
        % ([t for t in _traced(xwpe) if "said" in t],)
    assert _traced(xwpe).count(stop) == 1, \
        "the session should stay stopped on line %d" % BREAK_LINE


# @scenario SC-debug-34
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", SESSIONS[:1], indirect=True, ids=["cli"])
def test_finish_in_a_called_function_marks_the_caller(xwpe):
    """Stopped in sq, Ctrl-G F runs it to its end and the stop shown is the
    caller's line."""
    for _ in range(IN_SQ_LINE - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    stop = "stop shown line %d" % IN_SQ_LINE
    assert _wait(lambda: stop in _traced(xwpe), "gdb to stop in sq"), \
        "gdb never stopped on line %d: %r" % (IN_SQ_LINE, _traced(xwpe))
    xwpe.key("ctrl+g", "f", delay=0.8)
    caller = "stop shown line %d" % CALL_LINE
    assert _wait(lambda: caller in _traced(xwpe), "the caller to be marked"), \
        "Finish should mark line %d: %r" \
        % (CALL_LINE, [t for t in _traced(xwpe) if t.startswith("stop ")])
