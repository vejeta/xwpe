"""A close request of the window while File > Save As is up (X11 and native Wayland, one body).

He pressed the window's X while the Save As window was open.  He expects the quit question or the end, never a lost
file and never nothing at all.  The close is not lost: the Save As window stays as it was and takes the next key;
when it is left, the quit question comes (the text is not saved), and Esc gives it up with the text still there.

The Wayland twin (tests/wayland/test_close_request_save_as.py) runs this body.

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_close_request_save_as.py
"""
from conftest import changed_pixels, wait_for

QUESTION_PIXELS = 400            # a box on screen changes at least this many
SAME_PIXELS = 50                 # two looks at one screen differ by less
ANSWER_S = 10.0
TYPED = "x"


def _alive(xwpe):
    """True while the editor runs: asked after an event the row waited for, never as the wait."""
    return xwpe.proc.poll() is None


# @scenario SC-editor-end-132
def test_a_close_with_save_as_open_waits_for_it_and_then_asks(window_closer, xwpe):
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("f", "a")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "Save As to be on screen", ANSWER_S)
    with_save_as = xwpe.screenshot()
    window_closer(xwpe)
    wait_for(lambda: changed_pixels(with_save_as, xwpe.screenshot()) <= SAME_PIXELS,
             "Save As to stay on the screen as it was", ANSWER_S)
    assert _alive(xwpe), "the close request ended the editor with Save As up"
    xwpe.key("Escape")                      # Save As takes it and closes
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question that waited", ANSWER_S)
    xwpe.key("Escape")                      # the question is given up
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as before, the text still there", ANSWER_S)
    assert _alive(xwpe)
