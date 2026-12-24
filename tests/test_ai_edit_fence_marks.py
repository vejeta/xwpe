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
                         [("~~~", "~~~"), ("~~~python", "~~~"), ("~~~~python", "~~~~"), ("~~~~", "~~~~~"),
                          ("```", "```"), ("```python", "```")],
                         ids=["tildes", "tildes-language", "four-tildes-language", "longer-close", "ticks",
                              "ticks-language"])
def test_the_fence_lines_are_not_code(tmp_path, opening, closing):
    reply = "Here it is:\n\n%s\nONE\n%s\nDone.\n" % (opening, closing)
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
def test_a_closing_run_indented_as_code_does_not_close(tmp_path):
    reply = "~~~\nONE\n    ~~~\nstray\n~~~\n"
    want = "head\nONE\n    ~~~\nstray\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "a run indented by four blanks closed the fence"


RST_SEED = "Title\n~~~~~\nbody\ntail\n"


def _run_rst(tmp_path, seed, first, reply, want):
    with WpeSession(str(tmp_path), seed, filename="t.rst", env_extra=_env(tmp_path, reply), wait=1.5) as s:
        _mark_lines(s, first, 1)
        out = _edit_and_accept(s, want)
        assert s.alive()
    return out


# @scenario SC-ai-edit-71
def test_a_reply_that_adds_a_heading_underlined_with_tildes_keeps_it(tmp_path):
    """The file has no such heading: the underline right under the title is the title's, not a fence."""
    want = "Intro\nPart\n~~~~\nbody2\ntail\n"
    out = _run_rst(tmp_path, "Intro\nbody\ntail\n", 2, "Part\n~~~~\nbody2\n", want)
    assert out == want, "the heading's title or underline was taken for a fence"


# @scenario SC-ai-edit-71
def test_a_reply_in_backticks_for_a_file_with_such_a_heading_has_no_fence_lines(tmp_path):
    want = "Title\n~~~~~\nnew body\ntail\n"
    out = _run_rst(tmp_path, RST_SEED, 3, "```rst\nnew body\n```\n", want)
    assert out == want, "a fence line went into the file"


# @scenario SC-ai-edit-71
def test_a_reply_in_tildes_that_holds_such_a_heading_keeps_the_heading(tmp_path):
    """The wrapper is longer than the underline, so the underline does not close it."""
    want = "head\nPart\n~~~~\nbody2\ntail\n"
    out = _run_rst(tmp_path, "head\nbody\ntail\n", 2, "~~~~~~\nPart\n~~~~\nbody2\n~~~~~~\n", want)
    assert out == want, "the heading closed the fence or was lost"


# @scenario SC-ai-edit-71
@pytest.mark.parametrize("indent", ["    ", "\t"], ids=["blanks", "tab"])
def test_a_backtick_fence_in_a_list_item_closes_where_it_was_indented(tmp_path, indent):
    reply = "1. Here:\n\n%s```c\nONE\n%s```\n\nDone.\n" % (indent, indent)
    want = "head\nONE\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "the closing line or the words after it went into the file"


# @scenario SC-ai-edit-71
def test_a_reply_that_adds_a_heading_with_a_line_of_tildes_above_and_under_keeps_it(tmp_path):
    reply = "~~~~~\nTitle\n~~~~~\n\nnew text\n"
    want = "head\n~~~~~\nTitle\n~~~~~\n\nnew text\ntail\n"
    out = _run_rst(tmp_path, "head\nbody\ntail\n", 2, reply, want)
    assert out == want, "the heading was taken for a fenced block"


# @scenario SC-ai-edit-71
def test_a_shorter_run_of_tildes_does_not_close_a_longer_one(tmp_path):
    reply = "~~~~\nONE\n~~~\nstray\n~~~~\n"
    want = "head\nONE\n~~~\nstray\ntail\n"
    out = _run(tmp_path, reply, want)
    assert out == want, "a shorter run closed the fence"
