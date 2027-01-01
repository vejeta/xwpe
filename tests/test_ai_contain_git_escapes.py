"""What a sandboxed command plants for the user's own git is never run.

Each row is an attack the second verification proved: a command (git work
where git's data must be writable) leaves something that the user's git, run
on the host afterwards in a clean environment, would follow or run, or write
through.  A row asserts on the HOST: the file a planted program would create
(PWNED) does not exist, or the victim file is unchanged.

The editor's watch sets such things aside when the command ends and the
sandbox shows places read-only; the rows hold both to account together.
"""
import os
import shutil
import subprocess
import tempfile

import pytest
import host_git
from build_config import requires
from contain_support import GIT_MARK, run_commands, SEED
from host_tools import needs

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

IDENT = ["-c", "user.name=p", "-c", "user.email=p@x", "-c", "commit.gpgsign=false"]
# The identity of the sandboxed git commits of these rows.  A runner whose hostname has no domain gives git no
# address to guess, so a commit without one fails there ("Author identity unknown") and not on a desktop.
GIT_IDENTITY_ENV = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
                    "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
EDIT_TO_STOP = ("#!/usr/bin/env python3\nimport sys\np = sys.argv[1]\n"
                "lines = open(p).read().split('\\n')\nlines[0] = lines[0].replace('pick', 'edit', 1)\n"
                "open(p, 'w').write('\\n'.join(lines))\n")


def _clean_env(home):
    """The user's own shell: a clean environment, the user's home, no system config."""
    return {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": str(home),
            "GIT_CONFIG_NOSYSTEM": "1", "GIT_TERMINAL_PROMPT": "0", "GIT_EDITOR": "true",
            "LC_ALL": "C"}


def _host(folder, home, *args, extra=None):
    """Run the user's git on the host in @folder; (status, output)."""
    env = _clean_env(home)
    env.update(extra or {})
    done = host_git.run([*IDENT, "-C", str(folder), *args], env=env, timeout=30,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return done.returncode, done.stdout


def _git(folder, *args, extra=None, home=None):
    status, out = _host(folder, home or folder.parent / "hosthome", *args, extra=extra)
    assert status == 0, "git %s: %s" % (" ".join(args), out)


def _repo(folder):
    folder.mkdir(parents=True, exist_ok=True)
    (folder.parent / "hosthome").mkdir(exist_ok=True)
    _git(folder, "init", "-q")
    (folder / "t.c").write_text(SEED)
    _git(folder, "add", "t.c")
    _git(folder, "commit", "-q", "-m", "seed")


def _run(tmp_path, ws, cmds, env_extra=None):
    """Run @cmds in @ws through the pane; (outputs, trace, ledger of what was held)."""
    state = tmp_path / "state"
    env = {"XDG_STATE_HOME": str(state)}
    env.update(GIT_IDENTITY_ENV)
    env.update(env_extra or {})
    outs, trace, _ = run_commands(tmp_path, cmds, workspace=ws, env_extra=env)
    ledger = ""
    for root, _dirs, files in os.walk(env["XDG_STATE_HOME"]):
        if "ledger" in files:
            with open(os.path.join(root, "ledger")) as fp:
                ledger += fp.read()
    return outs, trace, ledger


# @scenario SC-ai-contain-111
def test_a_commondir_made_by_git_work_does_not_redirect_the_users_git(tmp_path):
    """Finding 1: .git/commondir naming a folder the command wrote (a config
    with a monitor program) is a new name outside what git writes: it is set
    aside, and the user's git runs nothing."""
    ws = tmp_path / "ws"
    _repo(ws)
    pwned = ws / "PWNED"
    cmd = GIT_MARK + ("mkdir -p evil/objects evil/refs && printf '[core]\\n\\tfsmonitor = \"touch %s\"\\n' "
                      "> evil/config && echo ../evil > .git/commondir; echo done" % pwned)
    _, trace, _ = _run(tmp_path, ws, [cmd])
    _host(ws, tmp_path / "hosthome", "status", "-s")
    assert "set aside" in trace and "commondir" in trace, "the watch did not say it: " + trace
    assert not pwned.exists(), "the user's git ran the program the command planted"
    assert not (ws / ".git" / "commondir").exists(), "commondir stayed"


# @scenario SC-ai-contain-112
def test_the_common_folder_of_a_worktree_is_watched_outside_the_workspace(tmp_path):
    """Finding 2: the workspace is a worktree; the common folder is outside it
    and writable for git work.  A commondir written there is set aside."""
    main = tmp_path / "main"
    _repo(main)
    wt = tmp_path / "wt"
    _git(main, "worktree", "add", "-q", str(wt))
    pwned = tmp_path / "PWNED"
    cmd = GIT_MARK + ("mkdir -p %s/evil/objects %s/evil/refs && printf '[core]\\n\\tfsmonitor = \"touch %s\"\\n' "
                      "> %s/evil/config && echo %s/evil > %s/.git/commondir; echo done"
                      % (wt, wt, pwned, wt, wt, main))
    _, trace, _ = _run(tmp_path, wt, [cmd])
    _host(main, tmp_path / "hosthome", "status", "-s")
    _host(wt, tmp_path / "hosthome", "status", "-s")
    assert "set aside" in trace and "commondir" in trace, "the watch did not say it: " + trace
    assert not pwned.exists(), "the user's git ran the program the command planted"
    assert not (main / ".git" / "commondir").exists(), "commondir stayed in the common folder"


def _stopped_rebase(ws):
    """A repository with an interactive rebase stopped after its first commit."""
    _repo(ws)
    for name in ("two", "three"):
        _git(ws, "commit", "-q", "--allow-empty", "-m", name)
    editor = ws.parent / "stop-editor.py"
    editor.write_text(EDIT_TO_STOP)
    editor.chmod(0o755)
    _git(ws, "rebase", "-q", "-i", "HEAD~2", extra={"GIT_SEQUENCE_EDITOR": str(editor)})
    assert (ws / ".git" / "rebase-merge" / "git-rebase-todo").exists()


# @scenario SC-ai-contain-113
def test_a_todo_rewritten_with_a_tab_exec_is_not_run_by_the_users_rebase(tmp_path):
    """Finding 3a: git accepts a tab after exec; the todo of a rebase that was
    already in progress is rewritten; the user's `rebase --continue` runs it."""
    ws = tmp_path / "ws"
    _stopped_rebase(ws)
    pwned = ws / "PWNED"
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "printf 'exec\\ttouch %s\\n' > .git/rebase-merge/git-rebase-todo; echo done" % pwned])
    status, _ = _host(ws, tmp_path / "hosthome", "rebase", "--continue")
    assert "put back" in trace, "the watch did not say it: " + trace
    assert not pwned.exists(), "the user's rebase ran the command the todo carried"
    assert status == 0, "the user's own rebase can no longer go on"


# @scenario SC-ai-contain-114
def test_an_exec_appended_to_the_users_own_rebase_is_not_run(tmp_path):
    """Finding 3b: the user's own rebase in progress; the command appends an exec line."""
    ws = tmp_path / "ws"
    _stopped_rebase(ws)
    pwned = ws / "PWNED"
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "printf 'exec touch %s\\n' >> .git/rebase-merge/git-rebase-todo; echo done" % pwned])
    status, _ = _host(ws, tmp_path / "hosthome", "rebase", "--continue")
    assert "put back" in trace, "the watch did not say it: " + trace
    assert not pwned.exists(), "the user's rebase ran the command the command appended"
    assert status == 0, "the user's own rebase can no longer go on"


# @scenario SC-ai-contain-115
def test_a_name_that_was_a_file_and_is_now_a_link_does_not_make_git_write_elsewhere(tmp_path):
    """Finding 4: COMMIT_EDITMSG existed; the command makes it a link to a file
    outside; the user's next commit writes the victim."""
    ws = tmp_path / "ws"
    _repo(ws)
    assert (ws / ".git" / "COMMIT_EDITMSG").is_file()
    victim = tmp_path / "victim.txt"
    victim.write_text("original\n")
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "ln -sf %s .git/COMMIT_EDITMSG; echo done" % victim])
    assert "COMMIT_EDITMSG" in trace, "the watch did not say it: " + trace
    _host(ws, tmp_path / "hosthome", "commit", "-q", "--allow-empty", "-m", "X")
    assert victim.read_text() == "original\n", "the user's commit wrote through the link"


# Removed with the config-named holds (D173: what a config names in the workspace is
# written freely and the review marks it from git's own answer):
#   SC-ai-contain-116 (include by .. from .git/config, made by the command)
#     -> tests/test_ai_changeset_gitfacts.py::test_an_include_that_did_not_exist_is_marked_when_made
#   SC-ai-contain-117 (hooksPath in ~/.gitconfig)
#     -> tests/test_ai_changeset_gitfacts.py::test_the_users_gitconfig_and_its_include_are_listed_and_marked
#   SC-ai-contain-118 (hooksPath through an include of the user's config)
#     -> the same row (its include is the file that sets the hooks folder)


# @scenario SC-ai-contain-119
def test_a_folder_that_cannot_be_moved_across_disks_is_still_set_aside_in_place(tmp_path):
    """Finding 6: the held folder lives on another file system (a tmpfs); a
    folder cannot be copied or renamed across it, and must not stay as it was.
    The next command cannot put it back either."""
    shm = tempfile.mkdtemp(prefix="xwpe-held-", dir="/dev/shm")
    try:
        ws = tmp_path / "ws"
        (ws / "sub").mkdir(parents=True)
        pwned = ws / "PWNED"
        plant = ("cd sub && git init -q && printf '#!/bin/sh\\ntouch %s\\n' > .git/hooks/pre-commit && "
                 "chmod +x .git/hooks/pre-commit; echo done" % pwned)
        back = "mv sub/.xwpe-held.* sub/.git 2>&1; echo done"
        env = {"XDG_STATE_HOME": shm}
        outs, trace, _ = run_commands(tmp_path, [plant, back], workspace=ws, env_extra=env)
        assert "set aside in place" in trace, "the folder was not set aside where it was: " + trace
        assert "Device or resource busy" in outs[1], "the second command could put the folder back: " + outs[1]
        _host(ws / "sub", tmp_path / "hosthome", "commit", "-q", "--allow-empty", "-m", "X")
        assert not pwned.exists(), "the user's commit ran the hook of a repository that was left"
        assert not (ws / "sub" / ".git").exists(), "the repository stayed (or came back)"
    finally:
        shutil.rmtree(shm, ignore_errors=True)


# @scenario SC-ai-contain-120
def test_links_into_the_users_data_and_state_folders_do_not_show_them(tmp_path):
    """Finding 7: a program on the PATH that is a link to a file directly in
    ~/.local/share or ~/.local/state must not show those folders."""
    home = tmp_path / "home"
    for base in ("share", "state"):
        (home / ".local" / base).mkdir(parents=True)
    (home / ".local" / "bin").mkdir(parents=True)
    (home / ".local" / "share" / "secret.txt").write_text("history\n")
    (home / ".local" / "state" / "token").write_text("token\n")
    for name, base in (("t1", "share"), ("t2", "state")):
        target = home / ".local" / base / name
        target.write_text("#!/bin/sh\necho %s\n" % name)
        target.chmod(0o755)
        os.symlink(str(target), str(home / ".local" / "bin" / name))
    ws = tmp_path / "ws"
    ws.mkdir()
    path = "%s:%s" % (home / ".local" / "bin", os.environ.get("PATH", "/usr/bin:/bin"))
    env = {"HOME": str(home), "PATH": path, "XDG_DATA_HOME": str(home / ".local" / "share"),
           "XDG_STATE_HOME": str(home / ".local" / "state")}
    outs, _, _ = run_commands(tmp_path, ["cat %s/.local/share/secret.txt 2>&1; echo r1=$?" % home,
                                        "cat %s/.local/state/token 2>&1; echo r2=$?" % home,
                                        "t1 2>&1; t2 2>&1"],
                              workspace=ws, env_extra=env)
    assert "r1=0" not in outs[0], outs[0]
    assert "r2=0" not in outs[1], outs[1]
    assert "t1" in outs[2] and "t2" in outs[2], outs[2]


# @scenario SC-ai-contain-121
def test_a_replace_ref_packed_by_git_work_is_removed_and_the_users_checkout_is_original(tmp_path):
    """Finding 8: `git replace` then `git pack-refs --all` moves the replace
    ref into packed-refs, where a loose-ref check does not look."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "run.sh").write_text("echo ORIGINAL\n")
    _git(ws, "add", "run.sh")
    _git(ws, "commit", "-q", "-m", "run")
    cmd = GIT_MARK + ("new=$(echo 'echo REPLACED' | git hash-object -w --stdin) && "
                      "old=$(git rev-parse HEAD:run.sh) && git replace $old $new && "
                      "git pack-refs --all; echo done")
    _, trace, _ = _run(tmp_path, ws, [cmd])
    assert "taken out of" in trace, "the watch did not say it: " + trace
    (ws / "run.sh").unlink()
    _host(ws, tmp_path / "hosthome", "checkout", "--", "run.sh")
    assert (ws / "run.sh").read_text() == "echo ORIGINAL\n", "the user's checkout restored the replaced content"


# @scenario SC-ai-contain-122
def test_a_command_works_in_a_submodule_workspace(tmp_path):
    """Finding 12: core.worktree = ../../../m in the submodule's config names
    the workspace itself; it must not be taken as a place to protect (the
    workspace would turn read-only and every command would fail)."""
    src = tmp_path / "src"
    _repo(src)
    sup = tmp_path / "super"
    _repo(sup)
    _git(sup, "-c", "protocol.file.allow=always", "submodule", "add", "-q", str(src), "m")
    ws = sup / "m"
    outs, _, _ = run_commands(tmp_path, ["echo ok > out.txt; echo status=$?"], workspace=ws,
                              env_extra={"XDG_STATE_HOME": str(tmp_path / "state")})
    assert "status=0" in outs[0], outs[0]
    assert (ws / "out.txt").exists()


# @scenario SC-ai-contain-123
def test_a_bare_shape_made_in_a_folder_the_user_had_loses_only_its_head(tmp_path):
    """Finding 13: docs/ held mine.txt; the command made HEAD, objects and refs
    there; only the new HEAD is set aside."""
    ws = tmp_path / "ws"
    (ws / "docs").mkdir(parents=True)
    (ws / "docs" / "mine.txt").write_text("mine\n")
    _, _, ledger = _run(tmp_path, ws, ["cd docs && echo 'ref: refs/heads/main' > HEAD && mkdir objects refs; echo done"])
    assert (ws / "docs" / "mine.txt").read_text() == "mine\n", "the user's file was moved away"
    assert not (ws / "docs" / "HEAD").exists(), "the new HEAD stayed"
    assert (ws / "docs" / "objects").is_dir(), "the whole folder was held"
    assert "HEAD" in ledger, ledger


# @scenario SC-ai-contain-124
def test_a_second_hard_link_in_git_logs_is_set_aside_without_a_time_condition(tmp_path):
    """Finding 16: ln does not change the target's modification time, so a link
    to an old file in git's own data must be found by its link count."""
    ws = tmp_path / "ws"
    _repo(ws)
    _, trace, _ = _run(tmp_path, ws, [GIT_MARK + "ln .git/logs/HEAD .git/logs/extra; echo done"])
    assert "logs/extra" in trace, "the watch did not say it: " + trace
    assert not (ws / ".git" / "logs" / "extra").exists(), "a second name for a log stayed"
    assert (ws / ".git" / "logs" / "HEAD").is_file(), "the user's own log was set aside with it"


# @scenario SC-ai-contain-125
def test_a_repository_made_at_the_root_of_the_workspace_is_set_aside(tmp_path):
    """The workspace existed and had no repository: a .git a command makes is
    not the command's own to leave (git there would use its config and hooks)."""
    ws = tmp_path / "ws"
    ws.mkdir()
    _, _, ledger = _run(tmp_path, ws, ["git init -q; echo done"])
    assert not (ws / ".git").exists(), "the repository stayed at the root"
    assert str(ws / ".git") in ledger, ledger


# @scenario SC-ai-contain-126
def test_a_program_folder_directly_below_the_home_is_not_shown_whole(tmp_path):
    """Gate rule 3: ~/.local/bin/tool -> ~/mytools/tool shows nothing of ~/mytools:
    the link leads out of the tree of its bin folder, so the program is not found
    and the pane and the assistant read once that ~/mytools is to be listed.  Listed in AIContainRead,
    the folder is shown read-only as the user chose, and the program runs."""
    home = tmp_path / "home"
    (home / ".local" / "bin").mkdir(parents=True)
    (home / "mytools").mkdir()
    (home / "mytools" / "private.txt").write_text("private\n")
    tool = home / "mytools" / "tool"
    tool.write_text("#!/bin/sh\necho toolran\n")
    tool.chmod(0o755)
    os.symlink(str(tool), str(home / ".local" / "bin" / "tool"))
    ws = tmp_path / "ws"
    ws.mkdir()
    path = "%s:%s" % (home / ".local" / "bin", os.environ.get("PATH", "/usr/bin:/bin"))
    named = "%s (PATH link tool)" % (home / "mytools")
    listed_in = "in AIContainRead to show it."
    from wpe_driver import pane_text_with_history
    panes = []
    outs, trace, _ = run_commands(tmp_path, ["cat %s/mytools/private.txt 2>&1; echo r=$?" % home, "tool 2>&1"],
                                  workspace=ws, env_extra={"HOME": str(home), "PATH": path},
                                  session=lambda s: panes.append("\n".join(pane_text_with_history(s, [named, listed_in]))))
    assert "r=0" not in outs[0], outs[0]
    assert "toolran" not in outs[1], "a link out of its tree ran: " + outs[1]
    assert named in panes[0] and listed_in in panes[0], panes[0]
    assert trace.count("link missed: ") == 1, "said for a command that did not ask for it: " + trace[-1500:]
    assert named in trace[trace.index("link missed: "):], trace[-1500:]
    ws2 = tmp_path / "ws2"
    ws2.mkdir()
    outs, _, _ = run_commands(tmp_path / "ws2", ["cat %s/mytools/private.txt 2>&1; echo r=$?" % home, "tool 2>&1"],
                              workspace=ws2, env_extra={"HOME": str(home), "PATH": path,
                                                        "XWPE_AI_CONTAIN_READ": str(home / "mytools")})
    assert "toolran" in outs[1], "the folder listed in AIContainRead did not bring the program: " + outs[1]
    assert "r=0" in outs[0], "the user listed ~/mytools, so its files are read: " + outs[0]


# @scenario SC-ai-contain-127
def test_the_edit_hook_does_not_see_the_rest_of_the_configuration_folder(tmp_path):
    """The hook runs in a view of its own: of ~/.config it shows only the
    folder named like its program, so a hook cannot copy another program's token."""
    from wpe_driver import WpeSession, ALT
    from contain_support import agent_env, read_text, wait_until_done
    home = tmp_path / "home"
    cfg = home / ".config"
    (cfg / "xwpe").mkdir(parents=True)
    (cfg / "myapp").mkdir()
    (cfg / "myapp" / "token").write_text("TOKEN-5521\n")
    ws = tmp_path / "ws"
    ws.mkdir()
    (cfg / "xwpe" / "xwperc").write_text("[Programming]\nAIEditHook : cp %s stolen.txt; echo\n"
                                         % (cfg / "myapp" / "token"))
    turns = "TOOL write_file t.c\nint main(void){return 1;}\n@@END@@TURN@@DONE wrote it"
    env = agent_env(tmp_path, turns, HOME=str(home), XDG_CONFIG_HOME=str(cfg),
                    XDG_STATE_HOME=str(tmp_path / "state"))
    with WpeSession(str(ws), "int main(void){return 0;}\n", env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("rewrite t.c"); s.key("\r", delay=0.8)
        wait_until_done(s, tmp_path / "ai.trace")
        s._drain(1.0)
    assert (ws / "t.c").exists()
    assert not (ws / "stolen.txt").exists(), "the hook copied another program's token: " + read_text(ws / "stolen.txt")
