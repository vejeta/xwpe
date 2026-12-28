"""A File Manager on very few rows stays inside its frame (X11).

The terminal rows (tests/test_file_manager_low.py) carry the sizes.  This row holds that the graphical display,
made a few rows high, draws the manager's names above the status row, which keeps its keys.

The Wayland twin runs the body of this module (tests/wayland/test_file_manager_low.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_file_manager_low.py
"""
import pytest

import gui_owner
from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
LOW = (640, 130)          # about 80 columns by 8 rows
ALT_F = "\033f"
NAME = "aaa_first.c"


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


@pytest.fixture
def folder_file(tmp_path):
    """A file whose name the list has first: written before the editor starts."""
    (tmp_path / NAME).write_text("int x;\n")


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_low_file_manager_leaves_the_status_row(folder_file, xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *LOW, str(tmp_path / TRACE))
    gui_owner.hold_for(1.0, "the editor to lay its windows out for the new size")
    screen = ses.send([ALT_F, "m"], timeout=20).screen
    rows = [screen[n] for n in sorted(screen)]
    assert any(NAME[:6] in row for row in rows[1:-1]), "no name in the list:\n" + "\n".join(rows)
    status = rows[-1]
    assert "F1" in status and NAME[:3] not in status, "over the status row:\n" + "\n".join(rows)
