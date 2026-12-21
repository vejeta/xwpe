"""A dialog text field keeps what was typed before a character above Latin-1.

Typing ab<euro>cd into Search > Replace's New Text field used to leave only
"cd": a character of 3 or 4 bytes in UTF-8 (a codepoint of 255 or more) made
the field hand the key back to its dialog as if it were a command, and the
dialog reopened the field with its first-key rule, which replaces the text.
These rows type such characters into the field, move over them with Left,
Right, Home, End, Backspace and Delete, and check the Replace result on disk
(the field's value actually used) and a Find that must hit the typed text.
"""
import pytest
from wpe_driver import WpeSession, ALT

LEFT, RIGHT = "\033[D", "\033[C"
HOME, END = "\033[H", "\033[F"
BACKSPACE = "\x7f"
DELETE = "\033[3~"

EURO = "€"          # 3 bytes
CLEF = "\U0001d11e"      # 4 bytes
EACUTE = "é"        # 2 bytes
ABAR = "ā"          # 2 bytes, codepoint 257 (above Latin-1)
ACCENT = "\u0301"        # a combining acute: no cell of its own
CJK = "中"          # two cells
NEW_TEXT = "\033n"             # Alt-N: the New Text field


def replace_foo_with(tmp_path, typed_keys):
    """Run Replace foo -> (what typed_keys leave in New Text), Change All."""
    with WpeSession(str(tmp_path), "foo\n") as w:
        w.menu(ALT.SEARCH, "r")
        w.key("foo")
        w.key("\033n")                     # Alt-N: New Text
        for k in typed_keys:
            w.key(k, delay=0.3)
        w.key("\033p")                     # Prompt on Replace off
        w.key("\033a")                     # Change All
        w.key("\r")                        # dismiss the "Replaced" note
        w.save()
        assert w.alive()
        return w.text()


# @scenario SC-dialog-field-utf8-01
TYPED = [
    ("euro_inside", ["a", "b", EURO, "c", "d"], "ab" + EURO + "cd"),
    ("clef_inside", ["a", CLEF, "b"], "a" + CLEF + "b"),
    ("two_and_three", [EACUTE, EURO, EACUTE], EACUTE + EURO + EACUTE),
    ("above_latin1_2byte", ["x", ABAR, "y"], "x" + ABAR + "y"),
    ("euro_last", ["a", EURO], "a" + EURO),
]


@pytest.mark.parametrize("label,keys,want", TYPED, ids=[t[0] for t in TYPED])
def test_typing_keeps_the_text_before_a_wide_character(tmp_path, label, keys, want):
    assert replace_foo_with(tmp_path, keys).startswith(want)


# @scenario SC-dialog-field-utf8-02
EDITED = [
    ("backspace_over_euro", ["a", "b", EURO, "c", "d", LEFT, LEFT, BACKSPACE],
     "abcd"),
    ("delete_over_euro", ["a", "b", EURO, "c", "d", LEFT, LEFT, LEFT, DELETE],
     "abcd"),
    ("backspace_over_clef", ["a", CLEF, "b", LEFT, BACKSPACE], "ab"),
    ("delete_over_clef", ["a", CLEF, "b", LEFT, LEFT, DELETE], "ab"),
    ("left_right_over_euro", ["a", EURO, "b", LEFT, LEFT, RIGHT, "X"],
     "a" + EURO + "Xb"),
    ("home_then_right_over_clef", ["a", CLEF, "b", HOME, RIGHT, RIGHT, "X"],
     "a" + CLEF + "Xb"),
    ("end_after_left", ["a", EURO, "b", LEFT, LEFT, END, "X"],
     "a" + EURO + "bX"),
    ("left_over_euro_then_insert", ["a", EURO, LEFT, "X"], "aX" + EURO),
]


@pytest.mark.parametrize("label,keys,want", EDITED, ids=[t[0] for t in EDITED])
def test_cursor_keys_move_over_a_wide_character(tmp_path, label, keys, want):
    assert replace_foo_with(tmp_path, keys).startswith(want)


# @scenario SC-dialog-field-utf8-03
def test_find_field_takes_a_wide_character(tmp_path):
    """Find a typed euro sign: the match is where the cursor lands.

    A "c" stands before the euro sign, so a field that kept only the text
    typed after the euro sign would find that first "c" instead."""
    with WpeSession(str(tmp_path), "c " + EURO + "c d\n") as w:
        w.menu(ALT.SEARCH, "f")
        w.key(EURO, "c", delay=0.3)
        w.key("\r")
        w.key("X")
        w.save()
        t = w.text()
    assert "X" in t and t.index("X") > t.index(EURO), t


def _sgr_click(col, row):
    """An SGR 1006 left press and release at 0-based screen (col, row)."""
    return ("\x1b[<0;%d;%dM" % (col + 1, row + 1),
            "\x1b[<0;%d;%dm" % (col + 1, row + 1))


# @scenario SC-dialog-field-utf8-04
def test_click_after_wide_characters_puts_the_caret_between_letters(tmp_path):
    """A click on the second of three euro signs puts the caret before it.

    The click used to set the caret at the column number taken as a byte
    count, inside the first euro sign's bytes, and the next letter typed
    split it into bytes that are not UTF-8."""
    with WpeSession(str(tmp_path), "foo\n", env_extra={"TERM": "vt220"}) as w:
        w.menu(ALT.SEARCH, "r")
        w.key("foo")
        w.key("\033n")
        for k in (EURO, EURO, EURO):
            w.key(k, delay=0.3)
        rows = w.display()
        y = [i for i, r in enumerate(rows) if EURO * 3 in r][0]
        x = rows[y].index(EURO * 3) + 1
        w.key(*_sgr_click(x, y), delay=0.5)
        w.key("X", delay=0.3)
        w.key("\033p")
        w.key("\033a")
        w.key("\r")
        w.save()
        with open(tmp_path / "t.c", "rb") as fh:
            raw = fh.read()
    assert raw.startswith((EURO + "X" + EURO + EURO).encode()), raw


# @scenario SC-dialog-field-utf8-05
def test_go_to_line_drops_a_wide_character(tmp_path):
    """Go to Line takes digits: 2, a euro sign, 3 goes to line 23.

    The euro sign used to leave the number field, and the field came back
    with its first-key rule, so the 3 replaced the 2."""
    seed = "".join("L%d\n" % i for i in range(1, 40))
    with WpeSession(str(tmp_path), seed) as w:
        w.menu(ALT.SEARCH, "g")
        for k in ("2", EURO, "3"):
            w.key(k, delay=0.3)
        w.key("\r", delay=0.8)
        w.key("X")
        w.save()
        lines = w.text().split("\n")
    assert [i + 1 for i, line in enumerate(lines) if "X" in line] == [23], lines[:25]


# @scenario SC-dialog-field-utf8-06
def test_a_field_steps_over_a_letter_and_its_accent(tmp_path):
    """A letter and the accent typed after it are one character of the field.

    Two Lefts from the end of e<accent>x stand before the pair, so the Z
    typed there gives Ze<accent>x.  A field that steps by code point puts
    the caret between the letter and its accent and the Z splits them."""
    want = "Z" + "e" + ACCENT + "x"
    got = replace_foo_with(tmp_path, ["e", ACCENT, "x", LEFT, LEFT, "Z"])
    assert got.startswith(want), "the field holds %r, wanted %r" % (got[:12], want)


def _field_caret_after(workdir, keys):
    """(the screen rows, the caret column) of the New Text field after @keys.

    The caret is where the field drew it, read from the terminal's own."""
    with WpeSession(workdir, "foo\n") as w:
        w.menu(ALT.SEARCH, "r")
        w.key("foo")
        w.key(NEW_TEXT)
        for k in keys:
            w.key(k, delay=0.3)
        w.key(END, delay=0.4)
        rows = w.display()
        caret = w.screen.cursor.x
    return rows, caret


# @scenario SC-dialog-field-utf8-07
def test_a_field_draws_the_cursor_after_a_wide_letter(tmp_path):
    """A wide letter is two cells, so the caret after 中x is three cells
    right of it, where the caret after three letters of one cell is."""
    wide, wide_caret = _field_caret_after(str(tmp_path), [CJK, "x"])
    plain, plain_caret = _field_caret_after(str(tmp_path), ["a", "b", "c"])
    row = next(r for r in wide if CJK in r)
    at = row.index(CJK)
    assert wide_caret == at + 3, (
        "the caret is at column %d, the cell after 中x is %d:\n%s"
        % (wide_caret, at + 3, "\n".join(wide)))
    assert wide_caret == plain_caret, (
        "中x leaves the caret at %d, abc at %d" % (wide_caret, plain_caret))
    letters = next(r for r in plain if "abc" in r)
    assert plain_caret == letters.index("abc") + 3, (
        "the premise: three letters of one cell leave the caret at %d:\n%s"
        % (plain_caret, "\n".join(plain)))


RLO = "\u202e"      # drawn as the six cells \u202e
HISTORY_BUTTON = "v"


def _new_text_cells(workdir, typed):
    """The cells of the New Text row after typing @typed and Home.

    A cell that holds the second half of a wide letter reads ''."""
    with WpeSession(workdir, "foo\n") as w:
        w.menu(ALT.SEARCH, "r")
        w.key("foo")
        w.key(NEW_TEXT)
        w.key(typed, delay=0.4)
        w.key(HOME, delay=0.4)
        rows = w.display()
        y = next(i for i, r in enumerate(rows) if "New Text" in r)
        return [w.screen.buffer[y][x].data for x in range(w.screen.columns)]


# @scenario SC-dialog-field-utf8-08
EDGE = [
    # 27 letters leave three cells: the six of \u202e do not fit.
    ("escape", "a" * 27 + RLO + "b"),
    # 29 letters leave one cell: the two of a wide letter do not fit.
    ("wide", "a" * 29 + CJK + "b"),
]


@pytest.mark.parametrize("label,typed", EDGE, ids=[e[0] for e in EDGE])
def test_a_field_keeps_a_character_that_does_not_fit_inside_it(tmp_path, label, typed):
    """A character at the field's right edge that does not fit whole is left
    out of the view, as a wide letter on a window's last column is.  Drawn
    anyway, it ran over the field's scroll marker and the history button
    beside the field."""
    plain = _new_text_cells(str(tmp_path), "a" * 31)
    got = _new_text_cells(str(tmp_path), typed)
    shown = "".join(c or "@" for c in plain)
    button = shown.index(HISTORY_BUTTON, shown.index("aaa"))
    marker = button - 2
    assert got[button:] == plain[button:], (
        "the cells from the history button on changed:\n%r\n%r"
        % ("".join(c or "@" for c in got), "".join(c or "@" for c in plain)))
    assert got[marker] != "", (
        "the field's marker cell holds half of a wide letter:\n%r"
        % "".join(c or "@" for c in got))
