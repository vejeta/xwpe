"""A close request of the window (X11 and native Wayland, one body).

The window's close button reaches the editor as WM_DELETE_WINDOW on X11 and as
xdg_toplevel.close on Wayland.  The fixture window_closer sends it on either
display with one name and one shape, so each row is written once; the Wayland
twin (tests/wayland/test_close_request.py) runs this body.

The close runs the quit's boxes inside the read of events.  Three things must
hold of it:
 * the quit question open: a second request does nothing, the question stays
   on the screen and is what takes the next key;
 * another box open (Find): the request waits for it and asks when it is
   closed, and the box on the screen is the box that takes the key;
 * the question given up with Esc: the screen is painted whole again, the bars
   and the cursor as a key would have left them.

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_close_request.py
"""
from conftest import changed_pixels, wait_for

QUESTION_PIXELS = 400            # a box on screen changes at least this many
SAME_PIXELS = 50                 # two looks at one screen differ by less
ANSWER_S = 10.0
TYPED = "x"


def _asked(window_closer, xwpe, plain):
    """Close the window and return the screen with the quit question on it."""
    window_closer(xwpe)
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question to be on screen", ANSWER_S)
    return xwpe.screenshot()


# @scenario SC-editor-end-90
def test_esc_after_the_close_button_paints_the_whole_screen_again(window_closer, xwpe):
    """An unsaved file, the close, the question, Esc: the screen is the one from
    before the question, cursor, scroll bars and all."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    _asked(window_closer, xwpe, plain)
    xwpe.key("Escape")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as it was before the question", ANSWER_S)
    assert xwpe.proc.poll() is None


# @scenario SC-editor-end-91
def test_a_second_close_leaves_the_question_the_one_that_takes_the_key(window_closer, xwpe):
    """The question is open and the window is closed again: the question stays
    on the screen and is what the next key goes to; Esc gives it up and the
    screen is the one from before."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    asked = _asked(window_closer, xwpe, plain)
    window_closer(xwpe)
    xwpe.key("F13", delay=1.0)    # a key the question ignores: it is read after the close was handled
    assert changed_pixels(asked, xwpe.screenshot()) <= SAME_PIXELS, \
        "the second close changed what the question shows"
    xwpe.key("Escape")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as it was before the question", ANSWER_S)
    assert xwpe.proc.poll() is None


# @scenario SC-editor-end-92
def test_a_close_with_find_open_waits_for_it(window_closer, xwpe):
    """Search > Find is open and the window is closed: Find stays as it is and
    takes the next key (Esc closes it), and only then does the quit question
    come, because the close was not lost; Esc gives that up."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("s", "f")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "Find to be on screen", ANSWER_S)
    with_find = xwpe.screenshot()
    window_closer(xwpe)
    wait_for(lambda: changed_pixels(with_find, xwpe.screenshot()) <= SAME_PIXELS,
             "Find to stay on the screen as it was", ANSWER_S)
    xwpe.key("Escape")                      # Find takes it and closes
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question that waited", ANSWER_S)
    xwpe.key("Escape")                      # the question is given up
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as before", ANSWER_S)
    assert xwpe.proc.poll() is None
