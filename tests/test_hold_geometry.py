"""A window or a dialog dragged with the button held (terminal).

The title drag, the corner resize and the dialog's title drag follow the
pointer through the one owner of held buttons (we_hold.c): the editor sleeps
between the pointer's moves, so a request to end it is served with the button
down, a key typed or a new size ends the drag where it stands, and nothing
spins.  The X11 and Wayland rows are in tests/x11/test_hold_geometry.py.

The hold is a raw SGR press with motion reports and no release, the way a
terminal reports a button still down.
"""
import os
import signal

from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from wpe_driver import WpeSession, wait_screen

SEED = "int main() { return 0; }\n"
TYPED = "qzxkept"
CORNER = (1, 2)                   # 1-based (col, row): the window's top-left corner
TITLE = (30, 2)                   # 1-based: on the title row, off the buttons
CORNER_MOVED_TO = (21, 8)         # the corner dragged here
FILE_COL, MENU_BAR_ROW = 7, 1     # 1-based: the File title
GREP_MARK = " Grep q"            # the Grep dialog's title, inside its top frame row
SMALLER = (50, 14)                # a new size smaller than the window dragged
SETTLE_S = 0.8
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_WATCH_S = 2.0
FRAME_CORNER = "l"                # the frame's top-left corner as the screen text shows it


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _cell(w, col, row):
    """The character at 1-based (col, row)."""
    return w.display()[row - 1][col - 1]


def _press(w, where):
    """Press at @where and keep the button down."""
    w.key(_sgr(0, where[0], where[1]), delay=SETTLE_S)


def _drag_to(w, where):
    """Move to @where with the button down."""
    w.key(_sgr(32, where[0], where[1]), delay=SETTLE_S)


def _let_go(w, where):
    """Let the button go at @where."""
    w.key(_sgr(0, where[0], where[1], press=False), delay=SETTLE_S)


def _open_grep_dialog(w):
    """The File menu's Grep row, chosen with the mouse; returns the 1-based
    (col, row) just right of the dialog's title text start."""
    w.key(_sgr(0, FILE_COL, MENU_BAR_ROW), delay=SETTLE_S)
    grep_row = [i + 1 for i, line in enumerate(w.display()) if "Grep" in line][0]
    w.key(_sgr(32, FILE_COL + 3, grep_row), delay=SETTLE_S)
    w.key(_sgr(0, FILE_COL + 3, grep_row, press=False), delay=SETTLE_S)
    assert wait_screen(w, GREP_MARK), "the Grep dialog did not open"
    for i, line in enumerate(w.display()):
        j = line.find(GREP_MARK)
        if j >= 0:
            return (j + 2, i + 1)
    raise AssertionError("the dialog's title is not on the screen")


def _ended_by_sigterm(w):
    """SIGTERM, then the status once the editor has ended."""
    os.kill(w.proc.pid, signal.SIGTERM)
    w.ended_within(END_BOUND_S, "the editor to end by SIGTERM with a drag held")
    return w.proc.poll()


# @scenario SC-hold-geometry-01
def test_a_corner_dragged_with_the_button_held_resizes_the_window(tmp_path):
    """The top-left corner pressed, dragged and let go: the window's corner
    is where the pointer let go."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, CORNER)
        _drag_to(w, CORNER_MOVED_TO)
        assert _cell(w, *CORNER_MOVED_TO) == FRAME_CORNER, "the corner did not follow the pointer"
        _let_go(w, CORNER_MOVED_TO)
        assert _cell(w, *CORNER_MOVED_TO) == FRAME_CORNER
        assert w.alive()


# @scenario SC-hold-geometry-02
def test_a_title_dragged_with_the_button_held_moves_the_window(tmp_path):
    """A window made smaller, then its title dragged down (it already
    reaches the right edge): the window's corner moves by what the pointer
    moved."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, CORNER)
        _drag_to(w, CORNER_MOVED_TO)
        _let_go(w, CORNER_MOVED_TO)
        title = (CORNER_MOVED_TO[0] + 15, CORNER_MOVED_TO[1])
        _press(w, title)
        _drag_to(w, (title[0], title[1] + 4))
        _let_go(w, (title[0], title[1] + 4))
        assert _cell(w, CORNER_MOVED_TO[0], CORNER_MOVED_TO[1] + 4) == FRAME_CORNER, \
            "the window did not move with its title"


# @scenario SC-hold-geometry-03
def test_sigterm_with_a_title_held_ends_the_editor_and_saves_the_text(tmp_path):
    """Text typed and not saved, the title pressed and dragged, SIGTERM: the
    editor ends by the signal and the recovery file holds the text."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(TYPED, delay=0.5)
        _press(w, TITLE)
        _drag_to(w, (TITLE[0] + 3, TITLE[1] + 2))
        assert _ended_by_sigterm(w) == -signal.SIGTERM
    saved = [p for p in os.listdir(str(tmp_path)) if p.endswith(".ESV")]
    assert saved, "no recovery file in %r" % os.listdir(str(tmp_path))
    with open(os.path.join(str(tmp_path), saved[0]), errors="replace") as fh:
        assert TYPED in fh.read(), "the recovery file lacks the typed text"


# @scenario SC-hold-geometry-04
def test_sigterm_with_a_corner_held_ends_the_editor(tmp_path):
    """The corner pressed and dragged, SIGTERM: the editor ends by the signal."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, CORNER)
        _drag_to(w, CORNER_MOVED_TO)
        assert _ended_by_sigterm(w) == -signal.SIGTERM


# @scenario SC-hold-geometry-05
def test_sigterm_with_a_dialog_title_held_ends_the_editor(tmp_path):
    """A dialog's title pressed and dragged, SIGTERM: the editor ends by the signal."""
    with WpeSession(str(tmp_path), SEED) as w:
        title = _open_grep_dialog(w)
        _press(w, title)
        _drag_to(w, (title[0] + 2, title[1] + 2))
        assert _ended_by_sigterm(w) == -signal.SIGTERM


# @scenario SC-hold-geometry-06
def test_a_dialog_dragged_by_its_title_moves(tmp_path):
    """The dialog's title dragged: its title row follows the pointer down."""
    with WpeSession(str(tmp_path), SEED) as w:
        title = _open_grep_dialog(w)
        _press(w, title)
        _drag_to(w, (title[0], title[1] + 3))
        row = [i + 1 for i, line in enumerate(w.display()) if GREP_MARK in line]
        assert row == [title[1] + 3], "the dialog did not follow the pointer: title rows %r" % row
        _let_go(w, (title[0], title[1] + 3))
        assert w.alive()


# @scenario SC-hold-geometry-07
def test_a_title_held_with_nothing_to_do_uses_no_cpu(tmp_path):
    """Two seconds with the title pressed and the pointer still: the editor sleeps."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, TITLE)
        used = _cpu_fraction(w.proc.pid, CPU_WATCH_S)
        assert used < CPU_BOUND, \
            "the editor used %.0f%% of a core with a title held" % (used * 100)


# @scenario SC-hold-geometry-08
def test_a_key_typed_during_a_title_drag_ends_it_and_is_read_once(tmp_path):
    """A word typed with the title held ends the drag and reaches the text once."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, TITLE)
        _drag_to(w, (TITLE[0] + 2, TITLE[1] + 2))
        w.key(TYPED, delay=0.8)
        used = _cpu_fraction(w.proc.pid, 1.0)
        assert used < CPU_BOUND, "the editor used %.0f%% of a core after the key" % (used * 100)
        _let_go(w, TITLE)
        w.save()
        assert w.disk().count(TYPED.encode()) == 1, \
            "the key typed during the drag was not read exactly once"


# @scenario SC-hold-geometry-09
def test_a_key_typed_during_a_corner_drag_ends_it_and_is_read_once(tmp_path):
    """The same with the corner."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, CORNER)
        _drag_to(w, CORNER_MOVED_TO)
        w.key(TYPED, delay=0.8)
        _let_go(w, CORNER_MOVED_TO)
        w.save()
        assert w.disk().count(TYPED.encode()) == 1, \
            "the key typed during the corner drag was not read exactly once"


# @scenario SC-hold-geometry-10
def test_a_new_size_during_a_title_drag_ends_it_and_the_editor_goes_on(tmp_path):
    """The terminal resized with the title held: the drag ends, the editor
    stays up and a word typed after the release reaches the text."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, TITLE)
        _drag_to(w, (TITLE[0] + 2, TITLE[1] + 2))
        w.resize(*SMALLER)
        settled = w.display()
        _drag_to(w, (TITLE[0] + 5, TITLE[1] + 4))
        assert w.display() == settled, "the window followed the pointer after the new size"
        _let_go(w, (TITLE[0] + 5, TITLE[1] + 4))
        assert w.alive()
        w.key(TYPED, delay=0.8)
        w.save()
        assert w.disk().count(TYPED.encode()) == 1


# @scenario SC-hold-geometry-11
def test_a_new_size_during_a_corner_drag_ends_it_and_the_editor_goes_on(tmp_path):
    """The terminal resized with the corner held: the same."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, CORNER)
        _drag_to(w, CORNER_MOVED_TO)
        w.resize(*SMALLER)
        settled = w.display()
        _drag_to(w, (CORNER_MOVED_TO[0] + 5, CORNER_MOVED_TO[1] + 4))
        assert w.display() == settled, "the window followed the pointer after the new size"
        _let_go(w, (CORNER_MOVED_TO[0] + 5, CORNER_MOVED_TO[1] + 4))
        assert w.alive()
        w.key(TYPED, delay=0.8)
        w.save()
        assert w.disk().count(TYPED.encode()) == 1


RIGHT = "\x1b[C"                  # a key that changes nothing on the screen


def _made_smaller(w):
    """The window made smaller by its corner, so a title drag can move it;
    returns a cell on its title."""
    _press(w, CORNER)
    _drag_to(w, CORNER_MOVED_TO)
    _let_go(w, CORNER_MOVED_TO)
    return (CORNER_MOVED_TO[0] + 15, CORNER_MOVED_TO[1])


# @scenario SC-hold-geometry-25
def test_a_key_ends_a_title_drag_and_a_later_motion_leaves_the_window(tmp_path):
    """The title dragged, a key typed, the pointer moved again with the
    button still down: the window stays where the key left it."""
    with WpeSession(str(tmp_path), SEED) as w:
        title = _made_smaller(w)
        _press(w, title)
        _drag_to(w, (title[0], title[1] + 2))
        w.key(RIGHT, delay=SETTLE_S)
        moved = w.display()
        _drag_to(w, (title[0], title[1] + 5))
        assert w.display() == moved, "the window followed the pointer after the key"
        _let_go(w, (title[0], title[1] + 5))


# @scenario SC-hold-geometry-26
def test_a_key_ends_a_corner_drag_and_a_later_motion_leaves_the_window(tmp_path):
    """The same with the corner."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press(w, CORNER)
        _drag_to(w, CORNER_MOVED_TO)
        w.key(RIGHT, delay=SETTLE_S)
        moved = w.display()
        _drag_to(w, (CORNER_MOVED_TO[0] + 5, CORNER_MOVED_TO[1] + 4))
        assert w.display() == moved, "the window followed the pointer after the key"
        _let_go(w, (CORNER_MOVED_TO[0] + 5, CORNER_MOVED_TO[1] + 4))


# @scenario SC-hold-geometry-27
def test_a_key_ends_a_dialog_drag_and_a_later_motion_leaves_the_dialog(tmp_path):
    """The dialog's title dragged, a key typed, the pointer moved again:
    the dialog stays on the row the key left it."""
    with WpeSession(str(tmp_path), SEED) as w:
        title = _open_grep_dialog(w)
        _press(w, title)
        _drag_to(w, (title[0], title[1] + 2))
        w.key(RIGHT, delay=SETTLE_S)
        _drag_to(w, (title[0], title[1] + 5))
        rows = [i + 1 for i, line in enumerate(w.display()) if GREP_MARK in line]
        assert rows == [title[1] + 2], "the dialog followed the pointer after the key: %r" % rows
        _let_go(w, (title[0], title[1] + 5))
