"""The pixels of a letter and the accent typed after it, on the graphical
editor (X11; the native Wayland twin runs these bodies).

The window's picture is compared cell by cell.  A line with the accent as a
character of its own is drawn as the same line with the letter that has the
accent in it, plain and selected; a language server's problem colours the
letter and the accent; and no pixel of an accent stays behind when its letter is
deleted, or lies in the cell beside it.

Geometry (the fixture pins the font, XWPE_FONT_SIZE=10): a cell is 8 by 17
pixels and the first text cell's top left is at (8, 34).
"""
import atexit
import importlib.util
import pathlib
import shutil
import tempfile

import pytest

pytest.importorskip("PIL")  # python3-pil; skip cleanly if absent
from PIL import ImageChops

from gui_owner import holds_within

CELL_W = 8
CELL_H = 17
TEXT_X0 = 8                 # the left edge of column 0
TEXT_Y0 = 34                # the top edge of the first text row
COMPARED_COLS = 20
WAIT_S = 10

ACCENT = "\u0301"
NFD_E, NFC_E = "e" + ACCENT, "\u00e9"

# line 0 holds the cursor; the pairs follow
LINES = ["cursor",
         "x" + NFD_E + "y" + NFD_E, "x" + NFC_E + "y" + NFC_E,   # 1, 2
         "", "",                                                 # 3, 4
         ACCENT + "  z", "   z",                                 # 5, 6
         ""]
JOINED, PRECOMPOSED, EMPTY = 1, 2, 3
ALONE, NO_MARK = 5, 6
SEED = {"XWPE_TEST_SOURCE": ("\n".join(LINES) + "\n").encode("utf-8"),
        "XWPE_TEST_FILE": "t.txt"}


def _cells(image, line, col, count=1):
    """The picture of @count cells of a text line."""
    left = TEXT_X0 + CELL_W * col
    top = TEXT_Y0 + CELL_H * line
    return image.crop((left, top, left + CELL_W * count, top + CELL_H))


def _same(a, b):
    return ImageChops.difference(a, b).getbbox() is None


def _has_ink(cell):
    return len(cell.getcolors(CELL_W * CELL_H)) > 1


MAN, TONE = "\U0001F468", "\U0001F3FD"
FAMILY = "\u200d".join((MAN, "\U0001F469", "\U0001F467", "\U0001F466"))
# Each of these is one picture of two cells, other than the one of its first character.
SEQUENCES = [FAMILY, MAN + TONE, "\u2764\ufe0f", "1\ufe0f\u20e3", "\U0001F1EA\U0001F1F8"]
EMOJI_LINES = ["cursor", "xxZED", MAN + "ZED"] + [s + "ZED" for s in SEQUENCES] + [""]
EMOJI_SEED = {"XWPE_TEST_SOURCE": "\n".join(EMOJI_LINES).encode("utf-8"), "XWPE_TEST_FILE": "t.txt"}


@pytest.mark.parametrize("xwpe", [EMOJI_SEED], indirect=True)
def test_an_emoji_sequence_is_one_picture_of_two_cells(xwpe):
    """The text behind stands in the third cell and has no ink of the emoji in it; the emoji fills its two cells."""
    image = xwpe.screenshot()
    behind = _cells(image, 1, 2, 4)
    assert _has_ink(_cells(image, 1, 2)), "no letter where one is expected"
    for line, sequence in enumerate(SEQUENCES, 3):
        assert _same(_cells(image, line, 2, 4), behind), ascii(sequence)
        for half in (0, 1):
            assert _has_ink(_cells(image, line, half)), "%s has nothing in cell %d" % (ascii(sequence), half)
        assert not _same(_cells(image, line, 0, 2), _cells(image, 2, 0, 2)), ascii(sequence)


@pytest.mark.parametrize("xwpe", [SEED], indirect=True)
def test_an_accent_is_drawn_joined_to_its_letter(xwpe):
    """The two spellings of a word have the same picture."""
    image = xwpe.screenshot()
    assert _has_ink(_cells(image, JOINED, 1)), "no letter where one is expected"
    assert _same(_cells(image, JOINED, 0, COMPARED_COLS),
                 _cells(image, PRECOMPOSED, 0, COMPARED_COLS))


@pytest.mark.parametrize("xwpe", [SEED], indirect=True)
def test_an_accent_alone_is_drawn_in_its_own_cell(xwpe):
    """An accent with no letter has its ink in its cell, none beside it."""
    image = xwpe.screenshot()
    assert _has_ink(_cells(image, ALONE, 0)), "the accent alone is not drawn"
    assert _same(_cells(image, ALONE, 1, COMPARED_COLS),
                 _cells(image, NO_MARK, 1, COMPARED_COLS))


@pytest.mark.parametrize("xwpe", [SEED], indirect=True)
def test_nothing_is_left_of_a_deleted_letter_and_its_accent(xwpe):
    """Backspace over the letters, and over the accent alone, leaves the
    picture of an empty line."""
    empty = _cells(xwpe.screenshot(), EMPTY, 0, COMPARED_COLS)
    xwpe.key("Down", "End", *["BackSpace"] * 4)
    xwpe.key(*["Down"] * 4, "End", *["BackSpace"] * 4)
    xwpe.key("ctrl+Home")
    image = xwpe.screenshot()
    assert _same(_cells(image, JOINED, 0, COMPARED_COLS), empty)
    assert _same(_cells(image, ALONE, 0, COMPARED_COLS), empty)


@pytest.mark.parametrize("xwpe", [SEED], indirect=True)
def test_the_selection_covers_the_letter_with_its_accent(xwpe):
    """Selected, the two spellings still have one picture, and it is not the
    picture they had before."""
    before = _cells(xwpe.screenshot(), JOINED, 1)
    xwpe.key(*["shift+Down"] * 3)
    image = xwpe.screenshot()
    assert not _same(_cells(image, JOINED, 1), before), "the letter is not selected"
    assert _same(_cells(image, JOINED, 0, COMPARED_COLS),
                 _cells(image, PRECOMPOSED, 0, COMPARED_COLS))


# Pairs of lines that have one picture: a letter and two accents and the letter
# that has both (a below and above, then two above), and a letter that has one
# of the two, with the other left to draw over it.
STACKED = [("a\u0323\u0302", "\u1ead"), ("u\u0308\u0304", "\u01d6"),
           ("e\u0301\u0304", "\u00e9\u0304")]
STACKED_TEXT = "".join(
    "cursor\n" if not typed else "x%sy\nx%sy\n" % (typed, whole)
    for typed, whole in [("", "")] + STACKED)
STACKED_SEED = {"XWPE_TEST_SOURCE": STACKED_TEXT.encode("utf-8"),
                "XWPE_TEST_FILE": "t.txt"}


@pytest.mark.parametrize("xwpe", [STACKED_SEED], indirect=True)
def test_a_letter_with_two_accents_is_drawn_as_the_letter_that_has_them(xwpe):
    """Both spellings of each pair have one picture."""
    image = xwpe.screenshot()
    assert _has_ink(_cells(image, 1, 1)), "no letter where one is expected"
    unlike = [ascii(typed) for k, (typed, _) in enumerate(STACKED)
              if not _same(_cells(image, 1 + 2 * k, 0, COMPARED_COLS),
                           _cells(image, 2 + 2 * k, 0, COMPARED_COLS))]
    assert not unlike, "drawn unlike the letter that has the accents: %s" \
        % ", ".join(unlike)


@pytest.mark.parametrize("xwpe", [STACKED_SEED], indirect=True)
def test_a_letter_drawn_composed_is_saved_as_it_was_typed(xwpe):
    """Saved, the file holds the letters and the accents it held."""
    path = pathlib.Path(xwpe.srcfile)
    seeded = STACKED_TEXT.encode("utf-8")
    xwpe.key("End", "z", "F2")
    wanted = seeded.replace(b"cursor", b"cursorz")
    assert holds_within(lambda: path.read_bytes() == wanted, "the file saved",
                        WAIT_S), path.read_bytes()


def _load_support():
    """The terminal rows' stand-in server.  Its module goes by another name
    here: this folder has a module of the same name."""
    path = pathlib.Path(__file__).resolve().parents[1] / "test_lsp_positions.py"
    spec = importlib.util.spec_from_file_location("lsp_positions_for_pixels", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


lp = _load_support()
KIND = "N1"
MARKED = "    /* " + NFD_E + " */ "
LETTER = 7                  # the letter's column and unit; its accent is unit 8
lp.FIXTURES[KIND] = (MARKED + "int total = add(2, 3);", MARKED + "return bad_symbol;")
_STUB = tempfile.mkdtemp(prefix="xwpe-clpix-")
atexit.register(shutil.rmtree, _STUB, True)
_CONFIG = lp.fake_config(KIND, "utf-16")
_CONFIG["diag"]["start"], _CONFIG["diag"]["end"] = LETTER + 1, LETTER + 2
_ENV = lp._env(pathlib.Path(_STUB), _CONFIG)
PROBLEM = {"XWPE_TEST_SOURCE": lp.source(KIND), "XWPE_TEST_FILE": "demo.c",
           "PATH": _ENV["PATH"], "XWPE_LSP_TRACE": _ENV["XWPE_LSP_TRACE"]}


def _colours(cell):
    """The colours of a cell's pixels."""
    return {colour for _count, colour in cell.getcolors(CELL_W * CELL_H)}


@pytest.mark.parametrize("xwpe", [PROBLEM], indirect=True)
def test_a_problem_on_the_accent_colours_letter_and_accent(xwpe):
    """A problem reported on the accent alone colours the whole letter: no
    pixel keeps a colour it has on the line with no problem, and the cells
    beside it are as there."""
    def cell(line, col):
        return _cells(xwpe.screenshot(), line, col)

    xwpe.key("alt+q", "e")
    assert holds_within(
        lambda: not _same(cell(lp.BAD_LINE, LETTER), cell(lp.TOTAL_LINE, LETTER)),
        "the problem's colour on the letter", WAIT_S), "the problem never coloured the letter"
    plain = cell(lp.TOTAL_LINE, LETTER)
    kept = _colours(plain) & _colours(cell(lp.BAD_LINE, LETTER))
    assert not kept, "pixels the problem did not colour: %s" % kept
    for col in (LETTER - 1, LETTER + 1):
        assert _same(cell(lp.BAD_LINE, col), cell(lp.TOTAL_LINE, col)), col
