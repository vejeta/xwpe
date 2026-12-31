"""The window drawn with the X server's own font, when Xft has none.

The editor opens the Unicode form of 8x13, so letters outside ASCII and the
frame lines are drawn, and a letter the font lacks shows as '?'.  On a server
with no font package at all it draws with the one the server brings.
"""
import pytest

import gui_owner as owner_api
from conftest import XWPE_BIN, wait_for, xtool
from test_palette_display import _capture, _editor_window
from test_resize import NO_FONT_ENV

# The font the editor asks for: the Unicode form of 8x13.
UNICODE_FONT = "-misc-fixed-medium-r-normal--13-120-75-75-c-80-iso10646-1"
NO_SUCH_TOOL = 127         # what a tool that is not installed ends with

# The cells of the default core font, and where the first letter of the file
# stands: under the menu bar and the window's title, right of the frame.
CELL_W = 8
CELL_H = 13
TEXT_COL = 1
TEXT_ROW = 2

# A letter at every second cell; the next to last is a wide one no 8x13 has,
# and the last is the stand-in itself to compare it with.
LINE = "\u00e9 \u00f1 \u20ac \u0416 \u4e2d ?"
LETTERS = {"\u00e9": 0, "\u00f1": 2, "\u20ac": 4, "\u0416": 6}
LACKED_AT = 8
STAND_IN_AT = 11

CORE_FONT = dict(NO_FONT_ENV, XWPE_TEST_FILE="t.txt",
                 XWPE_TEST_SOURCE=LINE + "\nsecond line\nthird line\n")


def _cell(image, col, row=0):
    x = (TEXT_COL + col) * CELL_W
    y = (TEXT_ROW + row) * CELL_H
    return image.crop((x, y, x + CELL_W, y + CELL_H)).convert("RGB")


def _ink(cell):
    """The pixels of a cell that are not of its most common colour."""
    pixels = [cell.getpixel((x, y))
              for y in range(CELL_H) for x in range(CELL_W)]
    ground = max(set(pixels), key=pixels.count)
    return frozenset(i for i, p in enumerate(pixels) if p != ground)


def _painted(xwpe):
    """The window once the file shows and the cursor has left its first
    line.  The pictures are read by the cells of one font, so that a server
    without it is named here and not taken for an editor that paints nothing."""
    listed = xtool(["xlsfonts", "-fn", UNICODE_FONT])
    assert listed.stdout.strip() or listed.returncode == NO_SUCH_TOOL, \
        "the X server has no font %s (Debian: xfonts-base)" % UNICODE_FONT
    wait_for(lambda: _ink(_cell(xwpe.screenshot(), STAND_IN_AT)),
             "the first line of the file", 10.0)
    xwpe.key("Down")
    return xwpe.screenshot()


def _wait_cell(xwpe, col, ready, what):
    """The cell once it looks as `ready` wants it."""
    wait_for(lambda: ready(_cell(xwpe.screenshot(), col).tobytes()), what, 5.0)
    return _cell(xwpe.screenshot(), col)


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_letters_outside_ascii_are_drawn_each_as_itself(xwpe):
    image = _painted(xwpe)
    inks = {letter: _ink(_cell(image, col)) for letter, col in LETTERS.items()}
    blank = [letter for letter, ink in inks.items() if not ink]
    assert not blank, "shown as blanks: %r" % blank
    assert len(set(inks.values())) == len(inks), "two letters look the same"
    stand_in = _ink(_cell(image, STAND_IN_AT))
    assert stand_in not in inks.values(), "a letter shows as the stand-in"


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_a_letter_the_font_lacks_shows_the_stand_in(xwpe):
    image = _painted(xwpe)
    stand_in = _ink(_cell(image, STAND_IN_AT))
    assert stand_in, "the '?' of the file is not drawn: wrong cell geometry"
    assert _ink(_cell(image, LACKED_AT)) == stand_in
    assert not _ink(_cell(image, LACKED_AT + 1)), \
        "the second cell of the wide letter is not empty"


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_the_cursor_leaves_the_letter_as_it_was(xwpe):
    col = LETTERS["\u00e9"]
    before = _cell(_painted(xwpe), col)
    assert _ink(before), "the letter is not drawn"
    xwpe.key("Up")
    under = _wait_cell(xwpe, col, lambda now: now != before.tobytes(),
                       "the block on the letter")
    assert _ink(under) == _ink(before), "the block shows another glyph"
    xwpe.key("Down")
    _wait_cell(xwpe, col, lambda now: now == before.tobytes(),
               "the letter as it was once the block left")


@pytest.mark.parametrize("xwpe", [CORE_FONT], indirect=True)
def test_the_window_frame_is_an_unbroken_line(xwpe):
    """The left frame beside the text: one column of pixels of one colour,
    not the ground's, over three rows.  '|' leaves a gap between rows."""
    image = _painted(xwpe).convert("RGB")
    top = TEXT_ROW * CELL_H
    height = 3 * CELL_H
    ground = image.getpixel((0, top))
    lines = [x for x in range(CELL_W)
             if len({image.getpixel((x, top + y))
                     for y in range(height)}) == 1
             and image.getpixel((x, top)) != ground]
    assert lines, "the frame has gaps or is not a line"


# The cell of the font every X server brings, "fixed" (6x13), and a row of
# its widest letter: the letter leaves the last column of its cell empty.
BUILT_IN_CELL_W = 6
WIDE_LETTERS = 40
BARE_SCREEN = "1024x768x24"
WINDOW_S = 20.0


def _bare_server(owner, tmp_path, request):
    """A display with no font but the two the server brings."""
    server, name = owner_api.start_xvfb(
        owner, request, str(tmp_path), "Xvfb without fonts for %s" % request.node.nodeid,
        ["-screen", "0", BARE_SCREEN, "-nolisten", "tcp", "-fp", "built-ins"])
    return owner.register_x_display(name, server)


def _columns_with_ink(image, row):
    """The pixel columns of a text row that are not of one colour, from the
    first text cell to the last of the letters."""
    top = (TEXT_ROW + row) * CELL_H
    left = TEXT_COL * BUILT_IN_CELL_W
    return {x - left for x in range(left, left + WIDE_LETTERS * BUILT_IN_CELL_W)
            if len({image.getpixel((x, top + y)) for y in range(CELL_H)}) > 1}


def _name_font(folder, name):
    """The user's resources name the font."""
    (folder / ".Xdefaults").write_text("xwpe.altMask: mod1\nxwpe.font: %s\n" % name)


NOT_THERE = "no-such-font"
NOT_FIXED_WIDTH = "cursor"      # the other font every X server brings: pictures of many widths


@pytest.mark.parametrize("named", [None, "fixed", NOT_THERE, NOT_FIXED_WIDTH])
def test_a_server_without_fonts_shows_each_letter_in_its_own_cell(
        gui_owner, tmp_path, request, named):
    """No Xft font and no font package: the letters are drawn with the font
    the server brings, in cells of that font, whatever font the user names.
    Red while the cells keep the width of the font that is not there: each
    stretch of text then ends before its cells do, and the window has holes."""
    display = _bare_server(gui_owner, tmp_path, request)
    if named:
        _name_font(tmp_path, named)
    source = tmp_path / "t.txt"
    source.write_text("first\n" + "M" * WIDE_LETTERS + "\n")
    editor = owner_api.Editor.start(
        gui_owner, XWPE_BIN, [str(source)], "x11", display, str(tmp_path),
        str(tmp_path), extra_env=dict(NO_FONT_ENV), label=request.node.nodeid,
        request=request)
    window = _editor_window(gui_owner, display, tmp_path, request)
    own = {column for column in range(WIDE_LETTERS * BUILT_IN_CELL_W)
           if column % BUILT_IN_CELL_W != BUILT_IN_CELL_W - 1}

    def inked():
        image = _capture(gui_owner, display, tmp_path, request, window)
        return _columns_with_ink(image.convert("RGB"), 1)
    wait_for(lambda: inked() == own or not editor.running(),
             "every letter in its own cell", WINDOW_S,
             state_fn=lambda: "columns with ink %s; %s" % (
                 sorted(inked())[:2 * BUILT_IN_CELL_W], editor.log_text()))
    assert editor.running(), "the editor ended: %s" % editor.log_text()
    if named == NOT_THERE:
        assert named in editor.log_text(), "nothing says that the font named is not there"


NAMED_FONT, NAMED_CELL_W, NAMED_CELL_H = "9x15", 9, 15
NAMED_LETTERS = 20


@pytest.mark.parametrize("xwpe", [dict(
    NO_FONT_ENV, XWPE_TEST_FILE="t.txt", XWPE_TEST_SOURCE="first\n" + "M" * NAMED_LETTERS + "\n",
    XWPE_TEST_ENV_FOR=lambda folder: _name_font(folder, NAMED_FONT) or {})], indirect=True)
def test_a_font_the_user_names_draws_in_its_own_cells(xwpe):
    """The font of the user's resources stays, and the cells are its cells:
    each M of the second line looks like the first."""
    listed = xtool(["xlsfonts", "-fn", NAMED_FONT])
    assert listed.stdout.strip() or listed.returncode == NO_SUCH_TOOL, \
        "the X server has no font %s (Debian: xfonts-base)" % NAMED_FONT

    def letters():
        image = xwpe.screenshot().convert("RGB")
        top, left = (TEXT_ROW + 1) * NAMED_CELL_H, TEXT_COL * NAMED_CELL_W
        return [image.crop((left + i * NAMED_CELL_W, top, left + (i + 1) * NAMED_CELL_W,
                            top + NAMED_CELL_H)) for i in range(NAMED_LETTERS)]

    def one_letter():
        cells = letters()
        return len(cells[0].getcolors()) > 1 and len({c.tobytes() for c in cells}) == 1
    wait_for(one_letter, "twenty equal letters in cells of 9x15", WINDOW_S)
