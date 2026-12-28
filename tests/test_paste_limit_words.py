"""The words "Input at its limit" after a paste that was cut.

A paste longer than its input loses its tail, so the bottom row has to say so
when the paste is over.  A pasted byte is not the key that takes the words
away: the first key the user types afterwards is.  This holds also when the
paste's count or its "not finished" note lay over the row meanwhile.
"""
import pytest

from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"
LEFT = ESC + "[D"
SEED = "a foo b\n"
NOTE = "Paste not finished: Esc ends it"
COUNT = "Pasting:"
WORDS = "Input at its limit"
FIELD_OVER = 5000               # more than the field of Find, Replace or Save As holds
PROMPT_OVER = 33000             # more than a request of the assistant holds
COUNT_WAIT_S = 30
SAID_S = 60                     # a sanitizer build takes a whole request slowly

FIELDS = {"find": (ALT.SEARCH, "f"), "replace": (ALT.SEARCH, "r"), "save_as": (ALT.FILE, "a")}


def _bottom(s, drain=0.2):
    return s.display(drain=drain)[-1]


def _words_show(s, when):
    assert wait_until(s, lambda: WORDS in s.display(drain=0)[-1], SAID_S, what="the limit words"), \
        "%s the bottom row does not say the input is full: %r" % (when, _bottom(s))


def _paste_until_the_count_shows(s):
    """Start a paste and send single letters until its count lies over the row."""
    s.key(PASTE_BEG + "a", delay=0)

    def one_more():
        s.key("a", delay=0.2)
        return COUNT in _bottom(s, drain=0)

    assert wait_until(s, one_more, COUNT_WAIT_S, what="the paste's count"), _bottom(s)


def _paste_past_the_limit_under_the_count(s, over):
    _paste_until_the_count_shows(s)
    s.key("x" * over, delay=0.1)
    assert WORDS not in _bottom(s, drain=0), "the words were drawn over the paste's count: %r" % _bottom(s)
    s.key("y", delay=0.1)
    s.key("y", delay=0.1)
    s.key(PASTE_END, delay=0.6)


def _paste_past_the_limit_and_stall(s, over):
    """The field is full before the paste falls silent and the note shows."""
    s.key(PASTE_BEG + "x" * over, delay=0.1)
    assert wait_screen(s, NOTE, SAID_S), _bottom(s)
    s.key(PASTE_END, delay=0.6)          # no further letter: nothing says the words a second time


@pytest.mark.parametrize("field", list(FIELDS))
def test_letters_pasted_past_the_limit_leave_the_words(tmp_path, field):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.menu(*FIELDS[field])
        _paste_past_the_limit_under_the_count(s, FIELD_OVER)
        _words_show(s, "after a long paste")
        s.key(LEFT, delay=0.6)
        assert WORDS not in _bottom(s), "the next key left the words: %r" % _bottom(s)


def test_the_words_said_before_the_note_come_back_when_it_goes(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.menu(*FIELDS["find"])
        _paste_past_the_limit_and_stall(s, FIELD_OVER)
        _words_show(s, "after the note of a silent paste")


def test_the_next_key_takes_the_words_of_a_fast_paste_away(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.menu(*FIELDS["find"])
        s.key(PASTE_BEG + "x" * FIELD_OVER + PASTE_END, delay=0.6)
        _words_show(s, "after a fast paste")
        s.key(LEFT, delay=0.6)
        assert WORDS not in _bottom(s), "the next key left the words: %r" % _bottom(s)
        # every refused letter the user types is answered, not only the first
        s.key(ESC + "[F", delay=0.3)
        for again in ("first", "second"):
            s.key("z", delay=0.6)
            _words_show(s, "after the %s typed letter" % again)


def test_pasted_line_breaks_behind_the_cut_leave_the_words(tmp_path):
    """A one-line field drops them, so no further letter says the words again."""
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.menu(*FIELDS["find"])
        s.key(PASTE_BEG + "x" * FIELD_OVER + "\r\r" + PASTE_END, delay=0.6)
        _words_show(s, "after a paste that ends in line breaks")


def _assistant(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok"}
    return WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=env)


@requires("enable-ai")
@pytest.mark.parametrize("paste", [_paste_past_the_limit_under_the_count, _paste_past_the_limit_and_stall],
                         ids=["under-count", "before-note"])
def test_the_assistants_input_row_says_it_too(tmp_path, paste):
    with _assistant(tmp_path) as s:
        s.key(ALT.AI)
        s.key("a", delay=0.6)
        paste(s, PROMPT_OVER)
        _words_show(s, "after the paste into the assistant's row")
