"""The assistant's input wraps in the pane's own rows, on the graphical editor.

Twin of tests/test_ai_input_wrap.py for the backends that read the cells the
editor drew from its dump (we_testdump.c).  The Wayland twin runs these
bodies.

test_a_long_prompt_wraps_and_the_transcript_stays
    A prompt typed past the pane's width is shown whole in rows of its own,
    and the transcript's rows still start at the pane's first column.
"""
import pytest
from build_config import requires_gui
from conftest import XWPE_BIN  # noqa: E402,F401  (the layer's binary)

from edit_model.gui_session import GuiEditSession

PANE_NAME = "AI"
ALT_A = "\033a"
RETURN = "\r"
REPLY_S = 20
PROMPT = "> "
INDENT = "  "
WORDS = " ".join("word%02d" % n for n in range(1, 41))
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
       "XWPE_AI_MOCK_REPLY": "first reply line with several words " * 4,
       "XWPE_TEST_STATE_DUMP": True}


def _pane_rows(dump):
    """The text of each row of the pane, between its frame's two sides."""
    for window in dump.windows.values():
        if window.name == PANE_NAME:
            _cy, _cx, top, left, bottom, right = window.view
            return ["".join(char for col, char in dump.screen_cells(row)
                            if left < col < right)
                    for row in range(top + 1, bottom)]
    return []


def _input_rows(rows):
    """The last "> " row and the indented rows under it."""
    start = max(i for i, row in enumerate(rows) if row.startswith(PROMPT))
    found = [rows[start]]
    for row in rows[start + 1:]:
        if not row.startswith(INDENT) or not row.strip():
            break
        found.append(row)
    return found


# @scenario SC-ai-chat-80
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_long_prompt_wraps_and_the_transcript_stays(xwpe):
    """Forty words typed into the input are in rows of their own and none is
    lost, and the first row of the reply still starts at the pane's edge."""
    ses = GuiEditSession(xwpe, "t.c")
    ses.send([ALT_A, "a", "h", "i", RETURN], timeout=REPLY_S)
    dump = ses.send(list(WORDS), timeout=REPLY_S)
    rows = _pane_rows(dump)
    assert xwpe.proc.poll() is None, "xwpe died on the long prompt"
    assert any(row.startswith("You: hi") for row in rows), \
        "the transcript does not start at the pane's first column:\n%s" \
        % "\n".join(rows)
    shown = _input_rows(rows)
    assert len(shown) > 1, "the prompt is on one row:\n%s" % "\n".join(rows)
    words = [w for row in shown for w in row[len(PROMPT):].split()]
    assert words == WORDS.split(), \
        "a word was split or lost:\n%s" % "\n".join(rows)
