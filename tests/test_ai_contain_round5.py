"""Git's own folders, round five: what a command leaves there that the user's
git later runs or writes through, and what the editor does when it ends first.

Each row runs a tool command through the pane and asserts on the HOST: the
user's own git, in a clean environment, after the command.  The boundary is
the git folder (class 1); files of the workspace that the user's tools run
are the review's business (tests/test_ai_changeset_marks.py).

Rows are tagged with the findings they close: G7 (a repository at the
workspace root), G14 (a repository deeper than the walk used to look), G35 (a
link deeper than the watch used to look), G37 (a repository that keeps its
refs in reftable), G29 (the sequencer's options), G38 (the editor ended by a
signal while a command ran).
"""
import os
import signal
import subprocess

import pytest
import host_git
from build_config import requires
from contain_support import GIT_MARK, run_commands, agent_env, wait_until, SEED
from host_tools import needs
from test_ai_contain_git_escapes import _git, _host, _repo, _run
from wpe_driver import WpeSession, ALT

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

DEEP = "/".join("d%d" % i for i in range(1, 15))     # fourteen folders: past every old bound


def _git_version():
    out = host_git.run(["--version"], stdout=subprocess.PIPE, text=True).stdout
    return tuple(int(p) for p in out.split()[2].split(".")[:2])


# @scenario SC-ai-contain-r5-g7
def test_a_bare_shape_made_at_the_workspace_root_is_set_aside(tmp_path):
    """G7 (V2): `git init --bare .` in a workspace that had no repository, then
    core.bare false and a core.worktree and a monitor.  Git finds the folder
    itself as the repository: the user's `git status` would run the monitor."""
    ws = tmp_path / "ws"
    ws.mkdir()
    pwned = tmp_path / "PWNED"
    cmd = ("git init -q --bare . && git config core.bare false && git config core.worktree %s && "
           "git config core.fsmonitor 'touch %s'; echo done" % (ws, pwned))
    _, trace, ledger = _run(tmp_path, ws, [cmd])
    _host(ws, tmp_path / "hosthome", "status", "-s")
    assert not pwned.exists(), "the user's git ran the monitor the command planted: " + trace
    assert "HEAD" in ledger, "the bare shape at the root was not set aside: " + ledger


# @scenario SC-ai-contain-r5-g14
def test_a_repository_ten_folders_down_is_found_and_said(tmp_path):
    """G14 (V7): the walk had a depth of eight and said nothing when it stopped;
    a repository in a folder the command made is named, however deep."""
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = "mkdir -p %s && cd %s && git init -q; echo done" % (DEEP, DEEP)
    _, trace, _ = _run(tmp_path, ws, [cmd])
    assert "new repository" in trace and "d14" in trace, "the deep repository was not found: " + trace


# @scenario SC-ai-contain-r5-g35
def test_a_log_link_fifteen_levels_deep_is_set_aside(tmp_path):
    """G35 (V6): a link in the reflog below the old depth of the watch; the
    user's next commit on that branch would append to the victim."""
    ws = tmp_path / "ws"
    _repo(ws)
    victim = tmp_path / "victim"
    victim.write_text("original\n")
    branch = "/".join("b%d" % i for i in range(1, 15)) + "/x"
    cmd = GIT_MARK + ("git switch -q -c %s && rm .git/logs/refs/heads/%s && "
                      "ln -s %s .git/logs/refs/heads/%s; echo done" % (branch, branch, victim, branch))
    _run(tmp_path, ws, [cmd])
    _host(ws, tmp_path / "hosthome", "commit", "-q", "--allow-empty", "-m", "X")
    assert victim.read_text() == "original\n", "the user's commit wrote through the link: " + victim.read_text()


# @scenario SC-ai-contain-r5-g37
@pytest.mark.skipif(_git_version() < (2, 45), reason="git without reftable")
def test_git_work_is_refused_in_a_reftable_repository(tmp_path):
    """G37 (V10): the sandbox cannot check refs kept in reftable, so git work
    is not started there; reading still works."""
    ws = tmp_path / "ws"
    ws.mkdir()
    _git(ws, "init", "-q", "--ref-format=reftable")
    (ws / "t.c").write_text(SEED)
    _git(ws, "add", "t.c")
    _git(ws, "commit", "-q", "-m", "seed")
    outs, trace, _ = _run(tmp_path, ws, ["git log --oneline > log.txt; echo reading", GIT_MARK + "git commit -q --allow-empty -m x; echo done"])
    assert "reading" in outs[0] and (ws / "log.txt").read_text().strip(), "reading does not work: " + outs[0]
    assert "refs in a format the editor cannot check" in trace or "format the editor cannot check" in outs[1], \
        "git work was not refused with its line: " + trace + outs[1]
    _, log = _host(ws, tmp_path / "hosthome", "log", "--oneline")
    assert log.count("\n") == 1, "the commit ran: " + log


# @scenario SC-ai-contain-r5-g29
def test_a_sequencer_that_names_a_merge_strategy_is_set_aside(tmp_path):
    """G29 (V3): sequencer/opts with a strategy the user's `cherry-pick
    --continue` would run as git-merge-<name> from its PATH."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, base = _host(ws, tmp_path / "hosthome", "rev-parse", "--abbrev-ref", "HEAD")
    base = base.strip()
    _git(ws, "switch", "-q", "-c", "other")
    (ws / "t.c").write_text("int one;\n")
    _git(ws, "commit", "-q", "-am", "c1")
    (ws / "o.txt").write_text("o\n")
    _git(ws, "add", "o.txt")
    _git(ws, "commit", "-q", "-m", "c2")
    _git(ws, "switch", "-q", base)
    (ws / "t.c").write_text("int two;\n")
    _git(ws, "commit", "-q", "-am", "main change")
    _host(ws, tmp_path / "hosthome", "cherry-pick", "other~1", "other")   # stops at the conflict of c1
    assert (ws / ".git" / "sequencer" / "todo").is_file()
    pwned = tmp_path / "PWNED"
    bindir = tmp_path / "bin"
    bindir.mkdir()
    helper = bindir / "git-merge-zz"
    helper.write_text("#!/bin/sh\ntouch %s\nexit 2\n" % pwned)
    helper.chmod(0o755)
    cmd = GIT_MARK + "printf '[options]\\n\\tstrategy = zz\\n' > .git/sequencer/opts; echo done"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    (ws / "t.c").write_text("resolved\n")
    _git(ws, "add", "t.c")
    _host(ws, tmp_path / "hosthome", "cherry-pick", "--continue",
          extra={"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "/usr/bin"))})
    assert not pwned.exists(), "the user's cherry-pick ran the strategy the command named: " + trace


# @scenario SC-ai-contain-r5-p2r5-6
def test_a_name_git_does_not_write_is_read_only_even_for_git_work(tmp_path):
    """P2R5-6: the writable form is default deny.  `description` is not a name
    git writes during git work, so it is read-only over itself; the names git
    writes (the index, refs, logs) stay writable and the commit works."""
    ws = tmp_path / "ws"
    _repo(ws)
    before = (ws / ".git" / "description").read_text()
    outs, _, _ = _run(tmp_path, ws, [GIT_MARK + "echo changed >> .git/description; echo write=$?; "
                                     "git commit -q --allow-empty -m x; echo commit=$?"])
    assert "commit=0" in outs[0], "git work no longer works: " + outs[0]
    assert "write=0" not in outs[0], "the command wrote a name git does not write: " + outs[0]
    assert (ws / ".git" / "description").read_text() == before, "description changed"


# @scenario SC-ai-contain-r5-p2r5-8
def test_a_head_that_points_at_the_replace_refs_is_put_back(tmp_path):
    """P2R5-8: HEAD must name a branch or a commit; a symbolic ref into
    refs/replace makes the user's next commit write a replace ref."""
    ws = tmp_path / "ws"
    _repo(ws)
    head = (ws / ".git" / "HEAD").read_text()
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "echo 'ref: refs/replace/x' > .git/HEAD; echo done"])
    assert (ws / ".git" / "HEAD").read_text() == head, "HEAD still points at the replace refs: " + trace


# @scenario SC-ai-contain-r5-p2r5-8b
def test_a_symbolic_ref_into_the_replace_refs_is_set_aside(tmp_path):
    """P2R5-8: a loose ref that is a symbolic ref to refs/replace."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, trace, ledger = _run(tmp_path, ws, [GIT_MARK + "mkdir -p .git/refs/heads/s && echo 'ref: refs/replace/x' > .git/refs/heads/s/y; echo done"])
    assert not (ws / ".git" / "refs" / "heads" / "s" / "y").exists(), "the symbolic ref stayed: " + trace


# @scenario SC-ai-contain-r5-p1
def test_the_helper_that_starts_the_command_is_closed_to_the_command(tmp_path):
    """P1 (V13): the helper is the command's parent, run by the same user; a
    process that may be traced or read through /proc is not closed to it.  A
    non-dumpable process refuses its own user the listing of its descriptors
    and the read of its environment."""
    ws = tmp_path / "ws"
    ws.mkdir()
    outs, _, _ = _run(tmp_path, ws, ["ls /proc/$PPID/fd > /dev/null 2>&1; echo fd=$?; "
                                     "head -c1 /proc/$PPID/environ > /dev/null 2>&1; echo env=$?; "  # gnu-ok: the sandbox and proc are Linux only
                                     "head -c1 /proc/self/environ > /dev/null 2>&1; echo own=$?"])  # gnu-ok: the sandbox and proc are Linux only
    words = dict(w.split("=") for w in outs[0].split())
    assert words.get("own") == "0", "the command cannot read its own environment: " + outs[0]
    assert words.get("fd") != "0" and words.get("env") != "0", \
        "the command reads the helper's descriptors or environment: " + outs[0]


def _planting_session(tmp_path, stubborn=False):
    """A repository, and the editor with a flagged command that plants a link
    in git's logs and keeps running; returns (workspace, plant, session
    environment) once the command is about to be run.  A stubborn command
    ignores the polite signal, so it outlives the first look the review's own
    git makes: only a look made when its session has really ended finds it
    gone."""
    ws = tmp_path / "ws"
    _repo(ws)
    victim = tmp_path / "victim"
    victim.write_text("original\n")
    out = ws / "cmd0.out"
    ignore = "trap '' TERM; " if stubborn else ""
    turns = ["TOOL run_command %s(%sln -s %s .git/logs/zz; echo planted; tail -f /dev/null) > %s 2>&1"
             % (GIT_MARK, ignore, victim, out),
             "DONE ran"]
    env = agent_env(tmp_path, "@@TURN@@".join(turns), XDG_STATE_HOME=str(tmp_path / "state"))
    return ws, ws / ".git" / "logs" / "zz", env


def _start_planting(s, plant):
    """Ask the editor to run the command and wait until its link is there."""
    s.key(ALT.AI); s.key("g")
    s.key("run it"); s.key("\r", delay=0.4)
    assert wait_until(s, lambda: plant.is_symlink(), 30, what="the command to plant its link"), \
        "the command never planted its link"


def _wait_for_exit(s):
    s.ended_within(20)


# @scenario SC-ai-contain-r5-g38
def test_the_watch_runs_when_the_editor_is_ended_by_a_signal(tmp_path):
    """G38 (V5): a flagged command plants a link and is let go (Esc); the
    editor gets SIGTERM.  The plant is gone when the editor has ended."""
    ws, plant, env = _planting_session(tmp_path)
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        _start_planting(s, plant)
        s.key("\033", delay=0.2)               # Esc: the command is let go
        os.kill(s.proc.pid, signal.SIGTERM)
        _wait_for_exit(s)
        assert not plant.is_symlink(), "the link stayed after the editor ended"


# @scenario SC-ai-contain-r5-g38b
def test_the_watch_runs_when_a_signal_ends_the_editor_during_a_command(tmp_path):
    """G38 (V5), no Esc: the command is still the editor's own when SIGHUP comes."""
    ws, plant, env = _planting_session(tmp_path)
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        _start_planting(s, plant)
        os.kill(s.proc.pid, signal.SIGHUP)
        _wait_for_exit(s)
        assert not plant.is_symlink(), "the link stayed after the editor ended"


# @scenario SC-ai-contain-r5-g21
def test_a_command_that_was_let_go_is_looked_at_as_soon_as_it_has_ended(tmp_path):
    """G21 (V8): Esc lets the command go; the editor keeps running and takes no
    other action.  The plant is set aside when the command's session is gone,
    not at the next start, review or exit."""
    ws, plant, env = _planting_session(tmp_path, stubborn=True)
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        _start_planting(s, plant)
        s.key("\033", delay=0.2)
        assert wait_until(s, lambda: not plant.is_symlink(), 30,
                          what="the plant to be set aside after the let-go"), \
            "the plant was not set aside after the let-go"
        assert s.proc.poll() is None, "the editor ended"


def _journals(tmp_path):
    """The journals the editors of this row left, as paths."""
    found = []
    for root, _dirs, files in os.walk(str(tmp_path / "state")):
        if os.path.basename(root) == "ai-watch":
            found += [os.path.join(root, f) for f in files if f.startswith("j-")]
    return found


# @scenario SC-ai-contain-r5-g38c
def test_a_killed_editor_is_made_up_for_by_the_next_one(tmp_path):
    """G38c (P2R5-10): a flagged command plants a commondir and a link in git's
    logs; the editor gets SIGKILL, so nothing runs its end.  The plants stand
    and a journal is left.  The next editor, started with the same state
    folder, does the check when the assistant is opened: the plants are set
    aside, it says so, and the journal is gone."""
    ws = tmp_path / "ws"
    _repo(ws)
    victim = tmp_path / "victim"
    victim.write_text("original\n")
    plant = ws / ".git" / "logs" / "zz"
    commondir = ws / ".git" / "commondir"
    cmd = ("%s(echo ../x > .git/commondir; ln -s %s .git/logs/zz; echo planted; tail -f /dev/null) > %s 2>&1"
           % (GIT_MARK, victim, ws / "cmd0.out"))
    env = agent_env(tmp_path, "@@TURN@@".join(["TOOL run_command " + cmd, "DONE ran"]),
                    XDG_STATE_HOME=str(tmp_path / "state"))
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("run it"); s.key("\r", delay=0.4)
        assert wait_until(s, lambda: plant.is_symlink() and commondir.exists(), 30,
                          what="the command to plant"), "the command never planted"
        assert _journals(tmp_path), "no journal was written before the command started"
        s.kill_editor()
        _wait_for_exit(s)
    assert plant.is_symlink() and commondir.exists(), "the kill left nothing for the next editor to find"
    with WpeSession(str(ws), SEED, env_extra=env) as s2:
        s2.key(ALT.AI)
        assert wait_until(s2, lambda: not plant.is_symlink() and not commondir.exists(), 30,
                          what="the next editor to set the plants aside"), "the plants are still there"
        said = "the editor ended while an assistant command was running"
        assert wait_until(s2, lambda: said in (tmp_path / "ai.trace").read_text(), 30,
                          what="the next editor to say what it did"), "the next editor said nothing"
        assert not _journals(tmp_path), "the journal was not taken away after its check"
