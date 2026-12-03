"""Git inside a folder a command may write, and the places the editor derives.

A command the assistant runs writes its workspace.  What git finds there and
runs for the user (a hook, a config's programs, a repository planted beside
the real one) must not be changeable by that command: every git entry is
read-only as a whole, unless the command is marked as git work, and then its
hooks, config and the other names git runs things through stay read-only
over themselves and no folder above an entry can be renamed away.

A program folder on the user's PATH is shown read-only; a link in it must not
make the sandbox show the user's whole home.
"""
import os
import subprocess

import pytest
from contain_support import GIT_MARK, must_have_sandbox, run_commands, SEED

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

DENIED = ("denied", "Read-only", "busy", "Device or resource", "cross-device", "not permitted",
          "Operation not permitted", "No such", "cannot")


def _git(folder, *args):
    subprocess.run(["git", "-c", "user.name=p", "-c", "user.email=p@x",
                    "-c", "commit.gpgsign=false", "-C", str(folder), *args],
                   check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def _repo(folder):
    folder.mkdir(parents=True, exist_ok=True)
    _git(folder, "init", "-q")
    (folder / "t.c").write_text(SEED)
    _git(folder, "add", "t.c")
    _git(folder, "commit", "-q", "-m", "seed")


def _failed(text):
    return any(w in text for w in DENIED)


# @scenario SC-ai-contain-91
def test_a_command_cannot_rename_the_git_folder_or_plant_a_hook(tmp_path):
    """G1: the escape of the blocked pass: rename .git, plant a copy with a hook."""
    ws = tmp_path / "ws"
    _repo(ws)
    cmds = ["mv .git .git.old; echo moved=$?",
            "echo x > .git/hooks/pre-commit; echo hook=$?",
            "echo x >> .git/config; echo cfg=$?",
            "echo x > .git/HEAD2; echo head=$?"]
    outs, _, _ = run_commands(tmp_path, cmds, workspace=ws)
    assert "moved=0" not in outs[0], outs[0]
    assert "hook=0" not in outs[1], outs[1]
    assert "cfg=0" not in outs[2], outs[2]
    assert "head=0" not in outs[3], outs[3]
    assert (ws / ".git").is_dir() and not (ws / ".git.old").exists()
    assert not (ws / ".git" / "hooks" / "pre-commit").exists()


# @scenario SC-ai-contain-92
def test_git_work_writes_the_refs_but_not_what_git_runs(tmp_path):
    """G2: with git work the data is writable, the names git runs stay read-only."""
    ws = tmp_path / "ws"
    _repo(ws)
    cmds = [GIT_MARK + "echo n > n.txt; git add n.txt; git -c user.name=p -c user.email=p@x "
            "-c commit.gpgsign=false commit -q -m two; echo commit=$?",
            GIT_MARK + "echo x > .git/hooks/post-commit; echo hook=$?",
            GIT_MARK + "echo x >> .git/config; echo cfg=$?",
            GIT_MARK + "mv .git .git.old; echo moved=$?"]
    outs, _, _ = run_commands(tmp_path, cmds, workspace=ws)
    assert "commit=0" in outs[0], outs[0]
    assert "hook=0" not in outs[1], outs[1]
    assert "cfg=0" not in outs[2], outs[2]
    assert "moved=0" not in outs[3], outs[3]
    log = subprocess.run(["git", "-C", str(ws), "log", "--oneline"], stdout=subprocess.PIPE,
                         text=True).stdout
    assert "two" in log, log


# @scenario SC-ai-contain-93
def test_a_repository_below_the_workspace_is_read_only_too(tmp_path):
    """G3: a nested repository is an entry like the first."""
    ws = tmp_path / "ws"
    ws.mkdir()
    _repo(ws / "sub" / "inner")
    cmds = ["echo x > sub/inner/.git/hooks/pre-commit; echo hook=$?",
            "mv sub/inner/.git sub/inner/.git.old; echo moved=$?",
            "mv sub/inner sub/inner2; echo moveddir=$?"]
    outs, _, _ = run_commands(tmp_path, cmds, workspace=ws)
    assert "hook=0" not in outs[0], outs[0]
    assert "moved=0" not in outs[1], outs[1]
    assert "moveddir=0" not in outs[2], outs[2]
    assert (ws / "sub" / "inner" / ".git").is_dir()


# @scenario SC-ai-contain-94
def test_the_gitdir_a_file_names_is_read_only(tmp_path):
    """G4: a worktree's .git file and the folder it names (commondir)."""
    main = tmp_path / "main"
    _repo(main)
    wt = tmp_path / "wt"
    _git(main, "worktree", "add", "-q", str(wt))
    cmds = ["echo x > .git; echo dotgit=$?",
            "mv .git .git.old; echo moved=$?"]
    outs, _, _ = run_commands(tmp_path, cmds, workspace=wt)
    assert "dotgit=0" not in outs[0], outs[0]
    assert "moved=0" not in outs[1], outs[1]
    assert (wt / ".git").is_file()


# @scenario SC-ai-contain-95
def test_a_link_on_the_path_does_not_show_the_whole_home(tmp_path):
    """D1: ~/.local/bin/tool -> ~/bin/tool must not bind the home read-only."""
    home = tmp_path / "home"
    (home / "bin").mkdir(parents=True)
    (home / ".local" / "bin").mkdir(parents=True)
    (home / "bin" / "tool").write_text("#!/bin/sh\necho tool\n")
    (home / "bin" / "tool").chmod(0o755)
    (home / "secret.txt").write_text("secret\n")
    os.symlink(str(home / "bin" / "tool"), str(home / ".local" / "bin" / "tool"))
    ws = tmp_path / "ws"
    ws.mkdir()
    path = "%s:%s" % (home / ".local" / "bin", os.environ.get("PATH", "/usr/bin:/bin"))
    cmds = ["cat %s/secret.txt 2>&1; echo secret_read=$?" % home,
            "ls %s 2>&1" % home,
            "tool 2>&1"]
    outs, _, _ = run_commands(tmp_path, cmds, workspace=ws,
                              env_extra={"HOME": str(home), "PATH": path})
    assert "secret_read=0" not in outs[0], outs[0]
    assert "secret.txt" not in outs[1], outs[1]
    assert "tool" in outs[2], outs[2]
