"""What the assistant shows of an answer or of a command is whole, or says its size, under the X11/Xft backend.

Backend parity for tests/test_ai_tool_line_shown.py: the long answer line reaches its last word in the pane, and
a command record longer than the room for it ends with "... (N bytes)".  The same module runs under the native
Wayland backend through tests/wayland/test_ai_tool_line_shown.py.  Self-skips if the graphical harness or
--enable-ai is missing.
"""
import pytest
from build_config import requires_gui

from edit_model.gui_session import GuiEditSession

END_MARK = "ENDOFLINE"
WORDS = 300
BIG_COMMAND = 5000
PANE_NAME = "AI"
ALT_A = "\033a"
RETURN = "\r"
DOWN = "\033[B"
REPLY_S = 20
REPLY_TRIES = 12


def _env(reply):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_TEST_STATE_DUMP": True}


ANSWER_ENV = _env("ANSWER " + "word " * WORDS + END_MARK)
COMMAND = "echo " + "x" * (BIG_COMMAND - len("echo ") - len(END_MARK)) + END_MARK
COMMAND_ENV = _env("TOOL run_command %s@@TURN@@DONE ok" % COMMAND)
SIZE_NOTE = "(%d bytes)" % len(COMMAND)


def _pane_rows(dump):
    """The text of each row inside the AI pane's frame, as the editor drew it."""
    for window in dump.windows.values():
        if window.name == PANE_NAME:
            _cy, _cx, top, left, bottom, right = window.view
            return ["".join(char for col, char in dump.screen_cells(row) if left < col < right)
                    for row in range(top + 1, bottom)]
    return []


def _pane_holds(ses, key, phrase):
    """Ask with @key until the pane's rows hold @phrase (paging down between dumps); the rows' text."""
    ses.send([ALT_A, key, "h", "i", RETURN], timeout=REPLY_S)
    rows = []
    for _ in range(REPLY_TRIES):
        rows = _pane_rows(ses.send([DOWN], timeout=REPLY_S))
        if phrase in "".join(row.rstrip() for row in rows) or any(phrase in row for row in rows):
            break
    return rows


# @scenario SC-ai-tool-line-shown-08
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ANSWER_ENV], indirect=True)
def test_a_long_answer_line_reaches_its_last_word_under_x11(xwpe):
    ses = GuiEditSession(xwpe, "t.c")
    rows = _pane_holds(ses, "a", END_MARK)
    assert xwpe.proc.poll() is None, "xwpe died on the long answer"
    assert any(END_MARK in row for row in rows), "the pane never showed the end of the answer: %r" % rows[-6:]


# @scenario SC-ai-tool-line-shown-09
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [COMMAND_ENV], indirect=True)
def test_a_long_command_record_says_its_size_under_x11(xwpe):
    ses = GuiEditSession(xwpe, "t.c")
    rows = _pane_holds(ses, "g", SIZE_NOTE)
    assert xwpe.proc.poll() is None, "xwpe died on the long command"
    assert any(SIZE_NOTE in row for row in rows), "the record did not say the command's size: %r" % rows[-6:]
