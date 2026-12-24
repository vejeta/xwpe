"""A question of the assistant takes a plain key only after a full second with no key,
under X11/Xft (and under native Wayland through the twin of this module).

The box that asks for a write, the review at the end of a run and the notice of the
chat's first web search are each asked, the answer key is pressed at once and held
for most of a second, and nothing answers; after the editor's own line that the
second is over, one press answers.  The rows read the editor's traces, which say
when the question settled and when its second was counted.
Self-skips if the graphical harness or --enable-ai is missing.
"""
import os

import pytest
import gui_owner
from build_config import requires_gui
from conftest import wait_for
from test_question_typeahead import Held, AI_TRACE, UI_TRACE, WAIT_S

SETTLED = "question settled"
QUIET = "question quiet for a second"
HELD_PRESSES = 12


def _env(reply, policy):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_POLICY": policy,
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_TRACE": AI_TRACE,
        "XWPE_UI_TRACE": UI_TRACE,
        "XWPE_KEEP_ANSWER_SILENCE": "1",       # the second is what these rows are about
        "XDG_STATE_HOME": "",
    }


def _start(xwpe, launch):
    xwpe.key("alt+a")
    xwpe.key(launch, delay=0.6)
    xwpe.type("do it")
    xwpe.key_now("Return")


def _held_then_after_the_second(xwpe, h, key, answered, what):
    wait_for(lambda: SETTLED in h.ai(), "the question to be settled", WAIT_S)
    for _ in range(HELD_PRESSES):
        xwpe.key_now(key)
    assert not answered(), "%s was answered inside the second" % what
    wait_for(lambda: QUIET in h.ai()[h.ai().rfind("question ignored"):], "the second to be over", WAIT_S)
    assert not answered(), "%s was answered by the held key" % what
    xwpe.key_now(key)
    wait_for(answered, "the answer after the second", WAIT_S)


# @scenario SC-ai-turn-40
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "ask")],
                         indirect=True, ids=["write-box"])
def test_the_write_box_waits_for_its_second(xwpe):
    h = Held(xwpe)
    _start(xwpe, "g")
    _held_then_after_the_second(xwpe, h, "y", lambda: h.made("ONE"), "the write box")


# @scenario SC-ai-turn-41
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "auto")],
                         indirect=True, ids=["review"])
def test_the_review_waits_for_his_key(xwpe):
    """He is in Messages, where a review shows, and presses nothing: the run ends and the review waits.  An a held
    down keeps nothing; Alt-A O opens the review, and his next a is its answer."""
    h = Held(xwpe)
    xwpe.key("F9", delay=3.0)              # a build opens Messages
    xwpe.key("F6")
    _start(xwpe, "g")
    wait_for(lambda: gui_owner.QUESTION_WAITS in h.ai(), "the review to wait", WAIT_S)
    for _ in range(HELD_PRESSES):
        xwpe.key_now("a")
    assert gui_owner.REVIEW_SETTLED not in h.ai() and "changeset keep all" not in h.ai(), h.ai()[-800:]
    gui_owner.go_to_the_review(xwpe, h.ai, WAIT_S)
    xwpe.key_now("a")
    wait_for(lambda: "changeset keep all" in h.ai(), "his a to keep the changes", WAIT_S)


# @scenario SC-ai-turn-42
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL web_search what is new@@TURN@@ANSWER ok", "ask")],
                         indirect=True, ids=["web-notice"])
def test_the_web_notice_waits_for_its_second(xwpe):
    h = Held(xwpe)
    _start(xwpe, "a")
    _held_then_after_the_second(xwpe, h, "y", lambda: "chat web access enabled" in h.ai(), "the web notice")
