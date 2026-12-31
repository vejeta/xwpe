"""Max. Columns counts the cells a line is drawn in, not its bytes.

Every row compares the bytes on disk with the bytes that went in: a row cut
at another place on the screen must never cut, lose, double or reorder text.
"""
import pytest

from wpe_driver import WpeSession

WIDTH = 40
CELLS = (20, 39, 40, 41, 79, 80, 81)
# one unit of each kind, with the cells it takes
ACCENT, DECOMPOSED = "\u00e9", "e\u0301"
CJK, FACE = "\u4e2d", "\U0001F600"
ENTER, DOWN, HOME, END = "\r", "\x1b[B", "\x1b[H", "\x1b[F"
BACKSPACE = "\x7f"


def of_cells(unit, wide, cells):
    """A line of @cells cells made of @unit, filled up with "x"."""
    return unit * (cells // wide) + "x" * (cells % wide)


def mixed():
    lines = []
    for unit, wide in ((CJK, 2), (ACCENT, 1), (DECOMPOSED, 1), (FACE, 2),
                       ("\t", 8), ("a " + ACCENT + CJK + "-", 6)):
        lines += [of_cells(unit, wide, n) for n in CELLS]
    return "\n".join(lines) + "\n"


def open_file(tmp_path, data, width=WIDTH):
    options = tmp_path / ".config" / "xwpe"
    options.mkdir(parents=True, exist_ok=True)
    (options / "xwperc").write_text("[General]\nMaxColumn : %d\n" % width)
    return WpeSession(str(tmp_path), data.decode(), filename="t.txt")


def saved_after(tmp_path, text, *keys, width=WIDTH):
    """The bytes F2 writes after @keys were typed into a file of @text."""
    session = open_file(tmp_path, text.encode(), width)
    try:
        if keys:
            session.key(*keys)
        session.save()
    finally:
        session.close()
    return (tmp_path / "t.txt").read_bytes()


def test_accents_wrap_at_the_column_he_set(tmp_path):
    session = open_file(tmp_path, (ACCENT * 41 + "\n").encode())
    try:
        shown = session.display()
    finally:
        session.close()
    text = "\n".join(shown) if isinstance(shown, list) else str(shown)
    assert ACCENT * 40 in text
    assert ACCENT * 41 not in text


def test_save_after_one_letter_keeps_every_byte_of_mixed(tmp_path):
    assert saved_after(tmp_path, mixed(), "z") == ("z" + mixed()).encode()


def test_save_keeps_the_line_break_behind_a_full_wide_row(tmp_path):
    text = CJK * 20 + "\nsecond\n"
    assert saved_after(tmp_path, text, DOWN, END, "z") == \
        (CJK * 20 + "\nsecondz\n").encode()


@pytest.mark.parametrize("where", ["start", "middle", "end"])
def test_typing_wide_letters_past_the_margin_and_save(tmp_path, where):
    line = "one two three four"
    at = {"start": 0, "middle": 8, "end": len(line)}[where]
    typed = [CJK] * 45
    keys = [HOME] + ["\x1b[C"] * at + typed
    assert saved_after(tmp_path, line + "\n", *keys) == \
        (line[:at] + "".join(typed) + line[at:] + "\n").encode()


@pytest.mark.parametrize("unit", [CJK, ACCENT, DECOMPOSED, FACE, "\t"])
def test_typing_into_a_full_row_keeps_every_byte(tmp_path, unit):
    line = unit * 30
    keys = [HOME, "\x1b[C", "a", " ", "b"]
    assert saved_after(tmp_path, line + "\nlast\n", *keys) == \
        (unit + "a b" + line[len(unit):] + "\nlast\n").encode()


def test_enter_inside_a_long_wide_row(tmp_path):
    line = CJK * 40
    keys = [HOME] + ["\x1b[C"] * 7 + [ENTER]
    assert saved_after(tmp_path, line + "\n", *keys) == \
        (CJK * 7 + "\n" + CJK * 33 + "\n").encode()


def test_backspace_that_pulls_a_wide_row_up(tmp_path):
    text = CJK * 19 + "a\n" + CJK * 19 + "b\n"
    joined = saved_after(tmp_path, text, DOWN, HOME, BACKSPACE)
    assert joined == (CJK * 19 + "a" + CJK * 19 + "b\n").encode()


def test_crlf_file_with_wide_rows_keeps_every_cr(tmp_path):
    text = mixed().replace("\n", "\r\n")
    assert saved_after(tmp_path, text, "z") == ("z" + text).encode()


@pytest.mark.parametrize("undo", [False, True], ids=["typed", "undone"])
def test_a_letter_at_the_start_of_a_very_long_line_is_saved(tmp_path, undo):
    """One line of 5 MB, as a file a program wrote: each of its 43,000 rows is
    full, so the letter moves a word on every one of them."""
    text = "abcde " * 850000 + "\n"
    keys = [HOME, "x"] + (["\x15"] if undo else [])
    got = saved_after(tmp_path, text, *keys, width=120)
    want = (text if undo else "x" + text).encode()
    assert len(got) == len(want) and got == want


def test_undo_to_the_start_gives_the_old_text(tmp_path):
    text = CJK * 19 + " tail\n"
    keys = [HOME, CJK, CJK, CJK, "\x15", "\x15", "\x15"]
    assert saved_after(tmp_path, text, *keys) == text.encode()
