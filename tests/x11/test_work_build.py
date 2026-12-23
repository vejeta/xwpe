"""A second Esc that stops a long work ends no build that runs beside it, under X11/Xft
and under the native Wayland backend (tests/wayland/test_work_build.py).

A build runs.  An Undo is held at its first look; the row types two Esc
with the server, so both are in the queue at the look.  The first stops the
Undo, and the second is used up with it: it must not reach the key loop,
where it would end the build.  The row then types a letter and waits for it
to reach the saved text, which proves the loop has read what came before it,
and reads the editor's trace for a claim that the build ended.
Self-skips if the graphical harness is missing.
"""
import os

import pytest
from conftest import wait_for
from wpe_driver import release_fifo_hold

WAIT_S = 20.0
UI_TRACE = "ui.trace"
HOLD_FIFO = "../work-build.fifo"
ENV = {"XWPE_UI_TRACE": UI_TRACE, "XWPE_UI_HOLD": "work Undo=%s" % HOLD_FIFO, "XDG_STATE_HOME": ""}
STARTED = "build-started"
SLOW_MAKE = "all:\n\t@touch %s\n\t@sleep 60\n" % STARTED
BUILD_ENDED = "e_cancel_key what=the build"


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_second_esc_does_not_end_the_build(xwpe):
    folder = os.path.dirname(xwpe.srcfile)
    fifo = os.path.normpath(os.path.join(folder, HOLD_FIFO))
    if os.path.exists(fifo):
        os.unlink(fifo)
    os.mkfifo(fifo)
    with open(os.path.join(folder, "Makefile"), "w") as fh:
        fh.write(SLOW_MAKE)

    def ui():
        try:
            with open(os.path.join(folder, UI_TRACE)) as fh:
                return fh.read()
        except OSError:
            return ""

    xwpe.type("Z")
    xwpe.key("alt+k", delay=0.5)                   # Execute Make
    wait_for(lambda: os.path.exists(os.path.join(folder, STARTED)), "the build to start", WAIT_S)
    xwpe.key("alt+1", delay=0.4)                   # back to the text: Messages came up in front
    xwpe.key("ctrl+u", delay=0.2)
    wait_for(lambda: "hold work Undo" in ui(), "the Undo to be held", WAIT_S)
    xwpe.key("Escape", delay=0.1)
    xwpe.key("Escape", delay=0.1)
    release_fifo_hold(fifo, WAIT_S)
    wait_for(lambda: "work end Undo stopped=1" in ui(), "the Undo to be stopped", WAIT_S)
    xwpe.type("Q")
    xwpe.save()
    wait_for(lambda: xwpe.saved_text().startswith("ZQ"), "the letter to reach the text, after the keys before it", WAIT_S)
    assert BUILD_ENDED not in ui(), "the second Esc ended the build:\n" + ui()[-600:]
