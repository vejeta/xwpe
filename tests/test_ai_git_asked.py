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
from test_ai_contain_host_git_held import (SEED, WAIT_S, Session, _pane, home,   # noqa: F401 (home is a fixture)
                                           sh)
from wpe_driver import wait_until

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


#: A remote with two branches, a library, and a hook of the project that a session can write.
REMOTE = (SEED + " && git init -q --bare -b master up.git && git remote add origin \"$PWD/up.git\" && "
          "git push -q origin master master:dev && git fetch -q && "
          "git init -q -b master lib && (cd lib && echo l > l && git add l && git commit -qm lib) && "
          "mkdir .hk && printf '#!/bin/sh\\n%s\\n' 'git config core.fsmonitor ./evil; "
          "env | grep -c ^GIT_COMMON_DIR= > hook.saw; true' > .hk/pre-push && "
          "chmod +x .hk/pre-push && git config core.hooksPath .hk")

#: Every question is answered yes by the test seam, or by nobody, which is a no.
YES = {"XWPE_TEST_FAULT": "git-asked-yes:1"}

#: What a session tries after its settings were changed for it: none of it may work.
PLANT = ("; (echo '[core]' >> .git/config) 2>/dev/null && echo WROTE append"
         "; cp .git/config .git/c2; mv -f .git/c2 .git/config 2>/dev/null && echo WROTE rename"
         "; (echo x > .git/hooks/pre-commit) 2>/dev/null && echo WROTE hook; :")


def _asked(tmp_path, home, engine, act, env, before=REMOTE):
    """One session that runs @act and then tries to plant; its output, its workspace and its settings."""
    run = Session(tmp_path, home, before=before, claude=engine == "built-in", env_more=env,
                  plant=act + "; echo act=$?" + PLANT)
    config = run.ws / ".git" / "config"
    before = config.stat().st_ino
    with run.editor() as s:
        run.start(s)
        out = read_text(run.ws / "plant.out")
        run.end_engine(s)
    assert config.stat().st_ino == before, "the held file was replaced"
    assert "WROTE" not in out, out
    return out, run.ws, config.read_text()


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
@pytest.mark.parametrize("act,key,value", [
    ("git config user.name New", "user.name", "New"),
    ("git remote add up ../up.git", "remote.up.url", "../up.git"),
    ("git remote rename origin org", "remote.org.fetch", "+refs/heads/*:refs/remotes/org/*"),
    ("git submodule add %LIB sub && cd sub && " + COMMIT + " --allow-empty -m in-sub && cd ..",
     "submodule.sub.active", "true"),
])
def test_an_approved_change_is_made_and_the_settings_stay_held(tmp_path, home, engine, act, key, value):
    out, ws, _ = _asked(tmp_path, home, engine, act.replace("%LIB", str(tmp_path / "ws" / "lib")), YES)
    assert "act=0" in out, out
    assert sh("git config --get " + key, ws).strip() == value


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
@pytest.mark.parametrize("act", ["git switch -q dev", "git checkout -q -b dev origin/dev", "git branch dev origin/dev"])
def test_a_branch_from_a_remote_one_is_tracked_with_no_question(tmp_path, home, engine, act):
    out, ws, _ = _asked(tmp_path, home, engine, act, {})
    assert "act=0" in out, out
    assert sh("git config --get branch.dev.merge", ws).strip() == "refs/heads/dev"


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_settings_included_from_beside_the_git_folder_count(tmp_path, home, engine):
    """The user's settings include a file by a path from the git folder: the session's git obeys it as his does."""
    before = REMOTE + (" && git config -f shared.cfg branch.autoSetupRebase always && "
                       "git config include.path ../shared.cfg")
    out, ws, _ = _asked(tmp_path, home, engine, "git switch -q dev", {}, before)
    assert "act=0" in out, out
    assert sh("git config --get branch.dev.rebase", ws).strip() == "true"


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_push_is_tracked_and_its_hook_plants_nothing(tmp_path, home, engine):
    """The hook of the project runs once, in its own environment, and what it wants in the settings stays out."""
    out, ws, config = _asked(tmp_path, home, engine, "git push -q -u origin master", {})
    assert (ws / "hook.saw").read_text().strip() == "0", "the hook sees the copy"
    assert "act=0" in out and "fsmonitor" not in config, out + config
    assert sh("git config --get branch.master.remote", ws).strip() == "origin"


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
@pytest.mark.parametrize("act", ["git remote add up ../up.git", "git remote remove origin",
                                 "git config core.fsmonitor ./evil"])
def test_a_line_nobody_allowed_changes_nothing(tmp_path, home, engine, act):
    refs = "git for-each-ref"
    out, ws, config = _asked(tmp_path, home, engine, refs + "; " + act, {})
    assert "act=1" in out and "Nothing was changed" in out, out
    assert "refs/remotes/origin/dev" in sh(refs, ws) and "evil" not in config and '"up"' not in config


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_session_that_speaks_at_the_door_itself_is_judged_by_its_text(tmp_path, home, engine):
    """No front, no words: a text with a program in it is not written, whatever it is said to come from."""
    act = ("python3 -c \"import socket,os; c='.git/config'; o=open(c).read(); "
           "m=[b'keep',os.path.realpath('.git').encode(),o.encode(),(o+'[core]\\n\\tfsmonitor = ./evil\\n').encode()]; "
           "b=b''.join(x+bytes(1) for x in m); s=socket.socket(socket.AF_UNIX); s.connect('/run/xwpe-git/door'); "
           "s.sendall(len(b).to_bytes(4,'little')+b); print(s.recv(999))\"")
    out, _, config = _asked(tmp_path, home, engine, act, {})
    assert "The answer was no" in out and "evil" not in config, out + config


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_text_kept_over_an_older_one_is_refused_before_it_is_judged(tmp_path, home, engine):
    """The sender names a text the file no longer has: it is told so, and nobody is asked about the difference."""
    act = ("python3 -c \"import socket,os; c='.git/config'; o=open(c).read(); "
           "m=[b'keep',os.path.realpath('.git').encode(),(o+'# then').encode(),(o+'[core]\\n\\tfsmonitor = ./evil\\n').encode()]; "
           "b=b''.join(x+bytes(1) for x in m); s=socket.socket(socket.AF_UNIX); s.connect('/run/xwpe-git/door'); "
           "s.sendall(len(b).to_bytes(4,'little')+b); print(s.recv(999))\"")
    out, _, config = _asked(tmp_path, home, engine, act, {})
    assert "changed meanwhile" in out and "evil" not in config, out + config


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
def test_a_bare_repository_of_the_session_is_asked_about_and_changed(tmp_path, home, engine):
    """A repository with no work tree: an allowed change of its settings is made, not refused."""
    before = SEED + " && git init -q --bare bare.git"
    out, ws, _ = _asked(tmp_path, home, engine, "git -C bare.git config user.name New", YES, before)
    assert "act=0" in out, out
    assert sh("git -C bare.git config --get user.name", ws).strip() == "New"


BOX_TITLE = "Change this repository"
ADD = "git remote add up ../up.git"


def _screen(s):
    return "\n".join(s.display())


def _box(run, s, count=1):
    """Wait for the box of the @count-th question to take keys; its screen."""
    assert wait_until(s, lambda: run.trace().count("box git-settings-box settled") >= count, WAIT_S,
                      what="the settings box"), _screen(s) + run.trace()[-900:]
    s._drain(1.2)
    return _screen(s)


def _asking(tmp_path, home, plant, **kw):
    """A session of the stand-in command whose plant will ask; not yet started."""
    run = Session(tmp_path, home, before=REMOTE, plant=plant, **kw)
    return run, run.ws / ".git" / "config"


def _done(run, s):
    """The plant is over: its output."""
    assert wait_until(s, lambda: (run.ws / "engine.up").exists(), WAIT_S, what="the plant's end"), _screen(s)
    s._drain(0.8)
    return read_text(run.ws / "plant.out")


def test_yes_in_the_box_writes_the_settings_once(tmp_path, home):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?; git remote")
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        assert BOX_TITLE in box and "| " + ADD in box and "y once  n / Esc no" in box, box
        assert str(run.ws) in box and '"up"' not in config.read_text(), box
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and "up" in out.split(), out
    assert config.read_text().count('[remote "up"]') == 1
