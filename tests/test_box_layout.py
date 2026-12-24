"""Boxes have one layout path (terminal rows; the owner is we_layout.c).

What the user sees when the screen changes size while something holds the
screen: the editor comes back whole.  A command that takes the screen
(Ctrl-F9 on a shell script, which waits for Return) saves what was behind
it; if the terminal is resized meanwhile, that saved picture describes a
screen that is gone, and putting it back drew the old status row in the
middle of the new screen (grown) or an old text row on the last row
(shrunk).  The owner stamps every saved view with the screen's size and
puts back only a current one.

The dialogs, the error box and the About and System Info boxes are the
owner's too (second half of the rows; a long file operation shows no box
now, it names the file on the status row): each
is placed by a rule for the screen as it is now, so a resize centres it
again, the About and System Info boxes are centred and never reach the
status row, a dialog the user moved keeps its place across a resize (moved
in only as far as it must to stay whole), and a question that is longer
than the screen still shows its buttons.

Rows: tests/x11/test_box_layout.py and tests/wayland/test_box_layout.py
are the graphical twins; the placement rules are in test_layout (make
check).
"""
import os
import re

import pytest

from wpe_driver import WpeSession, ALT, wait_screen
import deep_folder
from dialog_place import dialog_corner_over_file_manager
from build_config import requires
from test_opt_dialog_move import ENV as AI_ENV

RUN_CTRL_F9 = "\x1b[20;5~"
STRIKE = "Strike <Return> to continue"
GROWN = (100, 40)
SHRUNK = (60, 20)

ESC = "\033"
ENTER = "\r"
ALT_F2 = "\033\033OQ"
ALT_V = "\033v"
LEFT, RIGHT = "\033[D", "\033[C"
SEED = "int main(void){return 0;}\n"
STATUS_START = "F1 Help"
# pyte shows the DEC line-drawing set as its ASCII code points.
CORNER_TL, CORNER_TR, CORNER_BL = "l", "k", "m"
ABOUT_W, ABOUT_H = 55, 18
ABOUT_TEXT = "Created by Fred Kruse"
ABOUT_TEXT_ROW, ABOUT_TEXT_COL = 5, 2     # where the line sits from the frame's corner
ERROR_TEXT = 'File already exist with "new.dir" name'
MESSAGE_TITLE = " Message "                 # the frame title of a refused folder's box
MESSAGE_FOLDER = "/proc/nope"               # a folder that does not exist
ERROR_MIN_TEXT = 20
OUTSIDE = "layout frame outside the path"
FIRST_ROW = 1                              # under the menu bar


def _screen_after_strike_return(tmp_path, start, resized):
    """The display after Ctrl-F9 on a script, a resize to `resized` while the
    wait is up (None for none), and Return.  The session starts at `start`."""
    with WpeSession(str(tmp_path), "echo HITMARK\n", filename="h.sh",
                    cols=start[0], rows=start[1]) as w:
        w.key(RUN_CTRL_F9, delay=1.5)
        assert STRIKE in "\n".join(w.display()), "the wait did not appear"
        if resized is not None:
            w.resize(resized[0], resized[1])
        w.key("\r", delay=1.0)
        return list(w.display())


def _fresh(tmp_path, size):
    return _screen_after_strike_return(tmp_path / "fresh", size, None)


# @scenario SC-box-06
@pytest.mark.parametrize("name,size", [("grow", GROWN), ("shrink", SHRUNK)])
def test_strike_return_ends_with_the_status_line_on_the_last_row(
        tmp_path, name, size):
    """Resizing during the wait must not bring the old screen back: the last
    row, the status line, is what a session started at that size shows, and
    no row of the old size's status line is left in the middle."""
    (tmp_path / "fresh").mkdir()
    fresh = _fresh(tmp_path, size)
    after = _screen_after_strike_return(tmp_path, (80, 30), size)
    assert after[-1].rstrip() == fresh[-1].rstrip(), \
        "the status row after %s is %r, a fresh session at that size shows %r" % (
            name, after[-1].rstrip(), fresh[-1].rstrip())
    status = fresh[-1].strip()
    stray = [i for i, row in enumerate(after[:-1]) if status and status in row]
    assert not stray, \
        "the old status line was put back on row(s) %s:\n%s" % (
            stray, "\n".join(after))


# ---- the About and System Info boxes ------------------------------------

def _screen(rows):
    return "\n".join(rows)


def _about_corner(rows):
    """(top, left) of the About frame, from its line of credits."""
    for i, row in enumerate(rows):
        col = row.find(ABOUT_TEXT)
        if col >= 0:
            return i - ABOUT_TEXT_ROW, col - ABOUT_TEXT_COL
    raise AssertionError("no About box on the screen:\n" + _screen(rows))


def _titled_frame(rows, title):
    """(top, bottom, left, right) of the frame whose top border carries
    `title`: the corners either side of it and the bottom-left corner below."""
    top = next((i for i, r in enumerate(rows) if title in r), None)
    assert top is not None, "no %r box on the screen:\n%s" % (title, _screen(rows))
    at = rows[top].index(title)
    left = rows[top].rfind(CORNER_TL, 0, at)
    right = rows[top].find(CORNER_TR, at)
    bottom = next((i for i in range(top + 1, len(rows)) if rows[i][left] == CORNER_BL), -1)
    assert left >= 0 and right > left and bottom > top, \
        "the frame of %r is not whole (%d,%d,%d,%d):\n%s" % (
            title, top, bottom, left, right, _screen(rows))
    return top, bottom, left, right


# @scenario SC-box-04
@pytest.mark.parametrize("size", [(100, 40), (80, 21), (60, 20)])
def test_the_about_box_is_centred_and_stays_above_the_status_row(tmp_path, size):
    """About is centred between the menu bar and the status row, also after
    the terminal changed size.  It used to be drawn at column 8, row 3 for
    ever, which put its lower rows over the status line below 22 rows."""
    cols, rows = size
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.menu(ALT.SYSTEM, "a", delay=0.8)
        w.resize(cols, rows, delay=1.0)
        shown = w.display()
        w.key(ESC, delay=0.8)
        closed = w.display()
    top, left = _about_corner(shown)
    assert left == (cols - ABOUT_W) // 2, \
        "About starts at column %d on %d columns:\n%s" % (left, cols, _screen(shown))
    assert top == FIRST_ROW + (rows - 2 - ABOUT_H) // 2, \
        "About starts at row %d on %d rows:\n%s" % (top, rows, _screen(shown))
    assert top + ABOUT_H - 1 <= rows - 2, "About reaches the status row:\n" + _screen(shown)
    assert shown[-1].rstrip() == closed[-1].rstrip(), \
        "the status row changed under About: %r, then %r" % (
            shown[-1].rstrip(), closed[-1].rstrip())


# @scenario SC-box-04
@pytest.mark.parametrize("rows", [21, 20])
def test_the_about_box_leaves_the_status_row_alone(tmp_path, rows):
    """On 21 and 20 rows the About box is 18 tall and fits between the menu
    bar and the status row.  Its fixed place, row 3, put its last rows on the
    status line (the last row read "F1 Helpmqqq...")."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.menu(ALT.SYSTEM, "a", delay=0.8)
        w.resize(80, rows, delay=1.0)
        shown = w.display()
        w.key(ESC, delay=0.8)
        closed = w.display()
    assert shown[-1].rstrip() == closed[-1].rstrip(), \
        "About wrote on the status row: %r, the status row is %r" % (
            shown[-1].rstrip(), closed[-1].rstrip())
    assert closed[-1].lstrip().startswith(STATUS_START), closed[-1]


# @scenario SC-box-04
def test_the_about_box_on_a_screen_too_small_is_cut_at_the_top_left(tmp_path):
    """50 by 14 cannot hold the 55 by 18 About box: it is drawn cut at the
    top left, where its first lines are, leaves the status row alone, and
    any key takes it away."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.menu(ALT.SYSTEM, "a", delay=0.8)
        w.resize(50, 14, delay=1.0)
        shown = w.display()
        w.key("x", delay=0.8)
        closed = w.display()
    top, left = _about_corner(shown)
    assert (top, left) == (FIRST_ROW, 0), \
        "the cut About box starts at row %d, column %d:\n%s" % (top, left, _screen(shown))
    assert shown[-1].rstrip() == closed[-1].rstrip(), \
        "the status row changed under About:\n" + _screen(shown)
    assert not any(ABOUT_TEXT in r for r in closed), \
        "a key should close About:\n" + _screen(closed)


# @scenario SC-box-04
@pytest.mark.parametrize("size", [(100, 40), (80, 40), (80, 24)])
def test_system_info_is_centred_after_a_resize(tmp_path, size):
    """System Info keeps the same margin to the left and the right and sits
    in the middle between the menu bar and the status row, whatever size the
    terminal has been resized to.  It used to start at row 3 for ever."""
    cols, rows = size
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.menu(ALT.SYSTEM, "s", delay=0.8)
        w.resize(cols, rows, delay=1.0)
        shown = w.display()
        w.key(ESC, delay=0.6)
    top, bottom, left, right = _titled_frame(shown, "Information")
    height = bottom - top + 1
    assert left == cols - 1 - right, \
        "System Info margins differ: left %d, right %d on %d columns:\n%s" % (
            left, cols - 1 - right, cols, _screen(shown))
    assert top == FIRST_ROW + (rows - 2 - height) // 2, \
        "System Info starts at row %d on %d rows, %d rows tall:\n%s" % (
            top, rows, height, _screen(shown))


# @scenario SC-box-04
def test_system_info_on_a_screen_too_small_is_cut_at_the_top_left(tmp_path):
    """40 by 8 holds neither the width nor the rows System Info asks for: its
    frame is drawn cut at the top left (column 0, under the menu bar), the
    status row is left alone and any key takes the box away."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.menu(ALT.SYSTEM, "s", delay=0.8)
        w.resize(40, 8, delay=1.0)
        shown = w.display()
        w.key("x", delay=0.8)
        closed = w.display()
    row = next((i for i, r in enumerate(shown) if "Information" in r), None)
    assert row == FIRST_ROW, "the title is on row %r:\n%s" % (row, _screen(shown))
    assert shown[row].startswith(CORNER_TL), "the frame is not at column 0:\n" + _screen(shown)
    assert shown[-1].rstrip() == closed[-1].rstrip(), \
        "the status row changed under System Info:\n" + _screen(shown)
    assert not any("Information" in r for r in closed), \
        "a key should close System Info:\n" + _screen(closed)


# ---- the error box --------------------------------------------------------

NEW_DIR_NAME = "new.dir"
ALT_K = "\033k"


def _open_the_error_box(w):
    """F3, then Alt-K (MakeDir) with a regular file called new.dir in the
    folder: the e_error box says the name is taken.  Needs no mode, so it runs
    for every user."""
    w.key("\033[13~", delay=0.8)
    w.key(ALT_K, delay=1.0)


def _open_the_message_box(w, folder=MESSAGE_FOLDER):
    """File > Save As to a folder that does not exist: the Message box."""
    w.key(ALT.FILE, delay=0.5)
    w.key("a", delay=0.8)
    w.key("\x15", delay=0.2)
    w.key(folder + "/x.c", delay=0.3)
    w.key(ENTER, delay=1.0)


def _message_frame(rows):
    """(top, left, width, height) of the frame of the box titled Message,
    read from its corners on the screen."""
    for top, row in enumerate(rows):
        at = row.find(MESSAGE_TITLE)
        if at < 0 or CORNER_TL not in row[:at]:
            continue
        left = row.rindex(CORNER_TL, 0, at)
        right = row.index(CORNER_TR, at)
        for bottom in range(top + 1, len(rows)):
            if rows[bottom][left:left + 1] == CORNER_BL:
                return top, left, right - left + 1, bottom - top + 1
    raise AssertionError("no Message box on the screen:\n" + _screen(rows))


def _box_corner(rows, text):
    """(top, left) of the box that holds `text`: two rows down, two in."""
    for i, row in enumerate(rows):
        col = row.find(text)
        if col >= 0:
            return i - 2, col - 2
    raise AssertionError("no box with %r on the screen:\n%s" % (text, _screen(rows)))


def _error_corner(rows):
    """(top, left) of the error box, from its text."""
    return _box_corner(rows, ERROR_TEXT)


# @scenario SC-box-04
@pytest.mark.parametrize("size", [(80, 30), (100, 40), (60, 20), (80, 25)])
def test_the_error_box_keeps_its_corner_and_follows_a_resize(tmp_path, size):
    """A control: the error box is where it was drawn since 1.5.30a, a text
    wide box centred as a box one column and one row smaller, and a resize
    centres it again at the same corner."""
    cols, rows = size
    (tmp_path / NEW_DIR_NAME).write_text("a file, so MakeDir cannot use the name\n")
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        _open_the_error_box(w)
        if size != (80, 30):
            w.resize(cols, rows, delay=1.0)
        shown = w.display()
        w.key(ENTER, delay=0.8)
        closed = w.display()
    top, left = _error_corner(shown)
    assert top == (rows - 6) // 2, \
        "the error box starts at row %d on %d rows:\n%s" % (top, rows, _screen(shown))
    assert left == (cols - max(len(ERROR_TEXT), ERROR_MIN_TEXT)) // 2 - 2, \
        "the error box starts at column %d on %d columns:\n%s" % (left, cols, _screen(shown))
    assert not any(ERROR_TEXT in r for r in closed), \
        "Return should close the error box:\n" + _screen(closed)


# @scenario SC-box-04
@pytest.mark.parametrize("size", [(80, 30), (100, 40), (60, 20), (80, 25)])
def test_the_message_box_of_a_refused_folder_keeps_its_corner_on_a_resize(tmp_path, size):
    """The Message box that says why a folder was refused ("Folder not found:
    /proc/nope.") is a dialog centred on the Save As window under it, and
    after a resize it is centred again on that window as the window stands
    at the new size."""
    cols, rows = size
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        _open_the_message_box(w)
        if size != (80, 30):
            w.resize(cols, rows, delay=1.0)
        shown = w.display()
    top, left, width, height = _message_frame(shown)
    want = dialog_corner_over_file_manager(cols, rows, width, height)
    assert (top, left) == want, \
        "the %dx%d message box starts at row %d, column %d on %dx%d, not at %r:\n%s" \
        % (width, height, top, left, cols, rows, want, _screen(shown))


FM_TITLE = " File-Manager "
FM_LAST_ROW_MARK = "<"                      # the lists' sideways scroll bars, their last row


def _file_manager_frame(rows):
    """(top, left, bottom) of the File Manager's frame on the screen; bottom
    is None when its lower edge is not on the screen above the status row."""
    for top, row in enumerate(rows):
        at = row.find(FM_TITLE)
        if at < 0 or CORNER_TL not in row[:at]:
            continue
        left = row.rindex(CORNER_TL, 0, at)
        for bottom in range(top + 1, len(rows) - 1):
            if rows[bottom][left:left + 1] == CORNER_BL:
                return top, left, bottom
        return top, left, None
    raise AssertionError("no File Manager on the screen:\n" + _screen(rows))


# @scenario SC-box-04
@pytest.mark.parametrize("start", [(60, 20), (80, 30)])
def test_save_as_on_a_small_screen_fits_above_the_status_row(tmp_path, start):
    """Save As opened on a 60x20 screen, and opened on 80x30 with the screen
    then made 60x20, is whole: its lower edge and the last row of its lists
    are on the screen above the status row.  Red when the window keeps its least
    size on a screen shorter than that: its last rows run under the status
    row and off the screen."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=start[0], rows=start[1]) as w:
        w.key(ALT.FILE, delay=0.5)
        w.key("a", delay=0.8)
        if start != (60, 20):
            w.resize(60, 20, delay=1.0)
        shown = w.display()
    top, left, bottom = _file_manager_frame(shown)
    assert bottom is not None, \
        "the Save As window has no lower edge above the status row:\n" + _screen(shown)
    assert any(FM_LAST_ROW_MARK in r for r in shown[top:bottom]), \
        "the Save As window's lists end below its frame:\n" + _screen(shown)


FM_FILES_LABEL = "Files:"
SHORT_SCREEN = (40, 10)                     # shorter than the window's lists need


# @scenario SC-box-04
@pytest.mark.parametrize("start", [SHORT_SCREEN, (80, 30)])
def test_save_as_on_a_short_screen_still_lists_the_files(tmp_path, start):
    """Save As on a screen too short for it to end above the status row,
    opened there or resized to it: it keeps the height its lists need, so
    the file of the folder is listed under the Files label.  Red when the
    window is cut below that height: the lists get no row and the scroll
    bars are drawn over the labels."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=start[0], rows=start[1]) as w:
        w.key(ALT.FILE, delay=0.5)
        w.key("a", delay=0.8)
        if start != SHORT_SCREEN:
            w.resize(*SHORT_SCREEN, delay=1.0)
        shown = w.display()
    label = [i for i, r in enumerate(shown) if FM_FILES_LABEL in r]
    assert label, "no Files label:\n" + _screen(shown)
    col = shown[label[0]].index(FM_FILES_LABEL)
    assert any(r[col:].lstrip().startswith("t.c") for r in shown[label[0] + 1:]), \
        "t.c is not listed under the Files label:\n" + _screen(shown)


# @scenario SC-box-04
@pytest.mark.parametrize("folder,parity", [(MESSAGE_FOLDER, 1), (MESSAGE_FOLDER + "s", 0)])
def test_the_message_box_after_a_resize_is_where_it_opens_at_that_size(tmp_path, folder, parity):
    """The Message box opened at 80x30, and the same box opened at 100x40
    with the screen then made 80x30, stand at the same corner, for a box an
    odd and an even number of columns wide: the Save As window under it is
    placed by one rule whether it opens at a size or is resized to it.  Red
    when a resize scales the window instead: it lands a column left and a
    row up of where it opens, and the box with it."""
    opened = tmp_path / "opened"
    resized = tmp_path / "resized"
    opened.mkdir()
    resized.mkdir()
    with WpeSession(str(opened), SEED, filename="t.c", cols=80, rows=30) as w:
        _open_the_message_box(w, folder)
        at_open = w.display()
    with WpeSession(str(resized), SEED, filename="t.c", cols=100, rows=40) as w:
        _open_the_message_box(w, folder)
        w.resize(80, 30, delay=1.0)
        after_resize = w.display()
    first = _message_frame(at_open)
    again = _message_frame(after_resize)
    assert first[2] % 2 == parity, \
        "the box is %d columns wide, the row needs one of parity %d:\n%s" \
        % (first[2], parity, _screen(at_open))
    assert again == first, \
        "opened at 80x30 the box is (top, left, w, h) %r, resized to 80x30 %r:\n%s\n%s" \
        % (first, again, _screen(at_open), _screen(after_resize))


SIZE_MOVE = "\033\033OQ"                   # Alt-F2: Size/Move
MOVE_RIGHT, MOVE_DOWN = "\033[C", "\033[B"
MOVED_COLS, MOVED_ROWS = 6, 1             # inside the screen: Save As opens 2 rows above the status row's limit


def _share_of(at, old, new):
    """Where a corner at @at on @old cells lands on @new when it keeps its
    share of the screen, to the cell: the place every window the user put
    somewhere keeps on a resize."""
    return at * new / old


TITLE_GRIP = 5                              # a cell of the top edge, clear of the corner


def _move_by_keys(w, top, left):
    """Size/Move, the arrows, Enter."""
    w.key(SIZE_MOVE, delay=0.5)
    for _ in range(MOVED_COLS):
        w.key(MOVE_RIGHT, delay=0.15)
    for _ in range(MOVED_ROWS):
        w.key(MOVE_DOWN, delay=0.15)
    w.key(ENTER, delay=0.6)


def _move_by_mouse(w, top, left):
    """Press on the top edge, drag, release: SGR reports, 1-based."""
    col, row = left + TITLE_GRIP + 1, top + 1
    w.key("\033[<0;%d;%dM" % (col, row), delay=0.2)
    w.key("\033[<32;%d;%dM" % (col + MOVED_COLS, row + MOVED_ROWS), delay=0.2)
    w.key("\033[<0;%d;%dm" % (col + MOVED_COLS, row + MOVED_ROWS), delay=0.6)


# @scenario SC-box-04
@pytest.mark.parametrize("move", [_move_by_keys, _move_by_mouse], ids=["keys", "mouse"])
def test_a_save_as_window_the_user_moved_keeps_its_place_on_a_resize(tmp_path, move):
    """Save As moved with Size/Move or dragged by its top edge, then the
    screen made 100x40: the window keeps its share of the screen, as every
    window the user placed does, and is not put back at the centre where
    Save As opens.  Red when every File Manager follows its opening rule on
    a resize: the user's move is lost."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.key(ALT.FILE, delay=0.5)
        w.key("a", delay=0.8)
        opened = w.display()
        top0, left0, _ = _file_manager_frame(opened)
        move(w, top0, left0)
        moved = w.display()
        w.resize(100, 40, delay=1.0)
        resized = w.display()
    top1, left1, _ = _file_manager_frame(moved)
    assert (top1, left1) == (top0 + MOVED_ROWS, left0 + MOVED_COLS), \
        "Size/Move did not move Save As:\n%s\n%s" % (_screen(opened), _screen(moved))
    top2, left2, _ = _file_manager_frame(resized)
    assert abs(left2 - _share_of(left1, 80, 100)) < 1 \
        and abs(top2 - _share_of(top1, 30, 40)) < 1, \
        "the moved Save As at row %d, column %d on 80x30 is at row %d, " \
        "column %d on 100x40:\n%s\n%s" \
        % (top1, left1, top2, left2, _screen(moved), _screen(resized))


# ---- a long file operation ------------------------------------------------

F3 = "\033[13~"
ALT_M = "\033m"
ALT_T = "\033t"
ALT_R = "\033r"
DOWN = "\033[B"
CTRL_C_HEADER = "Remove"
CTRL_C_NAMES = ("victim/a.txt", "victim/b.txt")


def _start_a_removal(w):
    """Options > File-Manager > Remove: No Prompt, then the file manager's
    tree on the folder `victim` and Remove: the operation names each file on
    the status row and goes on by itself."""
    w.key(ALT.OPTIONS, delay=0.6)
    w.key("f", delay=0.8)
    w.key(ALT_M, delay=0.6)
    w.key(ENTER, delay=0.8)
    w.key(F3, delay=1.2)
    w.key(ALT_T, delay=0.6)
    w.key(DOWN, delay=0.4)
    w.key(ALT_R, delay=1.0)


# @scenario SC-box-04
@pytest.mark.parametrize("size", [(80, 30), (100, 40), (60, 20)])
def test_a_folder_removal_shows_no_box_and_a_resize_leaves_the_screen_whole(tmp_path, size):
    """Removing a folder file by file no longer opens a box that waits for a
    key per file: the earlier row asserted that box and its corner, but the
    per-file wait was a 2026 debug leftover (1.5.30a polled for a key and
    went on).  Now the files are removed without a key, no box with the
    operation's header or the file names stands on the screen, and a resize
    right after leaves the file manager whole."""
    cols, rows = size
    work = tmp_path / "work"
    (work / "victim").mkdir(parents=True)
    for name in CTRL_C_NAMES:
        (work / name).write_text("x\n")
    with WpeSession(str(work), SEED, filename="t.c", cols=80, rows=30) as w:
        _start_a_removal(w)
        if size != (80, 30):
            w.resize(cols, rows, delay=1.0)
        final = w.display()
    assert not os.path.exists(str(work / "victim")), "the folder was not removed without a key"
    assert not any(CTRL_C_NAMES[0] in r or CTRL_C_NAMES[1] in r for r in final), \
        "a box naming the files stands on the screen:\n" + _screen(final)
    assert not any(re.search("%sq+ %s q+%s" % (CORNER_TL, CTRL_C_HEADER, CORNER_TR), r) for r in final), \
        "a box with the operation's header stands on the screen:\n" + _screen(final)
    assert any("Directory" in r or "File-Manager" in r for r in final), \
        "the file manager is gone after the resize:\n" + _screen(final)


# ---- a dialog the user moved ----------------------------------------------

AI_TITLE = "AI settings"
MOVE_LEFT_BY = 4
MOVE_BY = 4
FAR = 30               # a move that no 80x24 screen can hold
CENTRE_SLACK = 1       # an odd width is centred to either neighbour


def _open_ai_settings(tmp_path, cols=80, rows=30):
    w = WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows,
                   env_extra=AI_ENV)
    w.key(ALT.OPTIONS, delay=0.5)
    w.key("i", delay=0.7)
    # The dialog may come after the key's delay (the first one asks what the
    # sandbox can do here): a row that reads it starts when it is there.
    if not wait_screen(w, AI_TITLE):
        shown = "\n".join(w.display())
        w.close()
        raise AssertionError("the AI settings dialog did not open:\n" + shown)
    return w


needs_ai = requires("enable-ai")


# @scenario SC-box-07
@needs_ai
def test_a_moved_dialog_keeps_its_place_across_a_picker_and_a_resize(tmp_path):
    """The dialog is moved left (by four columns, or by what its margin
    allows); a picker floats over it and is
    closed, and the dialog is drawn again where the user left it (not
    centred anew); then the terminal is resized and the dialog stays where
    the user left it.  The first half is the owner's `redraw in place`; the
    second half is the place a resize keeps."""
    with _open_ai_settings(tmp_path) as w:
        _, _, opened_left, opened_right = _titled_frame(w.display(), AI_TITLE)
        # The box opens near the left edge of 80 columns: a move wider than
        # its margin would be cut at column 0 and prove nothing about the
        # amount, so the move stays inside the margin the box opened with.
        move_by = min(MOVE_LEFT_BY, opened_left - 1)
        assert move_by >= 1, "the dialog opened at column %d: no room to move it left" % opened_left
        w.key(ALT_F2, delay=0.6)
        w.key(LEFT * move_by, delay=1.0)
        w.key(ENTER, delay=0.6)
        moved = _titled_frame(w.display(), AI_TITLE)
        w.key(ALT_V, delay=0.8)
        assert "AI providers" in _screen(w.display()), "the picker did not open"
        w.key(ESC, delay=0.8)
        kept = _titled_frame(w.display(), AI_TITLE)
        w.resize(100, 30, delay=1.0)
        after_resize = _titled_frame(w.display(), AI_TITLE)
    assert moved[2] == opened_left - move_by, \
        "the keyboard move of %d did not move the dialog from column %d (now %d)" % (
            move_by, opened_left, moved[2])
    assert kept == moved, "the dialog was drawn at %r after the picker, not where it was left, %r" % (
        kept, moved)
    assert after_resize == moved, \
        "a resize to 100 columns left the dialog at %r, not where the user put it, %r" % (
            after_resize, moved)


def _move_dialog(w, keys, count):
    """Alt-F2, `count` presses of the arrow `keys`, Enter."""
    w.key(ALT_F2, delay=0.6)
    w.key(keys * count, delay=1.0)
    w.key(ENTER, delay=0.6)


# @scenario SC-box-07
@needs_ai
def test_a_moved_dialog_resized_larger_keeps_its_place(tmp_path):
    """The dialog is moved four columns right and two rows down on 80x30,
    the terminal grows to 120x40: the dialog stays at the cells the user put
    it on, it is not centred again."""
    with _open_ai_settings(tmp_path) as w:
        _move_dialog(w, RIGHT, MOVE_BY)
        _move_dialog(w, DOWN, MOVE_BY // 2)
        moved = _titled_frame(w.display(), AI_TITLE)
        w.resize(120, 40, delay=1.0)
        after = _titled_frame(w.display(), AI_TITLE)
    assert after == moved, \
        "after the terminal grew the dialog is at %r, the user left it at %r" % (after, moved)


SGR_PRESS, SGR_MOTION = 0, 32          # left button down, motion with it held
DRAG_RIGHT_BY, DRAG_DOWN_BY = 6, 3


def _sgr_mouse(button, col, row, final):
    """An SGR mouse report for the 0-based cell (col, row); `final` is M for
    a press or a motion, m for the release."""
    return "\033[<%d;%d;%d%s" % (button, col + 1, row + 1, final)


# @scenario SC-box-07
@needs_ai
def test_a_dialog_dragged_by_its_title_keeps_its_place_after_a_resize(tmp_path):
    """The dialog is dragged by its title with the mouse, six columns right
    and three rows down, then the terminal grows to 120x40: it stays where
    the mouse left it, as after a move with Alt-F2.  It opens on 100 columns,
    which leave it room on the right for the whole drag."""
    with _open_ai_settings(tmp_path, cols=100) as w:
        top, _, left, _ = _titled_frame(w.display(), AI_TITLE)
        col = w.display()[top].index(AI_TITLE)
        w.key(_sgr_mouse(SGR_PRESS, col, top, "M"), delay=0.3)
        w.key(_sgr_mouse(SGR_MOTION, col + DRAG_RIGHT_BY, top + DRAG_DOWN_BY, "M"), delay=0.3)
        w.key(_sgr_mouse(SGR_PRESS, col + DRAG_RIGHT_BY, top + DRAG_DOWN_BY, "m"), delay=0.6)
        dragged = _titled_frame(w.display(), AI_TITLE)
        w.resize(120, 40, delay=1.0)
        after = _titled_frame(w.display(), AI_TITLE)
    assert (dragged[0], dragged[2]) == (top + DRAG_DOWN_BY, left + DRAG_RIGHT_BY), \
        "the drag left the dialog at %r, opened at row %d column %d" % (dragged, top, left)
    assert after == dragged, \
        "after the terminal grew the dragged dialog is at %r, the mouse left it at %r" % (
            after, dragged)


# @scenario SC-box-07
@needs_ai
def test_a_moved_dialog_resized_smaller_is_moved_the_least_and_stays_whole(tmp_path):
    """On 120x40 the dialog is moved well right and down; the terminal shrinks
    to 80x24 so its place is gone.  It is moved only as far as needed to sit
    whole inside the screen: the same size, right edge on the last column or
    where it was if that fits, bottom on the last row above the status row,
    never under the menu bar."""
    with _open_ai_settings(tmp_path, cols=120, rows=40) as w:
        _move_dialog(w, RIGHT, FAR)
        _move_dialog(w, DOWN, FAR // 2)
        moved = _titled_frame(w.display(), AI_TITLE)
        w.resize(80, 24, delay=1.0)
        after = _titled_frame(w.display(), AI_TITLE)
    width = moved[3] - moved[2] + 1
    height = moved[1] - moved[0] + 1
    assert (after[3] - after[2] + 1, after[1] - after[0] + 1) == (width, height), \
        "the dialog was cut or resized: %r became %r" % (moved, after)
    assert after[2] == min(moved[2], 80 - width), \
        "the left edge is at %d, the least move is %d" % (after[2], min(moved[2], 80 - width))
    assert after[0] == max(FIRST_ROW, min(moved[0], 24 - 1 - height)), \
        "the top is at %d, the least move is %d" % (
            after[0], max(FIRST_ROW, min(moved[0], 24 - 1 - height)))
    assert after[1] <= 24 - 2, "the dialog reaches the status row: %r" % (after,)
    assert after != moved, "the move left the place unchanged, the test proves nothing"


# @scenario SC-box-07
@needs_ai
def test_a_dialog_never_moved_is_centred_again_after_a_resize(tmp_path):
    """A dialog the user did not move is still centred by its rule when the
    terminal changes size."""
    with _open_ai_settings(tmp_path) as w:
        w.resize(100, 30, delay=1.0)
        centred = _titled_frame(w.display(), AI_TITLE)
    width = centred[3] - centred[2] + 1
    assert abs(centred[2] - (100 - width) // 2) <= CENTRE_SLACK, \
        "a resize left the dialog at column %d, not centred on 100 columns" % centred[2]


# @scenario SC-box-07
@needs_ai
def test_a_resize_during_the_keyboard_move_goes_on_from_the_kept_place(tmp_path):
    """Alt-F2 starts the move, the terminal is resized, an arrow moves the
    dialog one more cell: it moves from where the user had put it (kept by
    the resize), as a frame that is whole."""
    with _open_ai_settings(tmp_path) as w:
        _, _, opened_left, _ = _titled_frame(w.display(), AI_TITLE)
        w.key(ALT_F2, delay=0.6)
        w.key(LEFT * MOVE_LEFT_BY, delay=1.0)
        w.resize(100, 30, delay=1.0)
        w.key(RIGHT, delay=0.8)
        after = _titled_frame(w.display(), AI_TITLE)
        w.key(ENTER, delay=0.6)
    kept_left = max(0, opened_left - MOVE_LEFT_BY)    # the mover stops at column 0
    assert after[2] == kept_left + 1, \
        "the dialog is at column %d after the resize and one step right, not %d" % (
            after[2], kept_left + 1)


# ---- a dialog cut by a small screen -----------------------------------------

FIND_TITLE = " Find "
CUT_SIZES = [(41, 12), (45, 15), (30, 8), (31, 7)]
CUT_ON_STATUS_ROW = pytest.mark.xfail(
    reason="INCOHERENCE: after a resize from 80x30 to 45x15 a '(' is left on "
           "the last column of the status line under Find; also on 0060461",
    strict=False, raises=AssertionError)


def _bottom_border_whole(rows, title):
    """Is the bottom border of the box titled `title` an unbroken line?"""
    top, bottom, left, right = _titled_frame(rows, title)
    return set(rows[bottom][left + 1:right]) == {"q"}


# @scenario SC-box-04
@pytest.mark.parametrize("size,how", [
    pytest.param(s, h, id="%dx%d-%s" % (s[0], s[1], h),
                 marks=[CUT_ON_STATUS_ROW] if (s, h) == ((45, 15), "resized") else [])
    for s in CUT_SIZES for h in ("fresh", "resized")])
def test_a_dialog_cut_by_the_screen_marks_only_the_widgets_it_shows(tmp_path, size, how):
    """Search > Find on a screen too small for the whole dialog: the box is
    cut and the checkboxes and radio buttons that fall outside it are not
    drawn, and neither are their marks.  A mark of a hidden radio button
    was written on the bottom border, inside the box beside the cut text,
    and on the status line (F1 He*p)."""
    cols, rows = size
    start = size if how == "fresh" else (80, 30)
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=start[0], rows=start[1]) as w:
        if how == "resized":
            w.resize(cols, rows, delay=1.0)
        status = w.display()[-1]
        if how == "resized":
            w.resize(80, 30, delay=1.0)
        w.key(ALT.SEARCH, delay=0.5)
        w.key("f", delay=0.8)
        if how == "resized":
            w.resize(cols, rows, delay=1.2)
        shown = w.display()
    assert shown[-1] == status, "the status line changed under the dialog:\n%r\n%r" % (
        status, shown[-1])
    assert _bottom_border_whole(shown, FIND_TITLE), \
        "the dialog's bottom border is broken:\n" + _screen(shown)
    assert not any("*" in r for r in shown[1:-1] if "(*)" not in r), \
        "a mark stands where no widget is:\n" + _screen(shown)


# ---- a question longer than the screen ------------------------------------

LONG_FOLDER_BYTES = 3500       # a configuration folder far over the screen's rows
QUESTION_BUTTONS = ("Yes", "No", "Cancel")
QUESTION_CUT = "..."


PAGE_DOWN = "\033[6~"
LAST_WORDS_ROW = "?"            # the question's own last row: "Save the options to / <path> / ?"
PAGES_AT_MOST = 80


def _last_row_in_view(rows):
    """True when a row of the box holds only the question mark that ends the question."""
    return any(row.replace("x", "").strip() == LAST_WORDS_ROW for row in rows)


def _answer_yes_after_reading(w, xdg):
    """The Yes of a question cut by the screen is not taken before its last row was in view: Y is refused,
    PgDn brings the rows up, and then Y saves."""
    saved = os.path.join(xdg, "xwpe", "xwperc")
    w.key("y", delay=1.5)
    assert not os.path.exists(saved), "Y was taken before the text was read"
    for _ in range(PAGES_AT_MOST):
        if _last_row_in_view(w.display()):
            break
        w.key(PAGE_DOWN, delay=0.4)
    assert _last_row_in_view(w.display()), "the last row of the question never came into view:\n" + _screen(w.display())
    w.key("y", delay=1.5)
    assert os.path.exists(saved), "Y did not save the options under the folder"


# @scenario SC-box-08
def test_a_question_longer_than_the_screen_still_shows_its_buttons(tmp_path):
    """Save Options in a 3500 byte configuration folder asks "Save the options
    to <the path>?": the path is 55 lines on 80 columns, more than a 40 row
    screen holds.  Yes, No and Cancel stay on the screen, the words scroll
    above them, and the Yes is not taken until the last row of the words was
    in view.  The buttons used to fall below the screen and only Esc was
    left.  A folder of 1000 bytes is 13 lines on 80 columns and fits a 40 row
    screen, so a system that holds less than 3500 bytes of path cannot show
    the defect and the row skips there."""
    deep_folder.held(tmp_path, LONG_FOLDER_BYTES)
    xdg = deep_folder.folder_of_length(tmp_path / "cfg", LONG_FOLDER_BYTES)
    work = tmp_path / "work"
    work.mkdir()
    with WpeSession(str(work), SEED, filename="t.c", cols=80, rows=40,
                    env_extra={"XDG_CONFIG_HOME": xdg}) as w:
        w.key(ALT.OPTIONS, delay=1.0)
        w.key("s", delay=1.5)
        shown = w.display()
        text = _screen(shown)
        assert "Save the options to" in text, text
        for button in QUESTION_BUTTONS:
            assert button in text, "%r is not on the screen:\n%s" % (button, text)
        _answer_yes_after_reading(w, xdg)


SMALL_SCREEN_COLS = 80
SMALL_SCREEN_ROWS = 24          # the smallest screen the editor supports
QUESTION_FRAME_ROWS = 8         # E_MESSAGE_FRAME_ROWS in we_wind.c
QUESTION_FORMAT = "Save the options to\n%s\n?"      # E_OPT_SAVE_LONG_FMT


def _question_rows(text, cols):
    """The rows the editor's question wrap makes of @text on a screen @cols
    wide: StringToStringArray in we_wind.c.  A row breaks at a newline or once
    it holds 0.8 * cols + 1 cells, at the last space if it has one, and a
    blank or newline at the break is left out.  Every character of the texts
    given here takes one cell, so a cell is a Python character."""
    width = int(0.8 * cols)
    rows = []
    start = 0
    i = 0
    while i < len(text):
        if i - start == width or text[i] == "\n":
            j = i - 1
            if text[i] != "\n":
                while j > 0 and not text[j].isspace():
                    j -= 1
            if j > start:
                i = j
            row = text[start:i + 1]
            if row[-1:].isspace():
                row = row[:-1]
            rows.append(row)
            start = i + 1
        i += 1
    rows.append(text[start:])
    return rows


def _question_line_count(text, cols):
    """How many lines the editor's question wrap makes of @text on a screen
    @cols wide (see _question_rows)."""
    return len(_question_rows(text, cols))


# @scenario SC-box-08
def test_a_question_as_deep_as_the_system_allows_is_cut_on_a_small_screen(
        tmp_path):
    """The same defect as the row above, on the smallest screen: Save Options
    in the deepest configuration folder the system holds (3500 bytes on Linux,
    924 on macOS) asks a question longer than the 24 rows hold.  The text is
    cut and says so, and Yes, No and Cancel stay on the screen, so Y answers.
    The row works out from the real question text how many lines it wraps to
    and fails if that is not more than the screen has room for, so a folder
    that is too short cannot make it pass without testing anything."""
    xdg = deep_folder.folder_of_length(
        tmp_path / "cfg",
        deep_folder.as_deep_as_allowed(tmp_path, LONG_FOLDER_BYTES))
    question = QUESTION_FORMAT % os.path.join(xdg, "xwpe", "xwperc")
    wrapped = _question_line_count(question, SMALL_SCREEN_COLS)
    room = SMALL_SCREEN_ROWS - QUESTION_FRAME_ROWS
    assert wrapped > room, (
        "the premise fails: the question wraps to %d lines and the screen "
        "has room for %d, so nothing is cut" % (wrapped, room))
    work = tmp_path / "work"
    work.mkdir()
    with WpeSession(str(work), SEED, filename="t.c", cols=SMALL_SCREEN_COLS,
                    rows=SMALL_SCREEN_ROWS,
                    env_extra={"XDG_CONFIG_HOME": xdg}) as w:
        w.key(ALT.OPTIONS, delay=1.0)
        w.key("s", delay=1.5)
        shown = w.display()
        text = _screen(shown)
        assert "Save the options to" in text, text
        for button in QUESTION_BUTTONS:
            assert button in text, "%r is not on the screen:\n%s" % (button, text)
        _answer_yes_after_reading(w, xdg)


QUESTION_LETTER = "ñ"      # two bytes, one cell
QUESTION_LETTERS = 120          # a folder name of 240 bytes: over three rows
QUESTION_TITLE = "Message"


def _box_columns(rows):
    """The columns of the left and right frame of the box titled Message."""
    for row in rows:
        at = row.find(QUESTION_TITLE)
        if at >= 0 and CORNER_TL in row[:at]:
            return row.rindex(CORNER_TL, 0, at), row.index("k", at)
    raise AssertionError("no Message box:\n" + _screen(rows))


# @scenario SC-box-08
def test_a_question_with_accented_letters_wraps_between_letters(tmp_path):
    """Save Options in a configuration folder named with two-byte letters:
    the question wraps where 0.8 of the screen's cells is reached, so each
    row is the one the wrap computes in cells, never half a letter, and
    stands inside the box's frame.  Red when the wrap counts bytes: a row
    then ends with half a letter, the next starts with the other half, and
    the box is as wide as the bytes."""
    xdg = tmp_path / "cfg" / (QUESTION_LETTER * QUESTION_LETTERS)
    xdg.mkdir(parents=True)
    question = QUESTION_FORMAT % os.path.join(str(xdg), "xwpe", "xwperc")
    want = _question_rows(question, SMALL_SCREEN_COLS)
    work = tmp_path / "work"
    work.mkdir()
    with WpeSession(str(work), SEED, filename="t.c", cols=SMALL_SCREEN_COLS,
                    rows=40, env_extra={"XDG_CONFIG_HOME": str(xdg)}) as w:
        w.key(ALT.OPTIONS, delay=1.0)
        w.key("s", delay=1.5)
        shown = w.display()
        w.key(ESC, delay=0.8)
    left, right = _box_columns(shown)
    inside = [r[left + 1:right].strip() for r in shown
              if len(r) > right and r[left] == "x" and r[right] == "x"]
    for row in want:
        assert row in inside, "the row %r is not whole inside the box:\n%s" \
            % (row, _screen(shown))
    assert QUESTION_LETTER * 2 in "".join(inside), _screen(shown)

BAR_HIGHLIGHT_BG = "green"
DROPDOWN_ROWS = ("Adjust Colors", "Save Options", "Debugger")


# @scenario SC-box-05
def test_the_menu_bar_highlight_is_redrawn_after_a_resize(tmp_path):
    """Alt-F paints File as the selected bar entry.  A resize must leave that
    entry selected beneath its dropdown, not repaint the whole bar in its
    ordinary colours and leave only the dropdown showing which menu is open."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.key(ALT.FILE, delay=0.8)
        before = w.cell_bg(0, 5)
        assert before == BAR_HIGHLIGHT_BG, "File did not open highlighted: %r" % before
        w.resize(100, 40, delay=1.0)
        after = w.cell_bg(0, 5)
        assert "File-Manager" in _screen(w.display()), "the File dropdown closed on the resize"
        assert after == before, \
            "the bar entry changed from %r to %r after the resize" % (before, after)


# @scenario SC-box-05
def test_a_dropdown_moves_left_and_keeps_every_control_after_a_resize(tmp_path):
    """The Options dropdown starts near the right edge.  Narrowing the screen
    must move the complete dropdown left, with all of its rows still usable,
    rather than close it because its old right edge is off the new screen."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30) as w:
        w.key(ALT.OPTIONS, delay=0.8)
        for label in DROPDOWN_ROWS:
            assert label in _screen(w.display()), "the Options row %r did not open" % label
        w.resize(60, 30, delay=1.0)
        shown = _screen(w.display())
        for label in DROPDOWN_ROWS:
            assert label in shown, "the Options row %r disappeared after the resize:\n%s" % (
                label, shown)
        w.key("e", delay=0.8)
        assert "Tabstops:" in _screen(w.display()), \
            "the Editor row did not run after the dropdown moved"


# ---- the section box ---------------------------------------------------------

SECTION_ROWS = ("Editor Colors", "Desk Colors", "Option Colors",
                "Progr. Colors", "AI pane Colors")


# @scenario SC-box-04
def test_the_section_box_moves_in_and_redraws_after_a_resize(tmp_path):
    """Adjust Colors opens a section box near the right edge.  Narrowing the
    screen must move its complete frame left and redraw every choice, rather
    than leave its right-hand rows beyond the new screen."""
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=100, rows=40) as w:
        w.menu(ALT.OPTIONS, "a", delay=0.8)
        w.resize(60, 30, delay=1.0)
        shown = w.display()
        positions = []
        for label in SECTION_ROWS:
            row = next((i for i, text in enumerate(shown) if label in text), None)
            assert row is not None, "%r disappeared after the resize:\n%s" % (
                label, _screen(shown))
            positions.append((row, shown[row].index(label)))
        top = positions[0][0] - 1
        left = positions[0][1] - 2
        assert (left, top) == (42, 2), \
            "the section box stayed at (%d, %d), not (42, 2):\n%s" % (
                left, top, _screen(shown))
        assert [row for row, _ in positions] == list(range(top + 1, top + 6))
        w.key("e", delay=0.8)
        assert "Adjust Colors" in _screen(w.display()), \
            "the Editor Colors choice did not run after the section box moved"


# ---- the colour editor and its nested picker --------------------------------

PLACED_RE = re.compile(
    r"layout placed (.+?) at (\d+),(\d+) (\d+)x(\d+)")


def _placed(trace, what):
    """The owner's rectangles for one named box, in placement order."""
    found = []
    for line in trace.read_text().splitlines():
        match = PLACED_RE.search(line)
        if match and match.group(1) == what:
            found.append(tuple(int(match.group(i)) for i in range(2, 6)))
    return found


# @scenario SC-box-04
def test_the_colour_editor_is_drawn_again_after_a_resize(tmp_path):
    """The centred editor and its preview move together when the screen
    narrows, and every colour choice is still visible and usable."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=100, rows=40,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.menu(ALT.OPTIONS, "a", delay=0.8)
        w.key("e", delay=0.8)
        w.resize(60, 30, delay=1.0)
        shown = w.display()
        assert _placed(trace, "the colour editor")[-1] == (0, 1, 60, 23)
        border = next((i for i, text in enumerate(shown) if "Border" in text), None)
        assert border is not None and shown[border].index("Border") == 48, \
            "the colour choices did not follow the resized editor:\n%s" % _screen(shown)
        assert "Filename" in shown[2] and shown[2].index("Filename") == 12, \
            "the example preview stayed at its old fixed position:\n%s" % _screen(shown)
        w.key(ENTER, delay=0.8)
        assert _placed(trace, "the colour picker"), \
            "the colour editor did not accept Return after its resize"


# @scenario SC-box-04
def test_the_nested_colour_picker_follows_its_parent_after_a_resize(tmp_path):
    """A resize lays out the parent first and the colour picker at its
    parent-relative corner; closing the picker leaves the parent whole."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=100, rows=40,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.menu(ALT.OPTIONS, "a", delay=0.8)
        w.key("e", ENTER, delay=0.8)
        w.resize(80, 30, delay=1.0)
        shown = w.display()
        assert _placed(trace, "the colour editor")[-1] == (0, 3, 80, 23)
        assert _placed(trace, "the colour picker")[-1] == (36, 4, 28, 20)
        assert "Colors" in shown[4] and shown[4].index("Colors") == 46, \
            "the nested picker did not follow its parent:\n%s" % _screen(shown)
        assert "Filename" in shown[4] and shown[4].index("Filename") == 12, \
            "the parent's preview did not move under the picker:\n%s" % _screen(shown)
        w.key(ESC, delay=0.8)
        shown = w.display()
        assert "Adjust Colors" in _screen(shown) and "Border" in _screen(shown), \
            "closing the nested picker did not redraw its parent"


# ---- every frame is opened by the owner -------------------------------------

MODAL_ENTER = re.compile(r"modal enter depth=(\d+) (.*)$")
MODAL_LEAVE = re.compile(r"modal leave depth=(\d+)")
KEY_READ = "a key read by a box"
# The boxes the layout owner opens; a frame written while one of these is the
# innermost box was opened around the owner.
OWNER_BOXES = ("a dialog", "the About box", "the System Info box",
               "an error box", "the Ctrl-C box", "a dropdown",
               "the menu bar highlight", "a prefix's dropdown")


def _outside_frames_by_box(trace):
    """{name of the innermost box: number of frames opened outside the path
    while it was} from the trace, following its modal enter and leave lines."""
    found = {}
    stack = []
    try:
        with open(trace) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return found
    for line in lines:
        entered = MODAL_ENTER.search(line)
        left = MODAL_LEAVE.search(line)
        if entered:
            del stack[int(entered.group(1)) - 1:]
            stack.append(entered.group(2))
        elif left:
            del stack[int(left.group(1)):]
        elif OUTSIDE in line:
            boxes = [b for b in stack if b != KEY_READ]
            name = boxes[-1] if boxes else "no box"
            found[name] = found.get(name, 0) + 1
    return found


# @scenario SC-box-09
def test_the_boxes_on_the_owner_open_no_frame_outside_its_path(tmp_path):
    """The trace names every frame opened while no box's draw was running,
    and the box that was open then.  The dropdowns, dialogs, the About and
    System Info boxes and the error box, with a resize under each, write none.
    Every box now opens through the owner, so no frame is outside it at all;
    the owner's own trace lines show the trace is live."""
    trace = tmp_path / "ui.trace"
    (tmp_path / "victim").mkdir()
    for name in CTRL_C_NAMES:
        (tmp_path / name).write_text("x\n")
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=30,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.key(ALT.FILE, delay=0.6)
        w.key(ESC, delay=0.6)
        w.key(ALT.SEARCH, delay=0.4)
        w.key("g", delay=0.6)                       # Goto Line, a dialog
        w.resize(100, 40, delay=1.0)
        w.key(ESC, delay=0.6)
        w.menu(ALT.SYSTEM, "a", delay=0.8)           # About
        w.resize(60, 20, delay=1.0)
        w.key(ESC, delay=0.6)
        w.menu(ALT.SYSTEM, "s", delay=0.8)           # System Info
        w.resize(80, 30, delay=1.0)
        w.key(ESC, delay=0.6)
        _open_the_error_box(w)                        # the error box over the file manager
        w.resize(100, 40, delay=1.0)
        w.key(ENTER, delay=0.8)
        w.key(ESC, delay=0.6)
        _start_a_removal(w)                           # a long file operation: no box now
        w.key("x", delay=1.0)
        assert w.alive()
    around ={b: n for b, n in _outside_frames_by_box(trace).items() if b in OWNER_BOXES}
    assert not around, "a box opened its frame around the owner: %r\n%s" % (
        around, open(trace).read())
    assert not _outside_frames_by_box(trace), \
        "a frame was opened around the owner: %r" % _outside_frames_by_box(trace)
    # The trace is live: the owner's own lines are in it, so the absence of
    # an outside frame above is a result, not a blind trace.  The rule that
    # a frame opened outside a draw is counted and written is checked on its
    # own in tests/test_layout.c (test_frames_outside_the_path).
    assert "layout placed" in trace.read_text(), \
        "the trace holds no line of the owner's: it cannot show an outside frame"


# ---- the assistant's pickers and review box ---------------------------------

REVIEW_TITLE = "Proposed change"
MODEL_TITLE = "Model"


def _ai_env(trace, **extra):
    env = dict(AI_ENV)
    env["XWPE_UI_TRACE"] = str(trace)
    env.update(extra)
    return env


# @scenario SC-box-04
def test_the_model_picker_is_placed_again_after_a_resize(tmp_path):
    """The model picker is a box of the owner: a resize centres it by its rule
    at the new size, and it stays on the screen where it can be used."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=100, rows=40,
                    env_extra=_ai_env(trace)) as w:
        w.menu(ALT.OPTIONS, "i", delay=0.8)           # the assistant's dialog
        w.key("\033m", delay=1.0)                      # its model picker
        first = _placed(trace, "the model picker")
        assert first, "the model picker did not open through the owner"
        w.resize(60, 20, delay=1.2)
        shown = w.display()
        last = _placed(trace, "the model picker")[-1]
        assert last != first[-1], "the owner did not place the picker again"
        assert last[0] + last[2] <= 60 and last[1] + last[3] <= 19, \
            "the picker was placed outside the 60x20 screen: %r" % (last,)
        assert MODEL_TITLE in _screen(shown), \
            "the picker is not drawn after the resize:\n%s" % _screen(shown)
        w.key(ESC, delay=0.6)
        w.key(ESC, delay=0.6)
        assert w.alive()


# @scenario SC-box-04
def test_the_review_box_is_placed_again_after_a_resize(tmp_path):
    """The assistant's review box is a box of the owner: after a resize it is
    placed by its rule at the new size, still showing the change."""
    trace = tmp_path / "ui.trace"
    seed = "int a = 1;\nint b = 2;\nint c = 3;\n"
    reply = "int a = 1;\nint b = 22;\nint c = 3;\n"
    env = _ai_env(trace, XWPE_AI_MOCK_REPLY=reply)
    with WpeSession(str(tmp_path), seed, filename="t.c", cols=100, rows=40,
                    env_extra=env) as w:
        w.key(ALT.AI, delay=0.4)
        w.key("e", delay=0.4)
        w.key("do it", delay=0.3)
        w.key(ENTER, delay=1.5)
        assert REVIEW_TITLE in _screen(w.display()), "no review box"
        first = _placed(trace, "the review box")
        assert first, "the review box did not open through the owner"
        w.resize(60, 24, delay=1.2)
        shown = w.display()
        last = _placed(trace, "the review box")[-1]
        assert last[0] + last[2] <= 60 and last[1] + last[3] <= 23, \
            "the review box was placed outside the 60x24 screen: %r" % (last,)
        assert REVIEW_TITLE in _screen(shown), \
            "the review box is not drawn after the resize:\n%s" % _screen(shown)
        assert "b = 22" in _screen(shown), \
            "the change is not shown after the resize:\n%s" % _screen(shown)
        w.key("n", delay=0.6)
        assert w.alive()


# @scenario SC-box-04
def test_the_language_server_tooltip_is_placed_again_after_a_resize(tmp_path):
    """The hover tooltip stays on the screen, beside the cursor, when the
    terminal is resized; it used to be closed by the resize."""
    import shutil
    from test_clangd_lsp import ALT_Q, HOVER_PROG, _find
    if shutil.which("clangd") is None:
        pytest.skip("clangd is not installed")
    (tmp_path / "compile_flags.txt").write_text("-std=c++17\n")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), HOVER_PROG, filename="demo.cpp", wait=2.0,
                    cols=100, rows=40,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w._drain(2.0)
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=8.0)
        w._drain(2.0)
        _find(w, "compute")
        w.key(ALT_Q, delay=0.4)
        w.key("h", delay=3.0)
        w._drain(1.0)
        if not any("Hover" in r for r in w.display()):
            pytest.fail("clangd returned no hover (cold start)")
        before = len(_placed(trace, "the language-server tooltip"))
        w.resize(60, 30, delay=1.5)
        shown = w.display()
        placed = _placed(trace, "the language-server tooltip")
        assert len(placed) > before, \
            "the tooltip was not placed again by the resize:\n%s" % _screen(shown)
        assert any("Hover" in r for r in shown), \
            "the resize closed the tooltip:\n%s" % _screen(shown)
        w.key(ESC, delay=0.8)
        assert not any("Hover" in r for r in w.display()), \
            "the tooltip did not close on a key after the resize"
