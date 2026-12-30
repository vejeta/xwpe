"""A Yes/No box takes a plain key at once from the user who opened it, and only
after a second of silence when it opened by itself.

A Yes/No box that opens in a later turn of the key loop than the user's own key
takes a plain key, Enter included, only after a second in which no key was read
(e_message_box).  The late box here is that box, asked by work of the key loop
through the desk-work seam (8, we_testseam.h) after a letter the user typed:
the writing of the fifo is the moment the program has something to ask.
The box Save opens over a file that was replaced opens in the turn of his key
and answers a letter at once.
"""
import os

import pytest

from desk_work_rig import Desk
from wpe_driver import WpeSession, wait_screen, wait_trace

WAIT_WORDS = "Wait a second, then press it again"
QUESTION = "Read it anyway?"
ANSWERED = "test desk question answered "
YES = ANSWERED + str(ord("Y"))
ESCAPED = ANSWERED + "27"
SILENCE_S = 1.4
ESC = "\033"


class _LateBox:
    """A session in which the program asks its own Yes/No question when told to."""

    def __init__(self, tmp_path, **size):
        self.desk = Desk(tmp_path)
        self.session = WpeSession(str(tmp_path), "int a = 1;\n", filename="t.c",
                                  env_extra=self.desk.env(8), **size)

    def open(self):
        """Type a letter, have the program ask, and press nothing until the box is drawn."""
        self.session.key("x")
        self.desk.ask()
        assert wait_screen(self.session, QUESTION), "\n".join(self.session.display())

    def answered(self):
        return ANSWERED in self.desk.text()


@pytest.mark.parametrize("key", ["y", "\r"], ids=["y", "enter"])
def test_a_key_pressed_as_the_late_box_opens_answers_nothing(tmp_path, key):
    late = _LateBox(tmp_path)
    with late.session as s:
        late.open()
        os.write(s.master_fd, key.encode())
        assert wait_screen(s, WAIT_WORDS), "the box did not say how to go on:\n" + "\n".join(s.display())
        disp = "\n".join(s.display())
        assert QUESTION in disp and not late.answered(), "the key answered the late box:\n" + disp
        s.key(ESC, delay=0.8)                         # Esc always answers: No
        assert wait_trace(s, late.desk.trace, ESCAPED, 12)


def test_the_wait_line_fits_the_box_on_a_40_column_screen(tmp_path):
    """40x12: the line that says how to go on is drawn between the box's frames."""
    late = _LateBox(tmp_path, cols=40, rows=12)
    with late.session as s:
        late.open()
        os.write(s.master_fd, b"y")
        assert wait_screen(s, "Wait a second"), "no wait line:\n" + "\n".join(s.display())
        rows = s.display()
        line = next(r for r in rows if "Wait a second" in r)
        assert line.startswith("x") and line.rstrip()[-2] == "x", \
            "the line wrote over the frame:\n" + "\n".join(rows)
        s.key(ESC, delay=0.8)


def test_a_user_who_waits_answers_the_late_box_with_his_first_key(tmp_path):
    late = _LateBox(tmp_path)
    with late.session as s:
        late.open()
        s._drain(SILENCE_S)
        assert WAIT_WORDS not in "\n".join(s.display())
        s.key("\r", delay=0.8)                        # Enter = Yes
        assert wait_trace(s, late.desk.trace, YES, 12), "\n".join(s.display())


def test_a_question_his_own_save_key_opened_answers_at_once(tmp_path):
    """Typed text then F2: the box that Save opens (the file was replaced on
    disk, we_write.c) opens in the turn of his key and answers a letter."""
    with WpeSession(str(tmp_path), "alpha\n") as s:
        s.key("X")
        incoming = tmp_path / "incoming"
        incoming.write_text("theirs\n")
        incoming.rename(tmp_path / "t.c")
        s.key("\033OQ")                               # F2 = Save
        assert wait_screen(s, "was replaced on disk since this window read it"), \
            "\n".join(s.display())
        assert WAIT_WORDS not in "\n".join(s.display())
        s.key("n", delay=0.8)
        assert "was replaced on disk" not in "\n".join(s.display())
