"""Resizing the window re-fits the editor grid (native Wayland).

The compositor draws the frame (xdg-decoration) and drives the size; when the
user drags an edge, xwpe must re-fit its cell grid to the new window size and
re-lay-out its windows -- the mirror of X11's ConfigureNotify handler.  Before
that, a shrink left MAXSCOL/MAXSLNS too large and the next paint wrote past the
smaller wl_shm buffer (a crash).  This drives a shrink then a grow of the weston
output (the surface is fullscreen under kiosk, so it follows the output size)
and checks xwpe survives and the dumped buffer tracks the window both ways.
"""
import os
import time

import pytest

import gui_owner
from conftest import XWPE_BIN, wait_for
from host_tools import needs

# glibc's heap checker: a write behind a block ends the program when the block
# is released.  A sanitizer build brings its own and takes no second one.
HEAP_CHECKER = "libc_malloc_debug.so.0"
HEAP_CHECK_ENV = {} if gui_owner.is_sanitizer_build(XWPE_BIN) else {
    "LD_PRELOAD": HEAP_CHECKER, "GLIBC_TUNABLES": "glibc.malloc.check=3"}


def _heap_checker_at_work(xwpe):
    """True when the editor under test checks its heap: the library is in its
    address space (a loader that does not find it only says so), or it is a
    sanitizer build."""
    if not HEAP_CHECK_ENV:
        return True
    with open("/proc/%d/maps" % xwpe.proc.pid) as maps:
        return "libc_malloc_debug" in maps.read()


TRACE = "wpe.trace"          # relative: the editor runs in the row's directory
CONFIGURE_S = 20
FIRST_W, FIRST_H = 1000, 700
NEXT_W, NEXT_H = 880, 620


def _trace(xwpe):
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), TRACE)) as fh:
            return fh.read()
    except OSError:
        return ""


def _frame_size(xwpe):
    """The size of the newest frame the editor dumped, or None."""
    try:
        return xwpe.screenshot().size
    except (OSError, AssertionError, ValueError):
        return None


# @scenario SC-display-04
@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": TRACE}], indirect=True)
def test_an_editor_started_at_a_resized_output_follows_the_next_change(xwpe):
    """The output is resized once, then once more: the second configure is
    answered as the first was, with a buffer of its size."""
    xwpe.door.resize(xwpe.wid, FIRST_W, FIRST_H)
    wait_for(lambda: "wl configure %dx%d" % (FIRST_W, FIRST_H) in _trace(xwpe),
             "the first configure", CONFIGURE_S, state_fn=lambda: _trace(xwpe))
    wait_for(lambda: _frame_size(xwpe) == (FIRST_W, FIRST_H),
             "a frame of the first size", CONFIGURE_S,
             state_fn=lambda: _frame_size(xwpe))
    xwpe.door.resize(xwpe.wid, NEXT_W, NEXT_H)
    wait_for(lambda: "wl configure %dx%d" % (NEXT_W, NEXT_H) in _trace(xwpe),
             "the second configure", CONFIGURE_S, state_fn=lambda: _trace(xwpe))
    wait_for(lambda: _frame_size(xwpe) == (NEXT_W, NEXT_H),
             "a frame of the second size", CONFIGURE_S,
             state_fn=lambda: _frame_size(xwpe))
    assert xwpe.proc.poll() is None, "xwpe died on the second change"


def test_resize_refits_grid(xwpe):
    xwpe.type("resize regression content")
    before = xwpe.screenshot()
    assert before is not None, "no initial frame"

    xwpe.door.resize(xwpe.wid, 640, 400)   # shrink -- the old crash case
    time.sleep(1.2)
    assert xwpe.proc.poll() is None, "xwpe died shrinking the window"
    small = xwpe.screenshot()
    assert small is not None, "no frame after shrink"
    assert small.size[0] < before.size[0], "buffer did not shrink with the window"

    xwpe.door.resize(xwpe.wid, 1000, 700)  # grow again
    time.sleep(1.2)
    assert xwpe.proc.poll() is None, "xwpe died growing the window"
    big = xwpe.screenshot()
    assert big is not None, "no frame after grow"
    assert big.size[0] > small.size[0], "buffer did not grow with the window"


@needs("fact:ld-preload")
@pytest.mark.parametrize("xwpe", [HEAP_CHECK_ENV], indirect=True)
def test_deep_shrink_survives(xwpe):
    """Shrinking the window down to ~48 columns and back, size after size, must
    not end the editor, and no write may land behind one of the grid's planes:
    a byte written there goes unnoticed for a long time in an ordinary run, so
    the editor runs with the C library's heap checker, which ends it when the
    plane is released at the next size (wpe_grid_planes_make).

    What the row does not see: a native Wayland window draws no frame lines,
    so nothing on its screen depends on e_make_xrect, and at the bar's present
    layout the cells it asks for past the right edge are on rows above the
    last, inside the plane."""
    assert _heap_checker_at_work(xwpe), "the editor runs without the heap checker"
    xwpe.type("int main(){ return 0; }")
    for _ in range(2):
        for w in range(1000, 380, -16):        # shrink deep, to ~48 columns
            xwpe.door.resize(xwpe.wid, w, int(w * 0.75))
            time.sleep(0.03)
        for w in range(380, 1000, 16):
            xwpe.door.resize(xwpe.wid, w, int(w * 0.75))
            time.sleep(0.03)
    # The sweep runs ahead of the editor: judge it once it has drawn a size
    # of its own, which releases the last planes of the sweep too.
    xwpe.door.resize(xwpe.wid, NEXT_W, NEXT_H)
    wait_for(lambda: _frame_size(xwpe) == (NEXT_W, NEXT_H),
             "a frame of the size after the sweep", CONFIGURE_S,
             state_fn=lambda: (xwpe.proc.poll(), _frame_size(xwpe)))
    assert xwpe.proc.poll() is None, "xwpe died shrinking the bottom bar past the grid"
