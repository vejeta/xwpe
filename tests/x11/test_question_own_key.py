"""A question the user opened with his own key answers a new press, and not the key he still holds (X11).

File > Print File, Yes: the key that answers "Print it?" opens the folder's
print question, so it is the key that asked.  Held down, the server repeats
it, and those repeats are not answers: the window display tells a repeat from
a new press by the release, with no clock.  Let go and pressed again, the same
key answers at once.  The Wayland twin (tests/wayland/test_question_own_key.py)
runs this same body, where the editor makes the repeats itself; the terminal
rows are in tests/test_question_own_key.py.
"""
import os
import signal

import pytest

import gui_owner
from conftest import _sleep
from gui_owner import holds_within

TRACE = "ui.trace"
SESSION = {"XWPE_UI_TRACE": TRACE, "XDG_STATE_HOME": ""}
ASK_WAIT_S = 8             # the question is up by then
HOLD_S = 2.0               # a key held this long has repeated many times
SETTLE_S = 1.0
ENTER = "Return"


def _trace(folder):
    try:
        return (folder / TRACE).read_text()
    except OSError:
        return ""


def _wait(predicate, timeout, event="the editor's start-command trace line"):
    return holds_within(predicate, event, timeout, poll=0.2)


@pytest.fixture
def folder_print(tmp_path):
    """The start folder's xwperc names a print command that leaves a mark."""
    (tmp_path / "xwperc").write_text("[General]\nPrintCmd : touch %s\n" % (tmp_path / "printed"))
    return tmp_path


@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_repeats_that_wait_in_the_queue_behind_a_release_answer_nothing(folder_print, xwpe):
    """Return held through the opening, the editor stopped while the server
    queues its repeats, the key let go, the editor continued: the repeats that
    are read after the release are still repeats of the hold, and none of
    them answers.  (On Wayland no repeat reaches a waiting box that this row
    could see, so there it guards the release path only.)"""
    xwpe.menu("f", "p", delay=0.4)
    with xwpe.door.held_key(ENTER):
        assert _wait(lambda: "startcmd ask PrintCmd" in _trace(folder_print), ASK_WAIT_S), \
            _trace(folder_print)
        os.kill(xwpe.proc.pid, signal.SIGSTOP)
        try:
            _sleep(HOLD_S)
        finally:
            pass
    try:
        _sleep(SETTLE_S)
    finally:
        os.kill(xwpe.proc.pid, signal.SIGCONT)
    _sleep(HOLD_S)
    assert "startcmd answer" not in _trace(folder_print), \
        "a repeat read after the release answered the question:\n" + _trace(folder_print)
    xwpe.key("Escape", delay=0.4)
    assert _wait(lambda: "startcmd answer PrintCmd cancel" in _trace(folder_print), ASK_WAIT_S), \
        _trace(folder_print)


@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_a_held_return_that_opened_a_question_leaves_no_empty_lines(folder_print, xwpe):
    """The Return that submits the Save As name is held down over a file that
    exists, the editor stopped while the server queues the repeats: they come
    before the overwrite question is drawn, and when it is closed none of them
    is a line break in his text."""
    (folder_print / "x.c").write_text("old\n")
    xwpe.menu("f", "a", delay=0.8)
    xwpe.type("x.c", delay=0.4)
    os.kill(xwpe.proc.pid, signal.SIGSTOP)
    try:
        with xwpe.door.held_key(ENTER):
            gui_owner.hold_for(HOLD_S, "the server to queue the repeats of the held key")
    finally:
        os.kill(xwpe.proc.pid, signal.SIGCONT)
    gui_owner.hold_for(SETTLE_S, "the editor to read what was queued and draw the question")
    xwpe.key("alt+n", delay=0.6)             # No: keep x.c
    xwpe.key("Escape", delay=0.6)            # leave the manager
    xwpe.save()
    assert xwpe.saved_text().startswith("int main"), repr(xwpe.saved_text()[:40])


@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_the_key_he_still_holds_does_not_answer_and_a_new_press_does(folder_print, xwpe):
    """Return held through the opening of the print question: its repeats
    answer nothing.  Let go, one more press answers it at once."""
    xwpe.menu("f", "p", delay=0.4)
    with xwpe.door.held_key(ENTER):
        assert _wait(lambda: "startcmd ask PrintCmd" in _trace(folder_print), ASK_WAIT_S), \
            _trace(folder_print)
        _sleep(HOLD_S)
        assert "startcmd answer" not in _trace(folder_print), \
            "a repeat of the held key answered the question:\n" + _trace(folder_print)
    _sleep(SETTLE_S)
    assert "startcmd answer" not in _trace(folder_print), _trace(folder_print)
    xwpe.key("r", delay=0.4)
    assert _wait(lambda: "startcmd answer PrintCmd run" in _trace(folder_print), ASK_WAIT_S), \
        _trace(folder_print)
    assert xwpe.proc.poll() is None, "xwpe died answering the question"
