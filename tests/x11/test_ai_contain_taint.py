"""The question that follows text the assistant read, under X11.

After the assistant has read a file, a web search the user did not type asks before anything leaves the
machine, even at the auto dial, and the editor's trace names the host and what was read.  The terminal
rows of tests/test_ai_contain_taint.py hold the words and the answers; this one holds that the same
question is put under the GUI backend.  The same module runs under the native Wayland backend through
tests/wayland/test_ai_contain_taint.py.
"""
import os

import pytest

from build_config import requires_gui
from conftest import wait_for

POLL_S = 0.1
WAIT_S = 20.0
TRACE_NAME = "ai.trace"       # relative: the editor runs in the row's folder
TAINT_ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XDG_CONFIG_HOME": "",
             "XWPE_AI_POLICY": "auto", "XWPE_AI_WEB": "1", "XWPE_AI_TRACE": TRACE_NAME,
             "XWPE_AI_MOCK_REPLY": "TOOL read_file notes.txt@@TURN@@TOOL web_search xwpe editor@@TURN@@ANSWER"}


def folder_of(xwpe):
    """The folder the editor started in, which is also its home."""
    return os.path.dirname(xwpe.srcfile)


def read_text(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-ai-sandbox-taint-gui
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [TAINT_ENV], indirect=True)
def test_a_search_after_a_read_is_asked_under_auto(xwpe):
    with open(os.path.join(folder_of(xwpe), "notes.txt"), "w") as fh:
        fh.write("ordinary notes\n")
    xwpe.key("alt+a")
    xwpe.key("a", delay=0.6)
    xwpe.type("what is new?")
    xwpe.key("Return", delay=1.0)
    trace = os.path.join(folder_of(xwpe), TRACE_NAME)
    wait_for(lambda: "taint asks " in read_text(trace) and "after file notes.txt" in read_text(trace),
             "the trace to say the search was asked about after the read", WAIT_S, poll=POLL_S,
             state_fn=lambda: read_text(trace) or "(no trace)")
