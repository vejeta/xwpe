"""The start question of a gdb start in a short window, on X11.

A window of 80 columns and 16 rows, started with -geometry on a bare display:
the question's frame, text and buttons have their rows first, so Alt-U and
Escape answer it.  The rows start their own display, so they are not run
under the Wayland compositor; the terminal rows for the short screens are in
tests/test_startplan_gdb_apart.py.
"""
import pytest
from host_tools import needs

from conftest import launch_editor
from test_grid import SOURCE, TRACE, _session, bare_display  # noqa: F401  (a fixture)
from test_startplan_debug import _wait

SHORT_GEOMETRY = "80x16"       # columns and rows of a short window
SHORT_TRACE_S = 40.0


def _read(tmp_path):
    """The editor's trace, or "" before it exists."""
    try:
        return (tmp_path / TRACE).read_text()
    except OSError:
        return ""


# @scenario SC-debug-116
@needs("gcc", "gdb")
@pytest.mark.parametrize("answer", ["alt+u", "Escape"])
def test_the_start_question_on_a_short_window_keeps_its_buttons(
        gui_owner, bare_display, tmp_path, request, answer):
    """A window of 80 columns and 16 rows: the question's frame, text and
    buttons have their rows first, so Alt-U and Escape answer it."""
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "t.c").write_text(SOURCE)
    (tmp_path / "sub" / "t.e-gdb.py").write_text("open(%r, 'w').close()\n" % str(tmp_path / "ran"))
    (tmp_path / ".gdbinit").write_text("set auto-load safe-path /\n")
    (tmp_path / ".Xdefaults").write_text("xwpe.altMask: mod1\n")
    env = {"XWPE_UI_TRACE": str(tmp_path / TRACE), "XWPE_LSP_NO_EAGER": "1"}
    owned = launch_editor(gui_owner, tmp_path, request,
                          ["-geometry", SHORT_GEOMETRY, str(tmp_path / "sub" / "t.c")], env)
    session = _session(owned, tmp_path)
    session.key("ctrl+g", "r", delay=0.6)
    assert _wait(lambda: "startcmd ask debug/gdb" in _read(tmp_path), SHORT_TRACE_S), \
        _read(tmp_path)
    session.key(answer, delay=0.6)
    taken = "cancel" if answer == "Escape" else "own"
    assert _wait(lambda: "startcmd answer debug/gdb %s" % taken in _read(tmp_path),
                 SHORT_TRACE_S), _read(tmp_path)
    assert not (tmp_path / "ran").exists(), "the script ran without Run it"
