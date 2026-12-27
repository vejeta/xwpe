"""A menu taller than the window, under X11/Xft (and under native Wayland through the twin of this module).

The rows of every menu are gone through in the terminal (tests/test_menu_low_screen.py).  Here: the menu
is drawn in a low window, the wheel scrolls it, End and Enter run its last row, and Alt-A O, whose row is at
the end of the assistant's menu, opens the review.
"""
import pytest

import gui_owner
from build_config import requires_gui
from conftest import changed_pixels, wait_for
from test_ai_second_kinds import UI_TRACE, _env, _start
from test_question_typeahead import Held, WAIT_S

LOW = (900, 230)                  # about a dozen rows
RUN = "TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok"
WHEEL_DOWN = 5
MENU_PIXELS = 3000                # a dropdown covers far more; a caret or a clock less
AT_THE_MENU = (80, 80)


def _make_low(xwpe, trace):
    try:
        from resize_owner import make_the_window_sizeable, resize_window
    except ImportError:             # native Wayland: the compositor's door gives the size
        xwpe.door.resize(xwpe.wid, *LOW)
        gui_owner.hold_for(0.8, "the desk to be laid out in the low window")
        return
    make_the_window_sizeable(xwpe)
    resize_window(xwpe, LOW[0], LOW[1], str(trace))


# @scenario SC-menu-low-06
@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": UI_TRACE}], indirect=True, ids=["file"])
def test_the_file_menu_of_a_low_window_is_drawn_scrolls_and_ends_with_quit(tmp_path, xwpe):
    _make_low(xwpe, tmp_path / UI_TRACE)
    closed = xwpe.screenshot()
    xwpe.key("alt+f", delay=0.6)
    opened = xwpe.screenshot()
    assert changed_pixels(closed, opened) > MENU_PIXELS, "the menu is not on the screen"
    for _ in range(4):
        xwpe.click(*AT_THE_MENU, delay=0.1, button=WHEEL_DOWN)
    assert changed_pixels(opened, xwpe.screenshot()) > MENU_PIXELS / 6, "the wheel did not scroll the menu"
    xwpe.key("End", delay=0.4)
    xwpe.key_now("Return")
    wait_for(lambda: xwpe.proc.poll() is not None, "Quit, the last row, to end the editor", WAIT_S)
    assert xwpe.proc.poll() == 0


# @scenario SC-menu-low-07
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env(RUN, "auto")], indirect=True, ids=["review"])
def test_the_review_opens_by_its_key_in_a_low_window(tmp_path, xwpe):
    h = Held(xwpe)
    _start(xwpe, "g")
    wait_for(lambda: gui_owner.QUESTION_WAITS in h.ai(), "the review to wait", WAIT_S)
    _make_low(xwpe, tmp_path / UI_TRACE)
    xwpe.key("alt+a", delay=0.8)
    xwpe.key_now("o")
    wait_for(lambda: gui_owner.REVIEW_SETTLED in h.ai(), "the review", WAIT_S)
