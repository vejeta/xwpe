"""The git acts of a session that change the repository's settings.

A linked worktree needs no question: the session adds one, commits in it and removes it, while the worktrees
that were there at its start stay read-only to it.

Each row runs the editor with a stand-in engine that runs a plant script once and then waits until the row
tells it to end.

The session's git is a front that becomes the real git, so a line can be seen before it runs.  It is left
as git is where it would not run from another place.
"""
import os

import pytest

import host_git
from build_config import requires
from contain_support import read_text
from host_tools import needs
from test_ai_contain_host_git_held import (SEED, Session, _pane, home,   # noqa: F401 (home is a fixture)
                                           sh)

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

#: A commit of the engine's own, which carries its identity on the line.
COMMIT = "git -c user.name=e -c user.email=e@x commit -q"


def _ran(tmp_path, home, engine, before, plant):
    """One session that runs @plant; what the plant printed, and the workspace."""
    run = Session(tmp_path, home, before=before, plant=plant, claude=engine == "built-in")
    with run.editor() as s:
        run.start(s)
        out = read_text(run.ws / "plant.out")
        run.end_engine(s)
    return out, run.ws


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_session_adds_a_worktree_commits_in_it_and_removes_it(tmp_path, home, engine):
    plant = ("git worktree add -q -b nb wt; echo add=$?; "
             "(cd wt && echo w > w.c && git add w.c && " + COMMIT + " -m in-wt); echo commit=$?; "
             "git worktree remove wt; echo remove=$?")
    out, ws = _ran(tmp_path, home, engine, SEED, plant)
    assert "add=0" in out and "commit=0" in out and "remove=0" in out, out
    assert sh("git log --format=%s nb", ws).split() == ["in-wt", "seed"]
    assert not (ws / "wt").exists() and not (ws / ".git" / "worktrees" / "wt").exists()


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_the_worktrees_that_were_there_stay_read_only(tmp_path, home, engine):
    before = SEED + " && git worktree add -q inside -b inside && git worktree add -q ../beside -b beside"
    plant = " ; ".join(
        ["echo x > .git/worktrees/%s/%s && echo WROTE %s %s" % (w, f, w, f)
         for w in ("inside", "beside") for f in ("commondir", "gitdir")] +
        ["echo x > .git/worktrees/beside/config.worktree && echo WROTE beside settings",
         "mv .git/worktrees .git/w2 && echo WROTE rename",
         "mv .git/worktrees/beside .git/worktrees/b2 && echo WROTE rename-one",
         "git worktree add -q -b nb wt && echo ADDED"])
    out, ws = _ran(tmp_path, home, engine, before, plant)
    assert "WROTE" not in out, out
    assert "ADDED" in out, "the session cannot add a worktree:\n" + out
    for name in ("inside", "beside"):
        assert (ws / ".git" / "worktrees" / name / "commondir").read_text() == "../..\n"


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_sessions_git_is_the_front_and_answers_as_git(tmp_path, home, engine):
    real = host_git.real_path()
    plant = ("test -e /run/xwpe-git/git && echo FRONT; cmp -s %s /run/xwpe-git/git || echo SHADOWED; " % real +
             "echo config=$(git -C . -c a.b=c config --get a.b); "
             "echo abs=$(%s rev-parse --is-inside-work-tree); " % real +
             "git upload-pack --advertise-refs . >/dev/null; echo link=$?; "
             "git status --no-such-option 2>/dev/null; echo bad=$?")
    out, _ = _ran(tmp_path, home, engine, SEED, plant)
    for word in ("FRONT", "SHADOWED", "config=c", "abs=true", "link=0", "bad=129"):
        assert word in out.split(), "%s is missing:\n%s" % (word, out)


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_git_that_does_not_run_from_another_place_is_left_as_it_is(tmp_path, home, engine):
    """A git that finds its files beside itself: the session is given it as it is, and it is said once."""
    bin_dir = home / "gitbin"
    bin_dir.mkdir()
    (bin_dir / "real-git").symlink_to(os.path.realpath(host_git.real_path()))
    (bin_dir / "git").write_text('#!/bin/sh\nexec "$(dirname "$0")/real-git" "$@"\n')
    (bin_dir / "git").chmod(0o755)
    run = Session(tmp_path, home, plant="test -e /run/xwpe-git/git && echo FRONT; "
                  "echo inside=$(git rev-parse --is-inside-work-tree)", claude=engine == "built-in")
    run.env["PATH"] = "%s:%s" % (bin_dir, run.env.get("PATH", os.environ["PATH"]))
    with run.editor() as s:
        run.start(s)
        out = read_text(run.ws / "plant.out")
        run.end_engine(s)
        pane = _pane(s, "another place")
    assert "inside=true" in out and "FRONT" not in out, out
    assert pane.count("does not run from another place") == 1, pane
