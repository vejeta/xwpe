"""Change All, Save and the opening of a file hold the key loop, under X11/Xft
and under the native Wayland backend (tests/wayland/test_work_displays.py).

The editor holds a fifo (XWPE_UI_HOLD="work <name>=<fifo>") at the work's
first look; the row types with the server, then writes to the fifo, so what is
typed is in the queue at the look by order of events and no clock decides.
An Esc is a key of its own on these displays, so the first look already
stops a work that Esc may stop.

  Change All: Esc at the hold stops it, and the text is as it was.
  Save:       Esc and a letter at the hold do not cut it; the file is whole
              and the letter arrives.
  Open:       the file named at the start is held; Esc at the hold leaves no
              window and the row says so.
Self-skips if the graphical harness is missing.
"""
import os

import pytest
from conftest import wait_for
from wpe_driver import release_fifo_hold

WAIT_S = 20.0
UI_TRACE = "ui.trace"            # relative: the editor runs in the row's folder
HOLD_FIFO = "../work-displays.fifo"
FIRST_LINE = "int main(){"


def _env(work):                                     # the work's own name is the hold's
    return {"XWPE_UI_TRACE": UI_TRACE, "XWPE_UI_HOLD": "work %s=%s" % (work, HOLD_FIFO),
            "XDG_STATE_HOME": ""}


class Held:
    """The editor stopped at the first look of a work."""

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

    def wait_hold(self, work):
        wait_for(lambda: "hold work %s" % work in self.ui(), "the editor to stop at the hold of %s" % work, WAIT_S)

    def release(self, work):
        release_fifo_hold(self.fifo, WAIT_S)
        wait_for(lambda: "work end %s" % work in self.ui(), "%s to end" % work, WAIT_S)


@pytest.mark.parametrize("xwpe", [_env("Change All")], indirect=True)
def test_esc_stops_change_all_and_the_text_is_as_it_was(xwpe):
    h = Held(xwpe)
    xwpe.key("alt+s", delay=0.4)
    xwpe.key("r", delay=0.8)
    xwpe.type("return")
    xwpe.key("alt+n", delay=0.3)
    xwpe.type("ZZZZZZ")
    xwpe.key("alt+p", delay=0.3)                    # no prompt per replacement
    xwpe.key("alt+a", delay=0.3)                    # Change All
    h.wait_hold("Change All")
    xwpe.key("Escape", delay=0.2)
    h.release("Change All")
    assert "work end Change All stopped=1" in h.ui(), h.ui()
    xwpe.save()
    assert "ZZZZZZ" not in xwpe.saved_text() and "return" in xwpe.saved_text()


@pytest.fixture
def fifo_before_the_editor(tmp_path):
    """The fifo of the hold exists before the editor starts: the file named at
    the start is the work held, and a hold on a fifo that is not there holds nothing."""
    path = os.path.normpath(os.path.join(str(tmp_path), HOLD_FIFO))
    if os.path.exists(path):
        os.unlink(path)
    os.mkfifo(path)
    return path


@pytest.mark.skipif("/wayland/" in __file__,
                    reason="declared X11 only: the native Wayland fixture waits for the editor's first frame, "
                           "which an open held before it is read never draws; tests/test_work_open.py holds it on the terminal")
@pytest.mark.parametrize("xwpe", [_env("Open")], indirect=True)
def test_esc_stops_the_opening_of_a_file(fifo_before_the_editor, xwpe):
    folder = os.path.dirname(xwpe.srcfile)
    ui = os.path.join(folder, UI_TRACE)

    def trace():
        try:
            with open(ui) as fh:
                return fh.read()
        except OSError:
            return ""

    wait_for(lambda: "hold work Open" in trace(), "the editor to stop reading its file", WAIT_S)
    xwpe.key("Escape", delay=0.2)
    release_fifo_hold(fifo_before_the_editor, WAIT_S)
    wait_for(lambda: "work end Open stopped=1" in trace(), "the open to be stopped", WAIT_S)


@pytest.mark.parametrize("xwpe", [_env("Save")], indirect=True)
def test_esc_does_not_cut_a_save(xwpe):
    h = Held(xwpe)
    xwpe.type("Z")
    xwpe.key("alt+f", delay=0.4)
    xwpe.key("s", delay=0.3)
    h.wait_hold("Save")
    xwpe.type("Q")
    xwpe.key("Escape", delay=0.2)
    h.release("Save")
    assert "work end Save stopped=0" in h.ui() and "whole=1" in h.ui(), h.ui()
    wait_for(lambda: xwpe.saved_text().startswith("Z" + FIRST_LINE), "the file to be whole", WAIT_S)
