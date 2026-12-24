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
from wpe_driver import WpeSession, ALT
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
