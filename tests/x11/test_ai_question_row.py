"""The row that says a review waits names the key where the key works (X11/Xft, and Wayland through
the twin of this module).

In his file the row says "Alt-A O to open it".  With the File Manager on top Alt-A is the manager's own key,
so the row says "Esc, then Alt-A O", and the words of his file come back when he is there again.  The rows
read the editor's trace line that says what the standing row says (the terminal rows read the screen:
tests/test_ai_question_row.py).
"""
import os

import pytest
from build_config import requires_gui
from conftest import wait_for
from wpe_driver import REVIEW_AWAY_ROW, REVIEW_ROW

AI_TRACE = "ai.trace"            # relative: the editor runs in the row's folder
UI_TRACE = "ui.trace"
WAIT_S = 30.0
HERE = "status row words: " + REVIEW_ROW + "Alt-A O to open it"
AWAY = "status row words: " + REVIEW_AWAY_ROW + "Esc, then Alt-A O"
ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_POLICY": "auto",
    "XWPE_AI_MOCK_REPLY": "TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok",
    "XWPE_AI_TRACE": AI_TRACE,
    "XWPE_UI_TRACE": UI_TRACE,
    "XDG_STATE_HOME": "",
}


def _read(xwpe, name):
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), name)) as fh:
            return fh.read()
    except OSError:
        return ""


def _last_words(xwpe):
    lines = [l for l in _read(xwpe, UI_TRACE).splitlines() if l.startswith("status row words: ")]
    return lines[-1] if lines else ""


# @scenario SC-ai-turn-43
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_row_says_to_leave_the_file_manager_first_and_names_the_key_again_in_his_file(xwpe):
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("do it")
    xwpe.key("Return", delay=1.0)
    xwpe.type("x")                             # he goes on typing in his file: the question waits for his key
    wait_for(lambda: "question waits for the user" in _read(xwpe, AI_TRACE), "the question to wait", WAIT_S)
    wait_for(lambda: _last_words(xwpe) == HERE, "the row to name the key in his file", WAIT_S)
    xwpe.key("alt+o")                          # Options > File Manager
    xwpe.key("r", delay=0.6)
    wait_for(lambda: _last_words(xwpe).startswith(AWAY), "the row to say to leave first", WAIT_S)
    xwpe.key("Escape")
    wait_for(lambda: _last_words(xwpe) == HERE, "the row to name the key again", WAIT_S)
