"""The line of a question that waits comes back when a newer question that took the bottom row is answered.

A review left for later stands on the bottom row with the key that opens it.  A chat asks for
web access in the meantime and takes the row; when that is answered the review still waits, and
the row says so again.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_line_back.py
"""
import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from test_ai_host_review_turn import ESC, shown
from test_ai_review_kept import Ws
from test_ai_review_unread import WRITES
from wpe_driver import ALT, wait_until

pytestmark = [requires("enable-ai"), needs("git"), pytest.mark.wpe_row_budget(300)]

WEB = "@@TURN@@TOOL web_search what is new@@TURN@@ANSWER ok"
REPLY_MS = 2000                    # he is in his file again before the question comes
UNARMED = "question opens unarmed"
OPEN_KEY = "Alt-A O"
LEFT = "for your review"
HIS_FILE = "\x1b1"                 # Alt-1
WEB_ROW = "enable web access"
WAIT_S = 40
QUIET_S = 0.8                      # twice: longer than the question's second


def bottom(s):
    return shown(s).splitlines()[-1]


def review_left(ws, s):
    """A run has written a file and he left its review for later: the bottom row names its key."""
    ws.ask()
    ws.owed()
    ws.open_it()
    s.key(ESC, delay=1.0)
    assert wait_until(s, lambda: OPEN_KEY in bottom(s), WAIT_S, what="the review's line"), shown(s)


def chat(s, types):
    """He asks in the chat; with @types he writes in his file when it has been sent."""
    s.key(ALT.AI, delay=0.5)
    s.key("a", delay=0.6)
    s.key("what is new", delay=0.2)
    s.key_at_his_pace("\r", pace=0.1)
    if types:
        s.key_at_his_pace(HIS_FILE, *"his words", pace=0.15)


def chat_asks(ws, s, types):
    """A chat asks for web access; with @types he writes in his file while it does."""
    before, old = ws.trace().count(gui_owner.QUESTION_SETTLED), ws.trace().count(UNARMED)
    chat(s, types)
    if types:
        assert wait_until(s, lambda: ws.trace().count(UNARMED) > old, WAIT_S, what="the chat's question"), \
            shown(s) + ws.trace()[-1200:]
        s.open_question_by_key()
    assert wait_until(s, lambda: ws.trace().count(gui_owner.QUESTION_SETTLED) > before, WAIT_S,
                      what="the open question"), shown(s) + ws.trace()[-1200:]
    assert wait_until(s, lambda: WEB_ROW in shown(s), WAIT_S, what="the web question"), shown(s) + ws.trace()[-1200:]
    s.pause_at_his_pace(QUIET_S)
    s.pause_at_his_pace(QUIET_S)


# @scenario SC-ai-question-line-back-01
@pytest.mark.parametrize("types", [False, True], ids=["he-waits", "he-types"])
@pytest.mark.parametrize("key", ["n", "y"])
def test_the_line_of_a_review_comes_back_after_a_newer_question(tmp_path, types, key):
    ws = Ws(tmp_path, builtin=WRITES + WEB, **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_MS))
    with ws.start() as s:
        review_left(ws, s)
        chat_asks(ws, s, types)
        s.key(key, delay=1.0)
        assert wait_until(s, lambda: "web access" in ws.trace().rpartition(gui_owner.QUESTION_SETTLED)[2], WAIT_S,
                          what="the answer"), ws.trace()[-1200:]
        assert wait_until(s, lambda: OPEN_KEY in bottom(s), 15, what="the review's line again"), \
            shown(s) + ws.trace()[-1500:]
        s.open_question_by_key()
        ws.opens(count=2)


# @scenario SC-ai-question-line-back-02
def test_the_line_of_a_review_left_by_an_earlier_editor_comes_back_word_for_word(tmp_path):
    """At the next start the row names the review an earlier editor left.  A chat's question takes its place while
    he types; then the same words name the review again."""
    ws = Ws(tmp_path, builtin=WRITES)
    with ws.start() as s:
        review_left(ws, s)
    ws.env.update(XWPE_AI_POLICY="ask", XWPE_AI_MOCK_REPLY=WEB.removeprefix("@@TURN@@"),
                  **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_MS))
    with ws.start() as s:
        assert wait_until(s, lambda: LEFT in bottom(s) and OPEN_KEY in bottom(s), WAIT_S,
                          what="the line of the review left before"), shown(s) + ws.trace()[-800:]
        chat(s, types=True)
        assert wait_until(s, lambda: UNARMED in ws.trace(), WAIT_S, what="the chat's question"), \
            shown(s) + ws.trace()[-1200:]
        assert LEFT not in bottom(s), shown(s)
        assert wait_until(s, lambda: gui_owner.QUESTION_SETTLED in ws.trace(), WAIT_S, what="the question to settle")
        s.pause_at_his_pace(QUIET_S)
        s.pause_at_his_pace(QUIET_S)
        s.open_question_by_key()
        s.pause_at_his_pace(QUIET_S)
        s.pause_at_his_pace(QUIET_S)
        s.key("n", delay=1.0)
        assert wait_until(s, lambda: LEFT in bottom(s) and OPEN_KEY in bottom(s), 15,
                          what="the review's line again"), shown(s) + ws.trace()[-1500:]
        s.open_question_by_key()
        ws.opens()
