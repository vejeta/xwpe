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
import host_git
from build_config import requires
from contain_support import (GIT_MARK, RUN_TIMEOUT_S, SEED, agent_env, read_text, run_commands,
                             tool_results)
from host_tools import needs
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_question_readable, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

SHA = "0123456789abcdef0123456789abcdef01234567"


def _git(folder, *args):
    host_git.run(["-c", "user.name=p", "-c", "user.email=p@x",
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
    count = host_git.run(["-C", str(outer), "rev-list", "--count", "HEAD"],
                         stdout=subprocess.PIPE, text=True).stdout.strip()
    assert count == "2", "git work ran in a folder inside a bigger repository: %s commits" % count
    assert "refused: outer repository" in trace, trace
    shown = host_git.run(["-C", str(outer), "ls-files"], stdout=subprocess.PIPE,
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


BOX_TITLE = "Allow this read?"
OFFER = "whose other files are not shown to commands"
SECRET = "kept-beside-the-folder"


def _subfolder(tmp_path):
    """A repository "outer" with a file at its top and a folder "sub" to open; (outer, sub)."""
    outer = tmp_path / "outer"
    _repo(outer)
    (outer / "top.txt").write_text("outside the workspace\n")
    (outer / "sub").mkdir()
    (outer / "sub" / "u.c").write_text(SEED)
    _git(outer, "add", "-A")
    _git(outer, "commit", "-q", "-m", "two")
    return outer, outer / "sub"


def _run_turns_answering(tmp_path, ws, turns, answer="n", env_extra=None, then=None):
    """Run the mock agent in @ws through @turns, pressing @answer whenever the read box is on the screen;
    (the tool results, the number of boxes).  @then: called with the session when the run is done."""
    home = tmp_path / "home"    # apart from the workspace: a top that holds the home is never offered
    home.mkdir(exist_ok=True)
    env = agent_env(tmp_path, "@@TURN@@".join(list(turns) + ["DONE looked"]),
                    **dict({"HOME": str(home), "XDG_STATE_HOME": str(tmp_path / "state")}, **(env_extra or {})))
    trace = tmp_path / "ai.trace"
    boxes = []
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("look"); s.key("\r", delay=0.4)

        def answered_or_done():
            if BOX_TITLE in "\n".join(s.display(drain=0)):
                wait_question_readable(s, str(trace))   # a plain key counts after the editor's quiet second
                boxes.append(1)
                s.key(answer, delay=0.8)
                return False
            return "agent done" in read_text(trace)
        assert wait_until(s, answered_or_done, RUN_TIMEOUT_S, what="the run to be done"), read_text(trace)[-800:]
        if then:
            then(s)
    return tool_results(read_text(trace)), len(boxes)


def test_git_in_a_folder_of_a_repository_says_how_to_show_it(tmp_path):
    """Git finds no repository in a subfolder: the model and the pane are told the top and how to ask for
    it, also when the command ends 0, and once in a task."""
    outer, ws = _subfolder(tmp_path)
    pane = []
    results, _ = _run_turns_answering(
        tmp_path, ws, ["TOOL run_command git status; echo x", "TOOL run_command git log; echo y"],
        then=lambda s: pane.append(pane_text_with_history(s, [str(outer), OFFER])))
    assert len(results) == 2, results
    assert OFFER in results[0] and "List %s with list_dir" % outer in results[0], results[0]
    assert OFFER not in results[1], results[1]
    said = "\n".join(pane[0])
    assert str(outer) in said and OFFER in said, said


def test_after_yes_for_the_top_git_reads_and_nothing_is_deleted(tmp_path):
    """Yes for this folder shows the whole repository read only: git lists the folder's change and no file
    as deleted, and nothing outside the folder can be written."""
    outer, ws = _subfolder(tmp_path)
    (ws / "u.c").write_text(SEED + "int changed;\n")
    results, boxes = _run_turns_answering(
        tmp_path, ws, ["TOOL run_command git status -s; echo one", "TOOL list_dir %s" % outer,
                       "TOOL run_command git status -s; echo two", "TOOL run_command echo z > ../top.txt; echo rc=$?"],
        answer="f")
    assert boxes == 1 and len(results) == 4, (boxes, results)
    assert OFFER in results[0], results[0]
    assert " M u.c" in results[2] and " D " not in results[2], results[2]
    assert "Read-only file system" in results[3], results[3]
    assert (outer / "top.txt").read_text() == "outside the workspace\n"


def test_a_no_leaves_the_files_beside_unread(tmp_path):
    """A no to the top keeps the files beside the folder out of a command's reach."""
    outer, ws = _subfolder(tmp_path)
    (outer / ".env").write_text(SECRET + "\n")
    results, boxes = _run_turns_answering(
        tmp_path, ws, ["TOOL run_command git status; echo x", "TOOL list_dir %s" % outer,
                       "TOOL run_command cat ../.env; echo end"])
    assert boxes == 1 and len(results) == 3, (boxes, results)
    assert OFFER in results[0], results[0]
    assert SECRET not in results[2] and "end" in results[2], results[2]


def test_a_top_the_user_said_no_to_is_not_offered(tmp_path):
    """A no to reading the top, given before git was tried, keeps the offer back."""
    outer, ws = _subfolder(tmp_path)
    results, boxes = _run_turns_answering(
        tmp_path, ws, ["TOOL list_dir %s" % outer, "TOOL run_command git status; echo x"])
    assert boxes == 1 and len(results) == 2, (boxes, results)
    assert "not a git repository" in results[1] and OFFER not in results[1], results[1]


def test_a_home_kept_as_a_repository_is_not_offered(tmp_path):
    """The top is the user's home, which is never opened whole: no offer, and the next command runs."""
    outer, ws = _subfolder(tmp_path)
    results, _ = _run_turns_answering(
        tmp_path, ws, ["TOOL run_command git status; echo x", "TOOL run_command echo next-ran"],
        env_extra={"HOME": str(outer)})
    assert len(results) == 2, results
    assert "not a git repository" in results[0] and OFFER not in results[0], results[0]
    assert "next-ran" in results[1], results[1]
