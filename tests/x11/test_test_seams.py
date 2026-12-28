"""X11 and Wayland: the test seams are honoured only in a test run.

The terminal rows are in tests/test_test_seams.py; these are the same two
facts for the graphical editor, started on the suite's display:

  * With the guard a malformed fault stops the start: the editor ends with
    status 2 and the reason on its stderr, before it opens a window.
  * Without the guard a stray "grid:1" does nothing: the first grid is taken
    at the size the display gave.  With the guard the same value refuses the
    first grid take, so the pair is a real red and green and not an editor
    that never had the seam.

The same module runs under the native Wayland backend through
tests/wayland/test_test_seams.py.
"""
import os
import re

from conftest import launch_editor, wait_for

TRACE = "ui.trace"
TRACE_S = 20.0
ENDED_S = 20.0
EXIT_REFUSED = 2
SOURCE = "int main(void){return 0;}\n"
GUARD = "XWPE_TEST_SEAMS"
FAULT = "XWPE_TEST_FAULT"
IGNORED_FAULT = "test seams off: XWPE_TEST_FAULT ignored"
TAKEN_GRID = re.compile(r"grid (\d+)x(\d+) taken")
KEPT_NOTICE = "grid notice Not Enough Memory"
FALLBACK_GRID = "grid 80x24 taken"
FIRST_TAKE_FAULT = "grid:1"


def _trace(tmp_path):
    try:
        with open(os.path.join(str(tmp_path), TRACE)) as fh:
            return fh.read()
    except OSError:
        return ""


def _start(xserver, gui_owner, tmp_path, request, extra_env):
    """Start the graphical editor with the row's own variables."""
    src = tmp_path / "t.c"
    src.write_text(SOURCE)
    env = {"XWPE_UI_TRACE": os.path.join(str(tmp_path), TRACE)}
    env.update(extra_env)
    return launch_editor(gui_owner, tmp_path, request, [str(src)], env)


# @scenario SC-test-seams-01
def test_a_malformed_fault_stops_the_graphical_start(
        xserver, gui_owner, tmp_path, request):
    """The graphical editor leaves before it opens a display: status 2 and
    the line on its log."""
    owned = _start(xserver, gui_owner, tmp_path, request, {FAULT: "grid:x"})
    owned.expect_exit(EXIT_REFUSED)
    wait_for(lambda: not owned.running(), "the refused editor to end", ENDED_S,
             state_fn=owned.log_text)
    assert owned.proc.poll() == EXIT_REFUSED, owned.proc.poll()
    assert "%s 'grid:x'" % FAULT in owned.log_text(), owned.log_text()
    assert "the count after ':'" in owned.log_text(), owned.log_text()
    assert not TAKEN_GRID.search(_trace(tmp_path)), _trace(tmp_path)


# @scenario SC-test-seams-02
def test_a_stray_grid_fault_without_the_guard_takes_the_grid(
        xserver, gui_owner, tmp_path, request):
    owned = _start(xserver, gui_owner, tmp_path, request,
                   {GUARD: None, FAULT: FIRST_TAKE_FAULT})
    wait_for(lambda: TAKEN_GRID.search(_trace(tmp_path)),
             "the first grid to be taken", TRACE_S,
             state_fn=lambda: _trace(tmp_path))
    assert IGNORED_FAULT in _trace(tmp_path), _trace(tmp_path)
    assert KEPT_NOTICE not in _trace(tmp_path), _trace(tmp_path)
    assert FALLBACK_GRID not in _trace(tmp_path), _trace(tmp_path)
    assert owned.running()


# @scenario SC-test-seams-02
def test_the_same_grid_fault_with_the_guard_refuses_the_first_take(
        xserver, gui_owner, tmp_path, request):
    owned = _start(xserver, gui_owner, tmp_path, request,
                   {FAULT: FIRST_TAKE_FAULT})
    wait_for(lambda: TAKEN_GRID.search(_trace(tmp_path)),
             "the first grid to be taken", TRACE_S,
             state_fn=lambda: _trace(tmp_path))
    assert TAKEN_GRID.search(_trace(tmp_path)).group(0) == FALLBACK_GRID, \
        "the first take was not refused:\n" + _trace(tmp_path)
    wait_for(lambda: KEPT_NOTICE in _trace(tmp_path),
             "the refused start to be said", TRACE_S,
             state_fn=lambda: _trace(tmp_path))
    assert owned.running()
