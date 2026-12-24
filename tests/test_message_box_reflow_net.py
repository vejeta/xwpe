"""A question that opened by itself waits for a quiet second again after the screen changed size.

The Yes/No box that comes up when a reply arrives late takes a plain key only after a second with no key.  A new
screen size builds its words and buttons again, so a key typed just after the new box is drawn answers
nothing, as a key typed as the box opened answers nothing.
"""
import pytest

import gui_owner
from build_config import requires
from test_message_box_net import (ESC, ORIG3, QUESTION, REVIEW, SILENCE_S, WAIT_WORDS, _env,
                                  _open_the_late_box)
from wpe_driver import WpeSession, wait_screen, wait_trace

pytestmark = requires("enable-ai")


# @scenario SC-ai-edit-72
@pytest.mark.parametrize("size", [(60, 15), (40, 12)], ids=["60x15", "40x12"])
def test_a_key_typed_just_after_the_late_box_was_built_again_answers_nothing(tmp_path, size):
    with WpeSession(str(tmp_path), ORIG3, env_extra=_env(tmp_path), filename="t.c") as s:
        _open_the_late_box(s)
        gui_owner.hold_for(SILENCE_S, "a second in which no key is typed")   # the box would take a letter now
        s.resize(*size, delay=0.1)
        s.key("y", delay=0.3)
        disp = "\n".join(s.display())
        assert QUESTION in disp and REVIEW not in disp, "the key answered the box built again:\n" + disp
        assert wait_screen(s, WAIT_WORDS) or QUESTION in "\n".join(s.display())
        s.key(ESC, delay=0.8)
        assert wait_trace(s, tmp_path / "e.trace", "edit reply declined", 12)
        assert s.alive()
