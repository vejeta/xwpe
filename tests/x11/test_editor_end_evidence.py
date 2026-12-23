"""The close button of a graphical window while the quit question is open (X11).

Question 8 of the editor's end (tests/test_editor_end_evidence.py holds the
others): the window manager's close button reaches the editor as a message
inside the reader of events, and calls the quit from there, so its boxes
open under whatever was waiting for a key.  With the quit question already
open, a second close must leave that one question as it is: the editor stays,
nothing is written, and no second box covers the first.

The close is sent by the fixture window_closer (conftest.py), as the window
manager sends it on X11.  The rows that are the same on Wayland are in
tests/x11/test_close_request.py with a twin there.

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q
     tests/x11/test_editor_end_evidence.py
"""
import pytest

from build_config import requires_gui
from conftest import changed_pixels, wait_for
from test_question_typeahead import APPROVE_ENV, Held

QUESTION_PIXELS = 400            # a box on screen changes at least this many
SAME_PIXELS = 50                 # two looks at one box differ by less
ANSWER_S = 8.0
TYPED = "x"


# @scenario SC-editor-end-73
def test_the_close_button_with_the_quit_question_open_leaves_it_alone(window_closer, xwpe):
    """An unsaved file, the quit question open, then the window manager's
    close: the editor is still there, the file is as it was on disk, and the
    screen shows the same one question.  Measured on this tree: it already
    holds; the row keeps it so a later change of how the close button reaches
    the quit does not lose it."""
    before_text = open(xwpe.srcfile).read()
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("f", "q")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question to be on screen", ANSWER_S)
    asked = xwpe.screenshot()
    window_closer(xwpe)
    # The answer is an event, not a time: the editor ends, or the screen
    # changes, or neither happens inside the bound and the question stayed.
    try:
        wait_for(lambda: xwpe.proc.poll() is not None
                 or changed_pixels(asked, xwpe.screenshot()) > SAME_PIXELS,
                 "the editor to act on the second close", ANSWER_S)
    except AssertionError:
        pass
    ended = xwpe.proc.poll()
    moved = changed_pixels(asked, xwpe.screenshot()) if ended is None else -1
    on_disk = open(xwpe.srcfile).read()
    assert ended is None and moved <= SAME_PIXELS and on_disk == before_text, (
        "the second close should leave the one question as it is: the "
        "editor's exit status %r, pixels changed since the question %d, the "
        "file on disk unchanged=%s" % (ended, moved, on_disk == before_text))


# @scenario SC-editor-end-93
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [APPROVE_ENV], indirect=True)
def test_a_close_with_the_approval_open_waits_for_it(window_closer, xwpe):
    """The assistant's question about running a command is open and the window
    manager closes the window: the approval stays as it is and takes the next
    key (n refuses the command), and only then does the quit question come,
    because the close was not lost; Esc gives that up."""
    h = Held(xwpe)
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    h.start_run("run it", "approve")
    held = xwpe.screenshot()
    h.release()
    wait_for(lambda: changed_pixels(held, xwpe.screenshot()) > QUESTION_PIXELS,
             "the approval to be on screen", ANSWER_S)
    wait_for(lambda: "ask approve" in h.ui(), "the approval to be asked", ANSWER_S)
    asked = xwpe.screenshot()
    window_closer(xwpe)
    wait_for(lambda: changed_pixels(asked, xwpe.screenshot()) <= SAME_PIXELS,
             "the approval to stay on the screen as it was", ANSWER_S)
    xwpe.key("n", delay=0.5)                # refuses the command
    wait_for(lambda: xwpe.proc.poll() is not None
             or changed_pixels(asked, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question that waited", ANSWER_S)
    assert xwpe.proc.poll() is None, "the editor ended on the typed n"
    xwpe.key("Escape")
    assert xwpe.proc.poll() is None
    assert not h.made("ran.txt"), "the refused command ran"
