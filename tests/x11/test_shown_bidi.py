"""X11: a character that reorders the text is drawn as a stand-in cell.

A right-to-left override and the other bidirectional controls have no width.
Handed to a font shaper as themselves they can reorder the text around them,
so the editor puts the replacement character in the cell instead (one column,
the same as in the terminal), and the file keeps its bytes.  The row opens one
file with a line for each such character, a line that holds the replacement
character itself and a line with a blank, and compares the pixels of the cell
between `a` and `b`: each control's cell is the replacement character's, and
that is not the blank's.

Geometry (the fixture pins the font, XWPE_FONT_SIZE=10): a cell is 8 by 17
pixels and the first text cell's top left is at (8, 34).  The row checks that
the `b` of every line has ink where it expects it, so a different layout
fails with its own message and not with a false comparison.
"""
import pytest

pytest.importorskip("PIL")  # python3-pil; skip cleanly if absent
from PIL import ImageChops

CELL_W = 8
CELL_H = 17
TEXT_X0 = 8                 # the left edge of column 0
TEXT_Y0 = 34                # the top edge of the first text row

CONTROLS = [0x202a, 0x202b, 0x202c, 0x202d, 0x202e, 0x2066, 0x2067, 0x2068,
            0x2069, 0x200e, 0x200f, 0x061c, 0xfeff]
LINES = ["a%sb\n" % chr(cp) for cp in CONTROLS]
# The same lines as the body shows them: the control by its code, \uNNNN.
SHOWN_LINES = ["a\\u%04xb\n" % cp for cp in CONTROLS]
BLANK_LINE = len(LINES) + len(SHOWN_LINES)
SOURCE = "".join(LINES) + "".join(SHOWN_LINES) + "a b\n"
MIDDLE_COLUMN = 1
LAST_COLUMN = 2
SHOWN_CELLS = 8             # a, the six cells of \uNNNN, and b


def cell_box(col, line):
    """The pixel box of a text cell: left, top, right, bottom."""
    left = TEXT_X0 + CELL_W * col
    top = TEXT_Y0 + CELL_H * line
    return (left, top, left + CELL_W, top + CELL_H)


def has_ink(image, col, line):
    """Does the cell hold a pixel other than its background?"""
    return len(image.crop(cell_box(col, line)).getcolors(CELL_W * CELL_H)) > 1


def same_pixels(image, a, b):
    """Do the cells of two lines (middle column) hold the same pixels?"""
    first = image.crop(cell_box(MIDDLE_COLUMN, a))
    second = image.crop(cell_box(MIDDLE_COLUMN, b))
    return ImageChops.difference(first, second).getbbox() is None


def same_row_pixels(image, a, b):
    """Do the cells of lines @a and @b, from the first to the last of
    `a\\uNNNNb`, hold the same pixels?"""
    # From the second column: the first holds the cursor on the first line.
    box_a = cell_box(1, a)
    box_b = cell_box(1, b)
    width = CELL_W * (SHOWN_CELLS - 1)
    first = image.crop((box_a[0], box_a[1], box_a[0] + width, box_a[3]))
    second = image.crop((box_b[0], box_b[1], box_b[0] + width, box_b[3]))
    return ImageChops.difference(first, second).getbbox() is None


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "t.txt"}], indirect=True)
def test_a_reordering_control_is_drawn_by_its_code(xwpe):
    """Every control's line is drawn as the line that spells its code
    (`a\\u202eb`), so it can never reorder what follows it, and a line with
    only a blank in its place is not the same."""
    image = xwpe.screenshot()
    lost = [i for i in range(BLANK_LINE + 1)
            if not has_ink(image, SHOWN_CELLS - 1, i) and i != BLANK_LINE]
    assert not lost, "the layout is not the one this row measures: no `b` on %s" % lost
    assert not has_ink(image, MIDDLE_COLUMN, BLANK_LINE)
    wrong = [hex(cp) for i, cp in enumerate(CONTROLS)
             if not same_row_pixels(image, i, len(CONTROLS) + i)]
    assert not wrong, "controls not drawn by their code: %s" % wrong


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": SOURCE}], indirect=True)
def test_the_file_keeps_the_control_bytes(xwpe):
    """An edit elsewhere and a save write the controls back as they were."""
    xwpe.type("Z")
    xwpe.save()
    saved = xwpe.saved_text()
    assert saved == "Z" + SOURCE, "%r" % saved[:40]


# A file that starts with the byte order mark, then the same line twice.
BOM_SOURCE = "\ufeffab\nab\n"
FIRST_COLUMN = 0


def same_cell(image, col, a, b):
    """Do the cells of column @col on lines @a and @b hold the same pixels?"""
    first = image.crop(cell_box(col, a))
    second = image.crop(cell_box(col, b))
    return ImageChops.difference(first, second).getbbox() is None


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BOM_SOURCE}], indirect=True)
def test_a_leading_byte_order_mark_is_not_drawn_and_is_saved_back(xwpe):
    """The first line is drawn as the second: its `b` in the second text
    column and nothing after it (the first column holds the cursor, so it
    is not compared); a Z typed at the start goes before the `a`, and the
    save writes the mark back first."""
    image = xwpe.screenshot()
    assert has_ink(image, FIRST_COLUMN, 1), \
        "the layout is not the one this row measures: no `a` on line 1"
    assert same_cell(image, MIDDLE_COLUMN, 0, 1), \
        "the first line's `b` is not in the second column"
    assert not has_ink(image, LAST_COLUMN, 0), \
        "the first line takes a column more than its text"
    xwpe.type("Z")
    xwpe.save()
    saved = xwpe.saved_text()
    assert saved == "\ufeffZab\nab\n", "%r" % saved[:20]
