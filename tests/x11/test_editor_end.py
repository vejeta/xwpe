"""The quit box on the graphical display (X11).

The box the editor asks on Alt-X is new drawing: a frame with a line, a check
box and three buttons (Save all and quit, Quit without saving, Cancel).  The
terminal rows (tests/test_editor_end.py) hold what it writes and keeps; these
rows hold what only the display does: the pointer on a button presses it, and
Esc gives the screen back as it was.

The box holds an unsaved t.c and a wastebasket with one entry, so it is the
list box and not the old question about one file.  It is placed by the layout
owner: centred, its three buttons in one row.  The row is found on the screen
by its colour, so the rows do not depend on the size of the window.

The Wayland twin runs the body of this module (tests/wayland/test_editor_end.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q
     tests/x11/test_editor_end.py
"""
import os

from conftest import changed_pixels, wait_for

CELL_W, CELL_H = 8, 17            # the cell the harness pins (FONT_SIZE 10)
BUTTON_LOW = 60                   # a button is cyan, and red under the focus:
BUTTON_HIGH = 150                 # one channel low, the others high
MIN_BUTTON_RUN = 20 * CELL_W      # the row of buttons is at least this long
INTO_BUTTON = 3                   # cells from the start of "Save all and quit"
QUESTION_PIXELS = 400             # a box on screen changes at least this many
SAME_PIXELS = 50                  # two looks at one screen differ by less
ANSWER_S = 10.0
TYPED = "x"


def _entry_in_the_wastebasket(xwpe):
    """The wastebasket below the editor's HOME, with one entry, so the quit
    has something besides the file to ask about."""
    basket = os.path.join(os.path.dirname(xwpe.srcfile), ".wastebasket")
    os.makedirs(basket, exist_ok=True)
    with open(os.path.join(basket, "old.txt"), "w") as fh:
        fh.write("gone\n")
    return basket


def _is_button_colour(pixel):
    """The colour of a button's cells in the harness's palette (cyan)."""
    red, green, blue = pixel
    cyan = red < BUTTON_LOW and green > BUTTON_HIGH and blue > BUTTON_HIGH
    focused = red > BUTTON_HIGH and green < BUTTON_LOW and blue < BUTTON_LOW
    return cyan or focused


def _save_all_button(xwpe):
    """The pixel inside the button "Save all and quit": the lowest rows of
    button colour that run at least 20 cells are the row of buttons (the check
    box above them is shorter or higher), and the first button starts where
    the run does."""
    image = xwpe.screenshot().convert("RGB")
    found_x, found_y = None, None
    for y in range(image.height):
        run, start = 0, 0
        for x in range(image.width):
            if not _is_button_colour(image.getpixel((x, y))):
                run = 0
                continue
            if run == 0:
                start = x
            run += 1
            if run >= MIN_BUTTON_RUN:
                found_x, found_y = start, y
    assert found_x is not None, "no row of buttons on the screen"
    return found_x + INTO_BUTTON * CELL_W, found_y - CELL_H // 2


def _ask_to_quit(xwpe):
    """Type into t.c, put an entry in the wastebasket and open the quit box;
    return the screen as it was before the box."""
    _entry_in_the_wastebasket(xwpe)
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("f", "q")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit box to be on screen", ANSWER_S)
    return plain


# @scenario SC-editor-end-24
def test_save_all_by_the_pointer_writes_and_ends(xwpe):
    """A click on "Save all and quit" writes t.c and ends the editor; the
    wastebasket's check box was not ticked, so its entry stays."""
    before = open(xwpe.srcfile).read()
    basket = os.path.join(os.path.dirname(xwpe.srcfile), ".wastebasket")
    _ask_to_quit(xwpe)
    px, py = _save_all_button(xwpe)
    xwpe.click(px, py)
    wait_for(lambda: xwpe.proc.poll() is not None,
             "the editor to end after the click on Save all and quit", ANSWER_S)
    assert xwpe.proc.poll() == 0, xwpe.proc.poll()
    assert open(xwpe.srcfile).read() == TYPED + before
    assert os.listdir(basket) == ["old.txt"]


# @scenario SC-editor-end-33
def test_a_program_writing_between_is_asked_about(xwpe):
    """t.c is typed in, another program rewrites it, File > Save: the editor
    asks before it writes over that text, and Esc keeps the program's."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    with open(xwpe.srcfile, "w") as fh:
        fh.write("outside\n")
    xwpe.save(wait_write=False)        # the question comes, nothing is written
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the question about the file another program wrote", ANSWER_S)
    xwpe.key("Escape")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as it was before the question", ANSWER_S)
    assert open(xwpe.srcfile).read() == "outside\n"


# @scenario SC-editor-end-25
def test_esc_gives_the_screen_back(xwpe):
    """Esc at the quit box: the pixels under the box are as before it, the
    file on disk is as it was and the editor still runs."""
    before = open(xwpe.srcfile).read()
    plain = _ask_to_quit(xwpe)
    xwpe.key("Escape")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as it was before the box", ANSWER_S)
    assert xwpe.proc.poll() is None
    assert open(xwpe.srcfile).read() == before
