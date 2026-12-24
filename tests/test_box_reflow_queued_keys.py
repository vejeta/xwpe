"""A key that waits in the queue when a box grows answers a box he has not seen.

The terminal grows and the user's key reaches the editor together with the new size: the box is laid out
again, and a key typed before it was drawn answers nothing, as at the opening of a box.  Alt-keys answer at
once on a box that is on the screen, so the queue is dropped when the box is built again.
"""
import os

import pytest

import gui_owner
from test_startcmd import BOX_WAIT, ESC, Folder, RUN_IT, SEED, _screen
from test_startcmd_reflow import F9, LONG_ARGS
from wpe_driver import WpeSession, wait_screen, wait_until

CTRL_W = "\x17"
NOT_SAVED = "NOT saved"
SILENCE_S = 1.3
SMALL_BOX_SIZE = (30, 6)
FULL = (80, 24)


def _grow_with_the_key_queued(s, key, size=FULL):
    """The size and the key reach the editor together: the pty has both before the editor reads either."""
    gui_owner.set_pty_size(s.master_fd, size[0], size[1])
    s.screen.resize(size[1], size[0])
    os.write(s.master_fd, key.encode())
    s._drain(0.8)


@pytest.mark.parametrize("key", ["n", "\033n"], ids=["n", "alt-n"])
def test_a_key_queued_with_the_growth_does_not_answer_the_close_question(tmp_path, key):
    with WpeSession(str(tmp_path), SEED, wait=1.5) as s:
        s.key("X", delay=0.4)
        s.resize(*SMALL_BOX_SIZE, delay=0.6)
        s.key(CTRL_W, delay=0.8)
        _grow_with_the_key_queued(s, key)
        assert wait_until(s, lambda: NOT_SAVED in _screen(s), 10, what="the close question, whole at 80x24"), \
            _screen(s)
        assert s.alive()
        s.key(ESC, delay=0.6)


def test_alt_r_queued_with_the_growth_does_not_run_the_command_of_a_start_question(tmp_path):
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc %s\n" % LONG_ARGS)
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), gui_owner.KEEP_ANSWER_SILENCE: "1"}
    with WpeSession(str(folder.ws), SEED, filename="t.c", env_extra=env) as s:
        s.resize(50, 10, delay=0.6)
        s.key(F9, delay=0.8)
        assert wait_screen(s, "Command from", tmo=BOX_WAIT), _screen(s)
        gui_owner.hold_for(SILENCE_S, "a second in which no key is typed")
        _grow_with_the_key_queued(s, RUN_IT, size=(132, 40))
        assert not folder.marker.exists(), "the command ran on a key he sent before the box was drawn"
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()
