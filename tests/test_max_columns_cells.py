"""Max. Columns counts the cells a line is drawn in, not its bytes.

Every row compares the bytes on disk with the bytes that went in: a row cut
at another place on the screen must never cut, lose, double or reorder text.
"""
import os
import signal

import pytest

from wpe_driver import ALT, WpeSession, wait_until

WIDTH = 40
UNDO, REDO, DELETE, F3 = "\x15", "\x12", "\x1b[3~", "\033OR"
TEXT_START = "\x1b[5;5~"         # Ctrl-Page Up
END_WAIT_S = 10          # the editor ends, or writes its copy, within this
HISTORY_KEYS = 40        # more Undo or Redo keys than the row makes changes
SCREEN_ROWS = 60         # a screen that shows all rows of the short files
CELLS = (20, 39, 40, 41, 79, 80, 81)
# one unit of each kind, with the cells it takes
ACCENT, DECOMPOSED = "\u00e9", "e\u0301"
CJK, FACE = "\u4e2d", "\U0001F600"
JOINER = "\u200d"
FAMILY = JOINER.join("\U0001F468\U0001F469\U0001F467\U0001F466")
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


def open_file(tmp_path, data, width=WIDTH, options=""):
    folder = tmp_path / ".config" / "xwpe"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "xwperc").write_text("[General]\nMaxColumn : %d\n%s"
                                   % (width, options))
    return WpeSession(str(tmp_path), data.decode(), filename="t.txt",
                      rows=SCREEN_ROWS)


def text_rows(session):
    """The rows from the start of the text, without the window's frame (the
    frame's side is drawn as "x" here, its corners as other letters)."""
    session.key(TEXT_START, delay=0.8)
    return [row[1:-1].rstrip() for row in session.display()
            if row.startswith("x")]


def rows_and_bytes(tmp_path, data):
    """What a new session shows of a file of @data, and the bytes it saves
    after a letter was typed and taken back."""
    session = open_file(tmp_path, data)
    try:
        shown = text_rows(session)
        session.key("z", UNDO)
        session.save()
    finally:
        session.close()
    return shown, (tmp_path / "t.txt").read_bytes()


def replace_all(session, what, by):
    """Search > Replace, change all, and close the box that counts them."""
    session.key(ALT.SEARCH, "r", what, "\033n", by, "\033p", "\033a",
                delay=0.8)
    session.key(ENTER, delay=0.8)


def set_option(session, field, value):
    """Alt-O e: give the numeric field Alt-@field the value @value."""
    session.key(ALT.OPTIONS, delay=0.5)
    session.key("e", delay=0.7)
    session.key("\033" + field, delay=0.4)
    session.key(HOME, *[DELETE] * 4, delay=0.2)
    session.key(*value, delay=0.2)
    session.key(ENTER, delay=0.8)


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


@pytest.mark.parametrize("typed", [False, True], ids=["read", "typed"])
def test_a_row_of_family_emoji_is_as_wide_as_max_columns(tmp_path, typed):
    """A family is 25 bytes in two cells: the row ends at the last column all the same."""
    fits = WIDTH // 2
    line = FAMILY * (fits + 1)
    session = open_file(tmp_path, b"\n" if typed else (line + "\n").encode())
    try:
        if typed:
            for _ in range(fits + 1):
                session.key(FAMILY, delay=0.1)
        session.key(TEXT_START, delay=0.8)
        # the plain screen keeps the last joiner of each family
        rows = [row.count(JOINER) for row in session.display()]
        session.key("z", UNDO)
        session.save()
    finally:
        session.close()
    first = next(y for y, count in enumerate(rows) if count)
    assert rows[first:first + 2] == [fits, 1], rows
    assert (tmp_path / "t.txt").read_bytes().startswith((line + "\n").encode())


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


def test_the_recovery_copy_holds_the_wide_text(tmp_path):
    session = open_file(tmp_path, mixed().encode())
    try:
        session.key("z")
        os.kill(session.proc.pid, signal.SIGTERM)
        session.ended_within(END_WAIT_S)
    finally:
        session.close()
    assert (tmp_path / "t.txt.ESV").read_bytes() == ("z" + mixed()).encode()


def test_the_autosave_copy_holds_the_wide_text(tmp_path):
    copy = tmp_path / "t.txt.ASV"
    wanted = [("z" * n + mixed()).encode() for n in (1, 2, 3)]
    session = open_file(tmp_path, mixed().encode(),
                        options="Autosave : 2\nMaxChanges : 2\n")
    try:
        for _ in wanted:
            session.key("z")
        assert wait_until(session,
                          lambda: copy.exists() and copy.read_bytes() in wanted,
                          END_WAIT_S, what="the autosave to hold the text")
    finally:
        session.close()


def test_replace_all_wraps_as_the_reader(tmp_path):
    text = ("a bb cc " * 12 + "\n") * 3 + "aaaaaaaa" * 9 + "\ntail\n"
    wanted = text.replace("a", CJK).encode()
    session = open_file(tmp_path, text.encode())
    try:
        replace_all(session, "a", CJK)
        replaced = text_rows(session)
        session.save()
    finally:
        session.close()
    assert (tmp_path / "t.txt").read_bytes() == wanted
    assert rows_and_bytes(tmp_path, wanted) == (replaced, wanted)


def test_a_file_reopened_has_the_same_rows_and_bytes(tmp_path):
    lines = [ACCENT * 41, CJK * 21, DECOMPOSED * 45, FACE * 30,
             "one two " + CJK * 20 + " three " + ACCENT * 50]
    wanted = ("\n".join(lines) + "\n\n").encode()
    session = open_file(tmp_path, b"\n")
    try:
        for line in lines:
            session.key(*line, delay=0.02)
            session.key(ENTER)
        typed = text_rows(session)
        session.save()
    finally:
        session.close()
    assert (tmp_path / "t.txt").read_bytes() == wanted
    assert rows_and_bytes(tmp_path, wanted) == (typed, wanted)


def test_redo_to_the_end_gives_the_edited_text(tmp_path):
    text = CJK * 30 + " a " + ACCENT * 50 + "\n" + "a last one\n"
    session = open_file(tmp_path, text.encode(), options="NumUndo : 99\n")
    try:
        session.key(HOME, CJK, ACCENT)
        session.menu(ALT.BLOCK, "o")
        session.menu(ALT.EDIT, "c")
        session.menu(ALT.EDIT, "p")
        replace_all(session, "a", CJK)
        session.key(HOME, DELETE, DELETE)
        session.save()
        edited = (tmp_path / "t.txt").read_bytes()
        session.key(*[UNDO] * HISTORY_KEYS, delay=0.3)
        session.save()
        undone = (tmp_path / "t.txt").read_bytes()
        session.key(*[REDO] * HISTORY_KEYS, delay=0.3)
        session.save()
    finally:
        session.close()
    assert edited != text.encode()
    assert undone == text.encode()
    assert (tmp_path / "t.txt").read_bytes() == edited


def test_undo_after_tabstops_was_changed(tmp_path):
    """18 tabs and letters are 36 cells with Tabstops 2 and 144 with 8: Undo
    puts back bytes that now need more than one row."""
    text = "\tx" * 18 + "\nlast\n"
    session = open_file(tmp_path, text.encode(), options="Tab : 2\n")
    try:
        session.key(HOME, *[DELETE] * 6)
        set_option(session, "t", "8")
        assert any("x" + " " * 7 + "x" in row for row in text_rows(session)), \
            "Tabstops did not change"
        session.key(*[UNDO] * 6)
        session.save()
    finally:
        session.close()
    assert (tmp_path / "t.txt").read_bytes() == text.encode()


def test_a_block_moved_to_a_window_of_another_width(tmp_path):
    """The first window keeps 40 columns, the one opened after the option was
    changed has 80: the text is copied to the wide one and moved back."""
    text = mixed()
    (tmp_path / "b.txt").write_bytes(b"y" * 70 + b"\n")
    session = open_file(tmp_path, text.encode())
    try:
        session.menu(ALT.BLOCK, "o")
        session.menu(ALT.EDIT, "c")
        set_option(session, "m", "80")
        session.key(F3, delay=1.2)
        session.key("b.txt", delay=0.6)
        session.key(ENTER, delay=1.2)
        assert any("y" * 70 in row for row in text_rows(session)), \
            "the second window is not wider than the first"
        session.menu(ALT.EDIT, "p")
        # Mark Whole ends before the last line's break, so none is copied
        both = (text[:-1] + "y" * 70 + "\n").encode()
        session.save(path=str(tmp_path / "b.txt"))
        assert (tmp_path / "b.txt").read_bytes() == both
        session.menu(ALT.BLOCK, "o")
        session.menu(ALT.EDIT, "t")
        session.key("\0331", delay=0.8)
        session.menu(ALT.BLOCK, "o")
        session.menu(ALT.EDIT, "d")
        session.menu(ALT.EDIT, "p")
        session.save()
    finally:
        session.close()
    assert (tmp_path / "t.txt").read_bytes() == both
