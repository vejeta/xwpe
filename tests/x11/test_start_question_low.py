"""The question about a folder's command keeps its answers in a low window (X11).

The terminal rows (tests/test_start_question_low.py) carry the sizes.  This row holds that the graphical display,
its window made a few rows high with the question open, draws every answer the box offers on a row of the screen.

The Wayland twin runs the body of this module (tests/wayland/test_start_question_low.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_start_question_low.py
"""
import pytest

import gui_owner
from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
LOW = (640, 150)          # about 80 columns by 9 rows
CTRL_F9, PAGE_UP, PAGE_DOWN = "\033[20;5~", "\033[5~", "\033[6~"
MOST_PAGES = 8


def _resize(xwpe, width, height, trace):
    """The resize request of this backend's own door; on X11 the editor's grid must follow."""
    if hasattr(xwpe, "wid"):
        xwpe.door.resize(xwpe.wid, width, height)
        return
    from resize_owner import resize_window
    resize_window(xwpe, width, height, trace)


def _words(dump):
    return "\n".join(dump.screen.values())


@pytest.fixture
def folder_arguments(tmp_path):
    """The start folder's xwperc sets Arguments: written before the editor starts."""
    (tmp_path / "xwperc").write_text("[Programming]\nArguments : from-the-folder\n")


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_low_window_draws_every_answer_of_the_start_question(folder_arguments, xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *LOW, str(tmp_path / TRACE))
    ses.send([CTRL_F9], timeout=30)          # the program is built first, the question follows
    assert gui_owner.holds_within(lambda: "startcmd page 1/" in gui_owner.trace_text(str(tmp_path / TRACE)),
                                  "the start question", 30, poll=0.2)
    seen = [_words(ses.send([PAGE_UP], timeout=20))]      # PgUp on the first page changes nothing
    while "Next" in seen[-1] and len(seen) < MOST_PAGES:
        seen.append(_words(ses.send([PAGE_DOWN], timeout=20)))
    for page in seen:
        assert "Use mine" in page and "Cancel" in page, page
    assert "Run it" in seen[-1], "the last page offers no Run it:\n" + seen[-1]
    assert "from-the-folder" in "\n".join(seen), "\n".join(seen)
    assert "startcmd answer" not in gui_owner.trace_text(str(tmp_path / TRACE))
