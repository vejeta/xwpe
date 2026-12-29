"""A build counts, and jumps to, the rows it wrote itself.

Messages also holds what the assistant's review wrote there ("n.txt:1: [AI]
new file"), and those rows have the shape of a compiler's.  A build that only
links keeps them above its own lines: its count and its first error must come
from its own lines alone.
"""
import re

from test_ai_changeset import ORIG, _git_repo, _review_missing, _wait_review
from wpe_driver import ALT, WpeSession, wait_screen

F9 = "\033[20~"
LINK_FAILS = "int gone(void);\nint main(void){return gone();}\n"
BUILD_S = 60


def _env(tmp_path):
    reply = ("TOOL write_file %s\nhello\n@@END" % (tmp_path / "n.txt")
             + "@@TURN@@DONE wrote it")
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto"}


def _keep_a_review(s):
    s.key(ALT.AI)
    s.key("g")
    s.key("write it")
    s.key("\r", delay=2.0)
    assert _wait_review(s), _review_missing(s)
    s.key("a", delay=1.5)


def _count_row(s, words):
    seen = wait_screen(s, words, BUILD_S)
    assert seen, "no %r:\n%s" % (words, "\n".join(s.display(drain=0)))


def test_a_link_after_a_review_counts_no_row_of_the_review(tmp_path):
    _git_repo(tmp_path)
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        s.key(F9, delay=1.0)
        _count_row(s, "0 errors, 0 warnings")
        _keep_a_review(s)
        (tmp_path / "t.e").unlink()          # the object is current: F9 links only
        s.key(F9, delay=1.0)
        _count_row(s, "Success")
        _count_row(s, "warnings")
        shown = "\n".join(s.display(drain=0))
    assert "0 errors, 0 warnings" in shown, shown


def test_a_failed_link_after_a_review_does_not_go_to_the_review_row(tmp_path):
    _git_repo(tmp_path)
    with WpeSession(str(tmp_path), LINK_FAILS, env_extra=_env(tmp_path)) as s:
        s.key(F9, delay=1.0)
        _count_row(s, "warnings")
        _keep_a_review(s)
        s.key(F9, delay=3.0)                 # the object is current: F9 links only
        _count_row(s, "warnings")
        shown = "\n".join(s.display())
    # a window's title stands in its frame; the pane may well name the file in its text
    assert not re.search("[q─═] n[.]txt [q─═]", shown), "the build went to the review's row:\n" + shown


def test_a_real_error_after_a_review_is_counted_once(tmp_path):
    _git_repo(tmp_path)
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        _keep_a_review(s)
        (tmp_path / "t.c").write_text("int main(void){return nothing;}\n")
        s.key(F9, delay=1.0)
        _count_row(s, "warnings")
        shown = "\n".join(s.display())
    assert "1 error, 0 warnings" in shown, shown
