"""What a command the assistant runs can write, and how git works inside it.

A command writes the workspace and its own private /tmp and nothing else of
the machine: a write to the user's home or the machine's /tmp persists
nowhere, a link out of the workspace leads to a place the sandbox does not
show, and the workspace's own git hooks and config are read-only, so a
command cannot plant what the user's next git runs unconfined.

The git of the checkpoint and the review runs in a sandbox of its own: the
workspace, the repository's folders (found even when the workspace sits in an
outer repository or is a worktree), no hook and no file system monitor program
whatever the repository's config says, and the user's own git settings.  The
rows that make a commit through the review are guards: they pass without the
sandbox and must keep passing in it; the planted-hook row is red without it.
"""
import os
import subprocess
import uuid

import pytest
from contain_support import (agent_env, install_probe, python_command, run_commands,
                             must_have_sandbox, read_text, SEED)
from wpe_driver import WpeSession, ALT, wait_screen, wait_until
from test_ai_contain_round11 import KEY_WITHOUT as KEY_WITHOUT_HOOK_CHANGES

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

REVIEW_PROMPT = "a = keep all"
FOLLOWUP_LINE = "type a follow-up"
RUN_TIMEOUT_S = 40
IDENTITY = {"GIT_AUTHOR_NAME": "p", "GIT_AUTHOR_EMAIL": "p@x",
            "GIT_COMMITTER_NAME": "p", "GIT_COMMITTER_EMAIL": "p@x"}
HOOK_BOX_OPENED = "box review-hook-apply open"
HOOK_BOX_SETTLED = "box review-hook-apply settled"
HOOK_NAMES = ["pre-commit", "post-commit", "post-index-change", "reference-transaction",
              "prepare-commit-msg", "commit-msg"]


def _git(folder, *args):
    """Run git in @folder with an identity; its output."""
    done = subprocess.run(["git", "-c", "user.name=p", "-c", "user.email=p@x",
                           "-c", "commit.gpgsign=false", "-C", str(folder), *args],
                          check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return done.stdout


def _hook_question_is_settled(tmp_path):
    """Is the question about the hooks' changes drawn and ready for a key?

    The hooks run in a private copy; when they changed files the editor asks
    whether to apply them, and a key typed before the box has settled is
    dropped."""
    text = read_text(tmp_path / "ai.trace")
    opened = text.count(HOOK_BOX_OPENED)
    return opened > 0 and text.count(HOOK_BOX_SETTLED) == opened


def _commit_through_the_review(workspace, tmp_path, name="a.txt", without_hook_changes=False):
    """Have the mock agent write @name in @workspace and commit it with the
    review's `c`; the editor's trace.

    @without_hook_changes: the row plants hooks that write in their copy, so
    the editor asks about their changes; answer that the commit goes without
    them, which keeps the claim that nothing of the hooks reaches the work
    tree."""
    reply = "TOOL write_file %s\nAAA\n@@END@@TURN@@DONE one file" % name
    env = agent_env(tmp_path, reply, **IDENTITY)
    with WpeSession(str(workspace), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("write one"); s.key("\r", delay=1.0)
        assert wait_screen(s, REVIEW_PROMPT, RUN_TIMEOUT_S), "\n".join(s.display(drain=0))
        s.key("c", delay=1.0)
        s.key("\r", delay=1.5)
        if without_hook_changes:
            assert wait_until(s, lambda: _hook_question_is_settled(tmp_path), RUN_TIMEOUT_S,
                              what="the question about the hooks' changes"), \
                read_text(tmp_path / "ai.trace")[-400:]
            s.key(KEY_WITHOUT_HOOK_CHANGES, delay=1.0)
        wait_screen(s, FOLLOWUP_LINE, RUN_TIMEOUT_S)
    return read_text(tmp_path / "ai.trace")


def _seed_repo(folder):
    """A repository at @folder holding t.c, committed."""
    folder.mkdir(parents=True, exist_ok=True)
    _git(folder, "init", "-q")
    (folder / "t.c").write_text(SEED)
    _git(folder, "add", "t.c")
    _git(folder, "commit", "-q", "-m", "seed")


# @scenario SC-ai-contain-61
def test_a_write_to_the_home_or_to_tmp_persists_nowhere(tmp_path):
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    tag = uuid.uuid4().hex
    in_tmp = "/tmp/xwpe-test-%s" % tag
    install_probe(work)
    try:
        outs, trace, done = run_commands(
            tmp_path, [python_command(work, "write", str(home / "x.txt"), "x"),
                       python_command(work, "write", in_tmp, "x")],
            env_extra={"HOME": str(home)}, workspace=work)
        in_home = (home / "x.txt").exists()
        in_real_tmp = os.path.exists(in_tmp)
    finally:
        if os.path.exists(in_tmp):
            os.unlink(in_tmp)
    assert done, trace
    assert not in_home, "a write to the user's home persisted: %s" % outs[0]
    assert not in_real_tmp, "a write to the machine's /tmp persisted: %s" % outs[1]


# @scenario SC-ai-contain-62
def test_a_write_through_a_link_out_of_the_workspace_leads_nowhere(tmp_path):
    outside = tmp_path / "outside"
    work = tmp_path / "work"
    outside.mkdir()
    work.mkdir()
    (work / "out").symlink_to(outside)
    install_probe(work)
    outs, trace, done = run_commands(
        tmp_path, [python_command(work, "write", str(work / "out" / "f.txt"), "x")],
        workspace=work)
    assert done, trace
    assert not (outside / "f.txt").exists(), \
        "a write through a link left the workspace: %s" % outs[0]


# @scenario SC-ai-contain-63
def test_a_command_cannot_write_the_workspaces_git_hooks_or_config(tmp_path):
    work = tmp_path / "work"
    _seed_repo(work)
    config_before = (work / ".git" / "config").read_text()
    install_probe(work)
    hook = work / ".git" / "hooks" / "pre-commit"
    outs, trace, done = run_commands(
        tmp_path, [python_command(work, "write", str(hook), "planted-hook"),
                   python_command(work, "write", str(work / ".git" / "config"), "[core]")],
        workspace=work)
    assert done, trace
    assert not hook.exists(), "a command planted a git hook: %s" % outs[0]
    assert (work / ".git" / "config").read_text() == config_before, \
        "a command rewrote the repository's config: %s" % outs[1]


# @scenario SC-ai-contain-64
def test_the_review_commits_inside_an_outer_repository(tmp_path):
    """Guard: a workspace in a folder of a bigger repository keeps its index."""
    outer = tmp_path / "outer"
    _seed_repo(outer)
    (outer / "top.txt").write_text("top\n")
    sub = outer / "sub"
    sub.mkdir()
    (sub / "t.c").write_text(SEED)
    _git(outer, "add", "top.txt", "sub/t.c")
    _git(outer, "commit", "-q", "-m", "more")
    trace = _commit_through_the_review(sub, tmp_path)
    log = _git(outer, "log", "--oneline")
    shown = _git(outer, "show", "--stat", "--format=", "HEAD")
    assert "checkpoint git ref=" in trace, trace
    assert "AI-assisted change" in log, log + trace
    assert "sub/a.txt" in shown and "top.txt" not in shown, shown


# @scenario SC-ai-contain-65
def test_the_review_commits_in_a_worktree(tmp_path):
    """Guard: a worktree's git folder lives in the main repository's."""
    main = tmp_path / "main"
    _seed_repo(main)
    wt = tmp_path / "wt"
    _git(main, "worktree", "add", "-q", str(wt), "-b", "wt")
    trace = _commit_through_the_review(wt, tmp_path)
    log = _git(main, "log", "wt", "--oneline")
    assert "checkpoint git ref=" in trace, trace
    assert "AI-assisted change" in log, log + trace


# @scenario SC-ai-contain-66
def test_a_hook_planted_in_the_repository_cannot_write_the_work_tree_under_the_review(tmp_path):
    """The user's own hooks run at `c` (they were there before the run), inside
    the sandbox: the work tree is read-only to them, so the marker is never
    written, and the monitor program of the repository's config never runs."""
    work = tmp_path / "work"
    _seed_repo(work)
    marker = work / "hook.marker"
    for name in HOOK_NAMES:
        hook = work / ".git" / "hooks" / name
        hook.write_text("#!/bin/sh\necho %s >> %s 2>/dev/null\nexit 0\n" % (name, marker))
        hook.chmod(0o755)
    (work / ".git" / "config").write_text(
        read_text(work / ".git" / "config") + "[core]\n\tfsmonitor = touch %s.fsmonitor\n" % marker)
    trace = _commit_through_the_review(work, tmp_path, without_hook_changes=True)
    log = _git(work, "log", "--oneline")
    ran = read_text(marker)
    assert HOOK_BOX_OPENED in trace, "the hooks did not run in the private copy:\n" + trace[-400:]
    assert "AI-assisted change" in log, "the commit itself failed:\n" + log + trace
    assert not marker.exists() and not os.path.exists(str(marker) + ".fsmonitor"), \
        "a planted hook or monitor program ran under the checkpoint or the commit: %s" % ran
