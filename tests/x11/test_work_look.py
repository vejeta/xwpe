"""Esc stops a long Undo, under X11/Xft and the native Wayland backend.

The terminal rows are in tests/test_work_look.py.  The editor holds a fifo
(XWPE_UI_HOLD="work Undo=<fifo>") at the work's first look; the row types
Esc with the server and then writes to the fifo, so the Esc is in the queue
at the look by order of events and no clock decides.  An Esc is a key of its
own on these displays, so the first look already stops the work.  The same
module runs under the native Wayland backend through
tests/wayland/test_work_look.py.
Self-skips if the graphical harness is missing.
"""
import os
import re

import pytest
from conftest import wait_for
from wpe_driver import release_fifo_hold

WAIT_S = 20.0
UI_TRACE = "ui.trace"            # relative: the editor runs in the row's folder
HOLD_FIFO = "../work-hold.fifo"  # beside the row's folder, not inside the workspace
HOLD_ENV = {
    "XWPE_UI_TRACE": UI_TRACE,
    "XWPE_UI_HOLD": "work Undo=%s" % HOLD_FIFO,
    "XDG_STATE_HOME": "",
}
HELD = "hold work Undo"
END_STOPPED = "work end Undo stopped=1"
TYPED = "Z"
FIRST_LINE = "int main(){"


class UndoHeld:
    """The editor stopped at the first look of an Undo."""

    def __init__(self, xwpe):
        self.x = xwpe
        self.folder = os.path.dirname(xwpe.srcfile)
        self.fifo = os.path.normpath(os.path.join(self.folder, HOLD_FIFO))
        if os.path.exists(self.fifo):
            os.unlink(self.fifo)
        os.mkfifo(self.fifo)

    def ui(self):
        try:
            with open(os.path.join(self.folder, UI_TRACE)) as fh:
                return fh.read()
        except OSError:
            return ""

    def start_undo(self):
        self.x.type(TYPED)
        self.x.key("ctrl+u", delay=0.2)
        wait_for(lambda: HELD in self.ui(), "the editor to stop at the hold of the Undo", WAIT_S)

    def release(self):
        release_fifo_hold(self.fifo, WAIT_S)
        wait_for(lambda: "work end Undo" in self.ui(), "the Undo to end", WAIT_S)


@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_esc_stops_undo_and_the_text_is_as_before(xwpe):
    h = UndoHeld(xwpe)
    h.start_undo()
    xwpe.key("Escape", delay=0.2)
    h.release()
    assert END_STOPPED in h.ui(), h.ui()
    xwpe.save()
    assert xwpe.saved_text().startswith(TYPED + FIRST_LINE), "the Undo was made"


@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_keys_typed_before_the_esc_are_dropped_and_counted(xwpe):
    h = UndoHeld(xwpe)
    h.start_undo()
    xwpe.type("abc")
    xwpe.key("Escape", delay=0.2)
    h.release()
    found = re.search(END_STOPPED + r" asks=\d+ dropped=(\d+)", h.ui())
    assert found and int(found.group(1)) == 3, h.ui()
    xwpe.save()
    assert "abc" not in xwpe.saved_text()
