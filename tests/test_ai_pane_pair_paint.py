"""A line written to Messages while the pane shares the strip paints both.

An agent rewrites a file with the assistant's pane open at the full width.
The review that follows writes its rows to Messages, which opens beside the
pane and halves it: the placement moves both windows.  The line is shown by
painting Messages alone, so the pane kept the frame it had at the full width
(the close glyph with no maximize glyph, seen once in about 3400 runs).  The
placement now owes a paint of the pair, and the line is shown with the whole
desk.

The row reads the editor's own paint trace, so the order of the paints is
read and not raced: the line that shows Messages must say it painted the
desk because the pair moved.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_pane_pair_paint.py
"""
import pytest
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen

pytestmark = requires("enable-ai")

ORIG = "int main(void){return 0;}\n"
REVIEW_KEY_ROW = "f = file by file"
REVIEW_OPEN_S = 30
MOVED = "the strip pair moved"


def _env(tmp_path):
    reply = ("TOOL write_file t.c\nint main(void){return 99;}\n@@END"
             "@@TURN@@DONE rewrote it")
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


def _messages_paints(tmp_path):
    path = tmp_path / "ui.trace"
    text = path.read_text() if path.exists() else ""
    return [l for l in text.splitlines() if l.startswith('paint written "Messages"')]


# @scenario SC-ai-pair-paint-01
def test_messages_opening_beside_the_pane_is_shown_with_both_frames(tmp_path):
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        assert wait_screen(s, REVIEW_KEY_ROW, REVIEW_OPEN_S), \
            "the review never came up:\n" + "\n".join(s.display(drain=0))
        paints = _messages_paints(tmp_path)
    assert paints, "Messages was never painted"
    assert any(MOVED in l for l in paints), \
        "Messages opened beside the pane and was painted alone:\n" + "\n".join(paints)
