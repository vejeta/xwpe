"""The assistant's input row wraps in the pane's own rows.

A prompt longer than the pane used to stay on one row, and the window
scrolled sideways to follow the caret: every row of the transcript showed
only its tail until Enter sent the prompt.  The input now goes on in rows of
its own under the "> " row, cut at the words the transcript is cut at, and
the transcript is never scrolled.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_input_wrap.py
"""
import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, pane_rows_drawn, wait_screen

pytestmark = requires("enable-ai")

REPLY = "first reply line with several words " * 8
DIGITS = "0123456789" * 10
WORDS = " ".join("word%02d" % n for n in range(1, 21))
PROMPT = "> "
INDENT = "  "
BACKSPACE = "\x7f"
COLS, ROWS = 100, 30
NARROW_COLS = 60
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
       "XWPE_AI_MOCK_REPLY": REPLY}
SOURCE = "int main(void){return 0;}\n"
ASKED = "hi"


def _open_chat(session):
    """The pane with one question answered and the input row armed."""
    session.key(ALT.AI)
    session.key("a", delay=0.6)
    session.key(ASKED, delay=0.2)
    session.key("\r", delay=1.5)
    assert wait_screen(session, "first reply", 20), \
        "the reply never reached the pane:\n" + "\n".join(session.display())


def _input_rows(rows):
    """The rows of the input region: the last "> " row and the rows of the
    same prompt under it."""
    start = max(i for i, row in enumerate(rows) if row.startswith(PROMPT))
    found = [rows[start]]
    for row in rows[start + 1:]:
        if not row.startswith(INDENT) or not row.strip():
            break
        found.append(row)
    return found


def _typed_back(rows):
    """What the input rows hold, without the prompt and the blanks that end
    each row."""
    text = ""
    for row in _input_rows(rows):
        text += row[len(PROMPT):].rstrip()
    return text


def _transcript(rows):
    """The rows above the input, without the blank rows the pane keeps under
    it."""
    start = max(i for i, row in enumerate(rows) if row.startswith(PROMPT))
    return [row.rstrip() for row in rows[:start] if row.strip()]


# @scenario SC-ai-chat-80
def test_a_hundred_characters_wrap_and_the_transcript_stays(tmp_path):
    """A hundred characters typed into the input are shown whole in rows of
    their own, every row of the transcript still starts where it started, and
    erasing the characters gives the pane back as it was."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        before = pane_rows_drawn(s)
        s.key(DIGITS, delay=0.8)
        typed = pane_rows_drawn(s)
        s.key(BACKSPACE * len(DIGITS), delay=0.8)
        erased = pane_rows_drawn(s)
    assert len(_input_rows(typed)) > 1, \
        "the input is on one row:\n" + "\n".join(typed)
    assert _typed_back(typed) == DIGITS, \
        "the input rows do not hold what was typed:\n" + "\n".join(typed)
    assert _transcript(typed) == _transcript(before), \
        "the transcript moved while typing:\n" + "\n".join(typed)
    assert _transcript(erased) == _transcript(before), \
        "the transcript is not as it was after erasing:\n" + "\n".join(erased)
    assert len(_input_rows(erased)) == 1, \
        "the rows of the input stay after erasing:\n" + "\n".join(erased)


# @scenario SC-ai-chat-81
def test_a_long_prompt_breaks_at_its_words(tmp_path):
    """A prompt of twenty words is cut between words, no word is split or
    lost, and the caret ends after the last one."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        s.key(WORDS, delay=0.8)
        rows = pane_rows_drawn(s)
        s.key("!", delay=0.6)
        marked = pane_rows_drawn(s)
    shown = [row[len(PROMPT):].split() for row in _input_rows(rows)]
    assert len(shown) > 1, "the prompt is on one row:\n" + "\n".join(rows)
    assert [w for row in shown for w in row] == WORDS.split(), \
        "a word was split or lost:\n" + "\n".join(rows)
    assert _typed_back(marked).endswith("word20!"), \
        "the character typed next is not after the last word:\n" + \
        "\n".join(marked)


# @scenario SC-ai-chat-82
def test_a_narrower_pane_lays_the_prompt_out_again(tmp_path):
    """The pane made narrower while a long prompt is typed shows the prompt
    whole at the new width and keeps the transcript's rows at their start."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        s.key(WORDS, delay=0.8)
        s.resize(NARROW_COLS, ROWS)
        rows = pane_rows_drawn(s)
    assert [w for row in _input_rows(rows)
            for w in row[len(PROMPT):].split()] == WORDS.split(), \
        "the prompt is not whole after the resize:\n" + "\n".join(rows)
    assert any(row.startswith("You: " + ASKED) for row in rows), \
        "the transcript does not start at its first column:\n" + \
        "\n".join(rows)
