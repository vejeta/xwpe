"""A close request of the window while File > Save As is up (X11 and native Wayland, one body).

He pressed the window's X while the Save As window was open.  He expects the quit question or the end, never a lost
file and never nothing at all.  The close is not lost and does not cut in: the Save As window stays as it was and
takes the next key (a letter typed after the request goes into its Name), the editor says nothing about quitting
until the window is left, then it asks (the text is not saved), and Esc gives the question up with the text still
there.  The order is read from XWPE_UI_TRACE ("endwork ask"), since the screen alone is the same before the editor
has taken the request.

The Wayland twin (tests/wayland/test_close_request_save_as.py) runs this body.

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_close_request_save_as.py
"""
import pytest

import gui_owner as owner_api
from conftest import changed_pixels, wait_for

QUESTION_PIXELS = 400            # a box on screen changes at least this many
SAME_PIXELS = 50                 # two looks at one screen differ by less
ANSWER_S = 10.0
TYPED = "x"
LETTER = "q"                     # typed after the close request: Save As takes it into its Name
ASK = "endwork ask kinds=unsaved"
STAY = "endwork answer=stay"
ENV = {"XWPE_TEST_UI_TRACE": True}


def _alive(xwpe):
    """True while the editor runs: asked after an event the row waited for, never as the wait."""
    return xwpe.proc.poll() is None


def _trace(xwpe):
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-editor-end-132
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_close_with_save_as_open_waits_for_it_and_then_asks(window_closer, xwpe):
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("f", "a")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "Save As to be on screen", ANSWER_S)
    with_save_as = xwpe.screenshot()
    window_closer(xwpe)
    xwpe.type(LETTER)                       # read after the request: Save As is what takes it
    wait_for(lambda: changed_pixels(with_save_as, xwpe.screenshot()) > 0,
             "the letter to show in Save As", ANSWER_S)
    assert ASK not in _trace(xwpe), "the quit question was asked while Save As was up"
    assert _alive(xwpe), "the close request ended the editor with Save As up"
    xwpe.key("Escape")                      # Save As takes it and closes
    owner_api.wait_for(lambda: ASK in _trace(xwpe), "the quit question that waited", ANSWER_S)
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question to be on screen", ANSWER_S)
    xwpe.key("Escape")                      # the question is given up
    owner_api.wait_for(lambda: STAY in _trace(xwpe), "the question to be given up", ANSWER_S)
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as before, the text still there", ANSWER_S)
    assert _alive(xwpe)
