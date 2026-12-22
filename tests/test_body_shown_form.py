"""The text body shows a byte that is no character, and a character that
reorders the text, by their value, as the dialogs do.

A file with the bytes 0xff and 0xa9 (Latin-1 letters to a reader who guesses),
a lone 0x85, a cut lead byte and U+202E (right-to-left override) used to show
as letters, a blank, a question mark and a replacement character: a file that
is not what it looks like.  Each byte is now \\xnn in four cells and the
override \\u202e in six, in the plain painter and in the syntax painter, and
the text after them keeps its columns.

Run: WPE_BIN=$PWD/wpe pytest tests/test_body_shown_form.py
"""
import pytest

from wpe_driver import WpeSession

SEED = b"q\xffw\xa9e\x85r\xc3t\xe2\x80\xaeZ end\nnext\n"
SHOWN = r"q\xffw\xa9e\x85r\xc3t\u202eZ end"
PAINTERS = ["t.txt", "t.c"]          # the plain painter and the syntax painter


ACCENTS = "re\u0301sume\u0301|end\nresume|end\n"        # an accent typed after its letter
ACCENTS_SEED = ACCENTS.encode("utf-8")


# @scenario SC-body-shown-02
@pytest.mark.parametrize("name", PAINTERS)
def test_a_letter_and_its_accent_take_one_cell(tmp_path, name):
    """A letter with the accent typed after it is one cell, as the terminal
    draws it: the bar after "resume" with two accents stands in the same
    column as after the plain word."""
    with WpeSession(str(tmp_path), ACCENTS_SEED, filename=name) as w:
        rows = w.display()
    bars = [r for r in rows if "|end" in r]
    assert len(bars) == 2, "the two lines are not on the screen:\n" + "\n".join(rows)
    accented = bars[0]
    plain = bars[1]
    assert "resume|end" in plain, "the plain line is not the second:\n" + plain
    assert accented.index("|") == plain.index("|"), \
        "the accents take a cell of their own:\n%s\n%s" % (accented, plain)


# @scenario SC-body-shown-01
@pytest.mark.parametrize("name", PAINTERS)
def test_a_byte_that_is_no_character_is_shown_by_its_value(tmp_path, name):
    """Every such byte is its \\xnn, the override its \\u202e, and the text
    after them is where its cells put it."""
    with WpeSession(str(tmp_path), SEED, filename=name) as w:
        rows = w.display()
    row = next((r for r in rows if "Z end" in r), None)
    assert row is not None, "the line is not on the screen:\n" + "\n".join(rows)
    assert SHOWN in row, "the bytes are not shown by their value:\n" + row
    assert "\ufffd" not in "\n".join(rows) and "\u00ff" not in row, \
        "a byte is still drawn as a letter or a replacement:\n" + row

