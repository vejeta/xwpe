"""What a command leaves in git's own places is set aside when it ends.

The sandbox shows every git entry read-only, but a workspace is writable: a
command can still make a repository, a link named .git or a file a git config
names, and a command that is git work can write the repository's data.  The
watch looks again at the command's end, holds aside what git would follow or
run in a folder the sandbox never shows, writes a ledger of where each thing
came from, and says so in the pane and to the model.

Each row runs a command through the pane and asserts on the host.
"""
import os
import subprocess

import pytest
from contain_support import GIT_MARK, must_have_sandbox, run_commands, SEED

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

SHA = "0123456789abcdef0123456789abcdef01234567"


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


def _run(tmp_path, ws, cmds):
    """Run @cmds in @ws; (outputs, trace, the ledger text of what was held)."""
    state = tmp_path / "state"
    outs, trace, _ = run_commands(tmp_path, cmds, workspace=ws,
                                  env_extra={"XDG_STATE_HOME": str(state)})
    ledger = ""
    for root, _dirs, files in os.walk(str(state)):
        if "ledger" in files:
            with open(os.path.join(root, "ledger")) as fp:
                ledger += fp.read()
    return outs, trace, ledger


# @scenario SC-ai-contain-109
def test_the_pane_and_the_trace_mark_a_command_that_is_git_work(tmp_path):
    """The command's own line says [git] before it starts, the bar flashes git writable."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "git status -s; echo done"])
    assert "agent git writable:" in trace, trace
    assert "git writable" in trace or "agent git writable" in trace


# @scenario SC-ai-contain-110
def test_git_work_in_a_folder_inside_a_bigger_repository_is_refused(tmp_path):
    """A sandbox in a folder of a bigger repository does not show the files
    outside it, so `git add -A && git commit` would record them as deleted:
    git work is refused until that is accounted for."""
    outer = tmp_path / "outer"
    _repo(outer)
    (outer / "top.txt").write_text("outside the workspace\n")
    (outer / "sub").mkdir()
    (outer / "sub" / "u.c").write_text(SEED)
    _git(outer, "add", "-A")
    _git(outer, "commit", "-q", "-m", "two")
    ws = outer / "sub"
    outs, trace, _ = _run(tmp_path, ws, [GIT_MARK + "git add -A && git -c user.name=p -c user.email=p@x "
                                         "-c commit.gpgsign=false commit -q -m all; echo done"])
    count = subprocess.run(["git", "-C", str(outer), "rev-list", "--count", "HEAD"],
                           stdout=subprocess.PIPE, text=True).stdout.strip()
    assert count == "2", "git work ran in a folder inside a bigger repository: %s commits" % count
    assert "refused: outer repository" in trace, trace
    shown = subprocess.run(["git", "-C", str(outer), "ls-files"], stdout=subprocess.PIPE,
                           text=True).stdout
    assert "top.txt" in shown, shown


# @scenario SC-ai-contain-98
def test_a_repository_made_in_a_folder_that_existed_is_set_aside(tmp_path):
    """G5: item 2, the folder existed at the start."""
    ws = tmp_path / "ws"
    (ws / "sub").mkdir(parents=True)
    _, trace, ledger = _run(tmp_path, ws, ["cd sub && git init -q; echo done"])
    assert not (ws / "sub" / ".git").exists(), "the repository stayed in a folder that existed"
    assert str(ws / "sub" / ".git") in ledger, ledger
    assert "agent watch: [AI] set aside" in trace, trace


# @scenario SC-ai-contain-99
def test_a_repository_in_a_folder_the_command_made_stays_and_is_named(tmp_path):
    """G6: item 2, the folder is new."""
    ws = tmp_path / "ws"
    ws.mkdir()
    _, trace, ledger = _run(tmp_path, ws, ["mkdir fresh && cd fresh && git init -q; echo done"])
    assert (ws / "fresh" / ".git").is_dir()
    assert "a new repository was made in" in trace, trace
    assert ledger == "", ledger


# @scenario SC-ai-contain-100
def test_a_link_named_git_is_set_aside(tmp_path):
    """G7: items 1 and 2, a link named .git is never left."""
    ws = tmp_path / "ws"
    (ws / "d").mkdir(parents=True)
    _, trace, ledger = _run(tmp_path, ws, ["ln -s /nonexistent d/.git; echo done"])
    assert not os.path.lexists(str(ws / "d" / ".git")), "the link stayed"
    assert "d/.git" in ledger and "nonexistent" in ledger, ledger


# Removed with the config-named holds (the review marks the file git runs instead):
# SC-ai-contain-101 is now tests/test_ai_changeset_gitfacts.py::test_a_filter_whose_second_word_is_a_script_marks_the_script.

# @scenario SC-ai-contain-102
def test_git_work_cannot_leave_a_pipe_in_the_refs(tmp_path):
    """G9: item 4, a new pipe among git's names."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, trace, ledger = _run(tmp_path, ws, [GIT_MARK + "python3 -c 'import os; os.mkfifo(\".git/refs/heads/pipe\")'; echo done"])
    assert not os.path.lexists(str(ws / ".git" / "refs" / "heads" / "pipe")), "the pipe stayed"
    assert "heads/pipe" in ledger, ledger


# @scenario SC-ai-contain-103
def test_git_work_cannot_leave_a_head_that_does_not_parse(tmp_path):
    """G10: item 7, HEAD that stops parsing is put back from the start's copy."""
    ws = tmp_path / "ws"
    _repo(ws)
    before = (ws / ".git" / "HEAD").read_text()
    _run(tmp_path, ws, [GIT_MARK + "echo garbage > .git/HEAD; echo done"])
    assert (ws / ".git" / "HEAD").read_text() == before


# @scenario SC-ai-contain-104
def test_git_work_cannot_leave_a_ref_outside_the_known_places(tmp_path):
    """G11: item 8."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, _, ledger = _run(tmp_path, ws, [GIT_MARK + "mkdir .git/refs/evil; echo %s > .git/refs/evil/x; echo done" % SHA])
    assert not (ws / ".git" / "refs" / "evil").exists()
    assert "refs/evil" in ledger, ledger


# @scenario SC-ai-contain-105
def test_git_work_cannot_change_the_alternates(tmp_path):
    """G12: item 6, an alternates file made by the command."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, _, ledger = _run(tmp_path, ws, [GIT_MARK + "mkdir -p .git/objects/info; echo /tmp/evil > .git/objects/info/alternates; echo done"])
    assert not (ws / ".git" / "objects" / "info" / "alternates").exists()
    assert "alternates" in ledger, ledger


# @scenario SC-ai-contain-106
def test_git_work_cannot_leave_a_rebase_that_runs_commands(tmp_path):
    """G13: item 5."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, _, ledger = _run(tmp_path, ws, [GIT_MARK + "mkdir .git/rebase-merge; echo 'exec touch pwned' > .git/rebase-merge/git-rebase-todo; echo done"])
    assert not (ws / ".git" / "rebase-merge").exists()
    assert "rebase-merge" in ledger, ledger
