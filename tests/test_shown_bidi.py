"""A character that reorders the text around it is never sent to the screen.

A right-to-left override (U+202E) and the other bidirectional controls have no
width.  Drawn as themselves, a terminal or a font shaper that applies the
bidirectional rule shows the text after them in another order than the file
holds it, so a line can read as something it is not.  The editor draws such a
character as the replacement character, one column wide, in the editor's text
(syntax colouring on or off), and the file keeps its bytes.

These rows write a line with each such character into a file, open it, and
read what the editor sent to the terminal (the bytes) and what the terminal
shows (the screen), then step over the character with the keys and save.  A
program's output in Messages goes through the same cell write.  A byte order
mark at the very start of a file is the file's encoding signature, not text:
it is not shown, and Save writes it back.
"""
import pytest

from wpe_driver import WpeSession, wait_until

HOME, RIGHT = "\033[H", "\033[C"
STAND_IN = "\ufffd"
SHOWN = "\\u%04x"           # the way the body shows such a character: its code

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
    """A line `ab<control>cd` is drawn `ab\\u202ecd` (the control's own code),
    and the bytes the editor wrote to the terminal hold no such control."""
    with WpeSession(str(tmp_path), line_with(ch), filename=filename) as w:
        screen = w.display()
        shot = "\n".join(screen)
        sent = bytes(w.raw)
        at = sent.find(ch.encode("utf-8"))
        assert at < 0, "U+%04X went to the terminal as itself: %r" \
            % (ord(ch), sent[max(0, at - 6):at + 9])
        row = row_of(screen, "ab" + SHOWN % ord(ch) + "cd")
        assert row is not None, "the control is not shown by its code:\n" + shot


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


CTRL_F9 = "\033[20;5~"            # Run
RUN_END_S = 40                    # compile, link, run and report
RETURN_LINE = "Return-Code: 0"
# A program that prints a right-to-left override between two words.  The
# source holds only the escape, so the control itself reaches the screen
# only from the program's output in Messages.
SRC_PRINTS_OVERRIDE = r'''
#include <stdio.h>
int main(void)
{
    printf("out\xe2\x80\xaeput\n");
    return 0;
}
'''


def test_program_output_in_messages_shows_the_stand_in(tmp_path):
    """A program that prints `out<RLO>put` shows `out\\u202eput` in Messages, and
    no U+202E goes to the terminal: the output window is drawn through the
    same cell write as a file."""
    rlo = "\u202e"
    with WpeSession(str(tmp_path), SRC_PRINTS_OVERRIDE, filename="t.c",
                    wait=1.5) as w:
        w.key(CTRL_F9, delay=0.5)
        ended = wait_until(w, lambda: RETURN_LINE in "\n".join(
            w.display(drain=0)), RUN_END_S)
        screen = w.display()
        shot = "\n".join(screen)
        assert ended, "the program's end was not reported:\n" + shot
        sent = bytes(w.raw)
        at = sent.find(rlo.encode("utf-8"))
        assert at < 0, "U+202E went to the terminal as itself: %r" \
            % sent[max(0, at - 6):at + 9]
        assert row_of(screen, "out" + SHOWN % ord(rlo) + "put") is not None, \
            "the override is not shown by its code in the output row:\n" + shot


# A file that starts with the UTF-8 byte order mark: an encoding signature,
# not a character of the text.
BOM_BYTES = b"\xef\xbb\xbf"
BOM_SEED = BOM_BYTES + b"ab\nsecond\n"


@pytest.mark.parametrize("filename", FILES)
def test_a_leading_byte_order_mark_is_not_shown(tmp_path, filename):
    """The first line of a file that starts with a byte order mark reads `ab`
    from the window's first text column, with no stand-in before it, and
    nothing of the mark goes to the terminal."""
    with WpeSession(str(tmp_path), BOM_SEED, filename=filename) as w:
        screen = w.display()
        shot = "\n".join(screen)
        sent = bytes(w.raw)
        assert BOM_BYTES not in sent, "the mark went to the terminal"
        assert row_of(screen, STAND_IN) is None, \
            "the mark is shown as a stand-in:\n" + shot
        first = row_of(screen, "ab")
        assert first is not None, "the first line is not shown:\n" + shot
        second = row_of(screen, "second")
        assert second is not None and \
            first.index("ab") == second.index("second"), \
            "the first line does not start in the text's first column:\n" \
            + shot


@pytest.mark.parametrize("filename", FILES)
def test_a_leading_byte_order_mark_is_saved_back(tmp_path, filename):
    """X typed at the start of the first line goes before `ab`, and the save
    writes the byte order mark back first, then `Xab`: the file keeps its
    signature and the user's edit lands where the user saw the cursor."""
    with WpeSession(str(tmp_path), BOM_SEED, filename=filename) as w:
        w.key(HOME, delay=0.3)
        w.key("X", delay=0.3)
        w.save()
        saved = w.disk()
    expected = BOM_BYTES + b"Xab\nsecond\n"
    assert saved == expected, "%r != %r" % (saved, expected)
