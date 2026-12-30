"""X11 and Wayland: File > Shell on a machine with no xterm says so.

The graphical editors run File > Shell, an executed file and a script in a
window of the xterm program.  Where it is not installed the user reads that in
a box, instead of seeing nothing happen.  The native Wayland backend runs the
same rows through tests/wayland/test_no_terminal.py.
"""
import pytest
from build_config import requires_gui
from conftest import wait_for

SEED = "int main(void){return 0;}\n"
WAIT_S = 30
ERROR_BOX = " an error box"       # the trace's line of a box of e_error, at whatever depth
TRACE_TAIL = 1500


def _no_programs(tmp_path):
    """An editor whose PATH holds no program, and its own trace."""
    empty = tmp_path / "nothing"
    empty.mkdir()
    return {"PATH": str(empty), "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


def _trace(session):
    with open(session.ui_trace, encoding="utf-8", errors="replace") as fh:
        return fh.read()


# @scenario SC-no-terminal-x11-01
@requires_gui()
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": _no_programs, "XWPE_TEST_SOURCE": SEED}], indirect=True)
def test_file_shell_without_xterm_says_what_is_missing(xwpe):
    """A box opens, and Return closes it: the editor is there as before."""
    xwpe.key("alt+f")
    xwpe.key("h")
    wait_for(lambda: ERROR_BOX in _trace(xwpe), "the box about the missing program", WAIT_S,
             state_fn=lambda: _trace(xwpe)[-TRACE_TAIL:])
    xwpe.key("Return")
    assert xwpe.proc.poll() is None
