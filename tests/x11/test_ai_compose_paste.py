"""X11: a clipboard with an Esc in it, pasted into the assistant's composer, loses the Esc.

Another program copies a text with an Esc.  Ctrl-V in the composer puts the
words in, leaves the Esc out and says so on the status row, as a terminal
paste does.  What the composer holds is read back by marking it and copying
it, which hands it to the other programs.
"""
import os
import subprocess

import pytest
from build_config import requires_gui
from host_tools import needs

from conftest import X_TOOL_S, xtool, xtool_env
from gui_owner import wait_for

pytestmark = needs("xclip")

TRACE = "ui.trace"
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok",
       "XWPE_UI_TRACE": TRACE}
COPIED = b"one\x1btwo"
SAID = "paste: 1 control byte of the paste left out"
SAID_S = 15.0


def _selection():
    return xtool(["xclip", "-selection", "clipboard", "-o"]).stdout


def _said(xwpe):
    with open(os.path.join(os.path.dirname(xwpe.srcfile), TRACE)) as fh:
        return SAID in fh.read()


@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_control_byte_of_the_clipboard_is_left_out_of_the_composer(xwpe):
    subprocess.run(["xclip", "-selection", "clipboard"], input=COPIED, env=xtool_env(), timeout=X_TOOL_S)
    wait_for(lambda: _selection() == COPIED, "the other program to own the selection", SAID_S)
    xwpe.key("alt+a", delay=0.8)
    xwpe.key("g", delay=0.8)
    xwpe.key("alt+m", delay=1.2)
    xwpe.key("ctrl+v", delay=0.8)
    wait_for(lambda: _said(xwpe), "the status row to say what was left out", SAID_S)
    xwpe.key("ctrl+k")
    xwpe.key("x")                        # mark the whole text
    xwpe.key("ctrl+c")
    wait_for(lambda: _selection() != COPIED, "the composer's text on the clipboard", SAID_S)
    assert _selection().rstrip(b"\n") == b"onetwo"
    assert xwpe.proc.poll() is None
