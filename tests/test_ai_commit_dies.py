"""A git that dies at a step of the commit never leaves the user's index staged.

The review's commit is one shell line (we_ai_ws.c, WS_COMMIT_FMT) that writes the listed files into the
user's real index and then moves the branch.  Whatever happens to git or to the line between the two (git
answers 127, git is killed, the shell is killed, the disk is full), the user must find HEAD where it was and
an index that holds what HEAD holds: a commit that was not made leaves nothing staged.

The git of the row is a stand-in first on PATH that runs the real one, except at the named step of the line
in the user's real repository, where it exits 127 or kills the shell that runs the line.
"""
import os
import subprocess

import pytest

import host_git
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, pane_text_with_history, wait_box_keys, wait_trace, wait_until
from gui_owner import REVIEW_SETTLED
from test_ai_changeset import ORIG, T_NEW, _git_repo

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

STUB = """#!/bin/sh
# The real git, except at one step of the commit line in the user's own repository.
case "$GIT_DIR" in
  "%(gitdir)s")
    for a in "$@"; do
      if [ "$a" = "%(marker)s" ]; then
        case "%(how)s" in
          exit127) echo "git: died" >&2; exit 127 ;;
          kill) kill -9 $PPID; exit 137 ;;
          after-kill) /usr/bin/git "$@"; kill -9 $PPID; exit 137 ;;
          after-kill-self) /usr/bin/git "$@"; kill -9 $$ ;;
          after-lock-dir) /usr/bin/git "$@"; rc=$?; rm -f "$GIT_DIR/index.lock"; mkdir "$GIT_DIR/index.lock"; exit $rc ;;
        esac
      fi
    done ;;
esac
exec /usr/bin/git "$@"
"""

# (id, the argument that names the step, how the git dies there, whether the commit was made all the same)
# A git killed after it moved the branch has made the commit: HEAD says so, and the index follows it.
STEPS = [
    ("index-info-127", "--index-info", "exit127", False),
    ("index-info-killed", "--index-info", "kill", False),
    ("index-written-then-killed", "--index-info", "after-kill", False),
    ("ref-127", "HEAD", "exit127", False),
    ("ref-killed", "HEAD", "kill", False),
    ("ref-moved-then-git-killed", "HEAD", "after-kill-self", True),
]


def _index_and_head(tmp_path):
    """What a user sees of the repository: HEAD, and the staged changes (index against HEAD)."""
    def out(*args):
        return host_git.run(list(args), cwd=tmp_path, check=True, stdout=subprocess.PIPE, text=True).stdout
    return out("rev-parse", "HEAD").strip(), out("diff", "--cached", "--name-status")


# @scenario SC-ai-contain-commit-dies
@pytest.mark.parametrize("step", STEPS, ids=[s[0] for s in STEPS])
def test_a_git_that_dies_in_the_commit_line_leaves_head_and_the_index_as_they_were(tmp_path, step):
    _name, marker, how, made = step
    _git_repo(tmp_path)
    head_before, staged_before = _index_and_head(tmp_path)
    assert staged_before == "", staged_before
    git_folder_before = set(os.listdir(tmp_path / ".git"))
    gbin = tmp_path.parent / (tmp_path.name + ".gbin")
    gbin.mkdir()
    stub = gbin / "git"
    stub.write_text(STUB % {"gitdir": str(tmp_path / ".git"), "marker": marker, "how": how})
    stub.chmod(0o755)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c", T_NEW)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state),
           "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
           "XWPE_AI_CONTAIN_READ": str(gbin),
           "PATH": str(gbin) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key("\r", delay=1.0)
        ends = "changeset commit end" if made else "changeset not committed"
        assert wait_trace(s, trace, ends, 60), open(str(trace)).read()[-800:]
        alive = s.alive()
    head_after, staged_after = _index_and_head(tmp_path)
    if made:
        assert head_after != head_before, "the git moved the branch, yet the line called the commit not made"
    else:
        assert head_after == head_before, "the branch moved though the commit line died"
    assert staged_after == "", "the commit line died and left the user's index staged:\n" + staged_after
    left = set(os.listdir(tmp_path / ".git")) - git_folder_before
    assert left <= {"index.lock"}, "the commit line left a file in .git that git does not know: %s" % sorted(left)
    assert alive, "a commit line that died ended the editor"


# @scenario SC-ai-contain-commit-locked
def test_a_locked_index_is_named_with_the_way_out(tmp_path):
    """An index.lock that a killed commit (or a git still running) left makes the next commit say which file
    it is and that it may be removed when no git runs, as git does; nothing is staged and HEAD stays."""
    _git_repo(tmp_path)
    head_before, _staged = _index_and_head(tmp_path)
    lock = tmp_path / ".git" / "index.lock"
    lock.write_text("")
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c", T_NEW)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state),
           "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key("\r", delay=1.0)
        assert wait_trace(s, trace, "changeset not committed", 60), open(str(trace)).read()[-800:]
        shown = "\n".join(pane_text_with_history(s, [
            "index.lock",
            "If no git is running, that lock is a leftover (a git or a commit was killed): remove the file and commit again."]))
    assert "index.lock" in shown, "the lock is not named:\n" + shown
    assert "If no git is running, that lock is a leftover (a git or a commit was killed): remove the file and commit again." in shown, \
        "the way out of the lock is not said:\n" + shown
    assert _index_and_head(tmp_path) == (head_before, ""), "a locked index was changed"


OLD_GIT_STUB = """#!/bin/sh
# A git older than 2.31 as far as the commit can tell: it says its version.  Everything else is the real git, so
# the checkpoint and the review are made as always and only the commit meets the old version.
if [ "$1" = "--version" ]; then echo "git version 2.30.2"; exit 0; fi
exec /usr/bin/git "$@"
"""


# @scenario SC-ai-contain-commit-old-git
def test_a_git_older_than_the_commit_needs_is_named_and_nothing_is_staged(tmp_path):
    """A git older than 2.31 (the commit line asks rev-parse for --path-format) is named with its version and
    what to do: the commit is not made, nothing is staged, HEAD stays and the editor goes on."""
    _git_repo(tmp_path)
    head_before, _staged = _index_and_head(tmp_path)
    gbin = tmp_path.parent / (tmp_path.name + ".gbin")
    gbin.mkdir()
    (gbin / "git").write_text(OLD_GIT_STUB)
    (gbin / "git").chmod(0o755)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c", T_NEW)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state),
           "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
           "XWPE_AI_CONTAIN_READ": str(gbin), "PATH": str(gbin) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: any(w in open(str(trace)).read() for w in ("changeset not committed", "changeset commit end")),
                          60, what="the commit's end")
        shown = "\n".join(pane_text_with_history(s, [
            "git 2.30.2 is too old to commit from here (2.31 is needed); your changes are in your files: commit them in your shell"]))
        alive = s.alive()
    assert "git 2.30.2 is too old to commit from here (2.31 is needed); your changes are in your files: commit them in your shell" in shown, \
        "the pane does not say that the git is too old:\n" + shown
    assert _index_and_head(tmp_path) == (head_before, ""), "an old git's refusal left the repository changed"
    assert alive, "a git that refuses an option ended the editor"


# @scenario SC-ai-contain-commit-index-lost
def test_a_commit_made_whose_index_could_not_be_replaced_is_called_committed(tmp_path):
    """The branch moved, then the new index could not be put in place (here index.lock became a folder): the
    editor says the commit is made and what to do about the index, and never "not committed"."""
    _git_repo(tmp_path)
    head_before, _staged = _index_and_head(tmp_path)
    gbin = tmp_path.parent / (tmp_path.name + ".gbin")
    gbin.mkdir()
    (gbin / "git").write_text(STUB % {"gitdir": str(tmp_path / ".git"), "marker": "HEAD", "how": "after-lock-dir"})
    (gbin / "git").chmod(0o755)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c", T_NEW)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state),
           "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
           "XWPE_AI_CONTAIN_READ": str(gbin), "PATH": str(gbin) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key("\r", delay=1.0)
        assert wait_trace(s, trace, "changeset commit end", 60), open(str(trace)).read()[-800:]
        shown = "\n".join(pane_text_with_history(s, [
            "[AI] committed, but your index could not be brought up to date: the commit is in your branch."]))
        text = open(str(trace)).read()
    assert "[AI] committed, but your index could not be brought up to date: the commit is in your branch." in shown, \
        "the pane does not say the commit was made:\n" + shown
    assert "changeset not committed" not in text, "a commit that is in the branch was called not made"
    assert _index_and_head(tmp_path)[0] != head_before, "the branch did not move"
