"""A live window size from the macOS window system layer, on a real X server.

Under libx11-compat a new window size is not an event in a queue.  AppKit
holds the thread in a modal loop for the whole drag, the loop starts inside
whichever Xlib call pumped the platform's events (XPending, XFlush,
XQueryPointer), and the shim calls the editor's registered hook from inside
that call.  The editor's answer is the noted-size owner of we_xterm.c: a size
the hook notes while the editor is painting is taken by the key reader at its
one top-level point, and a size that arrives while the editor is at that
point, inside the key reader's own Xlib call, is taken there at once.  The
second half is the user's: a person who drags a window corner while the editor
waits for a key sees the desk follow, not a black new area until the release.

No real libX11 does this, so the rows preload tests/x11/fake_shim.c into the
editor.  It registers nothing itself: the editor registers its own hook
through the weak symbol libx11CompatRegisterLiveResizeReflow, the preload
calls it from inside XPending or XQueryPointer when the row arms it, resizes
the real window first (as the shim adopts the size before it calls the hook),
refuses a hook call from a call made inside the hook (as the shim suppresses
the nested pump), and writes a "pump in" and "pump out" mark to the editor's
trace around the hook calls.  The rows read the editor's own "layout resized"
lines against those marks: a walk between the marks was done inside the call.

What these rows do not cover: AppKit's hold on the thread, the coalesced
presents and the pixels of a real drag.  The Mac session's checklist
(M-R1..M-R8) is where those are proven.  They are X11 only: Wayland has no
such hook (a compositor's size is an event the editor reads at the top of its
reader, which tests/wayland/test_resize.py already pins), and the terminal has
none either.

The editor's window is kept out of the window manager's hands (an
override-redirect window, as tests/x11/test_box_layout.py makes it), so the real
resize the preload asks for is the size asked for, and its ConfigureNotify
follows at once and in order.

The rows are written for the editor's answer and are red on a tree where the
hook only notes the size: L-R1, L-R3 and L-R8 fail because no walk happens
between the marks.  L-R2 is the guard of the other half (a size noted under a
paint is never taken under it) and is green on that tree; it goes red under
the mutation "the hook always takes", which the pass that adds the take shows.

Run: XWPE_BACKEND=x11 XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_macos_resize.py
"""
import os
import re

import pytest

import gui_owner as owner_api
from conftest import HERE
from host_tools import needs

CELL_W, CELL_H = 8, 17            # the cell the harness pins (FONT_SIZE 10)
CELL_SLACK = 1                    # a grid may be one cell off the pixel division
SHIM_SOURCE = os.path.join(HERE, "fake_shim.c")
BUILD_S = 60.0                    # the C compiler's deadline
MARK_S = 20.0                     # the editor's deadline to reach a mark
TRACE_NAME = "ui.trace"
ARM_NAME = "fake-shim.arm"
SHIM_VAR = "XWPE_FAKE_SHIM_ARM"
WAKE_KEY = "Shift_L"              # a key the editor reads and gives no code for
CLOSE_KEY = "Escape"              # closes the About box
ABOUT_KEYS = ("alt+f", "Left", "a")

# Sizes smaller than the 1024x768 the window starts at, several cells apart so
# each is a grid of its own.
SIZE_A = (960, 720)
SIZE_B = (880, 660)
SIZE_C = (800, 600)
SIZE_D = (720, 540)
LIVE_SIZES = (SIZE_A, SIZE_B, SIZE_C)

PUMP_IN = "fake pump in %s"
PUMP_OUT = "fake pump out %s"
WALK = re.compile(r"layout resized from (\d+)x(\d+) to (\d+)x(\d+)")
ABOUT_PLACED = "layout placed the About box at"
BOX_READ = "a key read by a box"
NO_MEMORY_SAID = "layout says no memory for"
REFUSED_READ = "key read under a live take"
READ_LEFT = "modal leave depth=3"        # a key read under the About box returned
# The box's loop enters this read once the key that closes it was handed to it.
INFO_CLICK = "a click while an information box shows"
ALL_CLOSED = "modal leave depth=0"       # the box and the menu above it are gone

_BUILT = {}


@pytest.fixture(scope="module")
def fake_shim_lib(gui_owner, tmp_path_factory):
    """The preload library, built once by the owner's tool door."""
    out = tmp_path_factory.mktemp("fake-shim") / "libfake_shim.so"
    done = owner_api.run_tool(
        ["cc", "-shared", "-fPIC", "-O1", "-Wall", "-Werror", "-o", str(out),
         SHIM_SOURCE, "-ldl"] + owner_api.x11_build_flags(), BUILD_S)
    assert done.returncode == 0, "the fake shim did not build: %s %s" % (
        done.stdout.decode(errors="replace"), done.stderr.decode(errors="replace"))
    _BUILT["lib"] = str(out)
    return str(out)


# The rows put a library in front of the editor with LD_PRELOAD: they run where
# the loader honours it (Linux), and on macOS, whose loader asks for another
# variable, they skip with the fact's sentence.  The Mac session's M-R rows
# prove the same thing against the real shim.
pytestmark = [needs("fact:ld-preload"), pytest.mark.usefixtures("fake_shim_lib")]


def _shim_env(folder):
    """The editor's environment for a row: the preload, its arm file and the
    trace both write to, all in the row's own folder."""
    return {"LD_PRELOAD": _BUILT["lib"],
            SHIM_VAR: str(folder / ARM_NAME),
            "XWPE_UI_TRACE": str(folder / TRACE_NAME)}


SHIM_ENV = {"XWPE_TEST_ENV_FOR": _shim_env}


def _arm(xwpe, groups):
    """Tell the preload what to do at its next entries.

    @groups: (call, queued, sizes) triples: the Xlib call the hook is run in,
    how many events the display must hold first (0 for none) and the pixel
    sizes of the hook calls.  The file is written whole and moved into place,
    so the preload never reads half of it."""
    lines = ["window 0x%x" % int(str(xwpe.win), 0)]
    for call, queued, sizes in groups:
        lines.append("on %s%s" % (call, " queued %d" % queued if queued else ""))
        lines.extend("tick %d %d" % size for size in sizes)
    path = os.path.join(os.path.dirname(xwpe.srcfile), ARM_NAME)
    with open(path + ".part", "w") as fh:
        fh.write("\n".join(lines) + "\n")
    os.replace(path + ".part", path)


def _trace(xwpe):
    """The lines of the editor's trace so far."""
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _mark(lines, text, after=0):
    """The index of the first line at or after @after that is @text, or None."""
    for i in range(after, len(lines)):
        if lines[i] == text:
            return i
    return None


def _walks(lines):
    """(index, grid) of every layout walk in the trace: the grid it ended at."""
    found = []
    for i, line in enumerate(lines):
        hit = WALK.search(line)
        if hit:
            found.append((i, (int(hit.group(3)), int(hit.group(4)))))
    return found


def _is_grid_of(grid, size):
    """True when @grid is the grid a window of @size pixels holds, to within
    CELL_SLACK cells."""
    return (abs(grid[0] - size[0] // CELL_W) <= CELL_SLACK
            and abs(grid[1] - size[1] // CELL_H) <= CELL_SLACK)


def _wait_trace(xwpe, what, ready):
    """The editor's trace once @ready(lines) holds; on the deadline the error
    shows the whole trace."""
    def seen():
        lines = _trace(xwpe)
        return lines if ready(lines) else None
    return owner_api.wait_for(seen, what, MARK_S,
                              state_fn=lambda: "\n".join(_trace(xwpe)))


def _pump_out_and_walked(call, walks=1):
    """A condition for _wait_trace: the preload left @call and the desk was
    laid out at least @walks times."""
    def ready(lines):
        return (_mark(lines, PUMP_OUT % call) is not None
                and len(_walks(lines)) >= walks)
    return ready


def _walks_between(lines, first, last):
    """The grids of the walks written strictly between two lines."""
    return [grid for i, grid in _walks(lines) if first < i < last]


def _take_the_window_from_the_manager(xwpe):
    """Make the editor's window one the window manager does not manage: it
    keeps the size it is given, as for a user, and the ConfigureNotify of a
    resize follows at once.  Each step waits for the server (--sync), and the
    focus is given back and waited for."""
    door = xwpe.door
    door.tool("set_window", "--overrideredirect", "1", xwpe.win)
    door.tool("windowunmap", "--sync", xwpe.win)
    door.tool("windowmap", "--sync", xwpe.win)
    xwpe.focus()


def _the_editor_is_ready(xwpe):
    """The window is the editor's own to size, and the preload bound: the
    editor registered its hook through it."""
    _take_the_window_from_the_manager(xwpe)
    lines = _trace(xwpe)
    assert _mark(lines, "fake hook registered") is not None, \
        "the editor never registered a hook through the preload:\n" + "\n".join(lines)


def _resize_for_real(xwpe, size):
    """A resize the way a window system that is not the shim gives one: the
    server's own ConfigureNotify, read by the editor's key reader."""
    xwpe.door.resize(xwpe.win, size[0], size[1], wait=False)


# @scenario SC-macos-13
@pytest.mark.parametrize("xwpe", [SHIM_ENV], indirect=True)
def test_each_size_given_inside_the_readers_look_at_the_queue_is_laid_out_there(xwpe):
    """L-R1: the editor waits for a key and three sizes arrive from inside
    XPending, as a drag on the Mac delivers them.  A person who drags a
    corner while the editor waits for a key sees the desk follow each rest of
    the pointer, so each size must be laid out between the preload's "pump in"
    and "pump out" marks, not once, afterwards, when AppKit has given the
    thread back.

    RED where the hook only notes the size: the trace holds one walk, to the
    last size, after "pump out" (the first two sizes were overwritten and are
    never laid out), and nothing between the marks."""
    _the_editor_is_ready(xwpe)
    _arm(xwpe, [("XPending", 0, LIVE_SIZES)])
    xwpe.key_now(WAKE_KEY)
    lines = _wait_trace(xwpe, "the hook to run inside XPending and the desk to "
                        "be laid out", _pump_out_and_walked("XPending"))
    first = _mark(lines, PUMP_IN % "XPending")
    last = _mark(lines, PUMP_OUT % "XPending", first)
    inside = _walks_between(lines, first, last)
    assert len(inside) == len(LIVE_SIZES), \
        "%d walks between the marks, %d sizes were given: the desk did not " \
        "follow inside the call:\n%s" % (len(inside), len(LIVE_SIZES), "\n".join(lines))
    for grid, size in zip(inside, LIVE_SIZES):
        assert _is_grid_of(grid, size), \
            "a walk ended at %s, not the grid of %s" % (grid, size)


# @scenario SC-macos-19
@pytest.mark.parametrize("xwpe", [SHIM_ENV], indirect=True)
def test_a_size_given_while_the_editor_paints_is_noted_and_taken_after(xwpe):
    """L-R2: the desk is being repainted for a resize, and the repaint's
    pointer poll (XQueryPointer) is where the platform pumps and hands the
    editor another size.  The editor is in the middle of a paint that still
    reads the old grid: the size is only noted, the grid does not change under
    the paint, and the key reader lays the desk out for it once the paint is
    done.

    GREEN where the hook only notes the size, so it guards the other half of
    the owner: it goes red under the mutation "the hook always takes" (a
    "grid ... taken" or a "layout walk re-entered" line between the marks),
    which the pass that adds the take shows."""
    _the_editor_is_ready(xwpe)
    _arm(xwpe, [("XQueryPointer", 0, [SIZE_C])])
    _resize_for_real(xwpe, SIZE_A)
    lines = _wait_trace(xwpe, "the pointer poll of the repaint to hand over a "
                        "size and the desk to be laid out twice",
                        _pump_out_and_walked("XQueryPointer", walks=2))
    first = _mark(lines, PUMP_IN % "XQueryPointer")
    last = _mark(lines, PUMP_OUT % "XQueryPointer", first)
    under_the_paint = [line for line in lines[first:last]
                       if WALK.search(line) or line.startswith("grid ")
                       or "walk re-entered" in line]
    assert not under_the_paint, \
        "the editor changed its grid or its layout under a paint: %r\n%s" % (
            under_the_paint, "\n".join(lines))
    grids = [grid for i, grid in _walks(lines) if i > last]
    assert grids and _is_grid_of(grids[-1], SIZE_C), \
        "the size noted under the paint was not laid out after it: %s\n%s" % (
            grids, "\n".join(lines))


# @scenario SC-macos-13
@pytest.mark.parametrize("xwpe", [SHIM_ENV], indirect=True)
def test_sizes_noted_under_a_paint_are_one_walk_and_a_tick_at_the_reader_is_taken(xwpe):
    """L-R3: two sizes arrive while the editor paints (noted, the newest
    wins), and later one more arrives from inside the key reader's XPending.
    The two noted sizes cost one walk, to the newest; the earlier of them is
    never laid out.  The one that arrives at the reader is laid out inside the
    call.

    RED where the hook only notes the size: the last walk is written after
    the "pump out" mark of XPending, not between its marks."""
    _the_editor_is_ready(xwpe)
    _arm(xwpe, [("XQueryPointer", 0, [SIZE_B, SIZE_C])])
    _resize_for_real(xwpe, SIZE_A)
    _wait_trace(xwpe, "the noted sizes to be laid out as one walk after the "
                "real resize", lambda lines: len(_walks(lines)) >= 2)
    _arm(xwpe, [("XPending", 0, [SIZE_D])])
    xwpe.key_now(WAKE_KEY)
    lines = _wait_trace(xwpe, "the size given to XPending to be laid out",
                        _pump_out_and_walked("XPending", walks=3))
    grids = [grid for _, grid in _walks(lines)]
    assert len(grids) == 3, "expected three walks (the real size, the newest " \
        "noted one and the tick at the reader), the trace holds %d:\n%s" % (
            len(grids), "\n".join(lines))
    assert _is_grid_of(grids[1], SIZE_C), \
        "the two noted sizes were not one walk, to the newest: %s" % grids
    assert not any(_is_grid_of(grid, SIZE_B) for grid in grids), \
        "the older noted size was laid out: %s" % grids
    first = _mark(lines, PUMP_IN % "XPending")
    last = _mark(lines, PUMP_OUT % "XPending", first)
    inside = _walks_between(lines, first, last)
    assert len(inside) == 1 and _is_grid_of(inside[0], SIZE_D), \
        "the size given inside XPending was not laid out between the marks " \
        "(walks there: %s):\n%s" % (inside, "\n".join(lines))


# @scenario SC-macos-13
@pytest.mark.parametrize("xwpe", [SHIM_ENV], indirect=True)
def test_a_box_loop_is_told_of_the_size_before_the_key_queued_behind_it(xwpe):
    """L-R8: the About box waits for a key.  A tick arrives inside XPending
    with a key already queued behind the one that woke the reader.  The desk
    and the box are laid out inside the call, and the box's loop is handed
    its resize answer first, the key after: its read returns once for the
    size and once for the key, in that order, as on a real server where the
    ConfigureNotify comes before the key typed after it.

    RED where the hook only notes the size: no walk between the marks.  After
    the pass that takes the size inside the call, the order is what this row
    pins: a take whose answer waits for the next pass hands the key to the
    box first and the box never hears of its new size."""
    _the_editor_is_ready(xwpe)
    xwpe.key(*ABOUT_KEYS, delay=0)
    _wait_trace(xwpe, "the About box to be on the screen",
                lambda lines: any(line.startswith(ABOUT_PLACED) for line in lines))
    _arm(xwpe, [("XPending", 2, [SIZE_C])])
    xwpe.door.key(WAKE_KEY, CLOSE_KEY, window=xwpe.win)
    lines = _wait_trace(xwpe, "the box and its menu to close after the size",
                        lambda lines: _mark(lines, ALL_CLOSED) is not None
                        and _mark(lines, PUMP_OUT % "XPending") is not None)
    first = _mark(lines, PUMP_IN % "XPending")
    last = _mark(lines, PUMP_OUT % "XPending", first)
    inside = _walks_between(lines, first, last)
    assert len(inside) == 1 and _is_grid_of(inside[0], SIZE_C), \
        "the box was not laid out for the new size inside XPending (walks " \
        "there: %s):\n%s" % (inside, "\n".join(lines))
    key_taken = next((i for i in range(last, len(lines))
                      if lines[i].endswith(INFO_CLICK)), len(lines))
    reads_before_the_key = [line for line in lines[last:key_taken]
                            if line == READ_LEFT]
    assert len(reads_before_the_key) >= 2, \
        "the box's read returned %d times between the size and the key's " \
        "answer; once for the size and once for the key are needed:\n%s" % (
            len(reads_before_the_key), "\n".join(lines))


def _box_read_again_after_a_resize(lines, last):
    """True once the box's read returned after @last and started again."""
    for i in range(last, len(lines)):
        if lines[i] == READ_LEFT:
            return any(line.endswith(BOX_READ) for line in lines[i + 1:])
    return False


# @scenario SC-macos-13
@pytest.mark.parametrize("xwpe", [SHIM_ENV], indirect=True)
def test_a_box_on_the_stack_follows_every_size_and_hears_of_it_once(xwpe):
    """L-R4: the About box is on the layout stack and three sizes arrive from
    inside XPending.  The desk and the box are laid out for each, inside the
    call, so a person dragging a corner sees the box follow, and the box's
    loop is handed the resize once, after the call, not once a tick.

    RED where the hook only notes the size: no walk between the marks, and
    one walk for the three sizes after them."""
    _the_editor_is_ready(xwpe)
    xwpe.key(*ABOUT_KEYS, delay=0)
    _wait_trace(xwpe, "the About box to be on the screen",
                lambda lines: any(line.startswith(ABOUT_PLACED) for line in lines))
    _arm(xwpe, [("XPending", 0, LIVE_SIZES)])
    xwpe.key_now(WAKE_KEY)
    lines = _wait_trace(xwpe, "the box to read again after the sizes",
                        lambda lines: _mark(lines, PUMP_OUT % "XPending") is not None
                        and _box_read_again_after_a_resize(
                            lines, _mark(lines, PUMP_OUT % "XPending")))
    first = _mark(lines, PUMP_IN % "XPending")
    last = _mark(lines, PUMP_OUT % "XPending", first)
    placed = [line for line in lines[first:last] if line.startswith(ABOUT_PLACED)]
    assert len(placed) == len(LIVE_SIZES), \
        "the About box was placed %d times inside the call, once a size " \
        "(%d) was given:\n%s" % (len(placed), len(LIVE_SIZES), "\n".join(lines))
    told = [line for line in lines[last:] if line == READ_LEFT]
    assert len(told) == 1, \
        "the box's loop was handed %d resizes after the call, one is " \
        "right:\n%s" % (len(told), "\n".join(lines))
    xwpe.key(CLOSE_KEY, delay=0)


def _said_or_opened_inside(lines):
    """True once the walk's sentence was said after the call, or a box opened
    inside it (the failure this row names)."""
    first = _mark(lines, PUMP_IN % "XPending")
    if first is None:
        return False
    last = _mark(lines, PUMP_OUT % "XPending", first)
    end = len(lines) if last is None else last
    if any("modal enter" in line for line in lines[first:end]):
        return True
    return last is not None and any(line.startswith(NO_MEMORY_SAID)
                                    for line in lines[last:])


# @scenario SC-macos-13
@pytest.mark.parametrize("xwpe", [dict(SHIM_ENV, XWPE_TEST_FAULT="view-in-walk:1")],
                         indirect=True)
def test_the_walk_that_runs_out_of_memory_says_so_at_the_next_read(xwpe):
    """L-R6: a size given inside XPending is laid out there, and the walk's
    first view is refused as if there were no memory.  The walk must read no
    key: the sentence is kept, and the key reader says it at its next top,
    where a box that waits for a key is safe.  Said inside the walk, the box
    would wait for a key inside the platform's modal loop and the window would
    freeze (the reader refuses such a read and traces "key read under a live
    take").

    RED where the walk says it itself: a box opens between the marks."""
    _the_editor_is_ready(xwpe)
    _arm(xwpe, [("XPending", 0, [SIZE_C])])
    xwpe.key_now(WAKE_KEY)
    lines = _wait_trace(xwpe, "the sentence of the refused view to be said, or "
                        "a box to open inside the call",
                        _said_or_opened_inside)
    first = _mark(lines, PUMP_IN % "XPending")
    last = _mark(lines, PUMP_OUT % "XPending", first)
    inside = _walks_between(lines, first, last)
    assert len(inside) == 1 and _is_grid_of(inside[0], SIZE_C), \
        "the size was not laid out inside the call (walks there: %s):\n%s" % (
            inside, "\n".join(lines))
    opened_inside = [line for line in lines[first:last] if "modal enter" in line]
    assert not opened_inside, \
        "a box opened inside the call, where no key can be read: %s\n%s" % (
            opened_inside, "\n".join(lines))
    assert REFUSED_READ not in lines, \
        "a key read began inside the take and was refused:\n" + "\n".join(lines)
    said = next(i for i, line in enumerate(lines) if line.startswith(NO_MEMORY_SAID))
    assert said > last, \
        "the sentence was said inside the call, not after it:\n" + "\n".join(lines)
    xwpe.key(CLOSE_KEY, delay=0)
    _wait_trace(xwpe, "the box of the sentence to close",
                lambda lines: _mark(lines, ALL_CLOSED, said) is not None)
    assert xwpe.proc.poll() is None, "the editor ended after the sentence"
