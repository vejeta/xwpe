"""Boxes have one layout path, on X11 (the owner is we_layout.c).

The terminal rows are in tests/test_box_layout.py; these read the pixels the
graphical backend draws.  Two rows, both about a picture saved before a resize
that must never be put back:

- a window closed after a resize restores its background, which the desk's
  repaint made again at the new size, so the screen is the desk drawn afresh;
- a command that runs in a window of its own while the editor's window is
  resized: the editor takes the new size when the command ends, drawn afresh,
  and not as the screen the command left behind.

The About and System Info boxes are the owner's as well: after a resize they
are centred in the window, and the About box on a window 21 rows tall stays
clear of the status row (its fixed place put its lower rows over it).

The Wayland twin (tests/wayland/test_box_layout.py) runs the same body.
"""
import os
import re
import pytest
from build_config import requires_gui
from host_tools import needs

from conftest import changed_pixels, _sleep
from gui_owner import wait_for
from dialog_place import dialog_corner_over_file_manager

START_W, START_H = 1024, 768      # the size every graphical row starts at
FULL_W, FULL_H = 880, 620
SMALL_W, SMALL_H = 800, 560
DROPDOWN_SMALL_W = 560
CELL_W, CELL_H = 8, 17
SETTLE_S = 1.5
# The script holds at a gate line (tests/program_gate.py) until the row opens
# pass 1, then ends and asks for Return; the fixture fills the line in.
GATE_MARKER = "@@GATE@@"
SCRIPT = "#!/bin/sh\n" + GATE_MARKER + "\n"
SCRIPT_PASS = 1
XTERM_UP_S = 2.5


def _door(xwpe):
    """The door the row sends its input through: the session's own."""
    return xwpe.door


def _window(xwpe):
    return getattr(xwpe, "win", None) or xwpe.wid


def _size(xwpe, w, h):
    _door(xwpe).resize(_window(xwpe), w, h)
    _sleep(SETTLE_S)


def _let_the_window_be_sized(xwpe):
    """The harness's window manager keeps an application window full-screen;
    a window it does not manage keeps the size it is given, as for a user."""
    if getattr(xwpe, "win", None) is None:
        xwpe.key("Escape", delay=SETTLE_S)   # Wayland: the editor is up
        return
    door = _door(xwpe)
    door.tool("set_window", "--overrideredirect", "1", xwpe.win)
    door.tool("windowunmap", "--sync", xwpe.win)
    door.tool("windowmap", "--sync", xwpe.win)
    _sleep(SETTLE_S)
    xwpe.focus()


def _let_the_script_end(xwpe):
    """Open the pass the script holds at and wait until it has gone through,
    so the row goes on when the script has ended and not after a guess of
    how long it takes."""
    xwpe.gate.open(SCRIPT_PASS)
    assert xwpe.gate.seen(SCRIPT_PASS), "the script never left its gate"


def _answer_the_xterm(xwpe):
    """Press Return in the xterm the script runs in: it ends there, and the
    editor's window is the one the user sees again."""
    door = _door(xwpe)
    found = door.window_ids("--class", "XTerm")
    assert found, "the script's xterm is not there"
    door.tool("windowfocus", found[0])
    _sleep(0.3)
    door.tool("key", "Return")
    _sleep(SETTLE_S)


def _where(a, b):
    from PIL import ImageChops
    return ImageChops.difference(a, b).getbbox()


def _resized(before, after):
    if before.size != after.size:
        return True
    return changed_pixels(before, after) > 0


# @scenario SC-box-06
def test_a_window_closed_after_a_resize_leaves_the_desk_drawn_afresh(xwpe):
    """Two windows, a resize, the top one closed: every window's saved view
    was made again by the desk's repaint at the new size, so closing restores
    the right background and the screen equals a single window's desk drawn
    at that size."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        full = xwpe.screenshot()
        _size(xwpe, SMALL_W, SMALL_H)
        fresh = xwpe.screenshot()
        assert _resized(full, fresh), "the window did not change size"
        _size(xwpe, FULL_W, FULL_H)
        xwpe.menu("f", "n")                       # File > New: a second window
        _sleep(SETTLE_S)
        _size(xwpe, SMALL_W, SMALL_H)
        two = xwpe.screenshot()
        assert changed_pixels(two, fresh) > 0, "the second window did not open"
        xwpe.key("ctrl+w", delay=0.8)             # close the top window
        _sleep(SETTLE_S)
        assert xwpe.proc.poll() is None, "xwpe died closing the window"
        closed = xwpe.screenshot()
        assert changed_pixels(closed, fresh) == 0, \
            "%d pixels differ between the screen after the window closed and " \
            "the desk drawn afresh at that size, within %s" % (
                changed_pixels(closed, fresh), _where(closed, fresh))
    finally:
        _size(xwpe, START_W, START_H)


@needs("xterm")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": SCRIPT,
                                   "XWPE_TEST_GATE": "sh",
                                   "XWPE_TEST_FILE": "t.sh"}],
                         indirect=True)
# @scenario SC-box-06
def test_a_command_window_does_not_bring_back_the_old_screen(xwpe):
    """Ctrl-F9 on a script that sleeps, the editor's window resized while its
    xterm runs, the script ended: the editor is the desk drawn afresh at the
    new size (a control row: X11 opens no screen-saving view for a command
    that runs in its own window).  X11 only: the Wayland editor has no X
    display for the script's xterm."""
    if getattr(xwpe, "win", None) is None:
        pytest.skip("the command's xterm needs an X display: X11 only")
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        _size(xwpe, SMALL_W, SMALL_H)
        fresh = xwpe.screenshot()
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("ctrl+F9", delay=0.5)
        _sleep(XTERM_UP_S)
        _size(xwpe, SMALL_W, SMALL_H)
        _let_the_script_end(xwpe)                 # it ends, then asks for Return
        _answer_the_xterm(xwpe)
        _sleep(SETTLE_S)
        assert xwpe.proc.poll() is None, "xwpe died after the command"
        after = xwpe.screenshot()
        assert changed_pixels(after, fresh) == 0, \
            "%d pixels differ between the editor after the command and the " \
            "desk drawn afresh at that size, within %s" % (
                changed_pixels(after, fresh), _where(after, fresh))
    finally:
        _size(xwpe, START_W, START_H)


@needs("xterm")
@pytest.mark.parametrize("how", ["ctrl+F9", "the Run menu"])
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": SCRIPT,
                                   "XWPE_TEST_GATE": "sh",
                                   "XWPE_TEST_FILE": "t.sh"}],
                         indirect=True)
# @scenario SC-box-06
def test_growing_the_window_while_a_command_runs_leaves_the_desk_afresh(
        xwpe, how):
    """The window made larger while the script runs in its xterm: when the
    script ends the editor takes the new size before it paints anything, so
    it is the desk drawn afresh at that size.  Taking the size while the
    command still ran changed the grid under screen buffers of the old
    size: the editor read past them (a black window, and a memory error
    under a sanitizer).  X11 only, as the command's xterm needs an X
    display."""
    if getattr(xwpe, "win", None) is None:
        pytest.skip("the command's xterm needs an X display: X11 only")
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        fresh = xwpe.screenshot()
        _size(xwpe, SMALL_W, SMALL_H)
        if how == "ctrl+F9":
            xwpe.key("ctrl+F9", delay=0.5)
        else:
            xwpe.menu("r", "r")
        _sleep(XTERM_UP_S)
        _size(xwpe, FULL_W, FULL_H)
        _let_the_script_end(xwpe)
        _answer_the_xterm(xwpe)
        xwpe.focus()
        _sleep(SETTLE_S)
        assert xwpe.proc.poll() is None, "xwpe died after the command"
        after = xwpe.screenshot()
        assert changed_pixels(after, fresh) == 0, \
            "%d pixels differ between the editor after the command (%s) and " \
            "the desk drawn afresh at that size, within %s" % (
                changed_pixels(after, fresh), how, _where(after, fresh))
    finally:
        _size(xwpe, START_W, START_H)


STATUS_PX = 17                    # the status row: one text row at the pinned font
TRACE_NAME = "ui.trace"           # relative: the editor's folder is the row's own
TRACED = {"XWPE_UI_TRACE": TRACE_NAME}
TALL_W, TALL_H = 800, 560
SHORT_W, SHORT_H = 800, 365       # 21 rows of the 17 pixel text row the harness pins
SHORT_ROWS = 21
ABOUT_KEYS = ("alt+f", "Left", "a")
SYSTEM_INFO_KEYS = ("alt+f", "Left", "s")
ABOUT_W, ABOUT_H = 55, 18
GRID_RE = re.compile(r"layout resized from \d+x\d+ to (\d+)x(\d+)")
PLACED_RE = re.compile(r"layout placed (?:the )?(.+?) box at (\d+),(\d+) (\d+)x(\d+)")


def _grid_and_placement(xwpe, box):
    """Where the owner placed `box` ("About", "System Info") the last time,
    and the grid the window had then, from the editor's trace: (cols, rows,
    left, top, width, height)."""
    trace = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    grid_now = None
    placed = None
    with open(trace) as fh:
        for line in fh:
            grid = GRID_RE.search(line)
            found = PLACED_RE.search(line)
            if grid:
                grid_now = (int(grid.group(1)), int(grid.group(2)))
            elif found and found.group(1) == box:
                assert grid_now is not None, "the trace names no resize before the box"
                placed = grid_now + tuple(int(found.group(i)) for i in range(2, 6))
    assert placed is not None, "the owner did not place the %s box" % box
    return placed


def _the_box_after_a_resize(xwpe, keys, width, height):
    """Open the box with the window at the larger size, resize the window to
    width x height, and return the screenshots with the box up and, after
    Esc, without it."""
    _size(xwpe, FULL_W, FULL_H)
    xwpe.key(*keys, delay=0.6)
    _sleep(SETTLE_S)
    _size(xwpe, width, height)
    assert xwpe.proc.poll() is None, "xwpe died on the resize under the box"
    under = xwpe.screenshot()
    xwpe.key("Escape", delay=0.8)
    _sleep(SETTLE_S)
    return under, xwpe.screenshot()


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
@pytest.mark.parametrize("size", [(TALL_W, TALL_H), (SHORT_W, SHORT_H)])
def test_the_about_box_is_centred_and_clear_of_the_status_row(xwpe, size):
    """After the window was resized the About box is centred between the menu
    bar and the status row, and on a window 21 rows tall it ends above the
    status row.  Its fixed place, column 8, row 3, was neither (a pixel
    check of the status row, then the owner's place from the trace)."""
    width, height = size
    _let_the_window_be_sized(xwpe)
    try:
        under, closed = _the_box_after_a_resize(xwpe, ABOUT_KEYS, width, height)
    finally:
        _size(xwpe, START_W, START_H)
    status = (0, height - STATUS_PX, width, height)
    assert changed_pixels(under.crop(status), closed.crop(status)) == 0, \
        "About wrote on the status row, which starts at y %d" % (height - STATUS_PX)
    cols, rows, left, top, w, h = _grid_and_placement(xwpe, "About")
    if size == (SHORT_W, SHORT_H):
        assert rows == SHORT_ROWS, "the window has %d rows, the row needs %d" % (rows, SHORT_ROWS)
    assert (w, h) == (ABOUT_W, ABOUT_H), "About was placed %dx%d" % (w, h)
    assert left == (cols - ABOUT_W) // 2, "About starts at column %d of %d" % (left, cols)
    assert top == 1 + (rows - 2 - ABOUT_H) // 2, "About starts at row %d of %d" % (top, rows)
    assert top + ABOUT_H - 1 <= rows - 2, "About reaches the status row"


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_system_info_is_centred_after_a_resize(xwpe):
    """The System Info box keeps the same margin left and right and sits in
    the middle between the menu bar and the status row after a resize: it
    used to start at row 3 for ever."""
    _let_the_window_be_sized(xwpe)
    try:
        _the_box_after_a_resize(xwpe, SYSTEM_INFO_KEYS, TALL_W, TALL_H)
    finally:
        _size(xwpe, START_W, START_H)
    cols, rows, left, top, w, h = _grid_and_placement(xwpe, "System Info")
    assert 2 * left + w == cols, "System Info has %d columns left and %d right" % (
        left, cols - left - w)
    assert top == 1 + (rows - 2 - h) // 2, \
        "System Info starts at row %d of %d, %d rows tall" % (top, rows, h)


ANY_PLACED_RE = re.compile(r"layout placed (.+?) at (\d+),(\d+) (\d+)x(\d+)")
ERROR_TEXT_W = 38                 # 'File already exist with "new.dir" name': the box's text width
MESSAGE_FOLDER = "/proc/nope"     # a folder that does not exist: its Message box
MESSAGE_BOX_NAME = "a dialog"    # what the layout owner calls it in the trace
MESSAGE_PLACED = "layout placed %s at" % MESSAGE_BOX_NAME
GRID_RESIZED = "layout resized from"
TRACE_WAIT_S = 10
AI_ENV = {"XWPE_UI_TRACE": TRACE_NAME, "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
MOVE_LEFT_BY = 4


NO_RESIZE_YET = (0, 0)     # the grid of a place made before any resize: not known


def _placements(xwpe, what):
    """Every place the owner gave the box named `what`, in order, each with
    the grid the window had then: [(cols, rows, left, top, width, height)]."""
    trace = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    grid_now = NO_RESIZE_YET
    found = []
    with open(trace) as fh:
        for line in fh:
            grid = GRID_RE.search(line)
            placed = ANY_PLACED_RE.search(line)
            if grid:
                grid_now = (int(grid.group(1)), int(grid.group(2)))
            elif placed and placed.group(1) == what and grid_now is not None:
                found.append(grid_now + tuple(int(placed.group(i)) for i in range(2, 6)))
    return found


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_error_box_keeps_its_corner_and_follows_a_resize(xwpe):
    """A control: the error box opened, the window resized under it: the
    owner places it again at the corner it has had since 1.5.30a, a box of
    the text's width centred as one column and one row smaller, for the
    new grid, and Return still closes it."""
    # A regular file called new.dir: MakeDir (Alt-K in the File Manager)
    # cannot use the name and says so in an error box, for every user.
    with open(os.path.join(os.path.dirname(xwpe.srcfile), "new.dir"), "w") as fh:
        fh.write("a file, so MakeDir cannot use the name\n")
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("F3", delay=0.8)
        xwpe.key("alt+k", delay=1.0)
        _sleep(SETTLE_S)
        _size(xwpe, SMALL_W, SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under the error box"
        xwpe.key("Return", delay=0.8)
        assert xwpe.proc.poll() is None, "xwpe died closing the error box"
    finally:
        _size(xwpe, START_W, START_H)
    placed = _placements(xwpe, "an error box")
    assert len(placed) >= 2, "the owner did not place the error box again: %r" % placed
    cols, rows, left, top, w, h = placed[-1]
    assert left == (cols - ERROR_TEXT_W) // 2 - 2, \
        "the error box starts at column %d of %d" % (left, cols)
    assert top == (rows - 6) // 2, "the error box starts at row %d of %d" % (top, rows)


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_message_box_of_a_refused_folder_keeps_its_corner_and_follows_a_resize(xwpe):
    """The Message box that says why a folder was refused ("Folder not found:
    /proc/nope.") is placed again when the window is resized under it,
    centred on the Save As window as that window stands at the new size."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        _open_the_message_box(xwpe, MESSAGE_FOLDER)
        _size(xwpe, SMALL_W, SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under the message box"
        xwpe.key("Return", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    placed = _placements(xwpe, MESSAGE_BOX_NAME)
    assert len(placed) >= 2, "the owner did not place the message box again: %r" % placed
    cols, rows, left, top, w, h = placed[-1]
    want = dialog_corner_over_file_manager(cols, rows, w, h)
    assert (top, left) == want, \
        "the %dx%d message box starts at row %d, column %d of %dx%d, not at %r" \
        % (w, h, top, left, cols, rows, want)


def _trace_count(xwpe, needle):
    """How many times the editor's trace holds `needle` so far."""
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)) as fh:
            return fh.read().count(needle)
    except OSError:
        return 0


def _wait_trace_grows(xwpe, needle, before):
    """Wait until the trace holds `needle` more than `before` times."""
    wait_for(lambda: _trace_count(xwpe, needle) > before,
             "the editor's trace to say %r again" % needle, TRACE_WAIT_S)


def _open_the_message_box(xwpe, folder):
    """File > Save As to a folder that does not exist: the Message box,
    once the owner has placed it."""
    before = _trace_count(xwpe, MESSAGE_PLACED)
    xwpe.key("alt+f", "a", delay=0.8)
    xwpe.key("ctrl+u", delay=0.3)
    xwpe.type(folder + "/x.c")
    xwpe.key("Return", delay=1.0)
    _wait_trace_grows(xwpe, MESSAGE_PLACED, before)


def _resize_traced(xwpe, w, h):
    """Give the window w x h pixels and wait until the editor has laid its
    grid out for them."""
    before = _trace_count(xwpe, GRID_RESIZED)
    _door(xwpe).resize(_window(xwpe), w, h)
    _wait_trace_grows(xwpe, GRID_RESIZED, before)


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
@pytest.mark.parametrize("folder,parity", [(MESSAGE_FOLDER, 1), (MESSAGE_FOLDER + "s", 0)])
def test_the_message_box_after_a_resize_is_where_it_opens_at_that_size(xwpe, folder, parity):
    """The Message box opened on the smaller window, and the same box opened
    on the larger one with the window then made the smaller size, are placed
    at the same corner, for a box an odd and an even number of columns wide:
    the Save As window under it is placed by one rule whether it opens at a
    size or is resized to it."""
    _let_the_window_be_sized(xwpe)
    try:
        _resize_traced(xwpe, SMALL_W, SMALL_H)
        _open_the_message_box(xwpe, folder)
        xwpe.key("Return", delay=0.8)
        xwpe.key("Escape", delay=0.8)
        _resize_traced(xwpe, FULL_W, FULL_H)
        _open_the_message_box(xwpe, folder)
        before = _trace_count(xwpe, MESSAGE_PLACED)
        _resize_traced(xwpe, SMALL_W, SMALL_H)
        _wait_trace_grows(xwpe, MESSAGE_PLACED, before)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under the message box"
        xwpe.key("Return", delay=0.8)
    finally:
        _resize_traced(xwpe, START_W, START_H)
    placed = _placements(xwpe, MESSAGE_BOX_NAME)
    assert len(placed) >= 3, "the owner placed the message box %d times: %r" % (len(placed), placed)
    first, again = placed[0], placed[-1]
    assert first[4] % 2 == parity, \
        "the box is %d columns wide, the row needs one of parity %d" % (first[4], parity)
    assert again == first, \
        "opened on the smaller window the box is (cols, rows, left, top, w, h) %r, " \
        "resized to it %r" % (first, again)


# @scenario SC-box-07
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_a_moved_dialog_keeps_its_place_across_a_picker_and_a_resize(xwpe):
    """The AI settings dialog moved four columns left with Alt-F2, a picker
    opened over it and closed: the dialog is drawn again where the user left
    it (the same pixels as right after the move, and not those of the place
    it opened at).  Then the window is resized and the dialog stays at the
    column and row the user left it on, moved in only if the window became
    too narrow for that place."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+o", "i", delay=0.8)
        _sleep(SETTLE_S)
        opened = xwpe.screenshot()
        xwpe.key("alt+F2", delay=0.6)
        xwpe.key(*(["Left"] * MOVE_LEFT_BY), delay=0.3)
        xwpe.key("Return", delay=0.8)
        _sleep(SETTLE_S)
        moved = xwpe.screenshot()
        xwpe.key("alt+v", delay=1.0)
        _sleep(SETTLE_S)
        picker = xwpe.screenshot()
        xwpe.key("Escape", delay=1.0)
        _sleep(SETTLE_S)
        kept = xwpe.screenshot()
        _size(xwpe, SMALL_W, SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under the dialog"
        xwpe.key("Escape", delay=0.8)
        _sleep(SETTLE_S)
        xwpe.key("alt+o", "i", delay=0.8)
        _sleep(SETTLE_S)
        xwpe.key("Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    assert changed_pixels(opened, moved) > 0, "Alt-F2 and Left did not move the dialog"
    assert changed_pixels(moved, picker) > 0, "the picker did not open"
    assert changed_pixels(moved, kept) == 0, \
        "%d pixels differ between the dialog after the picker closed and right " \
        "after the move, within %s" % (changed_pixels(moved, kept), _where(moved, kept))
    placed = _placements(xwpe, "a dialog")
    assert len(placed) >= 3, "the owner placed the dialog %d times: %r" % (len(placed), placed)
    opened_at, after_resize, fresh = placed[0], placed[-2], placed[-1]
    assert after_resize[:2] == fresh[:2], "the grid changed between the two: %r" % placed
    cols, width = after_resize[0], after_resize[4]
    kept_left = min(max(0, opened_at[2] - MOVE_LEFT_BY), cols - width)
    assert after_resize[2] == kept_left, \
        "after the resize the dialog is at column %d, the user left it at %d (opened at %d)" % (
            after_resize[2], kept_left, opened_at[2])
    assert after_resize[3] == opened_at[3], \
        "the resize moved the dialog off its row: %r, opened at %r" % (after_resize, opened_at)
    assert fresh[2:4] != after_resize[2:4], \
        "the dialog opened fresh at this size lands on the kept place %r too: " \
        "the row cannot tell keeping from centring" % (fresh,)


# The AI settings dialog's Model field: the row its button sits on and the
# column its caption starts in, both relative to the dialog's own top left
# corner (e_ai_options in we_ai_ui.c).
AI_MODEL_FIELD_ROW = 9
AI_MODEL_FIELD_COL = 20


def _open_the_model_list(xwpe, places):
    """Options > AI, then Alt-M; waits until the owner has placed the picker
    `places` times (the waiting box and then the list), closes it and returns
    every place the owner gave the dialog and the picker.  Every step waits
    on the owner's trace, not on a pause."""
    xwpe.key_now("alt+o")
    xwpe.key_now("i")
    wait_for(lambda: _trace_count(xwpe, "layout placed a dialog at") > 0,
             "the AI settings dialog to be placed", TRACE_WAIT_S)
    xwpe.key_now("alt+m")
    wait_for(lambda: _trace_count(xwpe, "layout placed the model picker at") >= places,
             "the model picker to be placed", TRACE_WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died opening the model picker"
    xwpe.key_now("Escape")
    dialog = _placements(xwpe, "a dialog")
    picker = _placements(xwpe, "the model picker")
    assert dialog, "the owner placed no dialog"
    assert picker, "the owner placed no model picker"
    return dialog, picker


# @scenario SC-box-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_the_model_picker_is_placed_at_the_field_that_opened_it(xwpe):
    """The list the Model field opens drops down from that field: the owner
    places the picker one row under the field, with its text at the field's own
    column, so the dialog's title row and its Enable row stay whole above it
    instead of being covered by a box centred at the top of the screen."""
    dialog, picker = _open_the_model_list(xwpe, 1)
    dleft, dtop = dialog[0][2], dialog[0][3]
    pleft, ptop = picker[-1][2], picker[-1][3]
    assert ptop == dtop + AI_MODEL_FIELD_ROW + 1, \
        "the picker is on row %d, not the row below the Model field (%d): the dialog opened at %r" \
        % (ptop, dtop + AI_MODEL_FIELD_ROW + 1, dialog[0])
    assert pleft + 1 == dleft + AI_MODEL_FIELD_COL, \
        "the picker's text starts at column %d, not the Model field's column %d" \
        % (pleft + 1, dleft + AI_MODEL_FIELD_COL)


def _serve_models(count):
    """A local Ollama-style server that lists `count` models; returns its
    endpoint.  The thread is a daemon: it ends with the test run."""
    import json
    import threading
    from http.server import BaseHTTPRequestHandler, HTTPServer
    tags = json.dumps({"models": [{"name": "model-%02d" % i}
                                  for i in range(count)]}).encode()

    class Tags(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(tags)))
            self.end_headers()
            self.wfile.write(tags)

    srv = HTTPServer(("127.0.0.1", 0), Tags)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return "http://127.0.0.1:%d" % srv.server_address[1]


MANY_MODELS = 60
LONG_LIST_ENV = dict(AI_ENV, XWPE_AI_BACKEND="ollama", XWPE_AI_MODEL="model-00",
                     XWPE_AI_ENDPOINT=_serve_models(MANY_MODELS))


# @scenario SC-box-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [LONG_LIST_ENV], indirect=True)
def test_a_long_model_list_stays_off_the_model_field(xwpe):
    """More models than the window has rows: the list is cut to the room
    beside the Model field and scrolls, so it never covers the field or the
    dialog's title row."""
    dialog, picker = _open_the_model_list(xwpe, 2)
    dialog = dialog[0]
    picker = picker[-1]
    field_row = dialog[3] + AI_MODEL_FIELD_ROW
    top, bottom = picker[3], picker[3] + picker[5] - 1
    assert top > field_row or bottom < field_row, \
        "the list covers the Model field (row %d): it is on rows %d to %d, the dialog %r" \
        % (field_row, top, bottom, dialog)
    assert top > dialog[3] or bottom < dialog[3], \
        "the list covers the dialog's title row (%d): it is on rows %d to %d" \
        % (dialog[3], top, bottom)


# @scenario SC-box-05
def test_the_menu_bar_highlight_survives_a_resize(xwpe):
    """The selected File entry is part of the menu bar beneath its dropdown.
    After a resize its pixels are the same as before: repainting the bar in
    ordinary colours would make the user lose the menu they are navigating."""
    _let_the_window_be_sized(xwpe)
    bar = (0, 0, 120, STATUS_PX)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+f", delay=0.8)
        _sleep(SETTLE_S)
        before = xwpe.screenshot()
        _size(xwpe, SMALL_W, SMALL_H)
        after = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    assert changed_pixels(before.crop(bar), after.crop(bar)) == 0, \
        "%d pixels changed in the selected bar entry, within %s" % (
            changed_pixels(before.crop(bar), after.crop(bar)),
            _where(before.crop(bar), after.crop(bar)))


def _box_crop(image, placed):
    """A dropdown's saved-view pixels, inside its one-column graphical inset."""
    _, _, left, top, width, height = placed
    inset = 1
    return image.crop(((left + inset) * CELL_W, top * CELL_H,
                       (left + width - inset) * CELL_W, (top + height) * CELL_H))


# @scenario SC-box-05
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_dropdown_moves_left_and_redraws_its_controls_after_a_resize(xwpe):
    """Options is too near the right edge to keep its old place on a narrower
    window.  The owner moves it left and redraws every row, so it is pixel for
    pixel the dropdown the user gets by opening Options fresh at that size."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+o", delay=0.8)
        _sleep(SETTLE_S)
        _size(xwpe, DROPDOWN_SMALL_W, SMALL_H)
        resized = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
        _sleep(SETTLE_S)
        xwpe.key("alt+o", delay=0.8)
        _sleep(SETTLE_S)
        fresh = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    placed = _placements(xwpe, "a dropdown")
    assert len(placed) >= 3, "the owner did not place the dropdown three times: %r" % placed
    opened, after_resize, reopened = placed[-3:]
    resized_box = _box_crop(resized, after_resize)
    fresh_box = _box_crop(fresh, reopened)
    assert changed_pixels(resized_box, fresh_box) == 0, \
        "%d pixels differ between the resized dropdown and a fresh one, within %s" % (
            changed_pixels(resized_box, fresh_box), _where(resized_box, fresh_box))
    assert after_resize[:2] == reopened[:2], "the grid changed between the two: %r" % placed
    assert after_resize == reopened, \
        "after the resize the dropdown is at %r, opened fresh it is at %r" % (
            after_resize, reopened)
    assert after_resize[2] < opened[2], \
        "the dropdown stayed at column %d instead of moving left to %d" % (
            opened[2], after_resize[2])


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_section_box_moves_in_and_redraws_after_a_resize(xwpe):
    """The Adjust Colors section box has the same pixels and placement after
    a narrowing resize as it has when opened fresh at the smaller size."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+o", "a", delay=0.8)
        _sleep(SETTLE_S)
        _size(xwpe, 480, SMALL_H)
        resized = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
        _sleep(SETTLE_S)
        xwpe.key("alt+o", "a", delay=0.8)
        _sleep(SETTLE_S)
        fresh = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    placed = _placements(xwpe, "the section box")
    assert len(placed) >= 3, "the owner did not place the section box three times: %r" % placed
    opened, after_resize, reopened = placed[-3:]
    assert after_resize == reopened, \
        "after the resize the section box is at %r, opened fresh it is at %r" % (
            after_resize, reopened)
    assert after_resize[0] == 60 and after_resize[2:] == (42, 2, 18, 7), \
        "the complete section box did not move left: %r" % (after_resize,)
    resized_box = _box_crop(resized, after_resize)
    fresh_box = _box_crop(fresh, reopened)
    assert changed_pixels(resized_box, fresh_box) == 0, \
        "%d pixels differ between the resized section box and a fresh one, within %s" % (
            changed_pixels(resized_box, fresh_box), _where(resized_box, fresh_box))
    assert after_resize[2] < opened[2], \
        "the section box stayed at column %d instead of moving left to %d" % (
            opened[2], after_resize[2])


def _frame_crop(image, placed):
    """The complete pixels of an owner-placed frame, with no menu inset."""
    _, _, left, top, width, height = placed
    return image.crop((left * CELL_W, top * CELL_H,
                       (left + width) * CELL_W, (top + height) * CELL_H))


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_colour_editor_is_drawn_again_after_a_resize(xwpe, tmp_path):
    """The resized colour editor, including its example preview, is pixel for
    pixel the editor opened fresh on the smaller screen."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+o", "a", "e", delay=0.8)
        _sleep(SETTLE_S)
        opened_image = xwpe.screenshot()
        _size(xwpe, 480, SMALL_H)
        resized = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
        _sleep(SETTLE_S)
        closed_image = xwpe.screenshot()
        xwpe.key("alt+o", "a", "e", delay=0.8)
        _sleep(SETTLE_S)
        fresh = xwpe.screenshot()
        xwpe.key("Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    placed = _placements(xwpe, "the colour editor")
    assert len(placed) >= 3, "the owner did not place the colour editor three times: %r" % placed
    opened, after_resize, reopened = placed[-3:]
    assert after_resize == reopened == (60, 32, 0, 1, 60, 23), \
        "the colour editor was not centred and clipped afresh: %r" % (placed,)
    resized_box = _frame_crop(resized, after_resize)
    fresh_box = _frame_crop(fresh, reopened)
    opened_image.save(tmp_path / "opened.png")
    closed_image.save(tmp_path / "closed.png")
    resized_box.save(tmp_path / "resized.png")
    fresh_box.save(tmp_path / "fresh.png")
    assert changed_pixels(resized_box, fresh_box) == 0, \
        "%d pixels differ between the resized colour editor and a fresh one, within %s" % (
            changed_pixels(resized_box, fresh_box), _where(resized_box, fresh_box))
    assert after_resize[:2] != opened[:2], "the colour editor did not move: %r" % placed


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_nested_colour_picker_follows_its_parent_after_a_resize(xwpe):
    """The owner redraws the editor and then its picker after a resize.  The
    nested frame and the parent behind it match a freshly opened pair."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+o", "a", "e", "Return", delay=0.8)
        _sleep(SETTLE_S)
        _size(xwpe, 640, SMALL_H)
        resized = xwpe.screenshot()
        xwpe.key("Escape", "Escape", delay=0.8)
        _sleep(SETTLE_S)
        xwpe.key("alt+o", "a", "e", "Return", delay=0.8)
        _sleep(SETTLE_S)
        fresh = xwpe.screenshot()
        xwpe.key("Escape", "Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    parents = _placements(xwpe, "the colour editor")
    pickers = _placements(xwpe, "the colour picker")
    assert len(parents) >= 3 and len(pickers) >= 3, \
        "the owner did not place both nested boxes three times: %r %r" % (parents, pickers)
    assert parents[-2] == parents[-1] == (80, 32, 0, 4, 80, 23), \
        "the parent did not follow the new screen: %r" % (parents,)
    assert pickers[-2] == pickers[-1] == (80, 32, 36, 5, 28, 20), \
        "the picker did not follow its parent's new corner: %r" % (pickers,)
    resized_box = _frame_crop(resized, pickers[-2])
    fresh_box = _frame_crop(fresh, pickers[-1])
    assert changed_pixels(resized_box, fresh_box) == 0, \
        "%d pixels differ between the resized picker and a fresh one, within %s" % (
            changed_pixels(resized_box, fresh_box), _where(resized_box, fresh_box))


AI_TRACED = {"XWPE_UI_TRACE": TRACE_NAME, "XWPE_AI_ENABLE": "1",
             "XWPE_AI_BACKEND": "mock"}


# @scenario SC-box-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_TRACED], indirect=True)
def test_the_model_picker_is_drawn_again_after_a_resize(xwpe):
    """The assistant's model picker is placed by the owner again after a
    resize, and the resized box is pixel for pixel the one opened fresh."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, FULL_W, FULL_H)
        xwpe.key("alt+o", "i", delay=0.8)
        xwpe.key("alt+m", delay=0.8)
        _sleep(SETTLE_S)
        _size(xwpe, 640, SMALL_H)
        resized = xwpe.screenshot()
        xwpe.key("Escape", "Escape", delay=0.8)
        _sleep(SETTLE_S)
        xwpe.key("alt+o", "i", delay=0.8)
        xwpe.key("alt+m", delay=0.8)
        _sleep(SETTLE_S)
        fresh = xwpe.screenshot()
        xwpe.key("Escape", "Escape", delay=0.8)
    finally:
        _size(xwpe, START_W, START_H)
    placed = _placements(xwpe, "the model picker")
    assert len(placed) >= 3, "the owner did not place the model picker three times: %r" % (placed,)
    assert placed[-2] == placed[-1], \
        "the resized picker was not placed as a fresh one is: %r" % (placed,)
    resized_box = _frame_crop(resized, placed[-2])
    fresh_box = _frame_crop(fresh, placed[-1])
    assert changed_pixels(resized_box, fresh_box) == 0, \
        "%d pixels differ between the resized model picker and a fresh one, within %s" % (
            changed_pixels(resized_box, fresh_box), _where(resized_box, fresh_box))
