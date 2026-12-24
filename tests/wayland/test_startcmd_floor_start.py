"""Wayland: an editor that STARTS in a window under the least grid offers no Run it.

The editor never saw a change of size here: its first window already holds fewer cells than the least grid.
The frame hands the grid's owner the cells the window really has at the start as at a resize, so the question
that offers to run a folder's command knows the screen is cut and Alt-R starts nothing.  The window that
changes size is in tests/wayland/test_startcmd_floor.py.  An X11 editor asks for a window of the least grid at
the least and hands the grid owner the pixels of the window the server gave it (WpeXTakeGrid), by the same
function as at a resize.
"""
import os
import re
import stat

import gui_owner as owner_api
from conftest import XWPE_BIN, WINDOW_S, wait_for
from display_state import Door

TRACE = "ui.trace"
SOURCE = "int main(void){return 0;}\n"
# The output and the editor's own window: 150 x 400 pixels, 18 columns, under the least grid.
OUTPUT_W, OUTPUT_H = 150, 400
X_SCREEN = "1024x768x24"
ASK_S = 20.0
QUIET = "a second of silence is over"

FAKE = '''#!/bin/sh
touch "%(marker)s"
exit 1
'''


def _trace(tmp_path):
    try:
        return (tmp_path / TRACE).read_text()
    except OSError:
        return ""


def _keys_taken(tmp_path):
    """How many keys the editor has taken from its window so far, by its own count."""
    counts = re.findall(r"wl keys added=\d+ taken=(\d+)", _trace(tmp_path))
    return int(counts[-1]) if counts else 0


# @scenario SC-compile-28
def test_an_editor_started_under_the_floor_offers_no_run_it_and_alt_r_starts_nothing(gui_owner, tmp_path, request):
    fake = tmp_path / "fake-cc"
    fake.write_text(FAKE % {"marker": tmp_path / "ran-fake"})
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    (tmp_path / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc\n")
    src = tmp_path / "t.c"
    src.write_text(SOURCE)
    x_display = owner_api.start_x_server(gui_owner, request, str(tmp_path), X_SCREEN)
    compositor = owner_api.start_compositor(gui_owner, request, x_display, str(tmp_path), OUTPUT_W, OUTPUT_H)
    owned = owner_api.Editor.start(
        gui_owner, XWPE_BIN, [str(src)], "wayland", compositor, str(tmp_path), str(tmp_path),
        extra_env={"XWPE_UI_TRACE": str(tmp_path / TRACE), "XDG_STATE_HOME": "",
                   "XWPE_WL_WIDTH": str(OUTPUT_W), "XWPE_WL_HEIGHT": str(OUTPUT_H),
                   "XWPE_WL_DUMP": str(tmp_path / "frame.ppm")},
        label=request.node.nodeid, request=request)
    wait_for(lambda: os.path.exists(str(tmp_path / "frame.ppm")), "the editor's first frame", WINDOW_S,
             state_fn=owned.log_text)
    door = Door(gui_owner, x_display, wayland=True)
    window = door.weston_window()
    door.focus(window)
    door.key("F9", window=window)
    wait_for(lambda: "startcmd ask build/C" in _trace(tmp_path), "the question", ASK_S,
             state_fn=lambda: _trace(tmp_path))
    wait_for(lambda: QUIET in _trace(tmp_path).rpartition("startcmd ask build/C")[2],
             "the box to be drawn and its first second to pass", ASK_S, state_fn=lambda: _trace(tmp_path))
    taken_before = _keys_taken(tmp_path)
    door.key("alt+r", window=window)
    wait_for(lambda: _keys_taken(tmp_path) > taken_before, "the key to be read", ASK_S,
             state_fn=lambda: _trace(tmp_path))
    assert not os.path.exists(str(tmp_path / "ran-fake")), \
        "Alt-R ran a command nobody could read:\n" + _trace(tmp_path)[-600:]
    assert "startcmd answer build/C run" not in _trace(tmp_path)
    assert owned.proc.poll() is None
