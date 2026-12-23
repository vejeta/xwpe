"""Options > AI opens at once under X11/Xft (and under native Wayland through the twin of this module).

The sandbox's probe runs beside the editor; a row holds it with a fifo (the seam
"probe-hold=<fifo>" of XWPE_AI_CONTAIN_FORCE).  The dialog is on the screen while the probe is
held, Esc closes it under the held probe, and when the probe is let go the editor says in its
trace that it wrote the line.  The terminal rows are in tests/test_options_probe.py.
"""
import os

import pytest

from build_config import requires_gui
from conftest import changed_pixels, wait_for

WAIT_S = 30.0
DIALOG_MIN_PIXELS = 2000
HOLD_NAME = "probe.fifo"
TRACE_NAME = "ai.trace"
UI_TRACE_NAME = "ui.trace"
WAITS = "options sandbox line waits for the probe"
WRITTEN = "options sandbox line written"
STARTED = "containment probe started"
ENDED = "containment probe ended"
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask", "XDG_CONFIG_HOME": "",
       "XWPE_TEST_SEAMS": "1", "XWPE_AI_CONTAIN_FORCE": "probe-hold=" + HOLD_NAME,
       "XWPE_AI_TRACE": TRACE_NAME, "XWPE_UI_TRACE": UI_TRACE_NAME}


def _folder(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _text(xwpe, name):
    try:
        with open(os.path.join(_folder(xwpe), name)) as fh:
            return fh.read()
    except OSError:
        return ""


def _release(xwpe):
    """Let the held probe go: the fifo is opened for reading and writing, so the row never blocks."""
    fd = os.open(os.path.join(_folder(xwpe), HOLD_NAME), os.O_RDWR)
    try:
        os.write(fd, b"x")
    finally:
        os.close(fd)


def _open_options(xwpe):
    """Open Options > AI and say how many pixels the dialog changed."""
    before = xwpe.screenshot()
    xwpe.menu("o", "i", delay=0.3)
    return before


def _dialog_is_up(xwpe, before):
    return changed_pixels(before, xwpe.screenshot()) > DIALOG_MIN_PIXELS


# @scenario SC-ai-options-65
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_dialog_is_there_while_the_probe_is_held_and_its_line_is_written_when_let_go(xwpe):
    os.mkfifo(os.path.join(_folder(xwpe), HOLD_NAME))
    before = _open_options(xwpe)
    wait_for(lambda: _dialog_is_up(xwpe, before), "the dialog, with the probe held", WAIT_S)
    wait_for(lambda: WAITS in _text(xwpe, TRACE_NAME), "the line to say it waits for the probe", WAIT_S)
    assert WRITTEN not in _text(xwpe, TRACE_NAME)
    _release(xwpe)
    wait_for(lambda: WRITTEN in _text(xwpe, TRACE_NAME), "the line written when the probe ended", WAIT_S)
    assert _dialog_is_up(xwpe, before), "the dialog went away when the answer came"


# @scenario SC-ai-options-66
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_esc_closes_the_dialog_under_the_held_probe_and_two_opens_start_one_probe(xwpe):
    os.mkfifo(os.path.join(_folder(xwpe), HOLD_NAME))
    before = _open_options(xwpe)
    wait_for(lambda: _dialog_is_up(xwpe, before), "the dialog, with the probe held", WAIT_S)
    xwpe.key("Escape", delay=0.5)
    wait_for(lambda: not _dialog_is_up(xwpe, before), "the dialog to close under the held probe", WAIT_S)
    _open_options(xwpe)
    wait_for(lambda: _text(xwpe, TRACE_NAME).count(WAITS) >= 2, "the second open to wait too", WAIT_S)
    assert _text(xwpe, UI_TRACE_NAME).count(STARTED) == 1, _text(xwpe, UI_TRACE_NAME)
    xwpe.key("Escape", delay=0.5)
    _release(xwpe)
    wait_for(lambda: ENDED in _text(xwpe, UI_TRACE_NAME), "the probe to end", WAIT_S)
