"""A character that reorders the text around it is never sent to the screen.

A right-to-left override (U+202E) and the other bidirectional controls have no
width.  Drawn as themselves, a terminal or a font shaper that applies the
bidirectional rule shows the text after them in another order than the file
holds it, so a line can read as something it is not.  The editor draws such a
character as the replacement character, one column wide, in the editor's text
(syntax colouring on or off), and the file keeps its bytes.

These rows write a line with each such character into a file, open it, and
read what the editor sent to the terminal (the bytes) and what the terminal
shows (the screen), then step over the character with the keys and save.
"""
import pytest

from wpe_driver import WpeSession

HOME, RIGHT = "\033[H", "\033[C"
STAND_IN = "\ufffd"

# Every character wpe_shown_is_format_char names: the embeddings and overrides,
# the isolates, the direction marks, the Arabic letter mark and the byte order
# mark.
CONTROLS = [
    ("LRE", "\u202a"), ("RLE", "\u202b"), ("PDF", "\u202c"),
    ("LRO", "\u202d"), ("RLO", "\u202e"),
    ("LRI", "\u2066"), ("RLI", "\u2067"), ("FSI", "\u2068"), ("PDI", "\u2069"),
    ("LRM", "\u200e"), ("RLM", "\u200f"), ("ALM", "\u061c"), ("BOM", "\ufeff"),
]
# The two painters of the editor's text: with and without syntax colouring.
FILES = ["t.txt", "t.c"]

ids = [name for name, _ in CONTROLS]


def line_with(ch):
    """The seed: a line where @ch sits between two words."""
    return "ab" + ch + "cd\nsecond\n"


def row_of(screen, needle):
    """The screen row that holds @needle, or None."""
    return next((r for r in screen if needle in r), None)


@pytest.mark.parametrize("filename", FILES)
@pytest.mark.parametrize("name,ch", CONTROLS, ids=ids)
def test_the_control_is_not_sent_and_the_cell_shows_a_stand_in(
        tmp_path, name, ch, filename):
    """A line `ab<control>cd` is drawn `ab�cd`, and the bytes the editor wrote
    to the terminal hold no such control."""
    with WpeSession(str(tmp_path), line_with(ch), filename=filename) as w:
        screen = w.display()
        shot = "\n".join(screen)
        sent = bytes(w.raw)
        at = sent.find(ch.encode("utf-8"))
        assert at < 0, "U+%04X went to the terminal as itself: %r" \
            % (ord(ch), sent[max(0, at - 6):at + 9])
        row = row_of(screen, "ab" + STAND_IN + "cd")
        assert row is not None, "no stand-in in the cell:\n" + shot


@pytest.mark.parametrize("filename", FILES)
@pytest.mark.parametrize("name,ch", CONTROLS, ids=ids)
def test_the_cursor_steps_over_it_as_one_cell_and_save_keeps_the_bytes(
        tmp_path, name, ch, filename):
    """Three Right keys from the start of `ab<control>cd` land after the
    control: an X typed there is saved between it and `cd`, and the file holds
    the control's own bytes."""
    with WpeSession(str(tmp_path), line_with(ch), filename=filename) as w:
        w.key(HOME, RIGHT, RIGHT, RIGHT, delay=0.3)
        w.key("X", delay=0.3)
        w.save()
        saved = w.disk()
    expected = ("ab" + ch + "Xcd\nsecond\n").encode("utf-8")
    assert saved == expected, "%r != %r" % (saved, expected)
