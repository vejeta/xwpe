"""A terminal paste is text to the composer and to every box that reads keys.

Between ESC [ 200 ~ and ESC [ 201 ~ each byte is a byte of the pasted text.
An Esc or Ctrl-C among them ends nothing, and a pasted letter or line end
picks nothing: the assistant's composer leaves the control bytes out of the
prompt and says how many, and shows the rest as soon as the paste is in; the
command palette and a list that finds names take the printable characters,
and a menu passes the paste over.  The first key typed after the paste works
as always.  A clipboard put into the composer with the Paste key loses its
control bytes too.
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
CTRL_A, CTRL_C, CTRL_P, CTRL_V, CTRL_Z = "\x01", "\x03", "\x10", "\x16", "\x1a"
CTRL_END = ESC + "[1;5F"
F3 = ESC + "OR"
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
        shown = _screen(s)
        assert first_line in shown and "three" in shown, "the paste is not drawn:\n" + shown
        assert QUESTION not in shown, "the paste ended the composer:\n" + shown
        s.key("z", delay=0.8)
        _until(s, "threez")         # typed behind the paste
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


@needs_ai
@pytest.mark.parametrize("selected", [False, True], ids=["at-the-cursor", "over-a-selection"])
def test_the_clipboards_control_byte_is_left_out_of_the_composer(tmp_path, selected):
    """Copied from a file that holds an Esc, pasted with the Paste key: the prompt has no Esc, the file's copy has."""
    source = "one\x1btwo\nthree\x7f\n"
    with WpeSession(str(tmp_path), source, env_extra=dict(ENV, **MODERN)) as s:
        s.key(CTRL_A, delay=0.4)
        s.key(CTRL_C, delay=0.6)
        _composer(s)
        if selected:
            s.key("gone", delay=0.4)
            s.key(CTRL_A, delay=0.4)
        s.key(CTRL_V, delay=1.0)
        _bottom_says(s, "2 control bytes of the paste left out")
        shown = _screen(s)
        assert "onetwo" in shown and "three" in shown and "gone" not in shown, shown
        s.key("z", delay=0.6)
        s.key(CTRL_Z, delay=0.6)
        s.key(CTRL_Z, delay=0.6)
        assert "onetwo" not in _screen(s), "one Undo leaves some of the paste:\n" + _screen(s)
        s.key("w", delay=0.4)          # an empty prompt is not asked about
        s.key(ESC, delay=1.0)
        _until(s, QUESTION)
        s.key("n", delay=0.8)
        s.key(CTRL_END, delay=0.4)
        s.key(CTRL_V, delay=0.8)       # the clipboard is as it was: a file takes the Esc
        s.save()
        assert s.text().count("one\x1btwo") == 2, repr(s.text())


def test_a_name_pasted_into_a_list_of_files_finds_it(tmp_path):
    """The list jumps to what is typed in it: a pasted name is found, its Esc and line end do nothing."""
    for name in ("alpha.c", "beta.c", "gamma.c"):
        (tmp_path / name).write_text("X-%s\n" % name)
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key(F3, delay=1.0)
        _until(s, "Files:")
        s.key(ESC + "f", delay=0.5)     # into the list
        s.key(_paste("\x1bgam\x03\r"), delay=0.8)
        assert "Files:" in _screen(s), "the paste closed the box:\n" + _screen(s)
        s.key("\r", delay=1.0)
        _until(s, "X-gamma.c")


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
