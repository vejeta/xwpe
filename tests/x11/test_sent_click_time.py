"""Clicks another program sends to the window are clicks of their own (X11).

A button event sent to a window (`xdotool click --window`, a remote control,
an on-screen keyboard) says no time.  Two of them a pause apart are two
clicks: they neither jump in Messages like a double click, nor is the second
dropped on the cell that closed a popup.  X11 only: the harness cannot send a
press without a time to a compositor.
"""
import pytest

from build_config import requires_gui
from conftest import _real_sleep
from gui_owner import wait_for
from test_ai_picker_mouse import (AI_TRACE, ENV as PICKER_ENV, WAIT_S, _count,
                                  _list_over_a_setting, changed_pixels,
                                  models_server)
from test_messages_click_time import (CELL_H, CELL_W, CLICK_COL, ENV,
                                      WARNING_ROW, _built, _marked_line,
                                      _type_a_mark_and_save)
from host_tools import needs

PAUSE_S = 2                      # well over the editor's double-click time


def _sent_click(xwpe, px, py):
    """One click sent to the editor's window, with no time in its events."""
    window = getattr(xwpe, "win", None) or xwpe.wid
    xwpe.door.pointer(px, py, window=window)
    xwpe.door.pointer(px + 1, py, window=window)
    xwpe.door._run("click", "--window", str(window), "1")


# @scenario SC-compile-06
@needs("gcc")
@requires_gui()
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_two_sent_clicks_a_pause_apart_do_not_jump(xwpe):
    _built(xwpe)
    px = CLICK_COL * CELL_W + CELL_W // 2
    py = WARNING_ROW * CELL_H + CELL_H // 2
    _sent_click(xwpe, px, py)
    _real_sleep(PAUSE_S)         # the time between the clicks is the subject
    _sent_click(xwpe, px, py)
    xwpe.key_now("Escape")       # Messages: back to the source, cursor unmoved
    _type_a_mark_and_save(xwpe)
    wait_for(lambda: _marked_line(xwpe) != 0, "the mark to be saved", WAIT_S,
             state_fn=xwpe.saved_text)
    assert _marked_line(xwpe) == 1, \
        "two sent clicks a pause apart jumped like a double click:\n" + xwpe.saved_text()


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [PICKER_ENV], indirect=True)
def test_a_sent_click_a_pause_after_one_that_closed_a_list_acts(xwpe):
    blank = xwpe.screenshot()
    kept, _, before_list, bottom, px, py = _list_over_a_setting(xwpe, "ok")
    _sent_click(xwpe, px, py)
    wait_for(lambda: _count(xwpe, AI_TRACE, "model set") > 0,
             "a model to be chosen by the first click", WAIT_S)
    wait_for(lambda: changed_pixels(before_list.crop(bottom), xwpe.screenshot().crop(bottom)) == 0,
             "the list to leave the screen", WAIT_S)
    _real_sleep(PAUSE_S)         # no key in between: a key would end the run
    _sent_click(xwpe, px, py)
    wait_for(lambda: changed_pixels(blank.crop(kept), xwpe.screenshot().crop(kept)) == 0,
             "the second click to press Ok", WAIT_S)
