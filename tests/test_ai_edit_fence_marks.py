"""An Edit reply fenced with tildes is cleaned like one fenced with backticks.

A reply may wrap its code in a fence of three or more tildes, with or without a language word, and the code
fence of the other mark inside it is the code's own text: only a run of the same mark, at least as long as the
opening one, closes a fence (as CommonMark has it).  The fence lines used to go into the proposal as code.  The
tool-call judge and the Edit's cleaner read a fence through one function.  Every row reads the bytes on disk.
"""
import pytest
from build_config import requires
from test_ai_edit_block_blanks import _env, _mark_lines
from test_ai_edit_wrapped_lines import _edit_and_accept
from wpe_driver import WpeSession

pytestmark = requires("enable-ai")

SEED = "head\none\ntail\n"


def _run(tmp_path, reply, want):
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply), wait=1.5) as s:
        _mark_lines(s, 2, 1)
        out = _edit_and_accept(s, want)
        assert s.alive()
    return out


# @scenario SC-ai-edit-71
@pytest.mark.parametrize("opening,closing",
                         [("~~~", "~~~"), ("~~~python", "~~~"), ("~~~~", "~~~~"), ("~~~~", "~~~~~"),
                          ("```", "```"), ("```python", "```")],
                         ids=["tildes", "tildes-language", "four-tildes", "longer-close", "ticks", "ticks-language"])
def test_the_fence_lines_are_not_code(tmp_path, opening, closing):
    reply = "Here it is:\n%s\nONE\n%s\nDone.\n" % (opening, closing)
    want = "head\nONE\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "a fence line went into the file"


# @scenario SC-ai-edit-71
def test_a_backtick_fence_inside_a_tilde_fence_is_the_codes_own_text(tmp_path):
    reply = "~~~\nONE\n```\nstray\n```\n~~~\n"
    want = "head\nONE\n```\nstray\n```\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "the inner fence closed the outer one"


# @scenario SC-ai-edit-71
def test_a_tilde_fence_inside_a_backtick_fence_is_the_codes_own_text(tmp_path):
    reply = "```\nONE\n~~~\nstray\n~~~\n```\n"
    want = "head\nONE\n~~~\nstray\n~~~\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "the inner fence closed the outer one"


# @scenario SC-ai-edit-71
def test_a_shorter_run_of_tildes_does_not_close_a_longer_one(tmp_path):
    reply = "~~~~\nONE\n~~~\nstray\n~~~~\n"
    want = "head\nONE\n~~~\nstray\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "a shorter run closed the fence"
