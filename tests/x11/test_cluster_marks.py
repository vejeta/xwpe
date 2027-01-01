"""A character the window's left edge cuts draws blanks, on the graphical editor.

Twin of the rows in tests/test_cluster_marks.py for the backends that read
the cells the editor drew from its dump (we_testdump.c) and not a terminal.
The Wayland twin runs these bodies.

test_a_wide_letter_cut_by_the_left_edge_draws_blanks
test_a_tab_cut_by_the_left_edge_draws_blanks
    A window scrolled so that its left edge falls inside a wide letter or
    inside a tab shows blanks in the cells that character has on screen, and
    the character after it keeps the column the walk of the row gives it.
    Neither painter of a text row may draw one byte of the cut character.
test_the_cursor_leaves_no_ink_beside_a_plain_letter
    A cursor that went over a letter leaves the cells beside it as they were,
    however the desktop smooths its letters.
"""
import os
import unicodedata

import pytest

from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)
from edit_model.gui_session import GuiEditSession  # noqa: E402

RIGHT = "\033[C"
BATCH = 8                  # Right presses sent before the view is read again
BATCHES = 40               # a row of them at most: one scroll jump, no more
TAB_WIDTH = 8              # the editor's own tab stop
SOFT_HYPHEN = "\u00ad"     # the last byte of U+4E2D read as a character
MAX_COLUMNS = 300          # wide enough to hold a row this window cannot
# A row is wrapped at Max. Columns, which by default is narrower than this
# window, so nothing here would scroll without raising it.  The view then
# jumps once, to the window's width less half of it: 63 for the 127 columns
# this suite's window has.  The character under test stands in the column
# left of that, so the edge falls inside it; both rows ask the dump for the
# column the view really scrolled to and fail if it cuts no character, so a
# window of another width is a loud failure and never a row that proves
# nothing.
EDGE_COLUMN = 63
CUT_COLUMN = EDGE_COLUMN - 1      # the column the cut character stands in
TAIL = "b" * 200 + "\nend\n"
SEEDS = {"wide": "a" * CUT_COLUMN + "\u4e2d" + TAIL,
         "tab": "\t" * (CUT_COLUMN // TAB_WIDTH + 1) + TAIL}
PAINTERS = ["t.c", "t.txt"]       # the syntax painter and the plain one
SEED_ROW = 0               # the file row the seed puts the cut character on


def _rows(seed, filename):
    """The xwpe fixture's parameter for one seed under one painter's file
    name: the syntax painter runs a name syntax_def knows, the plain one any
    other."""
    return {"XWPE_TEST_SOURCE": seed,
            "XWPE_TEST_STATE_DUMP": True,
            "XWPE_TEST_FILE": filename,
            "XWPE_TEST_XWPERC": "[General]\nMaxColumn : %d\n" % MAX_COLUMNS}


def _cells_of(character, column):
    """The cells one character of a row takes at display column @column."""
    if character == "\t":
        return TAB_WIDTH - column % TAB_WIDTH
    if unicodedata.east_asian_width(character) in "WF":
        return 2
    return 1


def _cut_character(row, edge):
    """(column, cells) of the character of @row that display column @edge
    falls inside, or None when the row ends before the edge."""
    column = 0
    for character in row:
        cells = _cells_of(character, column)
        if column <= edge < column + cells:
            return column, cells
        column += cells
    return None


def _scrolled_window(xwpe):
    """The dump of the editor's window once its view has scrolled right, the
    column it scrolled to, the cells of the seed's row by screen column, and
    the screen column of the window's first text cell."""
    session = GuiEditSession(xwpe, os.path.basename(xwpe.srcfile))
    dump = session.last
    while dump.win.view[1] == 0 and session.keys_sent < BATCH * BATCHES:
        dump = session.send([RIGHT] * BATCH)
    view = dump.win.view
    return dump, view[1], dict(dump.screen_cells(view[2] + 1 + SEED_ROW)), \
        view[3] + 1


def _where(dump, edge, cut):
    """What a row says when the view did not scroll to a cut character."""
    return ("the left edge %d cuts no character (%r): cursor %r, view %r, "
            "drawn %r" % (edge, cut, (dump.win.y, dump.win.x), dump.win.view,
                          dump.screen))


@pytest.mark.parametrize("xwpe", [_rows(SEEDS["wide"], name)
                                  for name in PAINTERS],
                         ids=PAINTERS, indirect=True)
def test_a_wide_letter_cut_by_the_left_edge_draws_blanks(xwpe):
    """The window shows one blank where the half of the wide letter it cut
    would be, and no byte of that letter anywhere on the screen."""
    dump, edge, drawn, first = _scrolled_window(xwpe)
    cut = _cut_character(SEEDS["wide"].split("\n")[SEED_ROW], edge)
    assert cut is not None and cut[0] < edge, _where(dump, edge, cut)
    assert SOFT_HYPHEN not in "".join(dump.screen.values()), \
        "a byte of the cut letter is drawn: %r" % dump.screen
    assert drawn.get(first) == " ", \
        "the first text cell holds %r, not a blank" % drawn.get(first)


# Characters the fonts draw wider than their one cell, an accent, two accents
# and a wide letter: each stands between plain letters on a row of its own.
INKED = ["\u24b6", "\u2460", "\u26a0\ufe0f", "\ufdfa", "e\u0301", "a\u0301\u0323", "\u4e2d"]
INK_SEED = {"XWPE_TEST_SOURCE": "".join("xy%sxy\n" % c for c in INKED) + "end\n",
            "XWPE_TEST_FILE": "t.txt"}
COLUMNS_BEFORE = 2
EMOJI_STYLE = "\ufe0f"      # a symbol with it is an emoji, two cells wide

# A machine with one family of fonts, as a small install has: the characters
# the fixed-width face lacks come from its proportional sister, whose circled
# digit made to fit goes a pixel past the size it reports.
FEW_FONTS = """<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
 <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
 <selectfont>
  <rejectfont><pattern/></rejectfont>
  <acceptfont><pattern><patelt name="family"><string>DejaVu Sans</string></patelt></pattern></acceptfont>
  <acceptfont><pattern><patelt name="family"><string>DejaVu Sans Mono</string></patelt></pattern></acceptfont>
 </selectfont>
</fontconfig>
"""


def _few_fonts_env(folder):
    """The editor's environment on a machine with the fonts of FEW_FONTS."""
    conf = folder / "fonts-few.conf"
    conf.write_text(FEW_FONTS)
    return {"FONTCONFIG_FILE": str(conf)}


@pytest.mark.parametrize("xwpe", [INK_SEED, dict(INK_SEED, XWPE_TEST_ENV_FOR=_few_fonts_env)],
                         ids=["the-machines-fonts", "few-fonts"], indirect=True)
def test_a_cursor_that_went_over_a_character_leaves_no_ink_beside_it(xwpe):
    """The cursor goes down over the characters and back to its start: each
    cell was painted again alone, and the picture is the one before it."""
    from PIL import ImageChops
    before = xwpe.screenshot()
    xwpe.key(*["Right"] * COLUMNS_BEFORE, delay=0.2)
    xwpe.key(*["Down"] * len(INKED), delay=0.2)
    away = xwpe.screenshot()
    xwpe.key("Home", *["Up"] * len(INKED), delay=0.2)
    after = xwpe.screenshot()
    assert ImageChops.difference(before, away).getbbox(), "the cursor did not move"
    box = ImageChops.difference(before, after).getbbox()
    assert box is None, "ink was left in %s" % (box,)


def _text_rows(image):
    """The picture of the seed's rows, without the window's frame."""
    return image.crop((TEXT_X0, TEXT_Y0, image.width,
                       TEXT_Y0 + CELL_H * (ACCENTED + 1)))


# Subpixel smoothing, as on most LCD desktops, from a fontconfig file of the
# row's own: the user's settings are never read or written.
SUBPIXEL_FONTS = """<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
 <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
 <match target="font">
  <edit name="antialias" mode="assign"><bool>true</bool></edit>
  <edit name="rgba" mode="assign"><const>rgb</const></edit>
  <edit name="lcdfilter" mode="assign"><const>lcddefault</const></edit>
 </match>
</fontconfig>
"""


def _subpixel_env(folder):
    """The editor's environment that turns subpixel smoothing on: fontconfig
    for the drawing a Wayland surface gets, and the X resource a desktop sets
    for an X window, added to the row's own resource file (@folder is the
    editor's HOME)."""
    conf = folder / "fonts-subpixel.conf"
    conf.write_text(SUBPIXEL_FONTS)
    with open(folder / ".Xdefaults", "a", encoding="ascii") as resources:
        resources.write("Xft.antialias: 1\nXft.rgba: rgb\n")
    return {"FONTCONFIG_FILE": str(conf)}


BLANKED = len(INKED)       # the row with a blank where the others have theirs
ACCENTED = BLANKED + 1     # the row of a letter and its two spellings
SIDE_SEED = {"XWPE_TEST_SOURCE":
             "".join("xy%sxy\n" % c for c in INKED)
             + "xy xy\nxye\u00e9\nend\n",
             "XWPE_TEST_FILE": "t.txt",
             "XWPE_TEST_ENV_FOR": _subpixel_env}
CELL_W, CELL_H = 8, 17     # the cell of the pinned font
TEXT_X0, TEXT_Y0 = 8, 34   # the top left of the first text cell
COLOUR_STEP = 0.2          # channels this far apart in coverage are fringes


def _cell(image, row, column):
    """The picture of one cell of the text."""
    left, top = TEXT_X0 + CELL_W * column, TEXT_Y0 + CELL_H * row
    return image.crop((left, top, left + CELL_W, top + CELL_H))


def _has_fringes(cell):
    """Is any pixel of @cell covered differently in its colour channels?"""
    pixels = [p for _, p in cell.getcolors(CELL_W * CELL_H)]
    ground = max(cell.getcolors(CELL_W * CELL_H))[1]
    ink = max(pixels, key=lambda p: sum(abs(a - b) for a, b in zip(p, ground)))
    for pixel in pixels:
        covered = [(p - g) / (i - g)
                   for p, g, i in zip(pixel, ground, ink) if i != g]
        if covered and max(covered) - min(covered) > COLOUR_STEP:
            return True
    return False


@pytest.mark.parametrize("xwpe", [SIDE_SEED], indirect=True)
def test_under_subpixel_smoothing_a_symbol_has_no_ink_beside_its_cells(xwpe):
    """The letters beside a wide symbol, an accent or a wide letter are the
    letters beside a blank, pixel for pixel, and a plain letter keeps the
    colour fringes the desktop asked for."""
    from PIL import ImageChops
    image = xwpe.screenshot()
    assert _has_fringes(_cell(image, BLANKED, 3)), \
        "a plain letter has no subpixel smoothing"
    assert _has_fringes(_cell(image, ACCENTED, 3)), \
        "an accented letter is smoothed unlike the letter beside it"
    spilled = {}
    for row, character in enumerate(INKED):
        width = _cells_of(character[0], COLUMNS_BEFORE)
        if character.endswith(EMOJI_STYLE):
            width = 2
        for column in (1, COLUMNS_BEFORE + width):
            blank = 1 if column == 1 else COLUMNS_BEFORE + 1
            box = ImageChops.difference(
                _cell(image, row, column),
                _cell(image, BLANKED, blank)).getbbox()
            if box is not None:
                spilled[(ascii(character), column)] = box
    assert not spilled, "ink beside the cells, {(text, column): box}: %r" \
        % spilled


@pytest.mark.parametrize("xwpe", [SIDE_SEED], indirect=True)
def test_under_subpixel_smoothing_the_cursor_leaves_no_ink(xwpe):
    """The same walk of the cursor, with subpixel smoothing: the rows of the
    text are as before it.  The line numbers of the frame are plain letters,
    whose fringes are the desktop's."""
    from PIL import ImageChops
    before = _text_rows(xwpe.screenshot())
    xwpe.key(*["Right"] * COLUMNS_BEFORE, delay=0.2)
    xwpe.key(*["Down"] * len(INKED), delay=0.2)
    away = _text_rows(xwpe.screenshot())
    xwpe.key("Home", *["Up"] * len(INKED), delay=0.2)
    after = _text_rows(xwpe.screenshot())
    assert ImageChops.difference(before, away).getbbox(), "the cursor did not move"
    box = ImageChops.difference(before, after).getbbox()
    assert box is None, "ink was left in %s" % (box,)


# How a desktop may shape its letters: (rgba, hintstyle).
SMOOTHINGS = {"grey": ("none", "hintslight"), "grey-unhinted": ("none", "hintnone"),
              "subpixel": ("rgb", "hintslight")}
LETTER_FONTS = """<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
 <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
 <match target="font">
  <edit name="antialias" mode="assign"><bool>true</bool></edit>
  <edit name="rgba" mode="assign"><const>%s</const></edit>
  <edit name="hinting" mode="assign"><bool>true</bool></edit>
  <edit name="hintstyle" mode="assign"><const>%s</const></edit>
 </match>
</fontconfig>
"""


def _letters_env(smoothing):
    """XWPE_TEST_ENV_FOR of a desktop that draws its letters as SMOOTHINGS
    names it, for a Wayland surface and for an X window."""
    rgba, hintstyle = SMOOTHINGS[smoothing]

    def env_for(folder):
        conf = folder / "fonts-letters.conf"
        conf.write_text(LETTER_FONTS % (rgba, hintstyle))
        with open(folder / ".Xdefaults", "a", encoding="ascii") as resources:
            resources.write("Xft.antialias: 1\nXft.rgba: %s\nXft.hinting: 1\n"
                            "Xft.hintstyle: %s\n" % (rgba, hintstyle))
        return {"FONTCONFIG_FILE": str(conf)}
    return env_for


# Every printable ASCII character, each with a blank on both sides, so its own
# ink beside its cell is not under a neighbour's.
PLAIN_ROWS = [" ".join(chr(c) for c in range(first, min(first + 24, 127))) for first in range(33, 127, 24)]


def _letters_seed(smoothing):
    return {"XWPE_TEST_SOURCE": "".join("%s\n" % row for row in PLAIN_ROWS) + "end\n",
            "XWPE_TEST_FILE": "t.txt", "XWPE_TEST_ENV_FOR": _letters_env(smoothing)}


@pytest.mark.parametrize("xwpe", [_letters_seed(name) for name in SMOOTHINGS],
                         ids=list(SMOOTHINGS), indirect=True)
def test_the_cursor_leaves_no_ink_beside_a_plain_letter(xwpe):
    """The cursor goes over every ASCII character to the right, then over all of
    them to the left: each cell was painted again alone, and the text is the
    picture before it.  Both ways count: the cell the cursor goes on to is
    painted after the letter it left, so only ink on the other side stays."""
    from PIL import ImageChops

    def text():
        return xwpe.screenshot().crop((TEXT_X0, TEXT_Y0, TEXT_X0 + CELL_W * (len(PLAIN_ROWS[0]) + 2),
                                       TEXT_Y0 + CELL_H * len(PLAIN_ROWS)))

    def over_the_rows(first, step):
        """Go over each row from @first with @step, then back to the start; the cells that changed."""
        for row in PLAIN_ROWS:
            xwpe.key(first, delay=0.2)
            for _ in range(len(row)):
                xwpe.key_now(step)
            xwpe.key("Down", delay=0.2)
        assert ImageChops.difference(before, text()).getbbox(), "the cursor did not move"
        xwpe.key("Home", *["Up"] * len(PLAIN_ROWS), delay=0.3)
        now = text()
        changed = ImageChops.difference(before, now)
        return sorted({(x // CELL_W, y // CELL_H) for x in range(now.width) for y in range(now.height)
                       if any(changed.getpixel((x, y)))})
    before = text()
    spots = {"to the right": over_the_rows("Home", "Right"), "to the left": over_the_rows("End", "Left")}
    assert not any(spots.values()), "ink was left in the cells (column, row) %s" % spots


@pytest.mark.parametrize("xwpe", [_rows(SEEDS["tab"], name)
                                  for name in PAINTERS],
                         ids=PAINTERS, indirect=True)
def test_a_tab_cut_by_the_left_edge_draws_blanks(xwpe):
    """The window shows blanks for the cells of the tab it cut, and the
    character after the tab is in the column the walk of the row gives it."""
    dump, edge, drawn, first = _scrolled_window(xwpe)
    cut = _cut_character(SEEDS["tab"].split("\n")[SEED_ROW], edge)
    assert cut is not None and cut[0] < edge, _where(dump, edge, cut)
    shown = cut[0] + cut[1] - edge
    assert all(drawn.get(first + k) == " " for k in range(shown)), \
        "the %d cells of the cut tab are %r" % (
            shown, [drawn.get(first + k) for k in range(shown)])
    assert drawn.get(first + shown) == "b", \
        "the character after the cut tab is not in its column: %r" % drawn
