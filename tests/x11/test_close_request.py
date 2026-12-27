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
import gui_owner as owner_api
from conftest import changed_pixels, wait_for

GIVE_UP_TRIES = 3
QUIET_WAIT_S = 3.0               # longer than the quiet second a question waits for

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
    # An Esc sent as soon as the question shows can be one the editor drops: it drops what was typed
    # before the compositor answered the question's paint, so that a key typed before he saw the
    # question never answers it (wl keys dropped=1 in the trace).  The row presses it as the others do.
    _give_up(xwpe, _plain_again(xwpe, plain), "the screen to be as it was before the question")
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
    # The close and the Esc reach the editor in the order they were sent: a second box that the
    # close opened would take the Esc, and the screen would not be the one from before.
    _give_up(xwpe, _plain_again(xwpe, plain), "the screen to be as it was before the question")
    assert xwpe.proc.poll() is None


def _give_up(xwpe, given_up, what):
    """Press Esc until the question is given up, which @given_up (a test of the screen) says.

    A question the user did not ask for waits for a quiet second before a key answers it, and a
    key pressed meanwhile starts the second again.  So the row presses Esc, then waits with no key
    for longer than that second; an Esc the question dropped is followed by one it takes."""
    for _try in range(GIVE_UP_TRIES):
        xwpe.key("Escape", delay=0.0)
        if owner_api.holds_within(given_up, what, QUIET_WAIT_S):
            return
    raise AssertionError("the question was not given up by %d Esc" % GIVE_UP_TRIES)


def _plain_again(xwpe, plain):
    """The test of the screen that says it is the one from before the question."""
    return lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS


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


def _alive(xwpe):
    """True while the editor runs: asked after an event the row waited for, never as the wait."""
    return xwpe.proc.poll() is None


# @scenario SC-editor-end-119
def test_letters_typed_after_a_close_request_do_not_answer_the_quit_question(window_closer, xwpe):
    """Two windows hold unsaved text and the window is closed from outside while the user types a
    word: the letters that come before the question is seen are not its answer (a q is "Quit
    without saving"), so the question stands and both texts are kept."""
    before = open(xwpe.srcfile).read()
    xwpe.type(TYPED)
    xwpe.menu("f", "n")                     # a second window
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    window_closer(xwpe)
    xwpe.type_now("quite so")               # the letters arrive with the close
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question to be on screen", ANSWER_S)
    asked = xwpe.screenshot()
    _give_up(xwpe, lambda: changed_pixels(asked, xwpe.screenshot()) > QUESTION_PIXELS,
             "the question to go")
    assert _alive(xwpe), "the letters answered the quit question"
    assert open(xwpe.srcfile).read() == before, "the file was written"


# @scenario SC-editor-end-120
def test_alt_x_then_s_at_once_still_answers_the_quit_question(xwpe):
    """The quit question the user asked for with File > Quit (Alt-X) is answered by his next press
    at once, with no quiet second first: Yes saves the file and the editor ends."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("f", "q")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question to be on screen", ANSWER_S)
    xwpe.key("alt+y", delay=0.0)           # the first key after the box is drawn: no quiet second first
    wait_for(lambda: not _alive(xwpe), "the editor to end after Alt-X and s", ANSWER_S)
    assert open(xwpe.srcfile).read().startswith(TYPED)
