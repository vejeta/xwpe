"""A Yes/No box the program opens takes a plain key only after a second of silence.

The editor's message box answers to the plain letter of its buttons, so a "y"
typed for the file answered a question that opened late (a reply that came
after a wait).  A Yes/No box that opens in a later turn than the user's own
key takes a plain key, Enter included, only after a second in which no key was
read; a key that comes sooner is dropped and the box says how to go on.  Esc,
Alt with a letter and a click answer at once.  A box his own key opened in the
same turn (Save over a replaced file) answers at once.

Rows: the assistant's edit reply that would destroy the file, asked after a
slow reply (we_ai_ui.c), with text typed meanwhile and with a user who waits;
and the question a Save opens.
"""
import gui_owner
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen, wait_trace

ORIG3 = "int a = 1;\nint b = 2;\nint c = 3;\n"
QUESTION = "review anyway?"
WAIT_WORDS = "Wait a second, then press it again"
REPLY_DELAY_MS = 3000
BOX = "Proposed change"
SILENCE_S = 1.3

pytestmark = requires("enable-ai")


def _env(workdir):
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "I cannot do that\n",
        "XWPE_AI_TRACE": str(workdir / "e.trace"),
    }
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS))
    return env


def _start_edit(s):
    s.key(ALT.AI)
    s.key("e")
    s._drain(0.4)
    s.key("do it")
    s.key("\r", delay=0.8)


def test_text_typed_while_the_reply_comes_answers_nothing(tmp_path):
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c") as s:
        _start_edit(s)
        for letter in "yyyy":                         # text for the file, typed meanwhile
            s.key(letter, delay=0.1)
        assert wait_screen(s, QUESTION), "\n".join(s.display())
        s.key("y")
        s.key("\r")
        disp = "\n".join(s.display())
        assert QUESTION in disp and BOX not in disp, \
            "a typed letter or Enter answered the late question:\n" + disp
        assert WAIT_WORDS in disp, "the box did not say how to go on:\n" + disp
        s.key("\033", delay=0.8)                      # Esc always answers: No
        assert wait_trace(s, tmp_path / "e.trace", "edit reply declined", 12)


def test_the_wait_line_fits_a_message_box_on_a_40_column_screen(tmp_path):
    """40x12: the box is no wider than the screen with both frames, and the
    line that says how to go on is drawn between them."""
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c",
                    cols=40, rows=12) as s:
        _start_edit(s)
        s.key("y", delay=0.1)
        assert wait_screen(s, QUESTION), "\n".join(s.display())
        s.key("y")
        s.key("\r")
        rows = s.display()
        line = next((r for r in rows if "Wait a second" in r), None)
        assert line is not None, "no wait line at 40 columns:\n" + "\n".join(rows)
        frame_right = line.rstrip()[-2]      # the box's frame, then the window's scroll bar
        assert line.startswith("x") and frame_right == "x", \
            "the line wrote over the frame:\n" + "\n".join(rows)
        s.key("\033", delay=0.8)


def test_a_user_who_waits_answers_the_late_question_with_his_first_key(tmp_path):
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c") as s:
        _start_edit(s)
        assert wait_screen(s, QUESTION), "\n".join(s.display())
        s._drain(SILENCE_S)
        assert WAIT_WORDS not in "\n".join(s.display())
        s.key("\r", delay=0.8)                        # Enter = Yes
        assert wait_screen(s, BOX), "\n".join(s.display())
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
