"""ncurses: the resize walk reads no key, and says "no memory" at the next read.

After a resize the layout owner lays the desk and every window out again (the
walk).  When a window's view cannot be made again the editor used to say so
from inside the walk, in a box that waits for a key.  On the terminal that
only delayed the screen; under the macOS window system layer the same walk
runs inside an Xlib call and a key read there freezes the window
(tests/x11/test_macos_resize.py, L-R6).  The walk therefore keeps the sentence
and the key reader says it at its next top, on every backend.

The seam XWPE_TEST_FAULT=view-in-walk:1 refuses the first view made while the
walk runs.  The trace then tells the order: the walk, the layout owner's line
"layout says no memory for ..." (written by the reader's top), then the error
box.  A box that opens before that line was opened by the walk itself.

RED where the walk says it itself (wpe_layout_note_no_memory always returning
0): the error box opens between "layout resized" and the walk's end, and the
reader's line never appears.  The Wayland twin is
tests/wayland/test_walk_no_memory_wayland.py; the X11 row is L-R6 of
tests/x11/test_macos_resize.py.
"""
from wpe_driver import WpeSession, wait_until

NEW_SIZE = (60, 20)
WALK = "layout resized from"
SAID = "layout says no memory for"
BOX_OPENED = "modal enter"
ESC = "\033"


def _trace(path):
    try:
        with open(path) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _first(lines, prefix, after=0):
    """Index of the first line at or after @after that starts with @prefix."""
    for i in range(after, len(lines)):
        if lines[i].startswith(prefix):
            return i
    return None


def test_the_walk_says_no_memory_at_the_next_read_not_inside_itself(tmp_path):
    trace = tmp_path / "ui.trace"
    env = {"XWPE_UI_TRACE": str(trace), "XWPE_TEST_FAULT": "view-in-walk:1"}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="t.c", env_extra=env) as w:
        w.resize(NEW_SIZE[0], NEW_SIZE[1], delay=0.5)
        # Either the reader says it (green) or a box opened inside the walk
        # (red): both end the wait.
        assert wait_until(
            w, lambda: _first(_trace(trace), SAID) is not None
            or _first(_trace(trace), BOX_OPENED, _first(_trace(trace), WALK) or 0) is not None,
            what="the sentence of the refused view"), \
            "neither the sentence nor a box came:\n" + "\n".join(_trace(trace))
        lines = _trace(trace)
        walk = _first(lines, WALK)
        said = _first(lines, SAID)
        assert walk is not None, "no walk after the resize:\n" + "\n".join(lines)
        end = len(lines) if said is None else said
        opened = [line for line in lines[walk:end] if line.startswith(BOX_OPENED)]
        assert said is not None and not opened, \
            "a box opened inside the walk (%s) before the reader said it:\n%s" % (
                opened, "\n".join(lines))
        assert wait_until(w, lambda: _first(_trace(trace), BOX_OPENED, said) is not None,
                          what="the error box of the sentence"), \
            "the sentence opened no box:\n" + "\n".join(_trace(trace))
        w.key(ESC, delay=0.6)
        assert w.alive(), "the editor ended after the sentence"
