"""Drags that follow the pointer, and how they end (terminal).

A list's scrollbar thumb, a text selection and a file name carried in the
File-Manager follow the pointer through the one owner of held buttons
(we_hold.c).  The rows: each does what the pointer says (thumb on the right
axis, selection scrolling at the edge, name carried and put back), the editor
sleeps while the pointer rests, and a request to end the editor is served with
the button down.  A click on the status row that a key cuts short chooses
nothing: the File-Manager stays open.

The hold is a raw SGR press with motion reports and no release, the way a
terminal reports a button still down.  The X11 and Wayland rows are in
tests/x11/.
"""
import os
import re
import signal

import pytest

from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from wpe_driver import WpeSession

F3 = "\033OR"                     # opens the File-Manager
TAB = "\t"                        # one Tab focuses the Files panel
RIGHT = "\x1b[C"
UP = "\x1b[A"
SETTLE_S = 0.8
END_BOUND_S = 3.0
CPU_WATCH_S = 2.0
STATUS_ROW = 30                   # 1-based
FILES = 60
LONG_END = "END"
LONG_NAME = "zz" + "0123456789" * 6 + LONG_END
FILE_TIME = re.compile(r"\d\d\.\d\d ")   # the time a file's row ends with, whole
V_BAR_COL, V_THUMB_ROW = 68, 12   # 1-based: the Files panel's vertical bar and its thumb
V_DRAG_ROW = 15                   # the thumb dragged here
H_BAR_ROW = 21                    # 1-based: the Files panel's horizontal bar
H_DRAG_BY = 12                    # cells the horizontal thumb is dragged right
NAME_COL, NAME_ROW = 45, 11       # 1-based: the first name of the Files panel
CARRIED_TO = (30, 16)             # 1-based: where the name is carried
TEXT_LINES = 120
TEXT = "".join("line %03d of the text\n" % i for i in range(TEXT_LINES))
TEXT_PRESS = (10, 5)              # 1-based: in the text
TEXT_INSIDE = (10, 15)            # 1-based: inside the window, off its edge
TEXT_EDGE = (10, 29)              # 1-based: the window's bottom row
FIRST_LINE = "line 000"
WIN_CORNER = (1, 2)               # 1-based: the window's top-left corner
WIN_CORNER_TO = (21, 8)           # the corner dragged here
BIGGER = (100, 34)                # a new size larger than the screen it was
BOX_PLAIN, BOX_ZOOMED = "□", "▣"   # the maximize box: not maximized, maximized
WINDOW_SEARCH_ROWS = 14           # the window's title row is within these screen rows
TOP_TEXT_ROW = 3                # 1-based: the window's first text row
ONE_STEP_SCROLL = 30              # one pointer move at the edge scrolls fewer lines than this


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _screen(w):
    return "\n".join(w.display())


def _make_files(workdir, count=FILES, long_name=False):
    for i in range(count):
        with open(os.path.join(workdir, "f%02d" % i), "w") as fh:
            fh.write("x\n")
    if long_name:
        with open(os.path.join(workdir, LONG_NAME), "w") as fh:
            fh.write("x\n")


def _open_files_panel(w):
    """The File-Manager open with the Files panel focused."""
    w.key(F3, delay=1.0)
    w.key(TAB, delay=0.6)
    assert "File-Manager" in _screen(w), "the File-Manager did not open"


def _ended_by_sigterm(w):
    os.kill(w.proc.pid, signal.SIGTERM)
    w.ended_within(END_BOUND_S, "the editor to end by SIGTERM with a drag held")
    return w.proc.poll()


def _status_help_col(w):
    """The 1-based column on the "F1 Help" hint of the status row."""
    return w.display()[STATUS_ROW - 1].index("F1 Help") + 2


# @scenario SC-hold-ends-01
def test_a_status_row_click_cut_short_by_a_key_does_not_close_the_file_manager(tmp_path):
    """F3 opens the File-Manager, "F1 Help" on the status row is pressed and
    a key is typed before the release: the click chose nothing, the
    File-Manager stays open and no help opens."""
    with WpeSession(str(tmp_path), "int x;\n") as w:
        w.key(F3, delay=1.0)
        assert "File-Manager" in _screen(w)
        col = _status_help_col(w)
        w.key(_sgr(0, col, STATUS_ROW), delay=SETTLE_S)
        w.key(UP, delay=SETTLE_S)
        w.key(_sgr(0, col, STATUS_ROW, press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert "File-Manager" in shown, "the key-cut click closed the File-Manager:\n" + shown
        assert "The purpose of the file-manager" not in shown, "the key-cut click opened the help"
        assert w.alive()


# @scenario SC-hold-ends-02
def test_a_status_row_click_on_help_that_is_let_go_opens_the_help(tmp_path):
    """The same click without the key: it opens the help (control for the row above)."""
    with WpeSession(str(tmp_path), "int x;\n") as w:
        w.key(F3, delay=1.0)
        col = _status_help_col(w)
        w.key(_sgr(0, col, STATUS_ROW), delay=SETTLE_S)
        w.key(_sgr(0, col, STATUS_ROW, press=False), delay=SETTLE_S)
        assert "The purpose of the file-manager" in _screen(w), \
            "a click on F1 Help did not open the help:\n" + _screen(w)


def _panel_rows(w):
    """The Files panel's text rows, 11 to 20."""
    return [line[42:66] for line in w.display()[10:20]]


# @scenario SC-hold-ends-03
def test_a_vertical_list_thumb_dragged_puts_the_list_where_it_was_let_go(tmp_path):
    """The Files panel's vertical thumb dragged down and let go: the list
    shows the entries that place stands for, not the top of the list."""
    _make_files(str(tmp_path))
    with WpeSession(str(tmp_path), "int x;\n") as w:
        _open_files_panel(w)
        assert "f00" in "".join(_panel_rows(w))
        w.key(_sgr(0, V_BAR_COL, V_THUMB_ROW), delay=SETTLE_S)
        w.key(_sgr(32, V_BAR_COL, V_DRAG_ROW), delay=SETTLE_S)
        w.key(_sgr(0, V_BAR_COL, V_DRAG_ROW, press=False), delay=SETTLE_S)
        rows = "".join(_panel_rows(w))
        assert "f00" not in rows and "f19" in rows, \
            "the list did not go where the thumb was let go:\n" + _screen(w)


# @scenario SC-hold-ends-04
def test_a_horizontal_list_thumb_dragged_scrolls_the_names_sideways(tmp_path):
    """The Files panel's horizontal thumb dragged right: the names have
    scrolled out, the time of each file, which was cut before, is in the
    panel, and the status row still says the selected long name whole."""
    _make_files(str(tmp_path), long_name=True)
    with WpeSession(str(tmp_path), "int x;\n") as w:
        _open_files_panel(w)
        w.key("zz", delay=SETTLE_S)                  # type-ahead selects the long name
        before = "".join(_panel_rows(w))
        assert "zz" in before and "f5" in before and not FILE_TIME.search(before), \
            "the panel does not start at the names:\n" + _screen(w)
        bar = w.display()[H_BAR_ROW - 1]
        col = bar.rindex("▮") + 1
        w.key(_sgr(0, col, H_BAR_ROW), delay=SETTLE_S)
        w.key(_sgr(32, col + H_DRAG_BY, H_BAR_ROW), delay=SETTLE_S)
        w.key(_sgr(0, col + H_DRAG_BY, H_BAR_ROW, press=False), delay=SETTLE_S)
        rows = "".join(_panel_rows(w))
        assert "zz" not in rows and "f5" not in rows and FILE_TIME.search(rows), \
            "the names did not scroll sideways:\n" + _screen(w)
        assert LONG_END in w.display()[-1], \
            "the status row does not say the long name whole:\n" + _screen(w)


# @scenario SC-hold-ends-05
def test_sigterm_with_a_list_thumb_held_ends_the_editor(tmp_path):
    """The vertical thumb pressed and dragged, SIGTERM: the editor ends by the signal."""
    _make_files(str(tmp_path))
    with WpeSession(str(tmp_path), "int x;\n") as w:
        _open_files_panel(w)
        w.key(_sgr(0, V_BAR_COL, V_THUMB_ROW), delay=SETTLE_S)
        w.key(_sgr(32, V_BAR_COL, V_DRAG_ROW), delay=SETTLE_S)
        assert _ended_by_sigterm(w) == -signal.SIGTERM


# @scenario SC-hold-ends-06
def test_a_text_selection_scrolls_while_the_pointer_rests_on_the_edge(tmp_path):
    """Text pressed, the pointer dragged to the window's bottom row and
    left there: the text keeps scrolling by itself, far past the one step a
    single pointer move takes."""
    with WpeSession(str(tmp_path), TEXT) as w:
        assert FIRST_LINE in _screen(w)
        w.key(_sgr(0, *TEXT_PRESS), delay=SETTLE_S)
        w.key(_sgr(32, *TEXT_EDGE), delay=1.5)
        top = int(w.display()[TOP_TEXT_ROW - 1].split()[1])
        assert top > ONE_STEP_SCROLL, \
            "the text stopped at line %d with the pointer resting on the edge" % top


# @scenario SC-hold-ends-07
def test_a_text_selection_held_inside_the_window_uses_no_cpu(tmp_path):
    """The pointer rests inside the window with the button down: the editor sleeps."""
    with WpeSession(str(tmp_path), TEXT) as w:
        w.key(_sgr(0, *TEXT_PRESS), delay=SETTLE_S)
        w.key(_sgr(32, *TEXT_INSIDE), delay=SETTLE_S)
        used = _cpu_fraction(w.proc.pid, CPU_WATCH_S)
        assert used < CPU_BOUND, \
            "the editor used %.0f%% of a core with a selection held" % (used * 100)


# @scenario SC-hold-ends-08
def test_sigterm_with_a_text_selection_held_ends_the_editor(tmp_path):
    """A selection being dragged, SIGTERM: the editor ends by the signal."""
    with WpeSession(str(tmp_path), TEXT) as w:
        w.key(_sgr(0, *TEXT_PRESS), delay=SETTLE_S)
        w.key(_sgr(32, *TEXT_INSIDE), delay=SETTLE_S)
        assert _ended_by_sigterm(w) == -signal.SIGTERM


# @scenario SC-hold-ends-09
def test_a_file_name_is_carried_by_the_pointer_and_put_back_on_release(tmp_path):
    """The first name of the Files panel pressed and dragged: it is drawn at
    the pointer; let go, the cells under it are as they were."""
    _make_files(str(tmp_path), count=30)
    with WpeSession(str(tmp_path), "int x;\n") as w:
        _open_files_panel(w)
        before = w.display()[CARRIED_TO[1] - 1]
        w.key(_sgr(0, NAME_COL, NAME_ROW), delay=SETTLE_S)
        w.key(_sgr(32, *CARRIED_TO), delay=SETTLE_S)
        carried = w.display()[CARRIED_TO[1] - 1]
        assert "f00" in carried[CARRIED_TO[0] - 12:CARRIED_TO[0] + 12], \
            "the name did not follow the pointer:\n" + _screen(w)
        w.key(_sgr(0, *CARRIED_TO, press=False), delay=SETTLE_S)
        assert w.display()[CARRIED_TO[1] - 1] == before, \
            "the cells under the carried name were not put back:\n" + _screen(w)
        assert w.alive()


# @scenario SC-hold-ends-10
def test_sigterm_with_a_file_name_carried_ends_the_editor(tmp_path):
    """A name being carried, SIGTERM: the editor ends by the signal."""
    _make_files(str(tmp_path), count=30)
    with WpeSession(str(tmp_path), "int x;\n") as w:
        _open_files_panel(w)
        w.key(_sgr(0, NAME_COL, NAME_ROW), delay=SETTLE_S)
        w.key(_sgr(32, *CARRIED_TO), delay=SETTLE_S)
        assert _ended_by_sigterm(w) == -signal.SIGTERM


def _title_row_with(w, glyph):
    """The 1-based (col, row) of @glyph on a window's title row, or None."""
    for row, line in enumerate(w.display()[:WINDOW_SEARCH_ROWS]):
        if glyph in line:
            return (line.index(glyph) + 1, row + 1)
    return None


def _click(w, where):
    w.key(_sgr(0, *where), delay=SETTLE_S)
    w.key(_sgr(0, *where, press=False), delay=SETTLE_S)


# @scenario SC-hold-ends-11
def test_a_resize_drag_cut_short_by_a_new_size_leaves_the_window_unmaximized(tmp_path):
    """A window made smaller, maximized by its box, then resized by its
    corner with the terminal resized under the drag: the window moved, so it
    is no longer maximized (its box shows the plain glyph again)."""
    with WpeSession(str(tmp_path), "int x;\n") as w:
        w.key(_sgr(0, *WIN_CORNER), delay=SETTLE_S)
        w.key(_sgr(32, *WIN_CORNER_TO), delay=SETTLE_S)
        w.key(_sgr(0, *WIN_CORNER_TO, press=False), delay=SETTLE_S)
        _click(w, _title_row_with(w, BOX_PLAIN))
        assert _title_row_with(w, BOX_ZOOMED), "the box did not maximize the window"
        w.key(_sgr(0, *WIN_CORNER), delay=SETTLE_S)
        w.key(_sgr(32, *WIN_CORNER_TO), delay=SETTLE_S)
        w.resize(*BIGGER)
        w.key(_sgr(0, *WIN_CORNER_TO, press=False), delay=SETTLE_S)
        assert _title_row_with(w, BOX_PLAIN) and not _title_row_with(w, BOX_ZOOMED), \
            "the window is still marked maximized after it was moved:\n" + _screen(w)


# A drag that ends on the cell of its release.  Each kind is the reports of a
# press, one motion a cell short of the end and the release on the end; the
# reference is the same drag whose last motion is already on the end.
SEL_PRESS, SEL_SHORT, SEL_END = (5, 10), (6, 10), (7, 10)
WIN_SHORT = (20, 8)
THUMB_SHORT_ROW = V_DRAG_ROW - 1
DRAG_KINDS = ("selection", "window", "list thumb")
DRAG_WRITES = ("one write", "three writes")
MENU_FILE_TITLE, MENU_ALONG, MENU_EDIT_TITLE = (8, 1), (10, 1), (14, 1)
EDIT_DROPDOWN_ROW = "Show Buffer"


def _drag_reports(kind, short):
    """The reports of the drag of @kind: press, motion, release; the motion
    is a cell short of the release when @short, else on it."""
    if kind == "selection":
        end, before = SEL_END, SEL_SHORT
    elif kind == "window":
        end, before = WIN_CORNER_TO, WIN_SHORT
    else:
        end, before = (V_BAR_COL, V_DRAG_ROW), (V_BAR_COL, THUMB_SHORT_ROW)
    start = {"selection": SEL_PRESS, "window": WIN_CORNER,
             "list thumb": (V_BAR_COL, V_THUMB_ROW)}[kind]
    motion = before if short else end
    return [_sgr(0, *start), _sgr(32, *motion), _sgr(0, *end, press=False)]


def _drag_screen(workdir, kind, short, one_write):
    """The screen after the drag of @kind, as the user sees it."""
    seed = "int x;\n" if kind == "list thumb" else TEXT
    with WpeSession(workdir, seed) as w:
        if kind == "list thumb":
            _open_files_panel(w)
        reports = _drag_reports(kind, short)
        if one_write:
            w.key("".join(reports), delay=SETTLE_S)
        else:
            for report in reports:
                w.key(report, delay=SETTLE_S)
        return _screen(w)


# @scenario SC-hold-ends-12
@pytest.mark.parametrize("writes", DRAG_WRITES)
@pytest.mark.parametrize("kind", DRAG_KINDS)
def test_a_drag_ends_on_the_cell_of_the_release(tmp_path, kind, writes):
    """A text selection, a window corner and a list's thumb dragged and let
    go one cell past the last motion report end on the cell of the release,
    the screen the same as when the last motion was already there."""
    _make_files(str(tmp_path))
    one_write = writes == "one write"
    got = _drag_screen(str(tmp_path), kind, short=True, one_write=one_write)
    want = _drag_screen(str(tmp_path), kind, short=False, one_write=False)
    assert got == want, "the %s drag, %s, ended a cell short of the release:\n%s\n--- wanted:\n%s" \
        % (kind, writes, got, want)


# @scenario SC-hold-ends-13
def test_a_menu_drag_released_on_another_title_opens_it(tmp_path):
    """File pressed, the pointer moved along the menu bar and let go on Edit,
    all reported at once: Edit's dropdown is open and File's is not, and
    nothing was chosen."""
    with WpeSession(str(tmp_path), "hello\n") as w:
        w.key(_sgr(0, *MENU_FILE_TITLE) + _sgr(32, *MENU_ALONG)
              + _sgr(0, *MENU_EDIT_TITLE, press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert EDIT_DROPDOWN_ROW in shown, "Edit's dropdown is not open:\n" + shown
        assert "File-Manager" not in shown, "File's dropdown stayed open:\n" + shown


# File's dropdown, 1-based: a cell on its frame under the title, and a cell
# on its File-Manager row.
MENU_FILE_FRAME, MENU_FILE_MANAGER_ROW = (9, 2), (10, 3)
FILE_DROPDOWN_ROW = "Quick Open"
FILE_MANAGER_PANEL = "DirTree:"


# @scenario SC-hold-ends-14
def test_a_menu_drag_released_on_a_row_runs_it(tmp_path):
    """File pressed, the pointer moved down and let go on the File-Manager
    row, all reported at once: the row runs (the File-Manager opens) and the
    dropdown is gone, as when the drag is reported move by move."""
    with WpeSession(str(tmp_path), "hello\n") as w:
        w.key(_sgr(0, *MENU_FILE_TITLE) + _sgr(32, *MENU_FILE_FRAME)
              + _sgr(0, *MENU_FILE_MANAGER_ROW, press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert FILE_DROPDOWN_ROW not in shown, "File's dropdown stayed open:\n" + shown
        assert FILE_MANAGER_PANEL in shown, "the File-Manager did not open:\n" + shown
