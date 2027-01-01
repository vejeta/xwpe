"""A refusal that fills a pane row to the width leaves the pane readable from its first column.

The refusal of a start is written row by row at the end of the transcript, with
the caret on the row just written.  A row that is the pane's width plus a break
space put that caret one column past the view and the pane scrolled sideways:
the start of the refusal was off the left edge.  The folder named in the refusal
is made as long as it takes for one row to be exactly full at the width the
refusal wraps to, so the row holds for any home path.
"""
import sys
from pathlib import Path

from build_config import requires
from host_tools import needs

from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run
from wpe_driver import WpeSession, ALT, read_pane, strip_row_mark, wait_trace
from test_ai_contain_host_names import _config_env, _credentials

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

PANE_WIDTH = 77   # the wrap width of the 80-column test terminal
LONGEST_FOLDER_NAME = 60
COMMAND_SHOWN_BYTES = 80    # the editor shows this much of the hosted command
REASON_SHOWN_BYTES = 240    # and this much of the reason it gives
LAST_ROW_PAST_HALF_VIEW = 40   # a shorter last row lets the view come back by itself
REFUSAL = "[agent] could not start %s: %s"
REASON = ("[AI] not started: AIHostRead lists %s, which is, or lies inside, "
          "a place your credentials are kept in.")


def _refusal_text(command, folder):
    """The line the editor writes into the pane when the start is refused."""
    return REFUSAL % (command[:COMMAND_SHOWN_BYTES], (REASON % folder)[:REASON_SHOWN_BYTES])


def _rows_with_a_hanging_break_space(text, width):
    """The rows of `text` wrapped at `width` by a wrapper that lets a break space hang past the margin."""
    rows = []
    while len(text) > width:
        if text[width] == " ":
            cut = width + 1
        else:
            space = text.rfind(" ", 1, width)
            cut = space + 1 if space > 0 else width
        rows.append(text[:cut])
        text = text[cut:]
    rows.append(text)
    return rows


def _row_hangs(row):
    """The row is the width plus its break space."""
    return len(row) == PANE_WIDTH + 1 and row.endswith(" ")


def _folder_name_that_fills_a_row(command, folder):
    """A folder name under `folder` for which one refusal row is exactly the pane width plus a break space
    and the last row is long enough that the sideways view cannot come back by itself."""
    for length in range(1, LONGEST_FOLDER_NAME):
        rows = _rows_with_a_hanging_break_space(_refusal_text(command, folder / ("d" * length)), PANE_WIDTH)
        if any(_row_hangs(r) for r in rows) and len(rows[-1]) >= LAST_ROW_PAST_HALF_VIEW:
            return "d" * length
    raise AssertionError("no folder name up to %d characters fills a row" % LONGEST_FOLDER_NAME)


def _hosted_command(tmp_path):
    """The command Run gives the editor to host (see Run.__init__): the interpreter, the engine, no arguments."""
    return "%s %s " % (sys.executable, tmp_path / "ws" / "engine.py")


# @scenario SC-ai-chat-72
def test_a_refusal_with_a_row_filled_to_the_width_is_read_from_its_first_column(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    gh = home / ".config" / "gh"
    listed = gh / _folder_name_that_fills_a_row(_hosted_command(tmp_path), gh)
    listed.mkdir()
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(listed), **_config_env(home)},
              wait_for_report=False, needles=["[agent] could not start"])
    lines = run.pane.splitlines()
    assert any(line.startswith("[agent] could not start") for line in lines), \
        "the start of the refusal is scrolled off the left edge:\n" + run.pane
    assert not any(line.startswith(" ") for line in lines), "a row starts with a break space:\n" + run.pane


WIDE_TERMINAL_COLS = 160
CAPPED_ROW_COLS = 80    # the readable measure a row is wrapped to in a wide pane
MARK_CELLS = 2          # the cells a row that is not the editor's gives to the pane's mark
END_TRACE = "agent end reason=done"


# @scenario SC-ai-chat-72
def test_a_wide_pane_keeps_a_row_of_the_full_measure_and_its_break_space_together(tmp_path):
    # the model's answer is drawn after the pane's mark, which takes two cells of the measure
    first = "a" * 39
    second = "b" * (CAPPED_ROW_COLS - MARK_CELLS - len(first) - 1)
    trace = tmp_path / "w.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_TRACE": str(trace),
           "XWPE_AI_MOCK_REPLY": "%s %s tail" % (first, second)}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env, cols=WIDE_TERMINAL_COLS) as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("hi")
        s.key("\r", delay=1.0)
        assert wait_trace(s, trace, END_TRACE, 12), trace.read_text() if trace.exists() else ""
        s._drain(0.5)
        rows = read_pane(s)
    assert any("%s %s" % (first, second) in strip_row_mark(r) for r in rows), \
        "a row of exactly the measure was broken before its last word:\n" + "\n".join(rows)
