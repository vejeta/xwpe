"""A Yes/No box takes a plain key at once from the user who opened it, and only
after a second of silence when it opened by itself.

A Yes/No box that opens in a later turn of the key loop than the user's own key
takes a plain key, Enter included, only after a second in which no key was read
(e_message_box).  The late box here is the one that asks before an edit reply
that would destroy the file is reviewed (we_ai_ui.c): the reply comes after
three seconds in which the user pressed nothing, and his next key falls as the
box opens.  (While he types it does not open at all, tests/test_ai_question_net.py.)
The box Save opens over a file that was replaced opens in the turn of his key
and answers a letter at once.
"""
import os

import pytest

import gui_owner
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace

WAIT_WORDS = "Wait a second, then press it again"
ORIG3 = "int a = 1;\nint b = 2;\nint c = 3;\n"
QUESTION = "review anyway?"
REVIEW = "Proposed change"
REPLY_DELAY_MS = 3000
SILENCE_S = 1.4
ESC = "\033"


def _env(workdir):
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "I cannot do that\n",
        "XWPE_AI_TRACE": str(workdir / "e.trace"),
    }
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS))
    return env


def _open_the_late_box(s):
    """Ask for an edit and press nothing until the box opens by itself."""
    s.key(ALT.AI)
    s.key("e")
    s.key("do it")
    s.key("\r", delay=0.05)
    assert wait_screen(s, QUESTION), "\n".join(s.display())


@requires("enable-ai")
@pytest.mark.parametrize("key", ["y", "\r"], ids=["y", "enter"])
def test_a_key_pressed_as_the_late_box_opens_answers_nothing(tmp_path, key):
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c") as s:
        _open_the_late_box(s)
        os.write(s.master_fd, key.encode())
        assert wait_screen(s, WAIT_WORDS), "the box did not say how to go on:\n" + "\n".join(s.display())
        disp = "\n".join(s.display())
        assert QUESTION in disp and REVIEW not in disp, "the key answered the late box:\n" + disp
        s.key(ESC, delay=0.8)                         # Esc always answers: No
        assert wait_trace(s, tmp_path / "e.trace", "edit reply declined", 12)


@requires("enable-ai")
def test_the_wait_line_fits_the_box_on_a_40_column_screen(tmp_path):
    """40x12: the line that says how to go on is drawn between the box's frames."""
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c",
                    cols=40, rows=12) as s:
        _open_the_late_box(s)
        os.write(s.master_fd, b"y")
        assert wait_screen(s, "Wait a second"), "no wait line:\n" + "\n".join(s.display())
        rows = s.display()
        line = next(r for r in rows if "Wait a second" in r)
        assert line.startswith("x") and line.rstrip()[-2] == "x", \
            "the line wrote over the frame:\n" + "\n".join(rows)
        s.key(ESC, delay=0.8)


@requires("enable-ai")
def test_a_user_who_waits_answers_the_late_box_with_his_first_key(tmp_path):
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c") as s:
        _open_the_late_box(s)
        s._drain(SILENCE_S)
        assert WAIT_WORDS not in "\n".join(s.display())
        s.key("\r", delay=0.8)                        # Enter = Yes
        assert wait_screen(s, REVIEW), "\n".join(s.display())
        s.key("q", delay=0.8)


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
