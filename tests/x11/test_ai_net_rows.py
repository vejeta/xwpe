"""What a key does at a question of the assistant, under X11/Xft (and under native Wayland
through the twin of this module).

The write box came by itself.  "why not" typed at it neither writes nor refuses; it falls
asleep and its key row names Alt-A O.  Opened with that key, an n refuses at once and a y
writes at once.  The unit test_askkey walks every other cell.  Self-skips if the graphical
harness or --enable-ai is missing.
"""
import pytest
from build_config import requires_gui
from conftest import wait_for
from gui_owner import holds_within
from test_ai_second_kinds import QUIET, SETTLED, _env, _start
from test_question_typeahead import Held, WAIT_S

ASLEEP = "question became unarmed"
ARMED = "question armed"
WRITE = "TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok"


# @scenario SC-ai-net-08
@requires_gui("enable-ai")
@pytest.mark.parametrize("answer", ["y", "n"])
@pytest.mark.parametrize("xwpe", [_env(WRITE, "ask")], indirect=True, ids=["write-box"])
def test_a_text_puts_a_question_to_sleep_and_its_key_wakes_it(xwpe, answer):
    h = Held(xwpe)
    _start(xwpe, "g")
    wait_for(lambda: SETTLED in h.ai(), "the question to be settled", WAIT_S)
    wait_for(lambda: QUIET in h.ai(), "a second without a key", WAIT_S)
    xwpe.key_now("w")                      # alone: letters that a busy editor reads in one piece are a paste
    wait_for(lambda: ASLEEP in h.ai(), "the question to fall asleep", WAIT_S)
    xwpe.type("hy not")
    xwpe.key_now("y")
    assert not holds_within(lambda: h.made("ONE") or "agent done" in h.ai(), "an answer", 1.5), h.ai()[-800:]
    xwpe.key("alt+a", delay=0.4)
    xwpe.key_now("o")
    wait_for(lambda: ARMED in h.ai(), "Alt-A O to wake it", WAIT_S)
    xwpe.key_now(answer)
    wait_for(lambda: "agent done" in h.ai(), "the answer at once", WAIT_S)
    assert h.made("ONE") == (answer == "y"), h.ai()[-800:]
