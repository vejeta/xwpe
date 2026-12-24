"""The one way an X11 row resizes the editor's window, and proves that the editor's grid took the size.

A row that says "resize" and resizes nothing is green for nothing: the harness's window manager keeps a managed
window at its own size, and the request is ignored.  resize_window makes the window unmanaged once (as a user's
window the manager leaves alone), sends the size, waits until the editor's own grid has a new size (the line
"grid CxR taken" of the editor's trace, not the pixels), and FAILS when it has not.  The grid can be the same
for two sizes (the floor of 30 columns, the ceiling): a row that means that says so with @same_grid.

The editor must run with XWPE_UI_TRACE set; resize_window reads that file.
"""
import re

import gui_owner
from test_box_layout import SETTLE_S, _door, _let_the_window_be_sized, _window

GRID_TAKEN = re.compile(r"grid (\d+)x(\d+) taken")
GRID_WAIT_S = 10          # the editor has taken the grid for the new size by then


def grids_taken(trace_text):
    """The (columns, rows) the editor's grid took, in order, from its trace."""
    return [(int(c), int(r)) for c, r in GRID_TAKEN.findall(trace_text)]


def make_the_window_sizeable(xwpe):
    """Take the editor's window out of the window manager's hands, once per window."""
    if getattr(xwpe, "_sizeable", False):
        return
    _let_the_window_be_sized(xwpe)
    xwpe._sizeable = True


def send_size(xwpe, width, height):
    """Send a size and go on, for a sweep that wants its sizes fast and checks the grids at the end
    (assert_grids_moved).  The window must be sizeable (make_the_window_sizeable)."""
    _door(xwpe).resize(_window(xwpe), width, height, wait=False)


def assert_grids_moved(trace_path, at_least):
    """Fail the row unless the editor's grid took @at_least different sizes: a sweep whose sizes the editor
    never took has proved nothing."""
    sizes = set(grids_taken(gui_owner.trace_text(trace_path)))
    assert len(sizes) >= at_least, ("the editor's grid took %d different sizes (%s), %d wanted: the window "
                                    "was asked for sizes it did not take" % (len(sizes), sorted(sizes), at_least))


def resize_window(xwpe, width, height, trace_path, same_grid=False):
    """Give the editor's window the size in pixels and wait for its grid to follow.

    Return: the (columns, rows) the editor's grid has now.  Fails the row when the grid took no new size in
    GRID_WAIT_S, unless @same_grid says this size is meant to give the grid it already has."""
    make_the_window_sizeable(xwpe)
    before = grids_taken(gui_owner.trace_text(trace_path))
    _door(xwpe).resize(_window(xwpe), width, height, wait=False)
    if same_grid:
        gui_owner.hold_for(SETTLE_S, "the editor to read a size that gives its grid no change")
        return (grids_taken(gui_owner.trace_text(trace_path)) or [None])[-1]
    changed = gui_owner.holds_within(
        lambda: len(grids_taken(gui_owner.trace_text(trace_path))) > len(before),
        "the editor's grid to take the size %dx%d" % (width, height), GRID_WAIT_S, poll=0.2)
    assert changed, ("the window was asked for %dx%d and the editor's grid did not change (still %s): "
                     "the row would prove nothing\n%s" % (width, height, (before or [None])[-1],
                                                          gui_owner.trace_text(trace_path)[-800:]))
    return grids_taken(gui_owner.trace_text(trace_path))[-1]
