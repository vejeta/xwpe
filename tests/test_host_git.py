"""The owner of the row's git: a commit leaves nothing running and nothing to collect.

A row's own `git commit` starts git's upkeep as a process of its own, detached from the call.  A pytest
worker is the child subreaper of its rows, so that process came back to the worker and ended there as an
entry nobody collected, one per commit.  tests/host_git.py makes git do the upkeep inside the call.  The
rows read the direct children of pytest right after the call, before any owner end sweeps them.
"""
import os
import re
import stat
import subprocess

import pytest

import gui_owner
import host_git
import test_ai_changeset as review_rows
import test_ai_contain_git_escapes as escapes
from host_tools import needs

pytestmark = needs("git")
# Off Linux there is no child subreaper: a detached git goes to launchd or init, never to pytest, so
# there is nothing for these rows to count.  The refused table is asked everywhere.
READS_CHILDREN = pytest.mark.skipif(not gui_owner.IS_LINUX,
                                    reason="the row reads the children lists of a child subreaper")

DETACHING_GIT = (2, 47)
# How long the detached upkeep of an empty commit in a new repository may run before the row gives up.
UPKEEP_END_S = 30
HOOK_MODE = stat.S_IRWXU
DETACHED_CONFIG = "[maintenance]\n\tautoDetach = true\n[gc]\n\tautoDetach = true\n"
DETACH_KEYS = r"^(maintenance|gc)\.autodetach$"
DETACHED_SETTINGS = ["gc.autodetach true", "maintenance.autodetach true"]


def _env(home):
    """The environment of a row's git: a home of its own and nothing of the user's."""
    return {"PATH": os.environ["PATH"], "HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"),
            "GIT_CONFIG_NOSYSTEM": "1"}


def _repo(tmp_path, env):
    """A repository in a folder of the row, made through the owner, and the folder."""
    folder = tmp_path / "repo"
    folder.mkdir()
    host_git.run(["init", "-q", str(folder)], env=env, check=True)
    return folder


def _children():
    """{pid: stat fields} of the direct children of pytest, in any state."""
    assert gui_owner.subreaper_set(), "pytest is not the child subreaper"
    return {pid: fields for pid, fields in gui_owner._direct_children_linux(os.getpid())}


def _commit_words(message="one"):
    """The words of an empty commit by the row's identity."""
    return list(host_git.IDENTITY) + ["commit", "-q", "--allow-empty", "-m", message]


def _new_children(before):
    """{pid: fields} of the children of pytest that were not there before."""
    return {pid: fields for pid, fields in _children().items() if pid not in before}


def _git_version():
    """(major, minor) of the machine's git."""
    said = host_git.run(["--version"], capture_output=True, text=True, check=True).stdout
    found = re.search(r"(\d+)\.(\d+)", said)
    return int(found.group(1)), int(found.group(2))


def _global_settings(env):
    """The two upkeep keys as the row's home gives them, read through the owner with --global."""
    said = host_git.run(["config", "--global", "--get-regexp", DETACH_KEYS], env=env, check=False,
                        capture_output=True, text=True).stdout
    return sorted(said.splitlines())


def _write_hook(folder, name, text):
    """An executable hook of the repository."""
    hook = folder / ".git" / "hooks" / name
    hook.write_text("#!/bin/sh\n" + text)
    hook.chmod(HOOK_MODE)


def _fields_once_ended(pid):
    """The stat fields of the detached git once it has ended, still uncollected.

    git's detach forks, lets the commit return, and only then calls setsid in the child, so a read taken
    as the commit returns can still show the caller's session.  The ended process's fields are final."""
    watch = gui_owner.watch_process(pid)
    try:
        assert watch.wait(UPKEEP_END_S * gui_owner.wait_scale()), "the detached git did not end"
    finally:
        watch.close()
    return gui_owner._stat_fields(pid)


def _collect(pids):
    """Wait for the detached children by their own pids, so nothing is left to the sweep."""
    for pid in pids:
        os.waitpid(pid, 0)


# @scenario SC-harness-owner-104
@READS_CHILDREN
def test_a_commit_through_the_owner_leaves_no_process_behind(tmp_path):
    """git does its upkeep inside the call: after the commit nothing of it runs and nothing waits to be
    collected, so the worker does not pile up one ended process per commit."""
    env = _env(tmp_path)
    folder = _repo(tmp_path, env)
    before = _children()
    host_git.run(_commit_words(), cwd=folder, env=env, check=True)
    left = _new_children(before)
    assert not left, "the commit left children of pytest: %s" % sorted(left)


# @scenario SC-harness-owner-105
@READS_CHILDREN
def test_a_commit_outside_the_owner_leaves_what_this_git_detaches(tmp_path):
    """The premise: the same commit started without the owner leaves one detached git in a session of its
    own when this git is 2.47 or later, and none before.  It is what the owner prevents."""
    env = _env(tmp_path)
    folder = _repo(tmp_path, env)
    before = _children()
    subprocess.run([host_git.real_path()] + _commit_words(), cwd=folder, env=env, check=True,
                   timeout=UPKEEP_END_S * gui_owner.wait_scale())
    left = _new_children(before)
    try:
        if _git_version() < DETACHING_GIT:
            assert not left, "this git detaches nothing, yet left %s" % sorted(left)
            return
        assert len(left) == 1, "expected one detached git, found %s" % sorted(left)
        (pid, _), = left.items()
        fields = _fields_once_ended(pid)
        assert gui_owner.command_name(pid) == "git"
        assert int(fields[gui_owner.STAT_SESSION]) == pid, "the detached git is not a session leader"
    finally:
        _collect(left)


# @scenario SC-harness-owner-106
@READS_CHILDREN
def test_the_rows_own_config_table_reaches_git_untouched(tmp_path):
    """A row's GIT_CONFIG_COUNT table reaches git byte for byte, in the commit's hook too, and the commit
    still leaves nothing behind."""
    env = _env(tmp_path)
    env.update({"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "core.abbrev", "GIT_CONFIG_VALUE_0": "12"})
    folder = _repo(tmp_path, env)
    seen = tmp_path / "seen"
    _write_hook(folder, "post-commit",
                "printf '%%s\\n%%s\\n%%s\\n' \"$GIT_CONFIG_COUNT\" \"$GIT_CONFIG_KEY_0\" "
                "\"$GIT_CONFIG_VALUE_0\" > '%s'\ngit config core.abbrev >> '%s'\n" % (seen, seen))
    before = _children()
    host_git.run(_commit_words(), cwd=folder, env=env, check=True)
    assert seen.read_text().split() == ["1", "core.abbrev", "12", "12"]
    assert not _new_children(before)


# @scenario SC-harness-owner-107
def test_a_config_table_git_refuses_is_refused_in_gits_words(tmp_path):
    """A table git must refuse is not rewritten by the owner: git says so in its own words."""
    env = _env(tmp_path)
    env["GIT_CONFIG_COUNT"] = "x"
    folder = _repo(tmp_path, _env(tmp_path))
    done = host_git.run(["status"], cwd=folder, env=env, check=False, capture_output=True, text=True)
    assert done.returncode == 128
    assert "GIT_CONFIG_COUNT" in done.stdout + done.stderr


# @scenario SC-harness-owner-108
@READS_CHILDREN
def test_a_global_config_that_asks_for_detached_upkeep_does_not_win(tmp_path):
    """The row's home asks git for detached upkeep in both keys; the command line of the owner wins, and
    the commit leaves nothing behind."""
    env = _env(tmp_path)
    (tmp_path / ".gitconfig").write_text(DETACHED_CONFIG)
    folder = _repo(tmp_path, env)
    assert _global_settings(env) == DETACHED_SETTINGS, "git does not read the row's home"
    before = _children()
    host_git.run(_commit_words(), cwd=folder, env=env, check=True)
    left = _new_children(before)
    assert not left, "the home's setting won: %s" % sorted(left)


# @scenario SC-harness-owner-109
@READS_CHILDREN
def test_a_commit_made_by_a_hook_of_the_rows_commit_leaves_none(tmp_path):
    """A hook that commits once more starts a git of its own; it reads the owner's settings through the
    environment git hands it, so the two commits leave nothing behind."""
    env = _env(tmp_path)
    folder = _repo(tmp_path, env)
    marker = tmp_path / "again"
    _write_hook(folder, "post-commit",
                "[ -e '%s' ] && exit 0\n: > '%s'\ngit -c user.name=t -c user.email=t@t commit -q "
                "--allow-empty -m again\n" % (marker, marker))
    before = _children()
    host_git.run(_commit_words(), cwd=folder, env=env, check=True)
    counted = host_git.run(["rev-list", "--count", "HEAD"], cwd=folder, env=env, check=True,
                           capture_output=True, text=True)
    assert counted.stdout.strip() == "2"
    left = _new_children(before)
    assert not left, "the hook's commit left %s" % sorted(left)


# @scenario SC-harness-owner-110
@READS_CHILDREN
def test_a_repository_made_by_the_shared_helper_leaves_no_process_behind(tmp_path):
    """The repository most contain rows start from (init, add, commit by the shared helper, which 25 files
    import) leaves nothing of git running or waiting to be collected, so those rows do not pile up one
    ended process per commit in the worker."""
    folder = tmp_path / "ws"
    before = _children()
    escapes._repo(folder)
    assert (folder / ".git").is_dir(), "the shared helper made no repository"
    left = _new_children(before)
    assert not left, "the shared helper's repository left children of pytest: %s" % sorted(left)


MACHINE_HOME = os.environ.get("HOME", "")
IDENTITY_WORDS = [*host_git.IDENTITY, "commit", "-q", "-m", "x"]
BARE_WORDS = ["commit", "-q", "-m", "x"]
FOUR_NAMES = {"GIT_AUTHOR_NAME": "a", "GIT_AUTHOR_EMAIL": "a@a",
              "GIT_COMMITTER_NAME": "c", "GIT_COMMITTER_EMAIL": "c@c"}


def _refused(words, **how):
    """The sentence host_git gives for a commit that leans on the machine, or "" when it lets it pass."""
    try:
        host_git.check_row_commit(words, how)
    except host_git.MachineIdentity as refusal:
        return str(refusal)
    return ""


# @scenario SC-harness-owner-111
@pytest.mark.parametrize("command", ["commit", "merge", "cherry-pick", "rebase", "revert", "stash", "am", "pull"])
def test_a_commit_that_names_no_identity_is_refused_whatever_the_machine_has(tmp_path, command):
    """Whether a row's commit works on a machine with an account name, a host name and a global config is
    not the row's to rely on: the runner has none of them.  The owner refuses the call, with the sentence
    that names the missing part, before git runs."""
    said = _refused([command, "-q"], env={"HOME": str(tmp_path), "PATH": "/usr/bin"})
    assert "author or committer" in said, said


# @scenario SC-harness-owner-111
def test_a_commit_whose_signing_is_left_to_the_machine_is_refused(tmp_path):
    """The identity is the row's, but with the whole environment of the machine (no env of its own) a
    global commit.gpgsign still decides whether it signs."""
    assert "signing" in _refused(IDENTITY_WORDS), "the inherited environment was let through"
    assert "signing" in _refused(IDENTITY_WORDS, env={"HOME": MACHINE_HOME, "PATH": "/usr/bin"}), \
        "the machine's own home was let through"


# @scenario SC-harness-owner-111
@pytest.mark.parametrize("how", [
    {"env": {"HOME": "/row/home", "PATH": "/usr/bin"}},
    {"env": {"GIT_CONFIG_GLOBAL": "/dev/null", "PATH": "/usr/bin"}},
])
def test_a_commit_with_its_identity_and_an_env_of_its_own_passes(how):
    assert _refused(IDENTITY_WORDS, **how) == ""
    assert _refused(BARE_WORDS, env=dict(FOUR_NAMES, HOME="/row/home")) == "", "the four names are an identity"


# @scenario SC-harness-owner-111
def test_the_signing_decision_on_the_command_line_is_the_rows_own():
    assert _refused([*IDENTITY_WORDS[:4], "-c", "commit.gpgsign=false", "commit", "-q"]) == ""


# @scenario SC-harness-owner-111
def test_the_repositorys_own_user_is_an_identity_of_the_row(tmp_path):
    folder = tmp_path / "r"
    (folder / ".git").mkdir(parents=True)
    (folder / ".git" / "config").write_text("[core]\n\tbare = false\n[user]\n\tname = r\n\temail = r@r\n")
    env = {"HOME": str(tmp_path), "PATH": "/usr/bin"}
    assert _refused(["commit", "-q"], cwd=str(folder), env=env) == ""
    assert _refused(["-C", str(folder), "commit", "-q"], env=env) == ""
    assert "author or committer" in _refused(["-C", str(tmp_path), "commit", "-q"], env=env)


# @scenario SC-harness-owner-111
def test_a_command_that_writes_no_commit_is_not_asked_for_one():
    for words in (["status", "-s"], ["log", "-1"], ["-C", "/x", "-c", "a=b", "diff"], ["cat-file", "commit", "HEAD"],
                  ["config", "--get", "user.name"], ["commit-tree", "HEAD^{tree}"]):
        assert _refused(words, env={"HOME": "/row/home"}) == "", words


# @scenario SC-harness-owner-111
def test_a_commit_made_in_a_home_with_no_identity_and_no_guessing_works_when_the_row_names_its_own(tmp_path):
    """The runner's account has no name, so git cannot guess one (user.useConfigOnly stands for that
    here): the row that names its identity and its signing commits, and the commit carries them."""
    home = tmp_path / "home"
    home.mkdir()
    env = {"PATH": os.environ["PATH"], "HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"),
           "GIT_CONFIG_NOSYSTEM": "1", "GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "user.useConfigOnly",
           "GIT_CONFIG_VALUE_0": "true"}
    folder = _repo(tmp_path, env)
    host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "commit", "-q", "--allow-empty", "-m", "x"],
                 cwd=folder, env=env, check=True)
    shown = host_git.run(["log", "-1", "--format=%an|%ae|%cn|%ce"], cwd=folder, env=env, check=True,
                         capture_output=True, text=True)
    assert shown.stdout.strip() == "t|t@t|t|t@t", shown.stdout
    guessed = host_git.run(["-C", str(folder), "var", "GIT_COMMITTER_IDENT"], env=env, capture_output=True, text=True)
    assert guessed.returncode != 0, "git guessed an identity here, so this row cannot stand for the runner"


# @scenario SC-harness-owner-111
def test_the_repository_of_the_review_rows_names_the_user_of_the_editors_commit(tmp_path):
    """The commit of a review is made by the editor's git, which no row gives an identity on the command line: the
    repository has one, so it commits also where git makes none up (user.useConfigOnly stands for the runner)."""
    folder = tmp_path / "ws"
    folder.mkdir()
    review_rows._git_repo(folder)
    (folder / "t.c").write_text("int changed;\n")
    env = gui_owner.tool_env(home=str(tmp_path), extra_env={"GIT_CONFIG_NOSYSTEM": "1"})
    as_the_editor = ["-c", "user.useConfigOnly=true", "commit", "-q", "-a", "-m", "his words"]
    done = host_git.run(as_the_editor, cwd=folder, env=env, capture_output=True, text=True)
    assert done.returncode == 0, done.stderr


# @scenario SC-harness-owner-115
def test_a_row_that_gives_no_environment_gets_the_owners_and_no_copy_of_the_machines(
        tmp_path, monkeypatch):
    """The user's git settings, session and keys never reach a row's git: its
    environment is the owner's tool environment with the home the row names,
    git's fixed settings and the row's additions in words."""
    monkeypatch.setenv("HOST_GIT_CANARY", "machine")
    env = host_git.environment(home=tmp_path, extra={"ADDED": "word"})
    assert "HOST_GIT_CANARY" not in env, "the machine's environment was copied"
    assert env["HOME"] == str(tmp_path) and env["ADDED"] == "word", env
    assert env["GIT_CONFIG_NOSYSTEM"] == "1" and env["GIT_TERMINAL_PROMPT"] == "0", env
    made = host_git.environment()
    assert os.path.isdir(made["HOME"]), "no home was made for a row that named none"
