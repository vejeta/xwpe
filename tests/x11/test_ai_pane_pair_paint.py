"""A line written to Messages while the pane shares the strip paints both,
on the graphical editor.

Twin of tests/test_ai_pane_pair_paint.py: the agent's review opens Messages
beside the pane, which the placement halves, and the line is shown with the
whole desk (the paint trace says the pair moved).  The Wayland twin runs
these bodies.
"""
import os

import pytest
from build_config import requires_gui

from conftest import XWPE_BIN  # noqa: F401  (the layer's binary)
from gui_owner import go_to_the_review, wait_for

REPLY = ("TOOL write_file t.c\nint main(void){return 99;}\n@@END"
         "@@TURN@@DONE rewrote it")
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
       "XWPE_AI_MOCK_REPLY": REPLY, "XWPE_AI_POLICY": "auto",
       "XWPE_AI_TRACE": "ai.trace",      # relative: the editor runs in the row's folder
       "XWPE_TEST_UI_TRACE": True}
MOVED = "the strip pair moved"
OPEN_S = 30


def _messages_paints(trace_path):
    try:
        with open(trace_path) as fh:
            text = fh.read()
    except OSError:
        return []
    return [l for l in text.splitlines() if l.startswith('paint written "Messages"')]


# @scenario SC-ai-pair-paint-01
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_messages_opening_beside_the_pane_is_shown_with_both_frames(xwpe):
    trace = xwpe.ui_trace
    xwpe.key("alt+a")
    xwpe.key("g")
    xwpe.key("r", "e", "w", "r", "i", "t", "e", "space", "i", "t")
    xwpe.key("Return", delay=2.0)
    ai_trace = os.path.join(os.path.dirname(xwpe.srcfile), "ai.trace")
    go_to_the_review(xwpe, lambda: open(ai_trace).read() if os.path.exists(ai_trace) else "", OPEN_S)
    wait_for(lambda: bool(_messages_paints(trace)), "Messages to open beside the pane", OPEN_S)
    paints = _messages_paints(trace)
    assert any(MOVED in l for l in paints), \
        "Messages opened beside the pane and was painted alone:\n" + "\n".join(paints)
