"""The letter behind Alt-A is never the answer of a question of the assistant, under
X11/Xft (and under native Wayland through the twin of this module).

The box that asks for a write came by itself and is awake.  Alt-A Y, the
permission dial, writes nothing, Alt-A Esc refuses nothing, and a y pressed
alone is the answer.  Self-skips if the graphical harness or --enable-ai is
missing.
"""
import pytest
from build_config import requires_gui
from conftest import wait_for
from test_ai_second_kinds import QUIET, SETTLED, _env, _start
from test_question_typeahead import Held, WAIT_S


def _quiet_again(h, seen):
    wait_for(lambda: h.ai().count(QUIET) > seen, "a second without a key", WAIT_S)


# @scenario SC-ai-two-keys-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "ask")],
                         indirect=True, ids=["write-box"])
def test_the_letter_behind_alt_a_is_no_answer(xwpe):
    h = Held(xwpe)
    _start(xwpe, "g")
    wait_for(lambda: SETTLED in h.ai(), "the question to be settled", WAIT_S)
    _quiet_again(h, 0)
    for letter in ("y", "Escape"):
        seen = h.ai().count(QUIET)
        xwpe.key("alt+a", delay=0.5)
        xwpe.key(letter, delay=0.5)
        _quiet_again(h, seen)
        assert not h.made("ONE"), "Alt-A %s wrote the file" % letter
        assert "agent done" not in h.ai(), "Alt-A %s refused the write:\n%s" % (letter, h.ai()[-800:])
    xwpe.key_now("y")
    wait_for(lambda: h.made("ONE"), "the write after y alone", WAIT_S)
