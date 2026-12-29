"""Wayland: a clipboard with an Esc in it, pasted into the assistant's composer, loses the Esc.

Twin of tests/x11/test_ai_compose_paste.py: another client copies the text,
Ctrl-V in the composer leaves the Esc out and says so on the status row, and
what the composer holds is read back by marking it and copying it.
"""
import os

import pytest
from build_config import requires_gui
from host_tools import needs

from gui_owner import wait_for

pytestmark = needs("wl-copy", "wl-paste")

ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok"}
COPIED = "one\x1btwo"
SAID = "paste: 1 control byte of the paste left out"
SAID_S = 15.0


def _said(xwpe):
    if not os.path.exists(xwpe.ui_trace):
        return False
    with open(xwpe.ui_trace, errors="replace") as fh:
        return SAID in fh.read()


@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_control_byte_of_the_clipboard_is_left_out_of_the_composer(xwpe):
    xwpe.clipboard_tool("wl-copy", COPIED)
    xwpe.key("alt+a", delay=0.8)
    xwpe.key("g", delay=0.8)
    xwpe.key("alt+m", delay=1.2)
    xwpe.key("ctrl+v", delay=0.8)
    wait_for(lambda: _said(xwpe), "the status row to say what was left out", SAID_S)
    xwpe.key("ctrl+k")
    xwpe.key("x")                        # mark the whole text
    xwpe.key("ctrl+c", delay=1.0)
    got = xwpe.clipboard_tool("wl-paste", "-n").stdout
    assert got.rstrip(b"\n") == b"onetwo"
    assert xwpe.proc.poll() is None
