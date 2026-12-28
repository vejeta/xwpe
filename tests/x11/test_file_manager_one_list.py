"""One list at a time in a narrow File Manager (X11).

The terminal rows (tests/test_file_manager_one_list.py) carry the sizes and the keys.  This row holds that the
graphical display, made narrow, shows the list of files alone with the key of the tree named, and the tree
alone after that key.

The Wayland twin runs the body of this module (tests/wayland/test_file_manager_one_list.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_file_manager_one_list.py
"""
import pytest

import gui_owner
from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
SMALL = (260, 380)        # about 32 columns by 23 rows
ALT_F, ALT_T = "\033f", "\033t"


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


def _shown(dump):
    """What is under the menu bar."""
    return "\n".join(line for row, line in sorted(dump.screen.items()) if row > min(dump.screen))


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_narrow_file_manager_shows_one_list_and_goes_to_the_other(xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *SMALL, str(tmp_path / TRACE))
    gui_owner.hold_for(1.0, "the editor to lay its windows out for the new size")
    shown = _shown(ses.send([ALT_F, "m"], timeout=20))
    assert "Files:" in shown and "DirTree:" not in shown and "Alt-T:Tree" in shown, shown
    shown = _shown(ses.send([ALT_T], timeout=20))
    assert "DirTree:" in shown and "Files:" not in shown and "Alt-F:Files" in shown, shown
