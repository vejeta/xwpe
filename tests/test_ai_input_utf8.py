"""The chat input caret lands AFTER an accented character, not on top of it.

The AI pane's input row stores UTF-8 bytes and is drawn by the ordinary editor
cursor code, which treats the caret x as a BYTE offset and collapses a
multi-byte glyph to its single display column itself (e_utf8_visual_step).  The
input caret must therefore be a byte offset too.  Returning a glyph count put
the caret on the trailing byte of an e-acute, so e_cursor drew it one column too
far left -- the cursor "stuck" on top of the accented character while typing.

Runs only against a --enable-ai build (Alt-A is compiled out otherwise).
"""
import os
import re
import subprocess
import unicodedata

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, WPE_BIN

E_ACUTE = "é"   # precomposed U+00E9, sent to the pty as UTF-8 c3 a9


pytestmark = requires("enable-ai")


# @scenario SC-ai-chat-25
def test_input_caret_after_accented_char(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "ok"}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.AI); s.key("a", delay=0.6)      # Ask -> the "> " input row
        s.key("a" + E_ACUTE, delay=0.4)           # type 'a' then e-acute
        rows = s.display()
        cy, cx = s.screen.cursor.y, s.screen.cursor.x

    assert any(">" in r and E_ACUTE in r for r in rows), \
        "the accented char did not render in the input row:\n" + "\n".join(rows)
    # The caret sits just PAST the e-acute: the cell to its left is the glyph.
    assert cx >= 1 and rows[cy][cx - 1] == E_ACUTE, (
        "caret is not immediately after the e-acute (row=%r cx=%d):\n%s"
        % (rows[cy], cx, "\n".join(rows)))
    # And it is NOT parked on top of the e-acute (the pre-fix symptom).
    assert rows[cy][cx] != E_ACUTE, \
        "caret is sitting on top of the e-acute:\n" + "\n".join(rows)


CJK = "\u65e5"          # 26085, 3-byte, wcwidth 2
EMOJI = "\U0001F600"    # 128512, 4-byte, wcwidth 2


# @scenario SC-ai-chat-25
@pytest.mark.parametrize("ch", [CJK, EMOJI], ids=["cjk", "emoji"])
def test_input_wide_char_types_and_renders(tmp_path, ch):
    # A wide (2-column) character -- CJK / emoji, codepoint >= U+0100 -- must
    # type into the AI input and render.  It used to be swallowed by the ncurses
    # key path (mistaken for a KEY_ code), so nothing appeared.  The caret must
    # also advance PAST it, not stick on it.
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "ok"}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        s.key("A" + ch, delay=0.4)
        rows = s.display()
        cy, cx = s.screen.cursor.y, s.screen.cursor.x
    row = rows[cy]
    assert ch in row, \
        "the wide char did not render in the AI input row:\n" + "\n".join(rows)
    col = row.find(ch)
    assert cx > col, (
        "caret did not advance past the wide char (col=%d cx=%d):\n%s"
        % (col, cx, "\n".join(rows)))


def test_pane_prints_accented_cjk_emoji(tmp_path):
    # The AI transcript renders any UTF-8 the model returns -- accented, CJK and
    # emoji alike -- the same way the editor renders buffer text.  Drive a mock
    # reply carrying all three and confirm each glyph reaches the pane.
    reply = "caf\u00e9 \u65e5\u672c\u8a9e \U0001F600 done"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply}
    import time
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        s.key("hi", delay=0.1)
        s.key("\r", delay=1.0)
        time.sleep(2)
        joined = "\n".join(s.display())
    for glyph in ("caf\u00e9", "\u65e5\u672c\u8a9e", "\U0001F600"):
        assert glyph in joined, \
            "the AI pane did not render %r:\n%s" % (glyph, joined)


ACCENT = "\u0301"        # a combining acute: no cell of its own
LEFT = "\033[D"
INPUT_PROMPT = "> "
COMPOSER_ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
                "XWPE_AI_MOCK_REPLY": "ok"}


def _composer_letters(rows):
    """The letters of the input row, in the order the row holds them."""
    for row in rows:
        at = row.find(INPUT_PROMPT)
        if at < 0:
            continue
        text = re.split(r"  +", row[at + len(INPUT_PROMPT):])[0]
        # A letter and its accent share a cell; the screen reader composes
        # them, so the accent is taken off again to read the letters typed.
        text = unicodedata.normalize("NFD", text)
        return "".join(ch for ch in text if ch.isalpha())
    return ""


# @scenario SC-ai-chat-25
def test_the_composer_steps_over_an_accent(tmp_path):
    """Left steps over a letter and the accent typed after it as one
    character, so the Z typed after two Lefts lands before the pair."""
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=COMPOSER_ENV, filename="t.c") as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        for k in ("e", ACCENT, "x"):
            s.key(k, delay=0.3)
        s.key(LEFT, delay=0.3)
        s.key(LEFT, delay=0.3)
        s.key("Z", delay=0.4)
        rows = s.display()
        assert s.alive(), "wpe died in the input row:\n%s" % "\n".join(rows)
    assert _composer_letters(rows) == "Zex", (
        "the input row holds %r, wanted the Z before the letter and its "
        "accent:\n%s" % (_composer_letters(rows), "\n".join(rows)))


UP = "\033[A"
CTRL_J = "\n"            # a new line in the input
EURO = "\u20ac"          # three bytes, one cell


def _composer_rows(rows):
    """The input's lines as drawn: the row after the prompt and the rows
    below it, trailing blanks off."""
    for at, row in enumerate(rows):
        if INPUT_PROMPT in row:
            first = row[row.find(INPUT_PROMPT) + len(INPUT_PROMPT):]
            return [first.rstrip(" a\u2592\u25ae")] + [
                r[2:].rstrip(" a\u2592\u25ae") for r in rows[at + 1:at + 2]]
    return []


# @scenario SC-ai-chat-25
def test_up_keeps_the_caret_between_characters(tmp_path):
    """Up keeps the caret's column as the screen shows it.  From the end of
    the second line "ab" (column 2) it goes to column 2 of "\u20acx", after
    the x; a caret moved by bytes landed inside the euro sign's three bytes
    and the Z typed there broke it."""
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=COMPOSER_ENV, filename="t.c") as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        for k in (EURO, "x", CTRL_J, "a", "b", UP, "Z"):
            s.key(k, delay=0.3)
        rows = s.display()
        assert s.alive(), "wpe died in the input row:\n%s" % "\n".join(rows)
    lines = _composer_rows(rows)
    assert lines and lines[0] == EURO + "xZ", (
        "the input's first line is %r, wanted %r:\n%s"
        % (lines[0] if lines else None, EURO + "xZ", "\n".join(rows)))
