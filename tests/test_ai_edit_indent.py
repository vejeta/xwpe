"""An Edit of a block keeps the indentation of the block's first line, and the blanks that end its last line.

A model that gives back a block often drops the blanks that begin its first line, and the reply used to be
trimmed before the text it replaced was looked at, so "    ONE" became "ONE" and a Python block no longer
parsed.  The first line keeps the indentation it had when the reply gives the same block with its other lines
where they were; an indentation the model changed on purpose (it moved the other lines too, or it wrote its
own in a code fence) is the model's.  The blanks at the end of the block's last line come back only when the
reply's last line is that line.  Every row reads the bytes on disk after the reply is accepted and saved.
"""
import pytest
from build_config import requires
from test_ai_edit_wrapped_lines import _edit_and_accept
from test_ai_edit_block_blanks import _env, _mark_lines
from wpe_driver import WpeSession

pytestmark = requires("enable-ai")

FENCE = "```"


def _run(tmp_path, seed, first, count, reply, want):
    with WpeSession(str(tmp_path), seed, env_extra=_env(tmp_path, reply), wait=1.5) as s:
        _mark_lines(s, first, count)
        out = _edit_and_accept(s, want)
        assert s.alive()
    return out


# @scenario SC-ai-edit-71
@pytest.mark.parametrize("indent", ["    ", "        ", "\t"], ids=["4-blanks", "8-blanks", "tab"])
def test_the_first_line_keeps_its_indentation(tmp_path, indent):
    seed = "head\n%sone\n%stwo\ntail\n" % (indent, indent)
    want = "head\n%sONE\n%stwo\ntail\n" % (indent, indent)
    out = _run(tmp_path, seed, 2, 2, "ONE\n%stwo\n" % indent, want)
    assert out == want, "the indentation of the block's first line was lost"


# @scenario SC-ai-edit-71
def test_a_first_line_moved_out_in_a_fence_is_moved_out(tmp_path):
    """The user asked for the first line to be the `else:` of the line above: in a fence the reply is exact."""
    seed = "if a:\n    b()\n    c()\nx()\n"
    want = "if a:\n    b()\nelse:\nx()\n"
    out = _run(tmp_path, seed, 3, 1, "%spython\nelse:\n%s\n" % (FENCE, FENCE), want)
    assert out == want, "the indentation the model wrote in a fence was put back"


# @scenario SC-ai-edit-71
def test_the_same_reply_without_a_fence_gets_the_first_indentation_back(tmp_path):
    """Without a fence the reply's first blanks are lost in the trimming, so the line keeps its own."""
    seed = "if a:\n    b()\n    c()\nx()\n"
    want = "if a:\n    b()\n    else:\nx()\n"
    out = _run(tmp_path, seed, 3, 1, "else:\n", want)
    assert out == want, "the first line lost its indentation"


# @scenario SC-ai-edit-71
def test_a_makefile_recipe_keeps_its_tab(tmp_path):
    seed = "all:\n\t$(CC) -o x x.c\n\t@echo done\nclean:\n"
    want = "all:\n\t$(CC) -g -o x x.c\n\t@echo done\nclean:\n"
    out = _run(tmp_path, seed, 2, 2, "$(CC) -g -o x x.c\n\t@echo done\n", want)
    assert out == want, "the recipe's tab was lost"


# @scenario SC-ai-edit-71
def test_a_block_of_one_line_keeps_its_indentation(tmp_path):
    seed = "def f():\n    return 1\nx = 1\n"
    want = "def f():\n    return 2\nx = 1\n"
    out = _run(tmp_path, seed, 2, 1, "return 2\n", want)
    assert out == want, "the one line lost its indentation"


# @scenario SC-ai-edit-71
def test_an_indentation_the_model_moved_with_the_other_lines_is_the_models(tmp_path):
    seed = "head\n    one\n    two\ntail\n"
    want = "head\nONE\ntwo\ntail\n"
    out = _run(tmp_path, seed, 2, 2, "ONE\ntwo\n", want)
    assert out == want, "the model's own indentation was overridden"


# @scenario SC-ai-edit-71
def test_an_indentation_the_model_wrote_in_a_fence_is_the_models(tmp_path):
    seed = "head\n    one\n    two\ntail\n"
    want = "head\n  ONE\n    two\ntail\n"
    out = _run(tmp_path, seed, 2, 2, "%spython\n  ONE\n    two\n%s\n" % (FENCE, FENCE), want)
    assert out == want, "the indentation the model wrote was overridden"


# @scenario SC-ai-edit-71
def test_the_blanks_ending_the_last_line_come_back_with_that_line(tmp_path):
    seed = "head\none\ntwo  \ntail\n"
    want = "head\nONE\ntwo  \ntail\n"
    out = _run(tmp_path, seed, 2, 2, "ONE\ntwo\n", want)
    assert out == want, "the blanks that ended the last line were lost"


# @scenario SC-ai-edit-71
def test_the_blanks_ending_the_last_line_stay_off_a_line_that_changed(tmp_path):
    seed = "head\none\ntwo  \ntail\n"
    want = "head\none\nTWO;\ntail\n"
    out = _run(tmp_path, seed, 2, 2, "one\nTWO;\n", want)
    assert out == want, "the blanks were put on a line that is not the one they ended"


# @scenario SC-ai-edit-71
def test_the_blanks_ending_the_last_line_stay_off_the_line_that_now_ends_the_block(tmp_path):
    seed = "head\none\ntwo  \ntail\n"
    want = "head\none\ntail\n"
    out = _run(tmp_path, seed, 2, 2, "one\n", want)
    assert out == want, "the blanks of a removed line were put on the line before it"
