"""Long lines in the assistant's pane end the run cleanly.

The rows here send lines as long as a pane row's memory (Max. Columns, 400
bytes), one less and one more, and around the wrapper's segment room, as an
assistant reply and as the query of a web search that goes out to a stand-in
on 127.0.0.1.  The wrapper cuts a line at 80 columns before it reaches a row,
so these rows hold the wrapper and not the row's own memory: a row wider than
its room is tested where the room is given, in tests/test_splice.c (cases 25
and 42), which the sanitizer build stops at the first byte too many.
"""
import pytest
from build_config import requires
import gui_owner
from wpe_driver import WpeSession, ALT, pane_rows_drawn, wait_trace

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
POLL_S = 40
# Max. Columns of the assistant's pane, and the widest row the wrapper cuts to
# (one less).  The wrapper's own segment room is a little larger.
ROW_BYTES = 400
SEGMENT_ROOM = 2016
EDGES = [1, ROW_BYTES - 2, ROW_BYTES - 1, ROW_BYTES, ROW_BYTES + 1, 2 * ROW_BYTES,
         SEGMENT_ROOM - 1, SEGMENT_ROOM, SEGMENT_ROOM + 1]


# Four people, each with a skin tone: 41 bytes in two cells.
MAN = "\U0001F468"
TONED_FAMILY = "\u200d".join(who + "\U0001F3FD" for who in MAN + "\U0001F469\U0001F467\U0001F466")
FAMILIES = 32                 # 64 cells: with the word behind them, less than the pane's measure of 80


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


# @scenario SC-ai-agent-187
def test_a_reply_of_family_emoji_fills_the_row_it_fits(tmp_path):
    """Many bytes in few cells: the line is wrapped by its cells, so all of it
    is on the one row it fits."""
    line = TONED_FAMILY * FAMILIES + "ZEND"
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=_env(tmp_path, ["DONE " + line])) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key("go"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, 1), \
            gui_owner.trace_text(tmp_path / "ai.trace")
        rows = pane_rows_drawn(s)
    emoji = [y for y, row in enumerate(rows) if MAN in row]       # the plain screen keeps the first member
    end = [y for y, row in enumerate(rows) if "ZEND" in row]
    assert emoji and emoji == end, "\n".join(ascii(row) for row in rows)
