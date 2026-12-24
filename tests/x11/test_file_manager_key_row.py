"""The File Manager's key row on a window of 15 rows is drawn by the graphical display too (X11).

The terminal rows (tests/test_file_manager_key_row.py) carry the sizes.  This row holds that the same window,
drawn by the graphical display after the window was made small, names its keys: Esc:Cancel and the window's
own Alt-E:Exec, on the last row inside the frame, where a screen of 17 rows or fewer had no key row.

The Wayland twin runs the body of this module (tests/wayland/test_file_manager_key_row.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_file_manager_key_row.py
"""
import pytest

from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
SMALL = (420, 250)        # about 52 columns by 15 rows
ALT_F = "\033f"
WORDS = ("Esc:Cancel", "Alt-E:Exec")


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_execute_on_a_window_of_fifteen_rows_names_its_keys(xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *SMALL, str(tmp_path / TRACE))
    dump = ses.send([ALT_F, "e"], timeout=20)
    text = "\n".join(dump.screen.values())
    assert "Directory:" in text, "the Execute window is not on the screen:\n" + text
    for word in WORDS:
        assert word in text, "%s is not in the key row:\n%s" % (word, text)
