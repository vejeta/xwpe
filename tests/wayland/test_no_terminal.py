"""File > Shell with no xterm under the native Wayland backend.

The rows are those of tests/x11/test_no_terminal.py, run here against this directory's native Wayland fixture,
so the two suites cannot drift.  Self-skips if the graphical harness is missing.
"""
import pytest
from conftest import run_x11_module
from host_tools import needs

run_x11_module(__name__, "test_no_terminal")


def _no_x_server(tmp_path):
    """A Wayland desktop with no Xwayland: xterm is there and has no display."""
    return {"DISPLAY": None, "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


@needs("xterm")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": _no_x_server, "XWPE_TEST_SOURCE": SEED}],  # noqa: F821
                         indirect=True)
def test_file_shell_without_an_x_server_says_what_is_missing(xwpe):
    """The box says why no terminal opens, and Return closes it."""
    xwpe.key("alt+f")
    xwpe.key("h")
    wait_for(lambda: ERROR_BOX in _trace(xwpe), "the box about the X server", WAIT_S,    # noqa: F821
             state_fn=lambda: _trace(xwpe)[-TRACE_TAIL:])                              # noqa: F821
    xwpe.key("Return")
    assert xwpe.proc.poll() is None
