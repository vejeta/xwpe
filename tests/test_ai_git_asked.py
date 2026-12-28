"""The git acts of a session that change the repository's settings.

A linked worktree needs no question: the session adds one, commits in it and removes it, while the worktrees
that were there at its start stay read-only to it.

Each row runs the editor with a stand-in engine that runs a plant script once and then waits until the row
tells it to end.
"""
import pytest

from build_config import requires
from contain_support import read_text
from host_tools import needs
from test_ai_contain_host_git_held import SEED, Session, home, sh   # noqa: F401 (home is a fixture)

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
