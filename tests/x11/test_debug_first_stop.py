"""A session's first stop and the text it debugs, on X11.

One row for each point; the logic is shared with the terminal, and the
terminal rows (tests/test_debugger_integration.py) hold every combination.

- pdb stands on the script's first statement when it starts: a breakpoint
  there, or a step as the first key, is the stop (S1).
- Rust under gdb stops at the start of main with no breakpoint (S8).
- Run saves the window before an adapter session reads the file (S2).

The editor's words are read from the trace line "stop shown line N".  The
Wayland twin (tests/wayland/test_debug_first_stop.py) runs this body.
"""
import os

import pytest
from host_tools import needs

from gui_owner import holds_within

TRACE = "ui.trace"
START_WAIT_S = 60
PY_SOURCE = "x = 3\ny = 4\nprint(x + y)\n"
RS_SOURCE = (
    "fn sq(v: i32) -> i32 {\n"
    "    let r = v * v;\n"
    "    r\n"
    "}\n"
    "fn main() {\n"
    "    let x = 3;\n"
    "    let y = sq(x);\n"
    "    println!(\"END {}\", y);\n"
    "}\n")
RS_MAIN_LINE = 6
UNSAVED_TEXT = "zz "
HEADER_TEXT = ("static inline int twice(int v)\n"
               "{\n"
               "    int r = v * 2;\n"
               "    return r;\n"
               "}\n")
HEADER_BREAK_LINE = 3
HEADER_MAIN = ("#include \"twice.h\"\n"
               "int main(void)\n"
               "{\n"
               "    return twice(3) != 6;\n"
               "}\n")
HEADER = {"XWPE_TEST_SOURCE": HEADER_MAIN, "XWPE_UI_TRACE": TRACE}
PDB = {"XWPE_TEST_FILE": "p.py", "XWPE_TEST_SOURCE": PY_SOURCE,
       "XWPE_UI_TRACE": TRACE}
RUST = {"XWPE_TEST_FILE": "main.rs", "XWPE_TEST_SOURCE": RS_SOURCE,
        "XWPE_UI_TRACE": TRACE, "XWPE_DAP_ADAPTER": "gdb"}


def _traced(xwpe):
    """The lines of the editor's UI trace, in order."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path) as fh:
            return [line.rstrip("\n") for line in fh]
    except OSError:
        return []


def _wait(predicate, event):
    return holds_within(predicate, event, START_WAIT_S, poll=0.2)


def _stop_shown_on(xwpe, line):
    return "stop shown line %d" % line in _traced(xwpe)


# @scenario SC-debug-30
@needs("python3")
@pytest.mark.parametrize("xwpe", [PDB], indirect=True)
def test_pdb_stops_on_its_first_statement_for_a_breakpoint(xwpe):
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: _stop_shown_on(xwpe, 1), "pdb to stop on line 1"), \
        "pdb should stop on its first statement: %r" % (_traced(xwpe),)


# @scenario SC-debug-30
@needs("python3")
@pytest.mark.parametrize("xwpe", [PDB], indirect=True)
def test_pdb_stops_on_its_first_statement_for_a_step(xwpe):
    xwpe.key("F8", delay=0.6)
    assert _wait(lambda: _stop_shown_on(xwpe, 1), "pdb to stop on line 1"), \
        "a step as the first key should stop on line 1: %r" % (_traced(xwpe),)


# @scenario SC-debug-05
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [HEADER], indirect=True)
def test_gdb_stops_at_a_breakpoint_set_in_a_header(xwpe):
    """A breakpoint on a line of a static inline function in a header."""
    with open(os.path.join(os.path.dirname(xwpe.srcfile), "twice.h"), "w") as fh:
        fh.write(HEADER_TEXT)
    xwpe.key("F3", delay=1.0)
    xwpe.type("twice.h", delay=0.5)
    xwpe.key("Return", delay=1.0)
    xwpe.key(*["Down"] * (HEADER_BREAK_LINE - 1), delay=0.2)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: _stop_shown_on(xwpe, HEADER_BREAK_LINE),
                 "gdb to stop in the header"), \
        "Run should stop in twice.h: %r" % (_traced(xwpe),)


# @scenario SC-debug-01
@needs("rustc", "gdb")
@pytest.mark.parametrize("xwpe", [RUST], indirect=True)
def test_rust_with_no_breakpoint_stops_at_the_start_of_main(xwpe):
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: _stop_shown_on(xwpe, RS_MAIN_LINE),
                 "gdb to stop at the start of main"), \
        "Run should stop at the start of main: %r" % (_traced(xwpe),)


# @scenario SC-debug-33
@needs("rustc", "gdb")
@pytest.mark.parametrize("xwpe", [RUST], indirect=True)
def test_run_saves_the_window_before_a_rust_session_reads_it(xwpe):
    xwpe.type(UNSAVED_TEXT)
    xwpe.key("ctrl+g", "r", delay=0.6)

    def saved():
        with open(xwpe.srcfile) as fh:
            return fh.read().startswith(UNSAVED_TEXT)

    assert _wait(saved, "the typed text to be saved"), \
        "Run should save the window first"
