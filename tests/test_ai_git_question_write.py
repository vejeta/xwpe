"""AI assistant -- a git question that got no answer never lets a write of the review go on as if it had one.

`r` (restore), `c` (commit) and the apply of a hook's change write to the user's files or to the user's
branch.  When the sandbox that holds git would not start, or git ran and gave neither answer, to a question
such a key depends on, nothing is written on a guess and the pane says which of the two it was, never worded
as something the user did (a filter, a change not committed, a branch that moved).

The test seam rows git-refused and git-unanswered (tests/git_questions.py holds the question numbers) make one
question end that way.  Each row asserts the bytes on the disk or the branch, and the words in the trace.
"""
import os

import pytest
from host_tools import needs
from wpe_driver import WpeSession, wait_trace
import gui_owner
from gui_owner import REVERT_ALL_DONE
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _host, _repo
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import RUN_EDIT, _env, _open_review, _press_c, _screen, _session, _end_of_commit
from test_ai_contain_d185_box import _wait_box
from test_ai_contain_d185_box_fixes import UNLISTED_HOOK, _each_yes_all
from git_questions import refused, sandbox_refused, unanswered

pytestmark = [
    requires("enable-ai"),
    needs("git"),
    needs("fact:namespaces"),
]

NOT_ANSWERED = "git did not answer"
SANDBOX_REFUSED = "the sandbox that holds git could not be started on this system"
NOTHING_WRITTEN = "Nothing was written."
QUESTION_LINE = "git question "


def _squeezed(text):
    """The screen text with its borders and line breaks gone, so a sentence the pane wrapped reads whole."""
    return " ".join(text.replace("│", " ").split())


def _restore_with(tmp_path, ws, command, more):
    """Run @command in @ws, press r in the review, wait for the end of the revert; the trace."""
    env, trace = _env(tmp_path, command, more)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        s.key("r", delay=1.5)
        assert wait_trace(s, trace, REVERT_ALL_DONE, 30), "the revert never ended:\n" + _trace_text(trace)[-600:]
        s._drain(1.0)
    return _trace_text(trace)


# @scenario SC-ai-git-question-write-11
def test_a_restore_whose_link_question_got_no_answer_writes_nothing(tmp_path):
    """git-unanswered:link on `r` over a file that is a link in the checkpoint: the name keeps what the run made.

    Red on the tree before this pass: the question read as "not a link", the file's own restore went on, and
    git's copy of the link (its target text) was written as the file's content.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    os.symlink("t.c", ws / "l.c")
    _git(ws, "add", "l.c")
    _git(ws, "commit", "-q", "-m", "link")
    trace = _restore_with(tmp_path, ws, "rm l.c && printf 'x\\n' > l.c && echo ok", unanswered("link"))
    assert not os.path.islink(ws / "l.c") and (ws / "l.c").read_text() == "x\n", \
        "the name was written to after a question that got no answer:\n" + trace[-600:]
    assert NOT_ANSWERED + ". " + NOTHING_WRITTEN in trace, trace[-800:]
    assert any("reply=unanswered" in l and (QUESTION_LINE + "link ") in l for l in trace.splitlines()), trace[-800:]


# @scenario SC-ai-git-question-write-11
def test_a_restore_whose_link_question_the_sandbox_refused_writes_nothing_and_says_so(tmp_path):
    """git-refused:link on `r`: nothing is written and the sentence names the sandbox, not "the command failed".

    Red on the tree before this pass: the reason was "the command failed (status 69)", and the file was
    written from git's copy of the link.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    os.symlink("t.c", ws / "l.c")
    _git(ws, "add", "l.c")
    _git(ws, "commit", "-q", "-m", "link")
    trace = _restore_with(tmp_path, ws, "rm l.c && printf 'x\\n' > l.c && echo ok", refused("link"))
    assert (ws / "l.c").read_text() == "x\n" and not os.path.islink(ws / "l.c"), trace[-600:]
    assert SANDBOX_REFUSED + ". " + NOTHING_WRITTEN in trace, trace[-800:]
    assert "status 69" not in trace, trace[-800:]


# @scenario SC-ai-git-question-write-12
def test_a_restore_whose_filter_question_got_no_answer_writes_nothing(tmp_path):
    """git-unanswered:filter on `r` of a file with `text eol=crlf`: the file is not written and not called raw.

    Red on the tree before this pass: the unanswered question read as "a filter is named", the stored bytes
    were written with LF line ends and "restored ... as git stores it" was said for a file with no filter.
    The same question answered (a real filter named) still restores raw: tests/test_ai_contain_d185.py.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.txt text eol=crlf\n")
    (ws / "e.txt").write_bytes(b"one\r\ntwo\r\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "crlf")
    trace = _restore_with(tmp_path, ws, "printf 'changed\\n' > e.txt && echo ok", unanswered("filter"))
    assert (ws / "e.txt").read_bytes() == b"changed\n", \
        "e.txt was written after a question that got no answer:\n" + trace[-600:]
    assert NOT_ANSWERED + ". " + NOTHING_WRITTEN in trace, trace[-800:]
    assert "as git stores it" not in trace, "a file with no filter was called restored raw:\n" + trace[-600:]


# @scenario SC-ai-git-question-write-13
def test_c_with_the_signing_answer_unread_commits_unsigned_as_it_always_did(tmp_path):
    """GUARD of today's behaviour, not a fix: git-unanswered:signing on `c` in a repository that signs.

    The commit is made, with no signature, and the trace names the unread question.  Whether `c` should
    refuse instead is decided elsewhere; this row makes that change a one-line, row-guarded one, because a
    commit that tries to sign here fails (the stand-in signer ends 1).  Green before and after this pass.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "commit.gpgsign", "true")
    _git(ws, "config", "gpg.program", "false")
    before = _head(ws, tmp_path)

    def commit(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)

    _, trace = _session(tmp_path, ws, RUN_EDIT, commit, more=unanswered("signing"))
    after = _head(ws, tmp_path)
    assert after != before, "no commit was made:\n" + trace[-800:]
    commit_text = _host(ws, tmp_path / "hosthome", "cat-file", "-p", "HEAD")[1]
    assert "gpgsig" not in commit_text, commit_text
    assert any("reply=unanswered" in l and (QUESTION_LINE + "signing ") in l for l in trace.splitlines()), trace[-800:]


# @scenario SC-ai-git-question-write-14
def test_c_with_the_sandbox_refusing_where_the_branch_stands_says_so_and_commits_nothing(tmp_path):
    """git-refused:where@2 on `c`: the review's own question answered, the one at `c` was refused.

    Red on the tree before this pass: "your branch moved since the review" for a branch that did not move.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)

    def commit(s, trace):
        _press_c(s)
        s._drain(2.0)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, commit, more=refused("where", start=2))
    assert _head(ws, tmp_path) == before, "a commit was made:\n" + trace[-800:]
    assert "not committed: " + SANDBOX_REFUSED in trace, trace[-800:]
    assert "branch moved" not in trace and "branch moved" not in shown, trace[-800:]


# @scenario SC-ai-git-question-write-14
def test_c_with_git_not_answering_where_the_branch_stands_says_so_and_commits_nothing(tmp_path):
    """git-unanswered:where@2 on `c`: "git did not answer", never "your branch moved"."""
    ws = tmp_path / "ws"
    _repo(ws)
    before = _head(ws, tmp_path)

    def commit(s, trace):
        _press_c(s)
        s._drain(2.0)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, commit, more=unanswered("where", start=2))
    assert _head(ws, tmp_path) == before, "a commit was made:\n" + trace[-800:]
    assert "not committed: " + NOT_ANSWERED in trace, trace[-800:]
    assert "branch moved" not in trace and "branch moved" not in shown, trace[-800:]


# @scenario SC-ai-git-question-write-15
def test_an_apply_whose_clean_question_got_no_answer_says_git_did_not_answer(tmp_path):
    """git-unanswered:clean on the apply of a hook's change to a file the review did not list.

    The unlisted file is not overwritten, and the reason is that git did not answer.  Red on the tree before
    this pass: "it has changes you have not committed" for a file that holds what HEAD holds.
    """
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": UNLISTED_HOOK})
    before = _head(ws, tmp_path)
    env, trace = _env(tmp_path, RUN_EDIT, unanswered("clean"))
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _wait_box(s, trace)
        _each_yes_all(s, trace, 2)
        shown = _squeezed(_screen(s))
    assert (ws / "u.c").read_text() == "int u;\n", "the unlisted file was overwritten:\n" + _trace_text(trace)[-600:]
    assert _head(ws, tmp_path) == before, "a commit was made though the apply was refused:\n" + _trace_text(trace)[-600:]
    assert "u.c cannot be applied: " + NOT_ANSWERED in shown, shown[-800:]
    assert "have not committed" not in shown, shown[-800:]


COMMIT_END_LINE = "changeset commit end"


def _refused_lines(trace, question=None):
    """The trace lines that say a start of @question (any question when None) was refused by the sandbox."""
    prefix = QUESTION_LINE + ((question + " ") if question else "")
    return [l for l in trace.splitlines() if prefix in l and "reply=refused" in l]


def _a_start_after_commit_end(tmp_path):
    """The first start the trace at tmp_path/trace.txt says came after the end
    of the commit, or None: the owner reads the start lines."""
    return gui_owner.first_start_after(tmp_path / "trace.txt", COMMIT_END_LINE)


def _commit_then_rebuilt_review(tmp_path, more):
    """Press `c` in a review with @more armed and wait for the review that is rebuilt after it; the trace."""
    ws = tmp_path / "ws"
    _repo(ws)

    def commit(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)
        s._drain(3.0)

    return _session(tmp_path, ws, RUN_EDIT, commit, more=more)[1]


# @scenario SC-ai-git-question-write-16
def test_a_refused_commit_start_does_not_refuse_the_reads_that_follow(tmp_path):
    """git-sandbox-refused:commit on `c`: the review rebuilt after it still starts its reads.

    The sandbox refusing the commit's plan is no news of the read plan.  Red when one latch refuses every
    later start of the run: the rebuilt review's questions then end as refused without a start.
    """
    trace = _commit_then_rebuilt_review(tmp_path, sandbox_refused("commit"))
    assert len(_refused_lines(trace, "commit")) == 1, "the commit's start was not refused:\n" + trace[-800:]
    assert not _refused_lines(trace, "where"), trace[-800:]
    assert _a_start_after_commit_end(tmp_path) is not None, \
        "no read was started after the refusal:\n" + trace[-800:]
    others = [l for l in _refused_lines(trace) if (QUESTION_LINE + "commit ") not in l]
    assert not others, "a read was refused for the commit's refusal:\n" + "\n".join(others)


# @scenario SC-ai-git-question-write-16
def test_a_second_start_of_the_side_the_sandbox_refused_is_not_started(tmp_path):
    """git-sandbox-refused:where@2 on `c`: the reads of the same side that follow are refused without a start.

    The refusal is remembered for the read plan as a real one is.  A git-refused row at the same place
    leaves every later read to start (the row above), so only a row that sets the latch shows the latch.
    """
    trace = _commit_then_rebuilt_review(tmp_path, sandbox_refused("where", start=2))
    assert _refused_lines(trace, "where"), "the question was not refused:\n" + trace[-800:]
    others = [l for l in _refused_lines(trace) if (QUESTION_LINE + "where ") not in l]
    assert others, "a later start of the refused side was made:\n" + trace[-800:]
