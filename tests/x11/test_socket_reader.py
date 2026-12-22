"""X11 twin of tests/wayland/test_socket_reader.py, row R1: the same work
(the editor held where it opens a file) leaves Xlib's socket unread while
the pointer moves, and the X server keeps the events for the client.  The
editor lives, and takes a key after the release.  Green before the Wayland
reader existed: it shows that only the Wayland connection ended.
"""
import os

import pytest
from conftest import wait_for
from wpe_driver import release_fifo_hold

WAIT_S = 30.0
UI_TRACE = "ui.trace"            # relative: the editor runs in the row's folder
HOLD_FIFO = "../so-hold.fifo"    # beside the row's folder, not inside the workspace
OPENED_NAME = "other.txt"
MOVES = 1500
MOVES_PER_CALL = 50              # of the sender, as in the Wayland twin
TYPED = "z"
ENV = {
    "XWPE_UI_TRACE": UI_TRACE,
    "XWPE_UI_HOLD": "file-open=%s" % HOLD_FIFO,
    "XDG_STATE_HOME": "",
}


def _read(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_pointer_moves_while_held_do_not_end_the_editor(xwpe):
    """1500 pointer moves arrive while the editor is held: it lives and takes
    a key after the release."""
    folder = os.path.dirname(xwpe.srcfile)
    fifo = os.path.normpath(os.path.join(folder, HOLD_FIFO))
    other = os.path.join(folder, OPENED_NAME)
    with open(other, "w"):
        pass
    if os.path.exists(fifo):
        os.unlink(fifo)
    os.mkfifo(fifo)
    xwpe.key("F3", delay=0.8)
    xwpe.type_now(OPENED_NAME)
    xwpe.key_now("Return")
    wait_for(lambda: "hold file-open" in _read(os.path.join(folder, UI_TRACE)),
             "the editor to stop where it opens a file", WAIT_S)
    places = [(100 + (i % 7) * 30, 100 + (i % 5) * 30) for i in range(MOVES)]
    for start in range(0, MOVES, MOVES_PER_CALL):
        xwpe.door.pointer_through(places[start:start + MOVES_PER_CALL], xwpe.win)
    assert xwpe.proc.poll() is None, "the editor ended while it was held"
    release_fifo_hold(fifo, WAIT_S)
    xwpe.type(TYPED, delay=0.6)
    xwpe.key("alt+f", delay=0.6)
    xwpe.key("s", delay=0.6)
    wait_for(lambda: TYPED in _read(other), "the key typed after the release to be saved",
             WAIT_S)
    assert xwpe.proc.poll() is None
