"""A terminal paste is text to the composer and to every box that reads keys.

Between ESC [ 200 ~ and ESC [ 201 ~ each byte is a byte of the pasted text.
An Esc or Ctrl-C among them ends nothing, and a pasted letter or line end
picks nothing: the assistant's composer leaves the control bytes out of the
prompt and says how many, the command palette searches the printable
characters, and a menu or a list passes the paste over.  The first key typed
after the paste works as always.
"""
import pytest

from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"
SEED = "int main(void){return 0;}\n"
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok"}
MODERN = {"XWPE_KEYS": "modern"}
CTRL_P = "\x10"
QUESTION = "Send this prompt to the AI?"
ONE_LEFT_OUT = "1 control byte of the paste left out"
LIMIT_WORDS = "Input at its limit (32768 bytes)"
PAST_THE_LIMIT = 33000
SAID_S = 90                    # a sanitizer build takes a whole request slowly
needs_ai = requires("enable-ai")


def _paste(text):
    return PASTE_BEG + text + PASTE_END


def _screen(s, drain=0.3):
    return "\n".join(s.display(drain=drain))


def _until(s, needle):
    assert wait_screen(s, needle), "%r never appeared:\n%s" % (needle, _screen(s))


def _bottom_says(s, needle):
    assert wait_until(s, lambda: needle in s.display(drain=0)[-1], SAID_S, what=needle), \
        "the bottom row does not say %r: %r" % (needle, s.display()[-1])


def _composer(s):
    """Alt-A g, then Alt-M: the multi-line composer, empty."""
    s.key(ALT.AI)
    s.key("g", delay=0.8)
    s.key(ESC + "m", delay=1.2)


@needs_ai
@pytest.mark.parametrize("byte, first_line", [
    ("\x1b", "onetwo"), ("\x03", "onetwo"), ("\x00", "onetwo"), ("\x1b[A", "one[Atwo"),
], ids=["esc", "ctrl-c", "nul", "sequence"])
def test_a_control_byte_pasted_into_the_composer_is_left_out(tmp_path, byte, first_line):
    with WpeSession(str(tmp_path), SEED, env_extra=ENV) as s:
        _composer(s)
        s.key(_paste("one" + byte + "two\nthree"), delay=1.0)
        _bottom_says(s, ONE_LEFT_OUT)
        s.key("z", delay=0.8)       # typed behind the paste; it draws the window whole
        shown = _screen(s)
        assert first_line in shown and "threez" in shown, shown
        assert QUESTION not in shown, "the paste ended the composer:\n" + shown
        s.key(ESC, delay=1.0)
        _until(s, QUESTION)


@needs_ai
def test_a_cut_paste_with_a_control_byte_says_both(tmp_path):
    with WpeSession(str(tmp_path), SEED, env_extra=ENV) as s:
        _composer(s)
        s.key(_paste("\x1b" + "x" * PAST_THE_LIMIT), delay=2.0)
        _bottom_says(s, "control byte")
        bottom = s.display()[-1]
        assert LIMIT_WORDS in bottom and ONE_LEFT_OUT in bottom, bottom
        s.key(ESC, delay=1.0)
        _until(s, QUESTION)
        bottom = s.display()[-1]
        assert "Input at its limit" not in bottom and "Pasting" not in bottom, \
            "the question's keys are covered: %r" % bottom


def test_a_paste_into_an_open_menu_picks_nothing(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key(ALT.FILE, delay=0.8)
        _until(s, "Save As")
        s.key(_paste("\x1ba\x03\r"), delay=1.0)
        shown = _screen(s)
        assert "Save As" in shown, "the paste closed the menu or picked from it:\n" + shown
        s.key(ESC, delay=0.8)
        assert "Save As" not in _screen(s)


def test_a_paste_into_the_palette_is_searched_and_runs_nothing(tmp_path):
    (tmp_path / "beta_notes.txt").write_text("BETA-ONE\n")
    with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=MODERN) as s:
        s.key(CTRL_P, delay=1.0)
        s.key(_paste("beta\x1b\x03_notes\r\n"), delay=1.0)
        shown = _screen(s)
        assert "beta_notes" in shown, "the paste closed the box:\n" + shown
        assert "BETA-ONE" not in shown, "a pasted line end opened the file:\n" + shown
        s.key("\r", delay=1.0)
        _until(s, "BETA-ONE")


def test_a_paste_over_the_window_list_picks_nothing(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key(ESC + "0", delay=0.8)
        listed = _screen(s)
        s.key(_paste("\x1b\x03\r"), delay=1.0)
        assert _screen(s) == listed, "the paste acted on the window list:\n" + _screen(s)
