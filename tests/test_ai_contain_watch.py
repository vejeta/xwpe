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
from pathlib import Path

import pytest
import gui_owner
import host_git
from build_config import requires
from contain_support import (GIT_MARK, REVIEW_KEYS, RUN_TIMEOUT_S, SEED, agent_env, read_text, run_commands,
                             tool_results)
from git_standin import GitStandin
from host_tools import needs
from wpe_driver import (ALT, WpeSession, pane_text_with_history, wait_question_readable, wait_review_answerable,
                        wait_screen, wait_until)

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


def test_the_refusal_below_the_top_says_how_to_allow_git_work(tmp_path):
    """With the top not allowed to be read, the refusal names the two ways to allow it, and claims nothing
    about reading git there."""
    outer, ws = _subfolder(tmp_path)
    results, _ = _run_turns_answering(tmp_path, ws, [GIT_TURN + "git status; echo ran"])
    assert "Yes for this folder" in results[0] and "AIContainRead" in results[0], results[0]
    assert "read-only git still works" not in results[0] and "ran" not in results[0], results[0]


def _below(tmp_path):
    """_subfolder whose commands can commit; (outer, sub, the branch)."""
    outer, ws = _subfolder(tmp_path)
    _git(outer, "config", "user.name", "p")
    _git(outer, "config", "user.email", "p@x")
    _git(outer, "config", "commit.gpgsign", "false")
    return outer, ws, _ref(outer, "--abbrev-ref", "HEAD")


def _ref(folder, *args):
    """What git says of HEAD in @folder."""
    return host_git.run(["-C", str(folder), "rev-parse", *args], check=True,
                        stdout=subprocess.PIPE, text=True).stdout.strip()


def _branch(outer, main, name, rel, text):
    """A branch @name, one commit ahead of @main with @text in @rel; @main is checked out after."""
    _git(outer, "checkout", "-q", "-b", name)
    (outer / rel).write_text(text)
    _git(outer, "add", rel)
    _git(outer, "commit", "-q", "-m", name)
    _git(outer, "checkout", "-q", main)


def _run_listed(tmp_path, ws, turns, listed):
    """The [git] or plain commands of @turns in @ws with @listed in AIContainRead; their results."""
    results, _ = _run_turns_answering(tmp_path, ws, turns,
                                      env_extra={"XWPE_AI_CONTAIN_READ": str(listed)})
    assert len(results) == len(turns), results
    return results


def test_git_work_below_the_top_commits_and_removes_nothing(tmp_path):
    """Yes for the top: add -A and commit from the folder record the folder's change and no removal."""
    outer, ws, _ = _below(tmp_path)
    (ws / "u.c").write_text(SEED + "int changed;\n")
    results, boxes = _run_turns_answering(
        tmp_path, ws, ["TOOL list_dir %s" % outer, GIT_TURN + "git add -A && git commit -qm by-ai; echo rc=$?"],
        answer="f")
    assert boxes == 1 and "rc=0" in results[1], (boxes, results)
    changed = host_git.run(["-C", str(outer), "show", "--name-status", "--format=%s", "HEAD"],
                           stdout=subprocess.PIPE, text=True).stdout.splitlines()
    assert "M\tsub/u.c" in changed and not [c for c in changed if c.startswith("D\t")], changed
    assert all(c.split("\t")[1].startswith("sub/") for c in changed[1:] if c), changed
    assert (outer / "top.txt").read_text() == "outside the workspace\n"


def _changed(outer):
    """git's short status of what the whole repository tracks."""
    return host_git.run(["-C", str(outer), "status", "--porcelain", "--untracked-files=no"],stdout=subprocess.PIPE, text=True).stdout


def test_a_stash_that_reaches_outside_starts_nothing_and_one_of_the_folder_works(tmp_path):
    """With a change of the user's outside, a stash would keep the folder's change where pop cannot reach it:
    it does not start; the way it names, a stash of the folder alone, goes and comes back."""
    outer, ws, _ = _below(tmp_path)
    (outer / "top.txt").write_text("the user's own\n")
    (ws / "u.c").write_text(SEED + "int changed;\n")
    results = _run_listed(tmp_path, ws, [GIT_TURN + "git stash; echo rc=$?; git stash list; cat u.c",
                                         GIT_TURN + "git stash push -q -- . && git stash pop -q; echo rc=$?"], outer)
    assert "git stash push -- ." in results[0] and "rc=1" in results[0], results[0]
    assert "stash@{" not in results[0] and "int changed;" in results[0], results[0]
    assert "rc=0" in results[1] and (ws / "u.c").read_text() == SEED + "int changed;\n", results[1]
    assert (outer / "top.txt").read_text() == "the user's own\n", results


@pytest.mark.parametrize("command, says", [
    ("git stash pop", "this stash changes files outside"), ("git bisect start", "git bisect changes to commits"),
    ("git checkout side -- ../top.txt", "can only be read here")])
def test_what_cannot_be_put_right_outside_starts_nothing(tmp_path, command, says):
    """Each of these would leave the index, the stash or HEAD in a state its own undo refuses."""
    outer, ws, main = _below(tmp_path)
    _branch(outer, main, "side", "top.txt", "of the side branch\n")
    (outer / "top.txt").write_text("the user's own\n")
    (ws / "u.c").write_text(SEED + "int changed;\n")
    _git(outer, "stash", "-q")
    results = _run_listed(tmp_path, ws, [GIT_TURN + command + "; echo rc=$?"], outer)
    assert says in results[0] and "open %s" % outer in results[0] and "rc=1" in results[0], results[0]
    assert _changed(outer) == "" and not (outer / ".git" / "BISECT_START").exists(), results[0]


def test_a_repository_that_holds_a_hidden_place_is_not_open_to_git_work(tmp_path):
    """A tracked folder that is the user's ~/.ssh is hidden from commands, so `add -A` would record it as removed."""
    outer, ws, _ = _below(tmp_path)
    (outer / "ssh").mkdir()
    (outer / "ssh" / "config").write_text("Host x\n")
    _git(outer, "add", "-A")
    _git(outer, "commit", "-q", "-m", "ssh")
    home = tmp_path / "home"
    home.mkdir()
    (home / ".ssh").symlink_to(outer / "ssh")
    head = _ref(outer, "HEAD")
    results, _ = _run_turns_answering(
        tmp_path, ws, [GIT_TURN + "git add -A; git commit -qm by-ai; echo ran"],
        env_extra={"XWPE_AI_CONTAIN_READ": str(outer), "HOME": str(home)})
    assert "git work is not available in a folder of this bigger repository" in results[0], results
    assert "ran" not in results[0].split() and _ref(outer, "HEAD") == head and _changed(outer) == "", results


def test_a_top_listed_through_a_link_loses_nothing(tmp_path):
    """AIContainRead names the repository by a way that goes through a link: add -A records no removal."""
    outer, ws, _ = _below(tmp_path)
    (tmp_path / "way").symlink_to(tmp_path)
    (ws / "u.c").write_text(SEED + "int changed;\n")
    results = _run_listed(tmp_path, ws, [GIT_TURN + "git add -A && git commit -qm by-ai; echo rc=$?"],
                          tmp_path / "way" / "outer")
    assert "rc=0" in results[0], results
    said = host_git.run(["-C", str(outer), "show", "--name-status", "--format=", "HEAD"],
                        stdout=subprocess.PIPE, text=True).stdout.splitlines()
    assert "M\tsub/u.c" in said and not [s for s in said if s.startswith("D")], said


@pytest.mark.parametrize("command", [
    "git checkout side", "git switch side", "git checkout -", "git checkout --detach side",
    "git checkout -qb new side", "git switch -c new side", "git checkout -B new side --",
    "git checkout side...side", "git checkout far", "git checkout --no-such-option side",
    "git -C . checkout -f side", "git checkout ':/side'", "GIT_WORK_TREE=. git checkout side",
    "git --literal-pathspecs checkout side", "git switch -- side", "git switch --orphan x",
    "git -c diff.relative=true checkout side", "git -c alias.co='checkout -q' co side"])
def test_a_branch_that_differs_outside_is_not_changed_to(tmp_path, command):
    """Below the top, no form of checkout or switch moves HEAD to files outside the folder that cannot
    be written."""
    outer, ws, main = _below(tmp_path)
    _branch(outer, main, "side", "top.txt", "of the side branch\n")
    _git(outer, "update-ref", "refs/remotes/origin/far", "side")
    _git(outer, "config", "remote.origin.url", "/nowhere")
    _git(outer, "config", "remote.origin.fetch", "+refs/heads/*:refs/remotes/origin/*")
    head = _ref(outer, "HEAD")
    results = _run_listed(tmp_path, ws, [GIT_TURN + command.replace("main", main) + "; echo rc=$?"], outer)
    assert "this branch changes files outside the opened folder; open %s to change to it" % outer in results[0] \
        and "rc=1" in results[0], results[0]
    assert (_ref(outer, "HEAD"), _ref(outer, "--abbrev-ref", "HEAD")) == (head, main), results[0]
    assert (outer / "top.txt").read_text() == "outside the workspace\n"


def test_the_branch_changes_that_leave_the_files_outside_work(tmp_path):
    """A new branch, a branch that differs only inside the folder, and a file taken back."""
    outer, ws, main = _below(tmp_path)
    _branch(outer, main, "near", "sub/u.c", "int near;\n")
    results = _run_listed(tmp_path, ws, [GIT_TURN + "git checkout -q near && git switch -q -c fresh && "
                                         "git checkout -q %s && echo x >> u.c && git checkout -- u.c && "
                                         "echo y >> u.c && git checkout u.c && echo z >> u.c && "
                                         "echo y | git checkout -p && git checkout -q -b more; echo rc=$?"
                                         % main], outer)
    assert "rc=0" in results[0] and _ref(outer, "--abbrev-ref", "HEAD") == "more", results[0]


def test_hooks_and_config_of_the_top_stay_read_only(tmp_path):
    """Git work below the top writes no hook and no setting of the repository."""
    outer, ws, _ = _below(tmp_path)
    before = (outer / ".git" / "config").read_text()
    results = _run_listed(tmp_path, ws, [GIT_TURN + "echo x > ../.git/hooks/pre-commit; echo rc=$?; "
                                         "git config core.pager x; echo rc=$?"], outer)
    assert not (outer / ".git" / "hooks" / "pre-commit").exists(), results[0]
    assert (outer / ".git" / "config").read_text() == before, results[0]
    assert results[0].count("rc=0") == 0 and results[0].count("rc=") == 2, results[0]


def test_a_commit_made_below_the_top_is_named_and_stays(tmp_path):
    """The review names the commit made from the folder, and r leaves it."""
    outer, ws, _ = _below(tmp_path)
    seen, said, last, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "echo x >> u.c; git commit -am by-ai"],
                                         listed=outer)
    short, subject = _head(outer)
    assert subject == "by-ai" and (ws / "u.c").read_text() == SEED, (short, subject, seen)
    assert said == ["[AI] 1 commit made by the assistant stays: %s by-ai" % short], (said, seen)
    assert last == ["[AI] files reverted; commit %s stays (git reset --soft HEAD~1 undoes it)" % short], last


MOVED = "files outside the opened folder stay as they were before"


@pytest.mark.parametrize("work, named", [
    ("git add -A && git commit -qm by-ai", None), ("git reset -q --soft side", "top.txt"),
    ("git reset -q side~1", None), ("git update-ref --no-deref HEAD side", "top.txt")])
def test_only_a_file_outside_that_did_not_follow_head_is_named(tmp_path, work, named):
    """A commit of what the user had staged outside, with a later change of his on the disk, says nothing."""
    outer, ws, main = _below(tmp_path)
    _branch(outer, main, "side", "top.txt", "of the side branch\n")
    if not named:
        (outer / "top.txt").write_text("staged by the user\n")
        _git(outer, "add", "top.txt")
        (outer / "top.txt").write_text("and changed again\n")
        work = work.replace("add -A", "add .")
    results = _run_listed(tmp_path, ws, [GIT_TURN + "echo x >> u.c; " + work + "; echo rc=$?"], outer)
    assert "rc=0" in results[0] and (MOVED in results[0]) == bool(named), results[0]
    assert not named or "before: %s. In a terminal at %s" % (named, outer) in results[0], results[0]


def test_the_offer_promises_no_git_work_below_a_linked_worktree(tmp_path):
    """Git work stays refused there, also after the yes, so the offer names the reading only."""
    outer, _, _ = _below(tmp_path)
    _git(outer, "worktree", "add", "-q", "-b", "wt", str(tmp_path / "wt"))
    results, _ = _run_turns_answering(tmp_path, tmp_path / "wt" / "sub", ["TOOL run_command git status; echo x"])
    assert OFFER in results[0] and "[git]" not in results[0], results[0]


def test_a_checkout_by_an_alias_is_told_after_the_fact(tmp_path):
    """An alias that starts a shell passes the guard by: the result and the pane say HEAD moved and which files
    outside are old."""
    outer, ws, main = _below(tmp_path)
    _branch(outer, main, "side", "top.txt", "of the side branch\n")
    _git(outer, "config", "alias.co", "!git checkout")
    pane = []
    results, _ = _run_turns_answering(
        tmp_path, ws, [GIT_TURN + "git co -q side; echo rc=$?"], env_extra={"XWPE_AI_CONTAIN_READ": str(outer)},
        then=lambda s: pane.append(pane_text_with_history(_at_the_end(s), [MOVED])))
    assert "rc=0" in results[0] and _ref(outer, "--abbrev-ref", "HEAD") == "side", results[0]
    assert MOVED in results[0] and "top.txt" in results[0], results[0]
    assert MOVED in "\n".join(pane[0]), pane[0]


def test_a_merge_stopped_by_the_files_outside_says_why(tmp_path):
    """git's own error for a merge gets the reason after it."""
    outer, ws, main = _below(tmp_path)
    _branch(outer, main, "side", "top.txt", "of the side branch\n")
    results = _run_listed(tmp_path, ws, [GIT_TURN + "git merge -q side; echo rc=$?"], outer)
    assert "rc=0" not in results[0] and "open %s" % outer in results[0], results[0]
    assert (outer / "top.txt").read_text() == "outside the workspace\n"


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


def _at_the_end(s):
    """The session @s once its screen shows the run's end: Messages opens beside the pane then, and a click
    made before that was aimed at the screen that went."""
    assert wait_screen(s, "The assistant has finished", RUN_TIMEOUT_S), "\n".join(s.display())
    return s


def test_git_in_a_folder_of_a_repository_says_how_to_show_it(tmp_path):
    """Git finds no repository in a subfolder: the model and the pane are told the top and how to ask for
    it, also when the command ends 0, and once in a task."""
    outer, ws = _subfolder(tmp_path)
    pane = []
    results, _ = _run_turns_answering(
        tmp_path, ws, ["TOOL run_command git status; echo x", "TOOL run_command git log; echo y"],
        then=lambda s: pane.append(pane_text_with_history(_at_the_end(s), [str(outer), OFFER])))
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


# @scenario SC-ai-contain-offer-once-shown
@pytest.mark.parametrize("shown", ["listed", "yes-for-this-folder", "sandbox-off"])
def test_a_top_commands_can_read_is_not_offered(tmp_path, shown):
    """Commands see the whole repository already: a git that ran in some other folder brings no offer to show it."""
    outer, ws = _subfolder(tmp_path)
    env = {"listed": {"XWPE_AI_CONTAIN_READ": str(outer)}, "sandbox-off": {"XWPE_AI_CONTAIN": "off"}}.get(shown, {})
    asks = ["TOOL list_dir %s" % outer] if shown == "yes-for-this-folder" else []
    results, _ = _run_turns_answering(
        tmp_path, ws, asks + ["TOOL run_command cat ../top.txt; cd / && git status; echo x"], answer="f", env_extra=env)
    assert "outside the workspace" in results[-1] and "not a git repository" in results[-1], results
    assert OFFER not in results[-1], results[-1]


# @scenario SC-ai-contain-top-taken-back
def test_a_top_taken_back_is_shut_for_the_next_commands(tmp_path):
    """Yes for the top, then Read folders takes it back: in the next task git work is refused with its reason
    and a command no longer reads the files beside the folder."""
    outer, ws = _subfolder(tmp_path)
    trace = tmp_path / "ai.trace"

    def take_back_and_go_on(s):
        s.key(ALT.AI, delay=0.6); s.key("r", delay=0.8); s.key("\r", delay=0.8)
        assert wait_until(s, lambda: "agent read folder withdrawn %s" % outer in read_text(trace), RUN_TIMEOUT_S,
                          what="the folder taken back"), read_text(trace)[-800:]
        s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
        s.key("again", delay=0.1); s.key("\r", delay=0.4)
        assert wait_until(s, lambda: read_text(trace).count("agent done") == 2, RUN_TIMEOUT_S,
                          what="the second task to be done"), read_text(trace)[-800:]

    results, boxes = _run_turns_answering(
        tmp_path, ws, ["TOOL list_dir %s" % outer, GIT_TURN + "git status -s; cat ../top.txt", "DONE first",
                       GIT_TURN + "git status; echo ran", "TOOL run_command cat ../top.txt; echo end"],
        answer="f", then=take_back_and_go_on)
    assert boxes == 1 and len(results) == 4, (boxes, results)
    assert "outside the workspace" in results[1], results[1]
    assert "Yes for this folder" in results[2] and "ran" not in results[2], results[2]
    assert "outside the workspace" not in results[3] and "end" in results[3], results[3]


# What git work of a run leaves in git, said by the review.
STAYS = "made by the assistant stay"
ALL_BACK = "ALL changes reverted to the checkpoint"
GIT_TURN = "TOOL run_command " + GIT_MARK
COMMIT_TURN = GIT_TURN + "echo x >> t.c; git commit -am by-ai"
QUIET_TURN = GIT_TURN + "echo x >> t.c; git commit -qam by-ai"
OFFER_RESET = "git reset"
LONG_AGO = "2001-02-03T04:05:06Z"


def _named_repo(folder):
    """A repository whose commands can commit."""
    _repo(folder)
    _git(folder, "config", "user.name", "p")
    _git(folder, "config", "user.email", "p@x")


def _head(folder):
    """(the short name of HEAD's commit, its subject)."""
    out = host_git.run(["-C", str(folder), "log", "-1", "--format=%h %s"], check=True,
                       stdout=subprocess.PIPE, text=True).stdout
    return tuple(out.strip().split(" ", 1))


def _traced(trace, head):
    """The words the trace holds after @head, one entry each."""
    return [line.split(head, 1)[1] for line in trace.splitlines() if head in line]


def _to_the_review(tmp_path, ws, turns, meanwhile=None, before_r=None, listed=None, after_r=None, more=None):
    """Run the mock agent through @turns, wait for the review and press r when it has keys; (the screen as the
    review stood, the lines on what git keeps, the last lines of r, the trace).  @meanwhile: called while the
    run works; @before_r: called while the review stands open; @listed: a folder in AIContainRead; @after_r:
    called with the session once r is pressed; @more: more of the editor's environment."""
    home = tmp_path / "home"
    home.mkdir(exist_ok=True)
    more = dict({"XWPE_AI_CONTAIN_READ": str(listed)} if listed else {}, **(more or {}))
    env = agent_env(tmp_path, "@@TURN@@".join(list(turns) + ["DONE worked"]),
                    **dict({"HOME": str(home), "XDG_STATE_HOME": str(tmp_path / "state")}, **more))
    trace = Path(env["XWPE_AI_TRACE"])
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("work"); s.key("\r", delay=0.4)
        if meanwhile:
            meanwhile(s)
        assert wait_until(s, lambda: "agent done" in read_text(trace), RUN_TIMEOUT_S, what="the run to be done"), \
            read_text(trace)[-800:]
        wait_review_answerable(s, str(trace))
        if before_r:                       # such a row presses r: its review is on the screen first
            assert wait_screen(s, REVIEW_KEYS, RUN_TIMEOUT_S), read_text(trace)[-3000:]
        seen = "\n".join(s.display(drain=0.5))
        if before_r:
            before_r()
        if REVIEW_KEYS in seen:
            s.key("r", delay=1.0)
            if after_r:
                after_r(s)
            assert wait_until(s, lambda: "changeset revert all failed=" in read_text(trace), RUN_TIMEOUT_S,
                              what="the revert"), read_text(trace)[-800:]
        said = read_text(trace)
    return seen, _traced(said, "changeset git says "), _traced(said, "changeset last line "), said


def test_r_after_a_commit_of_the_run_names_it_and_does_not_say_all(tmp_path):
    """r puts the files back and moves no branch: the review names the commit that stays and what takes it back."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    seen, said, last, _ = _to_the_review(tmp_path, ws, [COMMIT_TURN])
    short, subject = _head(ws)
    assert subject == "by-ai" and (ws / "t.c").read_text() == SEED, (short, subject, seen)
    assert said == ["[AI] 1 commit made by the assistant stays: %s by-ai" % short], said
    assert last == ["[AI] files reverted; commit %s stays (git reset --soft HEAD~1 undoes it)" % short], last
    assert all(len(line) <= 80 for line in said + last), said + last


def test_a_run_that_only_committed_is_not_just_no_files_changed(tmp_path):
    """A run that changed no file but committed ends with a review that names the commits."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    one = "git commit --allow-empty -m n%d"
    seen, said, _, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "; ".join(one % i for i in range(5))])
    assert "no files changed" in seen, seen
    assert len(said) == 1 and said[0].startswith("[AI] 5 commits %s: " % STAYS), said
    assert said[0].endswith(" and 2 more") and len(said[0]) <= 80, said


def test_a_commit_of_the_users_own_is_not_called_the_assistants(tmp_path):
    """A commit the user makes while the run is at work, outside the assistant's git commands, is not counted,
    and no reset that would take it back is offered."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    mine = []

    def commit_meanwhile(s):
        assert wait_until(s, lambda: (ws / "waits").exists(), RUN_TIMEOUT_S, what="the plain command")
        mine.append(_head(ws)[0])
        (ws / "mine.c").write_text("int mine;\n")
        _git(ws, "add", "mine.c")
        _git(ws, "commit", "-q", "-m", "by-me")
        (ws / "go").write_text("")

    _, said, last, _ = _to_the_review(
        tmp_path, ws, [COMMIT_TURN, "TOOL run_command : > waits; until test -e go; do :; done"],
        meanwhile=commit_meanwhile)
    assert said == ["[AI] 1 commit made by the assistant stays: %s by-ai" % mine[0]], said
    assert last == ["[AI] files reverted; the commit %s stays" % mine[0]], last


def _commit_by_me(ws):
    """The user commits a file of their own in a terminal."""
    (ws / "mine.c").write_text("int mine;\n")
    _git(ws, "add", "mine.c")
    _git(ws, "commit", "-q", "-m", "by-me")


def test_a_commit_of_the_users_own_during_git_work_is_not_called_the_assistants(tmp_path):
    """The user commits while a [git] command of the assistant is at work: the words say when the commits were
    made and not by whom, and no reset that would take the user's away is offered."""
    ws = tmp_path / "ws"
    _named_repo(ws)

    def commit_meanwhile(s):
        assert wait_until(s, lambda: (ws / "waits").exists(), RUN_TIMEOUT_S, what="the git command")
        _commit_by_me(ws)
        (ws / "go").write_text("")

    _, said, last, _ = _to_the_review(
        tmp_path, ws, [COMMIT_TURN + "; : > waits; until test -e go; do :; done"], meanwhile=commit_meanwhile)
    assert len(said) == 1 and said[0].startswith("[AI] 2 commits made during the assistant's git work stay: "), said
    assert last == ["[AI] files reverted; 2 commits stay (see above)"], last


def test_a_quiet_commit_is_named_by_its_time_only(tmp_path):
    """git commit -q prints nothing that tells the assistant's commit from one of the user's: no claim, no reset."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _, said, last, _ = _to_the_review(tmp_path, ws, [QUIET_TURN])
    short = _head(ws)[0]
    assert said == ["[AI] 1 commit made during the assistant's git work stays: %s by-ai" % short], said
    assert last == ["[AI] files reverted; the commit %s stays" % short], last


@pytest.mark.parametrize("how", ["ff", "merge"])
def test_the_users_commits_a_merge_brings_are_not_the_assistants(tmp_path, monkeypatch, how):
    """The assistant merges a branch the user worked on: those commits were there before and are not counted."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    with monkeypatch.context() as then:
        then.setenv("GIT_COMMITTER_DATE", LONG_AGO)
        _git(ws, "checkout", "-q", "-b", "feature")
        _commit_by_me(ws)
        _git(ws, "checkout", "-q", "-")
    merge = {"ff": "git merge feature", "merge": "git merge --no-ff -m joined feature"}[how]
    _, said, last, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "echo x >> t.c; " + merge])
    if how == "ff":
        assert len(said) == 1 and " moved from " in said[0], said
    else:
        assert said == ["[AI] 1 commit made during the assistant's git work stays: %s joined" % _head(ws)[0]], said
    assert last and OFFER_RESET not in last[0] and ALL_BACK not in last[0], last


def _push(ws):
    """What a push leaves in the repository: the remote branch's name at the commit."""
    _git(ws, "update-ref", "refs/remotes/origin/main", "HEAD")


def _amend(ws):
    _git(ws, "commit", "-q", "--amend", "-m", "reworded")


def _other_branch(ws):
    _git(ws, "checkout", "-q", "-b", "elsewhere")


def test_no_reset_is_offered_when_head_can_no_longer_be_read(tmp_path):
    """HEAD is damaged while the review stands: r says that git did not say where it is, and names no command."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    seen, said, last, trace = _to_the_review(
        tmp_path, ws, [COMMIT_TURN], before_r=lambda: (ws / ".git" / "HEAD").write_text("no ref and no commit\n"))
    assert STAYS in said[0] and "git did not say where HEAD stands" in said[-1], (said, seen, trace[-3000:])
    assert OFFER_RESET not in "".join(last) and ALL_BACK not in "".join(last), last


GIT_LIMIT_S = 4                    # AIToolTimeout: a git that never answers is ended after it
ESC_LIMIT_S = 120                  # and where he ends the wait himself: never before his key


def _slow_git(tmp_path, limit=GIT_LIMIT_S):
    """(a git that can be held at the questions about the run's commits, the environment that uses it)."""
    git = GitStandin(tmp_path)
    return git, {**git.env(), **gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", limit)}


# @scenario SC-ai-contain-history-unanswered
@pytest.mark.parametrize("how", ["esc", "never-answers"])
def test_no_reset_is_offered_when_git_does_not_answer_at_r(tmp_path, how):
    """Git is slow, or silent for good, when r asks whether the reset still holds: Esc or the limit ends the
    wait, the file is back, and the last line says that the commit stays and names no command."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    git, env = _slow_git(tmp_path, ESC_LIMIT_S if how == "esc" else GIT_LIMIT_S)

    def stop(s):
        assert wait_until(s, git.held_pids, RUN_TIMEOUT_S, what="git to be held"), read_text(git.trace_path)[-800:]
        if how == "esc":
            opened = gui_owner.box_open_line(gui_owner.HISTORY_BOX)
            assert wait_until(s, lambda: opened in read_text(git.trace_path), RUN_TIMEOUT_S, what="the box of the wait")
            s.key("\x1b", delay=0.3)
    try:
        _, said, last, _ = _to_the_review(tmp_path, ws, [COMMIT_TURN], more=env, after_r=stop,
                                          before_r=lambda: git.hold_family(gui_owner.HISTORY_BOX))
    finally:
        git.release()
    assert STAYS in said[0] and (ws / "t.c").read_text() == SEED, said
    assert "git did not say" in "".join(said + last), (said, last)
    assert last and "stays" in last[0] and OFFER_RESET not in last[0] and ALL_BACK not in last[0], last


# @scenario SC-ai-contain-history-unanswered
def test_a_git_that_never_says_what_the_run_committed_does_not_keep_the_review(tmp_path):
    """No question about the run's commits is ever answered: the review still comes, says that HEAD moved and
    not whose the commit is, r puts the file back, and no command is named."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    git, env = _slow_git(tmp_path)
    git.hold_family(gui_owner.HISTORY_BOX)
    try:
        seen, said, last, trace = _to_the_review(tmp_path, ws, [COMMIT_TURN], more=env)
    finally:
        git.release()
    assert "=== AI changeset: 1 change" in seen and (ws / "t.c").read_text() == SEED, (seen, trace[-800:])
    assert " moved from " in said[0] and any("git did not say which commits" in line for line in said), said
    assert all(len(line) <= 80 for line in said + last), said + last
    assert last and OFFER_RESET not in last[0] and ALL_BACK not in last[0], last


@pytest.mark.parametrize("meanwhile", [_commit_by_me, _push, _amend, _other_branch])
def test_no_reset_is_offered_for_a_branch_that_changed_while_the_review_stood(tmp_path, meanwhile):
    """What the review saw may be an hour old: r offers the reset only when it still takes back what it says."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _, said, last, _ = _to_the_review(tmp_path, ws, [COMMIT_TURN], before_r=lambda: meanwhile(ws))
    assert len(said) == 1 and STAYS in said[0], said
    assert last and OFFER_RESET not in last[0] and ALL_BACK not in last[0], last


MAYBE_PUSHED = "may have been pushed"
ALL_BRANCHES = "+refs/heads/*:refs/remotes/origin/*"


@pytest.mark.parametrize("fetch, tracked, offered", [
    (ALL_BRANCHES, None, True),                                   # a push would show, and none does
    (None, None, False),                                          # a remote that keeps no branch here
    ("+refs/heads/only:refs/remotes/origin/only", None, False),   # a clone of another branch alone
    (ALL_BRANCHES, "/nowhere/else", False)],                      # the branch goes to an address
    ids=["shows", "no_fetch_line", "other_branch_only", "an_address"])
def test_the_reset_is_offered_only_where_a_push_would_show(tmp_path, fetch, tracked, offered):
    """Where a push leaves no remote branch behind, r cannot tell whether others have the commit: it says so."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    branch = host_git.run(["-C", str(ws), "symbolic-ref", "--short", "HEAD"], check=True,
                          stdout=subprocess.PIPE, text=True).stdout.strip()
    _git(ws, "config", "remote.origin.url", "/nowhere")
    if fetch:
        _git(ws, "config", "remote.origin.fetch", fetch)
    if tracked:
        _git(ws, "config", "branch.%s.remote" % branch, tracked)
    _, _, last, _ = _to_the_review(tmp_path, ws, [COMMIT_TURN])
    short = _head(ws)[0]
    assert last == [("[AI] files reverted; commit %s stays (git reset --soft HEAD~1 undoes it)" if offered else
                     "[AI] files reverted; the commit %s stays: it " + MAYBE_PUSHED) % short], last


@pytest.mark.parametrize("command, offered", [("git push ../there HEAD:refs/heads/x", False),
                                              ("git stash push; echo pushd", True)], ids=["push", "stash"])
def test_a_push_of_the_run_to_an_address_takes_the_reset_away(tmp_path, command, offered):
    """A push to an address leaves nothing in the repository; `git stash push` is none."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _, _, last, _ = _to_the_review(tmp_path, ws, [COMMIT_TURN, "TOOL run_command " + command])
    assert last and (OFFER_RESET in last[0]) == offered and (MAYBE_PUSHED in last[0]) != offered, last


@pytest.mark.parametrize("work", ["git commit --amend -am again","git checkout --detach; git commit -am loose",
                                  "git commit -am one; git merge --no-ff -m two side"])
def test_no_reset_is_offered_for_other_work_than_commits_in_a_line(tmp_path, work):
    """An amend, a commit on no branch, a merge: `git reset --soft HEAD~N` is not what undoes them."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _git(ws, "checkout", "-q", "-b", "side")
    _commit_by_me(ws)
    _git(ws, "checkout", "-q", "-")
    _, said, last, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "echo x >> t.c; " + work])
    assert said and any("stay" in line for line in said), said
    assert last and OFFER_RESET not in last[0] and ALL_BACK not in last[0], last


def test_a_branch_made_and_committed_on_in_one_command_names_both(tmp_path):
    """A new branch with a commit: the review names where HEAD is and the commit that stays there."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _, said, last, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "git checkout -b other; echo x >> t.c; git commit -am by-ai"])
    short = _head(ws)[0]
    assert len(said) == 2 and said[0].startswith("[AI] HEAD is on other now, it was on "), said
    assert said[1] == "[AI] 1 commit made by the assistant stays: %s by-ai" % short, said
    assert last == ["[AI] files reverted; the commit %s stays" % short], last


def test_a_strange_subject_and_a_long_branch_stay_plain_text(tmp_path):
    """Control characters, a right-to-left mark and 10,000 bytes of subject on a branch of 200 letters: one short
    line, and nothing in it that acts on the screen."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _git(ws, "checkout", "-q", "-b", "b" * 200)
    subject = "a\x1b[31mred\x07\u202etfel" + "z" * 10000
    (ws / "msg").write_text(subject)
    seen, said, last, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "echo x >> t.c; git commit -a -F msg"])
    assert len(said) == 1 and len(said[0]) <= 80 and STAYS in said[0], said
    assert not any(ch in said[0] for ch in "\x1b\x07\u202e"), said
    assert "\u202e" not in seen, seen
    assert last and "HEAD~1" in last[0], last


def test_a_repository_with_no_commit_yet_reviews_as_before(tmp_path):
    """The first commit of a repository is named, and no reset is offered: there is nothing under it."""
    ws = tmp_path / "ws"
    ws.mkdir()
    _git(ws, "init", "-q")
    _git(ws, "config", "user.name", "p")
    _git(ws, "config", "user.email", "p@x")
    (ws / "t.c").write_text(SEED)
    _, said, last, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "echo x >> t.c; git add t.c; git commit -m first"])
    assert said == ["[AI] 1 commit made by the assistant stays: %s first" % _head(ws)[0]], said
    assert last == ["[AI] files reverted; the commit %s stays" % _head(ws)[0]], last


@pytest.mark.parametrize("kind", ["--depth=1", "--filter=tree:0"])
def test_a_clone_without_its_whole_history_is_asked_without_fetching_or_running_anything(tmp_path, kind):
    """A shallow or partial clone whose origin is gone, with a program of the settings set for signatures: the
    review names the commit all the same, and the program never ran."""
    origin, ws, ran = tmp_path / "origin", tmp_path / "ws", tmp_path / "ran"
    _named_repo(origin)
    _commit_by_me(origin)
    _git(origin, "config", "uploadpack.allowFilter", "true")
    _git(tmp_path, "clone", "-q", kind, origin.as_uri(), str(ws))
    origin.rename(tmp_path / "gone")
    program = tmp_path / "program"
    program.write_text("#!/bin/sh\n: > %s\n" % ran)
    program.chmod(0o755)
    for name, value in (("user.name", "p"), ("user.email", "p@x"), ("log.showSignature", "true"),
                        ("gpg.program", str(program)), ("core.pager", str(program)), ("pager.log", "true")):
        _git(ws, "config", name, value)
    _, said, last, _ = _to_the_review(tmp_path, ws, [COMMIT_TURN])
    assert said == ["[AI] 1 commit made by the assistant stays: %s by-ai" % _head(ws)[0]], said
    assert last and "HEAD~1" in last[0], last
    assert not ran.exists()


def test_the_commit_of_c_is_not_the_assistants_at_the_next_review(tmp_path):
    """After c the next run starts from the user's commit: its review names what that run made, and no more."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    env = agent_env(tmp_path, "@@TURN@@".join([COMMIT_TURN, "TOOL run_command echo y >> t.c", "DONE one",
                                              GIT_TURN + "echo z >> t.c; git commit -am second", "DONE two"]),
                    HOME=str(tmp_path), XDG_STATE_HOME=str(tmp_path / "state"))
    trace = tmp_path / "ai.trace"
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g"); s.key("work"); s.key("\r", delay=0.4)
        wait_review_answerable(s, str(trace))
        first = _head(ws)[0]
        s.key("c", delay=0.8); s.key("\r", delay=1.0)
        assert wait_until(s, lambda: _head(ws)[0] != first, RUN_TIMEOUT_S, what="the commit of c")
        by_c = _head(ws)[0]
        s.key(ALT.AI); s.key("g"); s.key("more"); s.key("\r", delay=0.4)
        assert wait_until(s, lambda: len(_traced(read_text(trace), "changeset git says ")) > 1, RUN_TIMEOUT_S,
                          what="the second review"), read_text(trace)[-800:]
        said = _traced(read_text(trace), "changeset git says ")
    assert said == ["[AI] 1 commit made by the assistant stays: %s by-ai" % first,
                    "[AI] 1 commit made by the assistant stays: %s second" % _head(ws)[0]], (by_c, said)


def test_a_branch_the_run_left_is_named(tmp_path):
    """A run that changes to another branch leaves HEAD there: the review says where HEAD is."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    _, said, _, _ = _to_the_review(tmp_path, ws, [GIT_TURN + "git checkout -q -b other"])
    assert len(said) == 1 and said[0].startswith("[AI] HEAD is on other now, it was on "), said


def test_a_run_without_git_work_says_what_it_said(tmp_path):
    """A run with no git work: the review says nothing of commits, and r says all is reverted."""
    ws = tmp_path / "ws"
    _named_repo(ws)
    seen, said, last, trace = _to_the_review(tmp_path, ws, ["TOOL run_command echo x >> t.c"])
    assert "=== AI changeset: 1 change" in seen, seen
    assert said == [] and last == ["[AI] " + ALL_BACK] and "changeset commits=" not in trace, (said, last)
