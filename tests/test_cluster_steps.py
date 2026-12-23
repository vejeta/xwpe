"""A letter and the accent typed after it are one place of a row.

The body draws a letter with its accents in one cell.  Left, Right,
Backspace, Delete, typing, a click, the ends of a block, Undo, the word steps
and the hit of Find now step over that one place, as the assistant's input
row does, so no key or click puts the cursor between a letter and its accent,
and Backspace and Delete take the whole place.  The bytes of the file stay
what they are.

Every row runs in both key styles (Borland and Modern).  The rows use the
bytes of NFD text: a letter, then U+0301 (and U+0323, U+0302).

Run: WPE_BIN=$PWD/wpe pytest tests/test_cluster_steps.py
"""
import pytest

from wpe_driver import WpeSession

HOME, END, LEFT, RIGHT = "\033[H", "\033[F", "\033[D", "\033[C"
DELETE, BACKSPACE = "\033[3~", "\x7f"
SHIFT_RIGHT = "\033[1;2C"
CTRL_LEFT, CTRL_RIGHT = "\033[1;5D", "\033[1;5C"
ACUTE = "\u0301"
DOT_BELOW = "\u0323"
CIRCUMFLEX = "\u0302"
ZWJ = "\u200d"
STYLES = ["borland", "modern"]
UNDO = {"borland": "\x15", "modern": "\x1a"}       # Ctrl-U, Ctrl-Z


def first_row(tmp_path, seed, keys, style, delay=0.3):
    """Open @seed, press @keys, save, and return the first row as written."""
    with WpeSession(str(tmp_path), seed, env_extra={"XWPE_KEYS": style}) as w:
        w.key(*keys, delay=delay)
        w.save()
        assert w.alive(), "\n".join(w.display())
        with open(tmp_path / "t.c", "rb") as fh:
            return fh.read().split(b"\n")[0]


def nfd(text):
    return text.encode("utf-8")


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("style", STYLES)
def test_right_over_a_letter_and_its_accent_is_one_step(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, RIGHT, "X"), style)
    assert row == nfd("e" + ACUTE + "Xx"), row


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("style", STYLES)
def test_left_over_a_letter_and_its_accent_is_one_step(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (END, LEFT, LEFT, "X"), style)
    assert row == nfd("Xe" + ACUTE + "x"), row


# @scenario SC-cluster-steps-02
@pytest.mark.parametrize("style", STYLES)
def test_backspace_takes_the_letter_with_its_accent(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, RIGHT, BACKSPACE), style)
    assert row == b"x", row


# @scenario SC-cluster-steps-02
@pytest.mark.parametrize("style", STYLES)
def test_delete_takes_the_letter_with_its_accent(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, DELETE), style)
    assert row == b"x", row


# @scenario SC-cluster-steps-03
@pytest.mark.parametrize("style", STYLES)
def test_an_accent_alone_is_one_place(tmp_path, style):
    """An accent with no letter before it (the row's start) is a place of
    its own: Delete takes it, Right steps over it."""
    deleted = first_row(tmp_path, ACUTE + "x", (HOME, DELETE), style)
    assert deleted == b"x", deleted
    typed = first_row(tmp_path, ACUTE + "x", (HOME, RIGHT, "X"), style)
    assert typed == nfd(ACUTE + "Xx"), typed


# @scenario SC-cluster-steps-04
@pytest.mark.parametrize("style", STYLES)
def test_three_accents_on_a_letter_are_one_place(tmp_path, style):
    seed = "e" + ACUTE + DOT_BELOW + CIRCUMFLEX + "x"
    stepped = first_row(tmp_path, seed, (HOME, RIGHT, "X"), style)
    assert stepped == nfd("e" + ACUTE + DOT_BELOW + CIRCUMFLEX + "Xx"), stepped
    erased = first_row(tmp_path, seed, (END, LEFT, BACKSPACE), style)
    assert erased == b"x", erased


# @scenario SC-cluster-steps-05
@pytest.mark.parametrize("style", STYLES)
def test_a_letter_with_a_joiner_is_one_place(tmp_path, style):
    """The joiner is a mark of the letter before it.  Two emoji joined by it
    are two places (the letter owner takes marks, not whole sequences): the
    first emoji with its joiner, then the second."""
    letter = first_row(tmp_path, "a" + ZWJ + "b", (HOME, DELETE), style)
    assert letter == b"b", letter
    man, laptop = "\U0001F468", "\U0001F4BB"
    emoji = first_row(tmp_path, man + ZWJ + laptop, (HOME, DELETE), style)
    assert emoji == nfd(laptop), emoji


# @scenario SC-cluster-steps-06
@pytest.mark.parametrize("style", STYLES)
def test_a_word_step_stops_before_a_word_never_inside_a_place(tmp_path, style):
    seed = "re" + ACUTE + "sume" + ACUTE + " zed"
    forward = first_row(tmp_path, seed, (HOME, CTRL_RIGHT, "X"), style)
    assert forward == nfd("re" + ACUTE + "sume" + ACUTE + " Xzed"), forward
    back = first_row(tmp_path, seed, (END, CTRL_LEFT, CTRL_LEFT, "X"), style)
    assert back == nfd("X" + seed), back


# @scenario SC-cluster-steps-07
@pytest.mark.parametrize("style", STYLES)
def test_a_block_end_is_never_between_a_letter_and_its_accent(tmp_path, style):
    """Shift-Right over the letter marks the letter with its accent: the key
    that removes the block takes both."""
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, SHIFT_RIGHT, BACKSPACE), style)
    assert row == b"x", row


# @scenario SC-cluster-steps-08
@pytest.mark.parametrize("style", STYLES)
def test_undo_gives_back_the_letter_with_its_accent(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x",
                    (HOME, RIGHT, BACKSPACE, UNDO[style]), style)
    assert row == nfd("e" + ACUTE + "x"), row


def _sgr_click(col, row):
    """An SGR 1006 left press and release at 0-based screen (col, row)."""
    return ("\x1b[<0;%d;%dM" % (col + 1, row + 1),
            "\x1b[<0;%d;%dm" % (col + 1, row + 1))


def _start_of(rows, text):
    for y, r in enumerate(rows):
        if text in r:
            return y, r.index(text)
    raise AssertionError("%r is not on the screen:\n%s" % (text, "\n".join(rows)))


# @scenario SC-cluster-steps-09
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("cell,want", [
    (0, "X" + "e" + ACUTE + "xyz"),
    (1, "e" + ACUTE + "Xxyz"),
    (2, "e" + ACUTE + "xXyz"),
])
def test_a_click_puts_the_cursor_on_a_place(tmp_path, style, cell, want):
    """The cell of the letter is the letter and its accent; the cell after it
    is the next letter."""
    with WpeSession(str(tmp_path), "e" + ACUTE + "xyz",
                    env_extra={"XWPE_KEYS": style, "TERM": "vt220"}) as w:
        rows = w.display()
        y, x = _start_of(rows, "\u00e9xyz")
        w.key(*_sgr_click(x + cell, y), delay=0.5)
        w.key("X", delay=0.3)
        w.save()
        with open(tmp_path / "t.c", "rb") as fh:
            row = fh.read().split(b"\n")[0]
    assert row == nfd(want), row


MAXCOL_KEYS = ["\033o", "e", "\033m", "\x7f\x7f\x7f", "8", "\r"]   # Max. Columns 8


# @scenario SC-cluster-steps-10
@pytest.mark.parametrize("style", STYLES)
def test_no_row_starts_with_an_accent_at_the_wrap_of_max_columns(tmp_path, style):
    """A line cut at Max. Columns bytes where a letter ends exactly on the
    margin and its accent would be the next byte: the accent goes to the row
    below with its letter, never alone, and the file keeps its bytes."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 8\n")
    seed = "abcdefge" + ACUTE + "xy\n"
    with WpeSession(str(tmp_path), seed,
                    env_extra={"XWPE_KEYS": style, "HOME": str(tmp_path)}) as w:
        rows = w.display()
        w.save()
        assert w.alive(), "\n".join(rows)
        with open(tmp_path / "t.c", "rb") as fh:
            data = fh.read()
    shown = [r[1:-1].rstrip() for r in rows]
    assert not any(r.startswith((" " + ACUTE, ACUTE)) for r in shown), \
        "a row begins with an accent that lost its letter:\n" + "\n".join(rows)
    assert any("\u00e9xy" in r for r in shown), \
        "the letter and its accent were parted:\n" + "\n".join(rows)
    assert data == nfd(seed), data
