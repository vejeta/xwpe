"""An Edit of a marked block that ends in empty lines keeps those lines.

The reply of a block is whole lines, each ended by a line break; the splice puts
one break after it and drops the one the reply ended with.  It used to drop every
break at the end of the reply, so a block of "one" and two empty lines came back
as "one" and the empty lines were gone from the file.  The bytes on disk after the
reply is accepted and the file saved are the seed with the first line changed,
whatever the block's place in the file (start, middle, end) and however many empty
lines end it (one or three).
"""
import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_trace
from test_ai_edit_wrapped_lines import _edit_and_accept, _goto_line, CTRL_K

pytestmark = requires("enable-ai")

DOWN = "\033[B"


def _env(tmp_path, reply):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "e.trace")}


def _lines(where, blanks):
    block = ["one"] + [""] * blanks
    head = {"start": [], "middle": ["head1", "head2"], "end": ["head1", "head2"]}[where]
    tail = {"start": ["tail1", "tail2"], "middle": ["tail1", "tail2"], "end": []}[where]
    return head, block, tail


# @scenario SC-ai-edit-71
@pytest.mark.parametrize("blanks", [1, 3])
@pytest.mark.parametrize("where", ["start", "middle", "end"])
def test_a_block_that_ends_in_empty_lines_keeps_them(tmp_path, where, blanks):
    head, block, tail = _lines(where, blanks)
    seed = "".join(l + "\n" for l in head + block + tail)
    reply = "ONE\n" + "\n" * blanks
    want = "".join(l + "\n" for l in head + ["ONE"] + [""] * blanks + tail)
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, reply), wait=1.5) as s:
        _goto_line(s, len(head) + 1)
        s.key(CTRL_K, "b", delay=0.2)
        s.key(DOWN * len(block), delay=0.3)               # column 0 of the line after the block: it is not in it
        s.key(CTRL_K, "k", delay=0.2)
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the block's empty lines were lost or doubled"


def _mark_lines(s, first, count):
    """Mark @count lines from line @first (column 0 of the line after is the end, and is not in the block)."""
    _goto_line(s, first)
    s.key(CTRL_K, "b", delay=0.2)
    s.key(DOWN * count, delay=0.3)
    s.key(CTRL_K, "k", delay=0.2)


# @scenario SC-ai-edit-71
@pytest.mark.parametrize("blanks", [1, 3])
def test_a_block_of_only_empty_lines_with_a_reply_of_text_is_replaced(tmp_path, blanks):
    """Empty lines marked and the reply is "NEW": the lines are replaced by it, not given back after it."""
    seed = "head1\nhead2\n" + "\n" * blanks + "tail1\ntail2\n"
    want = "head1\nhead2\nNEW\ntail1\ntail2\n"
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, "NEW\n"), wait=1.5) as s:
        _mark_lines(s, 3, blanks)
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the empty lines were kept beside the reply"


# @scenario SC-ai-edit-71
# @scenario SC-ai-edit-71
@pytest.mark.parametrize("blanks", [1, 3])
def test_a_block_of_only_empty_lines_with_an_empty_reply_is_no_change(tmp_path, blanks):
    """Empty lines marked and the reply is as empty: nothing is proposed and the file is as it was."""
    seed = "head1\nhead2\n" + "\n" * blanks + "tail1\ntail2\n"
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, "\n" * blanks), wait=1.5) as s:
        _mark_lines(s, 3, blanks)
        s.key(ALT.AI)
        s.key("e")
        s._drain(0.5)
        s.key("change it")
        s.key("\r", delay=0.8)
        assert wait_trace(s, str(tmp_path / "e.trace"), "edit no-change"), (tmp_path / "e.trace").read_text()
        assert s.alive()


# @scenario SC-ai-edit-71
def test_a_block_that_ends_in_a_line_of_blanks_keeps_it(tmp_path):
    """The reply is read with its blanks trimmed; the block's last line of blanks stays."""
    seed = "head1\none\n  \ntail1\n"
    want = "head1\nONE\n  \ntail1\n"
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, "ONE\n"), wait=1.5) as s:
        _mark_lines(s, 2, 2)
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the block's line of blanks was lost"


# @scenario SC-ai-edit-71
def test_a_block_that_begins_with_an_empty_line_keeps_it(tmp_path):
    """The block's first line is empty and the reply starts at its text: the empty line stays."""
    seed = "head1\n\none\ntail1\n"
    want = "head1\n\nONE\ntail1\n"
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, "ONE\n"), wait=1.5) as s:
        _mark_lines(s, 2, 2)
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the block's first empty line was lost"


# @scenario SC-ai-edit-71
def test_a_whole_file_edit_keeps_the_empty_lines_the_file_ends_in(tmp_path):
    """Nothing marked: a file that ends in three empty lines is still ended by them after the edit."""
    seed = "one\n\n\n\n"
    want = "ONE\n\n\n\n"
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, "ONE\n"), wait=1.5) as s:
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the file's end was lost"
