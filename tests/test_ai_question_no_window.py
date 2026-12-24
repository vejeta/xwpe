"""With no window open the assistant's review still waits, and his key opens it.

He closes the last window while a run works, or after its end.  The bottom row names the key, and Alt-A O opens the
review: the pane opens itself for it.  A question that waits never leaves his sight without an answer.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_no_window.py
"""
import signal

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import OLD, Ws
from wpe_driver import wait_screen, wait_trace, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

RUN = "TOOL write_file old.txt\nthe run's\n@@END@@TURN@@DONE ok"
CLOSE = "\x17"                         # ^W, as the bottom row says


def _bottom(s):
    return shown(s).splitlines()[-1]


def _close_all(ws):
    s = ws.s
    for _ in range(6):
        if "qqq" not in shown(s) and "aaaa" not in shown(s):
            return
        s.key(CLOSE, delay=0.8)
    raise AssertionError("a window stays open:\n" + shown(s))


# @scenario SC-ai-question-no-window-01
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_review_opens_by_its_key_with_no_window_open(tmp_path, git):
    ws = Ws(tmp_path, git=git, builtin=RUN)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        in_his_file(s)
        _close_all(ws)
        assert "Alt-A O" in _bottom(s) and "Esc, then" not in _bottom(s), _bottom(s)
        s.open_question_by_key()
        ws.opens()
        assert "old.txt" in shown(s), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: (ws.dir / "old.txt").read_text() == OLD, 40, what="old.txt back"), shown(s)


# @scenario SC-ai-question-no-window-02
def test_a_review_of_an_earlier_editor_opens_with_no_window_open(tmp_path):
    ws = Ws(tmp_path, builtin=RUN)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_trace(s, ws.ai, "changeset kept files=", 60)
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    with ws.start() as s:
        assert wait_screen(s, "for your review", 20), shown(s)
        _close_all(ws)
        assert "1 file waits for your review: Alt-A O" in _bottom(s), _bottom(s)
        s.open_question_by_key()
        ws.opens()
        assert "old.txt" in shown(s) and gui_owner.REVIEW_SETTLED in ws.trace(), shown(s)
