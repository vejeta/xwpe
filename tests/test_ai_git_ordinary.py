"""How many questions a session's everyday git work puts to the user.

A question about a branch's own bookkeeping teaches him to press y without reading, so there is none; a line that
writes two repositories is asked for each of them, and one he allowed is not a yes for a repository it did not name.
"""
import pytest

from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import Session, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import (REMOTE, _allow_the_command, _asked, _box, _boxes, _commanding, _done, _output)

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

#: What other programs keep beside a branch's tracking: an editor's note of its base, a push target, a description.
NOTED = (REMOTE + " && git branch -q old && git config branch.old.remote origin && "
         "git config branch.old.merge refs/heads/old && git config branch.old.vscode-merge-base origin/master && "
         "git config branch.old.pushRemote origin && git config branch.old.description 'the old one'")


@pytest.mark.parametrize("act,left", [("git branch -D old", ""), ("git branch -m old new", "origin/master")],
                         ids=["delete", "rename"])
def test_a_branch_goes_or_is_renamed_with_all_that_is_noted_of_it_unasked(tmp_path, home, act, left):
    out, ws, config = _asked(tmp_path, home, "own-command", act, {}, NOTED)
    assert "act=0" in out and '[branch "old"]' not in config, out + config
    assert sh("git config --get branch.new.vscode-merge-base || :", ws).strip() == left


def test_one_note_of_a_branch_that_stays_is_not_taken_away_unasked(tmp_path, home):
    out, _, config = _asked(tmp_path, home, "own-command", "git config --unset branch.old.pushRemote", {}, NOTED, "n")
    assert "act=1" in out and "pushRemote" in config, out + config


@pytest.mark.parametrize("act", ["git clone -q up.git copy && git -C copy config user.name New", "git gc -q",
                                 "git worktree add -q -b nb wt && git worktree remove wt", "git push -q -u origin master",
                                 "git fetch -q", "git init -q"],
                         ids=["clone", "gc", "worktree", "push", "fetch", "init"])
def test_everyday_work_is_not_asked_about(tmp_path, home, act):
    """The project's hook is one that only looks here; one that changes a setting is asked about for that."""
    before = REMOTE + " && printf '#!/bin/sh\\ngit status --short\\n' > .hk/pre-push"
    run = Session(tmp_path, home, before=before, plant=act + "; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and _boxes(run) == 0, out


def test_an_allowed_line_that_writes_two_repositories_is_asked_for_the_other(tmp_path, home):
    line = "git config user.name New; cd lib; git config user.email New"
    run, config = _commanding(tmp_path, home, line)
    with run.editor() as s:
        run.ask(s)
        _allow_the_command(run, s)
        box = _box(run, s)
        s.key("n", delay=0.8)
        _output(run, s)
    assert "/lib" in box and _boxes(run) == 1, box
    assert "name = New" in config.read_text() and "New" not in (run.ws / "lib" / ".git" / "config").read_text()
