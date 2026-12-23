"""The assistant's input row wraps in the pane's own rows.

A prompt longer than the pane used to stay on one row, and the window
scrolled sideways to follow the caret: every row of the transcript showed
only its tail until Enter sent the prompt.  The input now goes on in rows of
its own under the "> " row, cut at the words the transcript is cut at, and
the transcript is never scrolled.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_input_wrap.py
"""
import unicodedata

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, pane_rows_drawn, wait_screen

pytestmark = requires("enable-ai")

REPLY = "first reply line with several words " * 8
DIGITS = "0123456789" * 10
WORDS = " ".join("word%02d" % n for n in range(1, 21))
ACCENT = "\u0301"
MARKED_CHUNKS = 6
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


def _cell_row(session, y):
    """Screen row @y as the cells hold it, a mark with the cell it is in."""
    screen = session.screen
    return "".join(screen.buffer[y][x].data or " " for x in range(screen.columns))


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


# @scenario SC-ai-chat-83
def test_a_row_of_the_prompt_never_starts_with_a_mark_cut_from_its_letter(tmp_path):
    """Sixty letters each with an accent typed as a mark, wider than a row:
    the rows break between letters, so no row begins with an accent on a
    blank, the cell the pane draws a mark of no letter in."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        s.key("x", delay=0.2)                  # puts the row's edge between a letter and its mark
        for _ in range(MARKED_CHUNKS):         # ten letters a time, as a typist's
            s.key(("e" + ACCENT) * 10, delay=0.5)
        pane_rows_drawn(s)
        # Read the cells, not the characters of the row: a mark is a character
        # of its own, so a row of marks is longer than the screen is wide.
        rows = [_cell_row(s, y)[1:] for y in range(s.screen.lines)]
    shown = _input_rows(rows)
    assert len(shown) > 1, "the prompt is on one row:\n" + "\n".join(rows)
    assert not any(row[len(PROMPT):].startswith(" " + ACCENT) for row in shown), \
        "a row begins with an accent cut from its letter:\n" + "\n".join(rows)
    # The screen reader composes a letter and its accent, which share a cell:
    # taken apart again, each of the sixty letters has its accent.
    text = unicodedata.normalize("NFD", "".join(shown))
    assert text.count("e") == 60 and text.count(ACCENT) == 60, \
        "a letter or an accent was lost:\n" + "\n".join(rows)


UP, DOWN = "\033[A", "\033[B"
CTRL_A, CTRL_E = "\x01", "\x05"           # Home and End of the prompt


def _typed_rows(tmp_path, keys):
    """The prompt of a hundred digits, then @keys (each a string sent as one
    press, in order), as the input rows read."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        s.key(DIGITS, delay=0.8)
        for key in keys:
            s.key(key, delay=0.4)
        rows = pane_rows_drawn(s)
    return [row[len(PROMPT):] for row in _input_rows(rows)], rows


# @scenario SC-ai-chat-84
def test_up_goes_to_the_row_shown_above_and_down_back(tmp_path):
    """A prompt of two shown rows with no typed line break: Up puts the caret
    in the first row, at the column it was in, and Down in the second."""
    up, rows = _typed_rows(tmp_path, [UP, "A"])
    assert "A" in up[0] and "A" not in up[1], \
        "Up did not go to the row above:\n" + "\n".join(rows)
    down, rows = _typed_rows(tmp_path, [UP, DOWN, "Z"])
    assert "Z" in down[1] and "Z" not in down[0], \
        "Down did not come back to the row below:\n" + "\n".join(rows)


# @scenario SC-ai-chat-85
def test_home_and_end_go_to_the_ends_of_the_shown_row_and_then_of_the_line(tmp_path):
    """Home goes to the start of the row shown and a second Home to the start
    of the line typed; End likewise to the end of the row, then of the line."""
    first, rows = _typed_rows(tmp_path, [CTRL_A, "H"])
    assert first[1].startswith("H"), \
        "Home did not stop at the start of the row shown:\n" + "\n".join(rows)
    second, rows = _typed_rows(tmp_path, [CTRL_A, CTRL_A, "T"])
    assert second[0].startswith("T"), \
        "a second Home did not go to the start of the line:\n" + "\n".join(rows)
    end, rows = _typed_rows(tmp_path, [CTRL_A, CTRL_A, CTRL_E, "E"])
    assert end[0].rstrip().endswith("E") and "E" not in end[1], \
        "End did not stop at the end of the row shown:\n" + "\n".join(rows)
    last, rows = _typed_rows(tmp_path, [CTRL_A, CTRL_A, CTRL_E, CTRL_E, "L"])
    assert last[1].rstrip().endswith("L"), \
        "a second End did not go to the end of the line:\n" + "\n".join(rows)


SGR_PRESS = "\033[<0;%d;%dM"
SGR_RELEASE = "\033[<0;%d;%dm"
CLICKED_DIGITS = 10                       # digits of the row left of the click


# @scenario SC-ai-chat-86
def test_a_click_in_a_wrapped_row_puts_the_caret_there(tmp_path):
    """A click in the first of two shown rows of a prompt: the next letter
    typed goes in at the place clicked, not where the caret was."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        s.key(DIGITS, delay=0.8)
        screen = s.display()
        y = next(i for i, row in enumerate(screen) if row[1:].startswith(PROMPT + "0123"))
        x = screen[y].index(PROMPT + "0123") + len(PROMPT) + CLICKED_DIGITS
        s.key(SGR_PRESS % (x + 1, y + 1), delay=0.2)
        s.key(SGR_RELEASE % (x + 1, y + 1), delay=0.3)
        s.key("C", delay=0.4)
        rows = pane_rows_drawn(s)
    first = _input_rows(rows)[0]
    assert "0123456789C0" in first, \
        "the letter did not go in at the place clicked:\n" + "\n".join(rows)


FAR_RIGHT = 10                             # cells past the row's text the click falls


# @scenario SC-ai-chat-87
def test_a_click_on_the_indent_or_past_a_rows_end_leaves_the_caret_drawn_in_the_text(tmp_path):
    """A click on the blanks before the text of the second row puts the caret
    at that row's start, one past the end of its text at that row's end, and
    the terminal's cursor is drawn there, not at the cell clicked."""
    with WpeSession(str(tmp_path), SOURCE, cols=COLS, rows=ROWS,
                    env_extra=ENV) as s:
        _open_chat(s)
        s.key(DIGITS, delay=0.8)
        screen = s.display()
        y = next(i for i, row in enumerate(screen)
                 if row[1:].startswith(INDENT) and row[3:4].isdigit())
        text_x = 1 + len(INDENT)                  # the frame's cell, then the indent
        last_x = text_x + len(screen[y][text_x:].split()[0]) - 1
        s.key(SGR_PRESS % (2, y + 1), delay=0.2)          # on the indent
        s.key(SGR_RELEASE % (2, y + 1), delay=0.3)
        at_start = (s.screen.cursor.x, s.screen.cursor.y)
        s.key(SGR_PRESS % (last_x + FAR_RIGHT, y + 1), delay=0.2)   # past the end
        s.key(SGR_RELEASE % (last_x + FAR_RIGHT, y + 1), delay=0.3)
        at_end = (s.screen.cursor.x, s.screen.cursor.y)
    assert at_start == (text_x, y), \
        "the caret is not drawn at the row's start: %r, wanted %r" % (at_start, (text_x, y))
    assert at_end == (last_x + 1, y), \
        "the caret is not drawn at the row's end: %r, wanted %r" % (at_end, (last_x + 1, y))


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
