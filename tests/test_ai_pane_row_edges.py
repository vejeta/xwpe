"""The assistant's pane rows at the edge of their memory.

A pane row has room for the bytes of Max. Columns (the assistant's pane: 400),
the line break and the zero after them, and the pane writes its rows whole
(a status on the stream row, a tool's request line) or cut at the width.  The
rows here put one line at, just under and just over each of those limits, as
an assistant reply and as the query of a web search that goes out to a stand-in
on 127.0.0.1, so the sanitizer build (wpe-asan) and a malloc that fills freed
memory (MALLOC_PERTURB_) read every byte a row's writer touches.  The editor
must still be alive and say what the model asked.
"""
import pytest
from build_config import requires
import gui_owner
from wpe_driver import WpeSession, ALT, wait_trace

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
POLL_S = 40
# Max. Columns of the assistant's pane, and the widest row the wrapper cuts to
# (one less).  The wrapper's own segment room is a little larger.
ROW_BYTES = 400
SEGMENT_ROOM = 1200
EDGES = [1, ROW_BYTES - 2, ROW_BYTES - 1, ROW_BYTES, ROW_BYTES + 1, 2 * ROW_BYTES,
         SEGMENT_ROOM - 1, SEGMENT_ROOM, SEGMENT_ROOM + 1]


def _env(tmp_path, turns, extra=None):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(extra or {})
    return env


def _agent(tmp_path, turns, extra=None, cols=200):
    with WpeSession(str(tmp_path), SEED, cols=cols, env_extra=_env(tmp_path, turns, extra)) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key("go"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, 1), \
            gui_owner.trace_text(tmp_path / "ai.trace")
        s.key("\033", delay=0.3)
        return gui_owner.trace_text(tmp_path / "ai.trace")


# @scenario SC-ai-agent-17
@pytest.mark.parametrize("length", EDGES)
@pytest.mark.parametrize("shape", ["solid", "words", "wide"])
def test_a_reply_line_at_every_edge_of_a_row_ends_the_run_cleanly(tmp_path, length, shape):
    if shape == "solid":
        text = "x" * length
    elif shape == "words":
        text = ("ab " * length)[:length]
    else:
        text = "\u00e9" * (length // 2 + 1)        # two bytes each: the row's bytes run out first
    trace = _agent(tmp_path, ["DONE " + text])
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-17
@pytest.mark.parametrize("length", EDGES)
def test_a_search_query_at_every_edge_of_a_row_reaches_the_fetch(tmp_path, length):
    query = "q" * length
    extra = {"XWPE_AI_WEB": "1", "XWPE_AI_SEARCH_URL": "http://127.0.0.1:9/?q=%s"}
    trace = _agent(tmp_path, ["TOOL web_search " + query, "DONE ok"], extra)
    assert "agent tool=web_search" in trace, trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-17
def test_a_row_of_nothing_but_spaces_ends_the_run_cleanly(tmp_path):
    trace = _agent(tmp_path, ["DONE " + " " * ROW_BYTES])
    assert "agent end reason=" in trace, trace
