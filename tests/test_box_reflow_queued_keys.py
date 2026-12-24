"""A key that waits in the queue when a box grows answers a box he has not seen.

The terminal grows and the user's key reaches the editor together with the new size: the box is laid out
again, and a key typed before it was drawn answers nothing, as at the opening of a box.  Alt-keys answer at
once on a box that is on the screen, so the queue is dropped when the box is built again.  The editor starts
small and the box is up for a second before the size and the key are sent: that is the order in which the
key was the box's answer.
"""
import os

import gui_owner
from test_startcmd import BOX_WAIT, ESC, Folder, RUN_IT, SEED, _screen
from wpe_driver import WpeSession, wait_screen, wait_until

CTRL_W = "\x17"
NOT_SAVED = "NOT saved"
SETTLED_S = 1.2          # the box has been up a second: a plain key would answer it
FULL = (80, 24)
F9 = "\033[20~"
# A command of wide letters, long enough to need pages on a small screen.
WIDE_WORDS = " ".join("\u6587\u5b57%02d" % i for i in range(60))


def _size_and_key_together(s, key, size):
    """The pty has the new size and the key before the editor reads either."""
    gui_owner.set_pty_size(s.master_fd, size[0], size[1])
    s.screen.resize(size[1], size[0])
    os.write(s.master_fd, key.encode())
    s._drain(1.5)


def test_n_queued_with_the_growth_does_not_answer_the_close_question(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=30, rows=6, wait=1.5) as s:
        s.key("X", delay=0.4)
        s.key(CTRL_W, delay=0.8)                          # at 30x6 only "NOT saved!..." is seen, only Esc is offered
        gui_owner.hold_for(SETTLED_S, "the question to have been up for a second")
        _size_and_key_together(s, "n", FULL)
        assert wait_until(s, lambda: NOT_SAVED in _screen(s), 10, what="the close question, whole at 80x24"), \
            _screen(s)
        assert s.alive()
        s.key(ESC, delay=0.6)


def test_alt_r_queued_with_the_growth_does_not_run_the_command_of_a_start_question(tmp_path):
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc %s\n" % WIDE_WORDS)
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), gui_owner.KEEP_ANSWER_SILENCE: "1"}
    with WpeSession(str(folder.ws), SEED, filename="t.c", cols=50, rows=10, env_extra=env) as s:
        s.key(F9, delay=0.8)
        assert wait_screen(s, "Command from", tmo=BOX_WAIT), _screen(s)
        gui_owner.hold_for(SETTLED_S, "the question to have been up for a second")
        _size_and_key_together(s, RUN_IT, (132, 40))
        said = folder.traced()
        assert "startcmd answer build/C run" not in said, "the command was answered Run it on a key sent with the size:\n" + said
        assert not folder.marker.exists()
        s.key(ESC, delay=0.6)
