"""The last line break of a pasted text and of the editor's own copy of whole lines.

Lines pasted in a terminal, with the terminal's paste marks or without them,
and lines copied inside the editor, are in the file byte for byte, the caret
behind them (the next typed key goes at the start of the line they were put
in front of), and one Undo takes them out.  The same for text another
program copied is in tests/x11/test_clipboard_final_break.py and
tests/wayland/test_clipboard_final_break.py.
"""
import pytest

from wpe_driver import WpeSession

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"
DOWN = ESC + "[B"
RIGHT = ESC + "[C"
HOME = ESC + "[H"
SHIFT_DOWN = ESC + "[1;2B"
CTRL_C = "\x03"
CTRL_V = "\x16"
CTRL_U = "\x15"
BASE = "one two\nthree four\nfive\n"
TYPED = "z"

TEXTS = ["ABC\nDEF\n", "ABC\nDEF\n\n", "\n", "ABC\r\nDEF\r\n", "ABC\nDEF"]
PLACES = {                           # keys, and the byte of BASE the paste goes in front of
    "start of a line": ([DOWN, HOME], len("one two\n")),
    "middle of a line": ([RIGHT] * 4, 4),
}


def _paste_with_marks(text):
    return PASTE_BEG + text + PASTE_END


def _paste_without_marks(text):
    return text.replace("\r\n", "\r").replace("\n", "\r")      # a terminal types its Enter as CR


@pytest.mark.parametrize("how", [_paste_with_marks, _paste_without_marks], ids=["marks", "no marks"])
@pytest.mark.parametrize("place", list(PLACES))
@pytest.mark.parametrize("text", TEXTS, ids=lambda t: repr(t))
def test_a_pasted_text_is_in_the_file_byte_for_byte_with_the_caret_behind_it(tmp_path, how, place, text):
    keys, at = PLACES[place]
    with WpeSession(str(tmp_path), BASE, filename="t.txt") as s:
        for key in keys:
            s.key(key, delay=0.3)
        s.key(how(text), delay=1.0)
        s.key(TYPED, delay=0.3)
        s.save()
        got = s.text()
    want = BASE[:at] + text.replace("\r\n", "\n") + TYPED + BASE[at:]
    assert got == want


@pytest.mark.parametrize("place", list(PLACES))
@pytest.mark.parametrize("lines", [1, 2])
def test_the_editors_own_copy_of_whole_lines_keeps_its_last_break(tmp_path, place, lines):
    keys, at = PLACES[place]
    copied = "".join(BASE.splitlines(True)[:lines])
    with WpeSession(str(tmp_path), BASE, filename="t.txt") as s:
        for _ in range(lines):
            s.key(SHIFT_DOWN, delay=0.3)
        s.key(CTRL_C, delay=0.3)
        s.key(ESC + "[1;5H", delay=0.3)          # Ctrl-Home
        for key in keys:
            s.key(key, delay=0.3)
        s.key(CTRL_V, delay=0.5)
        s.key(TYPED, delay=0.3)
        s.save()
        got = s.text()
    assert got == BASE[:at] + copied + TYPED + BASE[at:]


def test_one_undo_takes_a_pasted_text_with_its_last_break_out(tmp_path):
    with WpeSession(str(tmp_path), BASE, filename="t.txt") as s:
        s.key(DOWN, delay=0.3)
        s.key(HOME, delay=0.3)
        s.key(_paste_with_marks("ABC\nDEF\n"), delay=1.0)
        s.key(CTRL_U, delay=0.5)
        s.save()
        got = s.text()
    assert got == BASE
