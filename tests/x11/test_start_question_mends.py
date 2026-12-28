"""A window made larger in the middle of the start question's pages skips no row (X11).

The terminal rows (tests/test_start_question_mends.py) carry the sizes.  This row holds that the graphical
display, a few pages read in a low window and the window then made higher and wider, still draws every word of
the folder's Arguments before Run it.

The Wayland twin runs the body of this module (tests/wayland/test_start_question_mends.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_start_question_mends.py
"""
import re

import pytest

import gui_owner
from edit_model.gui_session import GuiEditSession

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_STATE_DUMP": True}
LOW = (320, 150)          # about 40 columns by 9 rows
WIDE = (640, 150)         # about 80 columns by 9 rows
CTRL_F9, PAGE_UP, PAGE_DOWN = "\033[20;5~", "\033[5~", "\033[6~"
TURNS, MOST_PAGES = 2, 30
WORDS = ["w%02d" % n for n in range(60)]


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
    """The start folder's xwperc sets sixty Arguments: written before the editor starts."""
    (tmp_path / "xwperc").write_text("[Programming]\nArguments : %s\n" % " ".join(WORDS))


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_window_made_wider_in_the_middle_of_the_pages_skips_no_word(folder_arguments, xwpe, tmp_path):
    ses = GuiEditSession(xwpe, "t.c")
    _resize(xwpe, *LOW, str(tmp_path / TRACE))
    ses.send([CTRL_F9], timeout=30)          # the program is built first, the question follows
    assert gui_owner.holds_within(lambda: "startcmd page 1/" in gui_owner.trace_text(str(tmp_path / TRACE)),
                                  "the start question", 30, poll=0.2)
    seen = [_words(ses.send([PAGE_UP], timeout=20))]      # PgUp on the first page changes nothing
    seen += [_words(ses.send([PAGE_DOWN], timeout=20)) for _ in range(TURNS)]
    _resize(xwpe, *WIDE, str(tmp_path / TRACE))
    gui_owner.hold_for(1.0, "the box to be built for the wider window")
    seen.append(_words(ses.send([PAGE_UP], timeout=20)))
    # wider, the text is cut into fewer rows: it is read from the start again (PgUp above page 1 changes nothing)
    assert "Page 1 of" in seen[-1], "the wider box went on past rows not yet read:\n" + seen[-1]
    while "Next" in seen[-1] and len(seen) < MOST_PAGES:
        seen.append(_words(ses.send([PAGE_DOWN], timeout=20)))
    missing = sorted(set(WORDS) - set(re.findall(r"\bw\d\d\b", "\n".join(seen))))
    assert not missing, "never drawn before Run it: %s\n%s" % (missing, seen[-1])
