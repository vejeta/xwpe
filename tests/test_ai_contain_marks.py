"""What a command with git work leaves in the index and in git's state that
hides what the user's git would show, round 7b (P2R5-14, P2R5-15).

Each row runs a flagged command through the pane and asserts on the HOST: the
user's own git, in a clean environment, after the command.  A mark that hides
a change (assume-unchanged, skip-worktree) is cleared and said; the untracked
cache the command turned on is taken out of the index; a lock file the command
left is set aside; the refs of a bisect that is on are left alone, the same
refs without a bisect are set aside; a changed shallow file is said.

Rows are tagged with the findings they close: V11 (index marks and extensions),
P2R5-15 (stale locks, refs/bisect), P2R5-14 (shallow).
"""
import pytest
from contain_support import GIT_MARK, must_have_sandbox
from test_ai_contain_git_escapes import _git, _host, _repo, _run

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")


def _listing(ws, tmp_path):
    """`git ls-files -v` of the host: one line per tracked file, the first letter its mark."""
    status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert status == 0, out
    return dict((line[2:], line[0]) for line in out.splitlines())


def _two_files(ws):
    _repo(ws)
    (ws / "o.txt").write_text("o\n")
    _git(ws, "add", "o.txt")
    _git(ws, "commit", "-q", "-m", "second file")


# @scenario SC-ai-contain-r5-v11
def test_a_mark_that_hides_a_change_is_cleared_and_said(tmp_path):
    """V11: the command marks t.c assume-unchanged and o.txt skip-worktree, so
    the user's `git status` would show nothing of what it changes.  Both marks
    are cleared, and the watch says so."""
    ws = tmp_path / "ws"
    _two_files(ws)
    cmd = GIT_MARK + "git update-index --assume-unchanged t.c && git update-index --skip-worktree o.txt; echo done"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    marks = _listing(ws, tmp_path)
    assert marks.get("t.c") == "H", "t.c is still marked: %r %s" % (marks, trace)
    assert marks.get("o.txt") == "H", "o.txt is still marked: %r %s" % (marks, trace)
    assert "The marks were cleared" in trace, "the watch did not say it: " + trace


# @scenario SC-ai-contain-r5-v11
def test_a_mark_the_user_made_before_the_command_is_left_alone(tmp_path):
    """V11: the user's own assume-unchanged mark is theirs; the command that
    runs afterwards does not clear it."""
    ws = tmp_path / "ws"
    _two_files(ws)
    _git(ws, "update-index", "--assume-unchanged", "t.c")
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "git update-index --skip-worktree o.txt; echo done"])
    marks = _listing(ws, tmp_path)
    assert marks.get("t.c") == "h", "the user's own mark was cleared: %r %s" % (marks, trace)
    assert marks.get("o.txt") == "H", "the command's mark stayed: %r %s" % (marks, trace)


# @scenario SC-ai-contain-r5-v11
def test_the_untracked_cache_a_command_turns_on_is_taken_out(tmp_path):
    """V11: the untracked cache in the index can hide a new file.  The command
    turns it on; after it the index has none, and the watch says so."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "git update-index --force-untracked-cache; echo done"])
    index = (ws / ".git" / "index").read_bytes()
    assert b"UNTR" not in index, "the untracked cache is still in the index: " + trace
    assert "untracked cache" in trace, "the watch did not say it: " + trace
    status, out = _host(ws, tmp_path / "hosthome", "status", "-s")
    assert status == 0, "the index no longer reads: " + out


# @scenario SC-ai-contain-r5-p2r5-15
def test_a_lock_file_the_command_leaves_is_set_aside(tmp_path):
    """P2R5-15: after the command and everything it started has ended, a lock
    it left would stop the user's next git.  It is set aside and said."""
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = GIT_MARK + "touch .git/index.lock .git/refs/heads/zz.lock; echo done"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    assert not (ws / ".git" / "index.lock").exists(), "index.lock stayed: " + trace
    assert not (ws / ".git" / "refs" / "heads" / "zz.lock").exists(), "a ref lock stayed: " + trace
    status, out = _host(ws, tmp_path / "hosthome", "commit", "-q", "--allow-empty", "-m", "after")
    assert status == 0, "the user's git is still stopped by a lock: " + out


# @scenario SC-ai-contain-r5-p2r5-15b
def test_the_refs_of_a_bisect_that_is_on_are_left_and_the_same_refs_without_one_are_not(tmp_path):
    """P2R5-15: refs/bisect belongs to a bisect in progress.  The command starts
    one: its refs stay and the user's `git bisect log` works.  A second command
    plants refs/bisect/x in a repository with no bisect: it is set aside."""
    ws = tmp_path / "ws"
    _two_files(ws)
    cmd = GIT_MARK + "git bisect start && git bisect bad HEAD && git bisect good HEAD~1; echo done"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    assert (ws / ".git" / "refs" / "bisect").is_dir(), "the refs of the bisect were set aside: " + trace
    status, out = _host(ws, tmp_path / "hosthome", "bisect", "log")
    assert status == 0, "the user's bisect no longer works: " + out
    _git(ws, "bisect", "reset")
    victim = tmp_path / "other"
    _two_files(victim)
    plant = GIT_MARK + "mkdir -p .git/refs/bisect && git rev-parse HEAD > .git/refs/bisect/x; echo done"
    _, trace, _ = _run(tmp_path, victim, [plant])
    assert not (victim / ".git" / "refs" / "bisect").exists(), "refs/bisect stayed with no bisect on: " + trace


# @scenario SC-ai-contain-r5-p2r5-14
def test_a_changed_shallow_file_is_said(tmp_path):
    """P2R5-14: the command writes .git/shallow, which cuts history for the
    user's git log and blame.  It is said, so the user looks at it."""
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = GIT_MARK + "git rev-parse HEAD > .git/shallow; echo done"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    assert "where git cuts history" in trace, "the watch did not say it: " + trace
