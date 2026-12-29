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
from gui_owner import box_settled
from host_tools import needs
from test_ai_contain_host_git_held import (SEED, WAIT_S, Session, _pane, home,   # noqa: F401 (home is a fixture)
                                           sh)
from wpe_driver import ALT, wait_box_keys, wait_until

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


#: What the user does at the box of a row in which nothing may change: his no, or no answer at all.
NOBODY_ALLOWED = pytest.mark.parametrize("answer", ["n", ""], ids=["no", "unanswered"])


def _asked(tmp_path, home, engine, act, env, before=REMOTE, answer=None):
    """One session that runs @act and then tries to plant; its output, its workspace and its settings.

    @answer: None where no box comes; "n" for a no in the box; "" for a box the user never answers, the
    editor ended under it.  Under either of the two the settings must be what they were, byte for byte."""
    run = Session(tmp_path, home, before=before, claude=engine == "built-in", env_more=env,
                  plant=act + "; echo act=$?" + PLANT)
    config = run.ws / ".git" / "config"
    inode, text = config.stat().st_ino, config.read_text()
    with run.editor() as s:
        if answer is None:
            run.start(s)
            out = read_text(run.ws / "plant.out")
            run.end_engine(s)
        else:
            run.ask(s)
            _box(run, s)
            if answer:
                s.key(answer, delay=0.8)
                out = _done(run, s)
                run.end_engine(s)
            else:
                s.kill_editor()
                s._drain(3.0)
                out = read_text(run.ws / "plant.out")
    assert config.stat().st_ino == inode, "the held file was replaced"
    assert "WROTE" not in out, out
    assert answer is None or config.read_text() == text, config.read_text()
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
@NOBODY_ALLOWED
def test_a_line_nobody_allowed_changes_nothing(tmp_path, home, engine, act, answer):
    refs = "git for-each-ref"
    out, ws, config = _asked(tmp_path, home, engine, refs + "; " + act, {}, answer=answer)
    assert not answer or "act=1" in out and "Nothing was changed" in out, out
    assert "refs/remotes/origin/dev" in sh(refs, ws) and "evil" not in config and '"up"' not in config


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
@NOBODY_ALLOWED
def test_a_session_that_speaks_at_the_door_itself_is_judged_by_its_text(tmp_path, home, engine, answer):
    """No front, no words: a text with a program in it is not written, whatever it is said to come from."""
    act = ("python3 -c \"import socket,os; c='.git/config'; o=open(c).read(); "
           "m=[b'keep',os.path.realpath('.git').encode(),o.encode(),(o+'[core]\\n\\tfsmonitor = ./evil\\n').encode()]; "
           "b=b''.join(x+bytes(1) for x in m); s=socket.socket(socket.AF_UNIX); s.connect('/run/xwpe-git/door'); "
           "s.sendall(len(b).to_bytes(4,'little')+b); print(s.recv(999))\"")
    out, _, config = _asked(tmp_path, home, engine, act, {}, answer=answer)
    assert (not answer or "The answer was no" in out) and "evil" not in config, out + config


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
    wait_box_keys(s, run.tmp / "ai.trace", box_settled("git-settings-box"), WAIT_S, count)
    return _screen(s)


def _asking(tmp_path, home, plant, **kw):
    """A session of the stand-in command whose plant will ask; not yet started."""
    run = Session(tmp_path, home, before=REMOTE, plant=plant, **kw)
    return run, run.ws / ".git" / "config"


#: A plant holds here until the row says go on.
HELD = "read x < go; "


def _gate(run):
    """The pipe a plant holds at; the answered call lets it go on, once."""
    os.mkfifo(run.ws / "go")
    return lambda: (run.ws / "go").write_text("go\n")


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


@pytest.mark.parametrize("key", ["n", "\033"], ids=["n", "esc"])
def test_no_in_the_box_changes_nothing_and_is_recorded(tmp_path, home, key):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    before = None
    with run.editor() as s:
        before = config.read_text()
        run.ask(s)
        _box(run, s)
        s.key(key, delay=0.8)
        out = _done(run, s)
        said = _pane(s, "denied")
        run.end_engine(s)
    assert "act=1" in out and "Nothing was changed" in out, out
    assert "denied: git remote add up" in said, said
    assert config.read_text() == before


def test_a_question_asked_while_the_user_types_waits_for_its_key(tmp_path, home):
    run, config = _asking(tmp_path, home, HELD + ADD + "; echo act=$?")
    go = _gate(run)
    with run.editor() as s:
        s.goes_to_questions = False      # the row is the user who types on: it opens the question itself
        run.ask(s)
        s.key("abc", delay=0.3)
        go()
        assert wait_until(s, lambda: "git question waits" in run.trace(), WAIT_S, what="the wait line"), _screen(s)
        s._drain(1.0)
        waiting = _screen(s)
        assert BOX_TITLE not in waiting and '"up"' not in config.read_text(), waiting
        assert "The assistant asks" in waiting.splitlines()[-1] or "Alt-A O" in waiting.splitlines()[-1], waiting
        s.key(ALT.AI, delay=0.5)
        s.key("o", delay=0.5)
        _box(run, s)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and '[remote "up"]' in config.read_text(), out


def test_two_requests_are_asked_one_after_the_other(tmp_path, home):
    plant = ADD + "; echo a=$?; git remote add other ../up.git; echo b=$?"
    run, config = _asking(tmp_path, home, plant)
    with run.editor() as s:
        run.ask(s)
        first = _box(run, s)
        s.key("y", delay=0.8)
        second = _box(run, s, count=2)
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "add up " in first and "add other " in second, first + second
    assert "a=0" in out and "b=1" in out, out
    assert '[remote "up"]' in config.read_text() and '"other"' not in config.read_text()


def test_two_requests_at_once_are_both_asked(tmp_path, home):
    plant = ADD + " > a.out 2>&1 & p=$!; git config user.name New; echo b=$?; wait $p; echo a=$?"
    run, config = _asking(tmp_path, home, plant)
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.key("y", delay=0.8)
        _box(run, s, count=2)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "a=0" in out and "b=0" in out, out
    text = config.read_text()
    assert '[remote "up"]' in text and "name = New" in text, text


def test_a_git_killed_under_the_box_leaves_the_answer_changing_nothing(tmp_path, home):
    plant = ADD + " & p=$!; " + HELD + "kill $p; wait $p; echo act=$?"
    run, config = _asking(tmp_path, home, plant)
    go = _gate(run)
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        go()
        assert wait_until(s, lambda: (run.ws / "plant.out").exists(), WAIT_S, what="the kill"), _screen(s)
        s._drain(1.0)
        assert BOX_TITLE in _screen(s), _screen(s)
        s.key("y", delay=0.8)
        said = _pane(s, "already ended")
        run.end_engine(s)
    assert "had already ended" in said, said
    assert '"up"' not in config.read_text()


def test_a_git_killed_before_its_question_opened_takes_the_line_away(tmp_path, home):
    plant = HELD + ADD + " & p=$!; " + HELD + "kill $p; wait $p; echo act=$?"
    run, config = _asking(tmp_path, home, plant)
    go = _gate(run)
    with run.editor() as s:
        s.goes_to_questions = False
        run.ask(s)
        s.key("abc", delay=0.3)
        go()
        assert wait_until(s, lambda: "git question waits" in run.trace(), WAIT_S, what="the wait line"), _screen(s)
        go()
        out = _done(run, s)
        s._drain(1.0)
        screen = _screen(s)
        s.key(ALT.AI, delay=0.5)
        menu = _screen(s)
        s.key("\033", delay=0.5)
        run.end_engine(s)
    assert "act=" in out and "box git-settings-box" not in run.trace(), out
    assert "Alt-A O" not in screen.splitlines()[-1] and "Open question" not in menu, screen + menu


def test_stopping_the_turn_answers_a_waiting_question_no(tmp_path, home):
    run, config = _asking(tmp_path, home, HELD + ADD + "; echo act=$?")
    go = _gate(run)
    with run.editor() as s:
        s.goes_to_questions = False
        run.ask(s)
        s.key("abc", delay=0.3)
        go()
        assert wait_until(s, lambda: "git question waits" in run.trace(), WAIT_S, what="the wait line"), _screen(s)
        s.key("\033", delay=1.0)
        assert wait_until(s, lambda: (run.ws / "plant.out").exists(), WAIT_S, what="the answer"), _screen(s)
        out = read_text(run.ws / "plant.out")
    assert "act=1" in out and "Nothing was changed" in out, out
    assert '"up"' not in config.read_text()


def test_a_session_that_ends_under_the_box_changes_nothing(tmp_path, home):
    plant = "(" + HELD + "kill $PPID) > /dev/null 2>&1 & " + ADD + "; echo act=$?"
    run, config = _asking(tmp_path, home, plant)
    go = _gate(run)
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        go()
        s._drain(2.0)
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: "host end" in run.trace(), WAIT_S, what="the session's end"), _screen(s)
        s._drain(1.0)
        said = _pane(s, "already ended")
    assert '"up"' not in config.read_text(), said
    assert "had already ended" in said, said


def test_a_very_long_command_is_cut_and_the_keys_stay(tmp_path, home):
    value = "v" * 3000 + "END"
    run, config = _asking(tmp_path, home, "git config user.name " + value + "; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        assert "bytes not shown" in box and "END" in box and "y once  n / Esc no" in box, box
        assert "writes this repository" in box, box
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and "name = " + value in config.read_text(), out


def test_a_program_named_is_warned_of(tmp_path, home):
    run, config = _asking(tmp_path, home, "git config core.fsmonitor ./evil; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "Careful: core.fsmonitor names a program" in box and "act=1" in out, box + out


def test_the_box_fits_a_screen_of_forty_columns(tmp_path, home):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    with run.editor(cols=40, rows=24) as s:
        run.ask(s)
        box = _box(run, s)
        assert "Change this" in box and "y once  n / Esc no" in box and "git remote add up" in box, box
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out, out


#: The seconds of silence after which the row's editor tells of a quiet engine, and longer than that.
NOTICE_S, QUIET_S = 6, 9.0


def test_a_question_that_waits_for_the_user_is_no_silence_of_the_engine(tmp_path, home):
    run, config = _asking(tmp_path, home, HELD + ADD + "; echo act=$?",
                          env_more={"XWPE_AI_STALL_NOTICE": str(NOTICE_S)})
    go = _gate(run)
    with run.editor() as s:
        s.goes_to_questions = False
        run.ask(s)
        s.key("abc", delay=0.3)
        go()
        assert wait_until(s, lambda: "git question waits" in run.trace(), WAIT_S, what="the wait line"), _screen(s)
        s._drain(QUIET_S)
        assert "host wait notice" not in run.trace(), _screen(s)
        s.key(ALT.AI, delay=0.5)
        s.key("o", delay=0.5)
        _box(run, s)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and '[remote "up"]' in config.read_text(), out
