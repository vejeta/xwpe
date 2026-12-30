"""The assistant's review in a project with a folder mounted in it that answers (a container's volume, a bind mount,
a USB stick): c commits, and what the run plants in there decides nothing of a commit.

The folder is a tmpfs, mounted for the editor alone in a namespace of its own.  The rows named "large" lower the
count of entries the look for attributes files ends at.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_mounted_folder.py
"""
import os
import shlex

import pytest

pytest.importorskip("pyte")

import host_git  # noqa: E402
import wpe_driver  # noqa: E402
from host_tools import needs  # noqa: E402
from test_dead_mount import (ASSISTANT_DEADLINE_S, _ask_the_assistant, _assistant_in_the_project,  # noqa: E402
                             _screen, _session, _trace)
from wpe_driver import pane_logical_lines, wait_box_keys, wait_until  # noqa: E402
import gui_owner  # noqa: E402

# Every row mounts its folder in namespaces that `unshare -Urm` makes; a host
# that lets only programs with a security profile have them cannot make the mount.
pytestmark = needs("fact:plain-userns")

SMALL = {"XWPE_TEST_TOOLS": "unshare mount"}
LARGE = dict(SMALL, XWPE_TEST_FAULT="walk-entries:1")
IGNORED = "/starter/\n/trace\n"
MOUNTS = 'mount -t tmpfs none "$1" && printf "kept\\n" > "$1/a.txt" && shift && exec "$@"'


def _project_with_a_mount(tmp_path, monkeypatch, job):
    """A repository whose folder mnt is a tmpfs with a tracked a.txt; the editor's starter for it."""
    def git(*words):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tmp_path), *words], check=True)

    mnt = tmp_path / "mnt"
    mnt.mkdir()
    (mnt / "a.txt").write_text("kept\n")
    (tmp_path / "keep.txt").write_text("kept\n")
    (tmp_path / "job.py").write_text(job)
    (tmp_path / ".gitignore").write_text(IGNORED)
    git("init", "-q")
    git("config", "user.name", "A User")
    git("config", "user.email", "user@example.org")
    git("config", "commit.gpgsign", "false")
    git("config", "filter.shout.clean", "tr a-z A-Z")
    git("add", ".gitignore", "keep.txt", "mnt/a.txt")
    git("commit", "-qm", "one")
    (tmp_path / "starter").mkdir()
    starter = tmp_path / "starter" / "wpe"
    words = ["unshare", "-Urm", "/bin/sh", "-c", MOUNTS, "sh", str(mnt), os.path.abspath(wpe_driver.WPE_BIN)]
    starter.write_text("#!/bin/sh\nexec %s \"$@\"\n" % " ".join(shlex.quote(word) for word in words))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))


def _said(w):
    return "\n".join(pane_logical_lines(w.display(drain=0)))


def _commit_after_the_run(w, tmp_path, answer=None):
    """The run is over and its review is on the screen; c, the message as it is offered, @answer about his hooks."""
    _ask_the_assistant(w)
    assert wait_until(w, lambda: "[AI] +1 -1" in _screen(w), ASSISTANT_DEADLINE_S, what="the review"), \
        _screen(w) + _trace(tmp_path)[-3000:]
    w.goes_to_questions = False
    w.key("c", delay=1.0)
    w.key("\r")
    if answer:
        assert wait_until(w, lambda: "This repository's hooks run at a commit" in _screen(w), ASSISTANT_DEADLINE_S,
                          what="the question about the hooks"), _screen(w) + _trace(tmp_path)[-3000:]
        wait_box_keys(w, str(tmp_path / "trace"), gui_owner.box_settled("commit-hooks-on-your-files"),
                      ASSISTANT_DEADLINE_S)
        w.key(answer)
    assert wait_until(w, lambda: "changeset commit end" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                      what="the answer to c"), _screen(w) + _trace(tmp_path)[-3000:]


def _committed(tmp_path, name):
    return host_git.run(["-C", str(tmp_path), "show", "HEAD:" + name], check=True, capture_output=True, text=True).stdout


# @scenario SC-ai-mounted-folder-1
@needs("unshare", "git")
@pytest.mark.parametrize("name", ["keep.txt", "mnt/a.txt"], ids=["beside", "below"])
@pytest.mark.parametrize("size", [SMALL, LARGE], ids=["small", "large"])
@pytest.mark.parametrize("contain", ["none", ""], ids=["bare", "sandbox"])
def test_c_commits_in_a_project_with_a_mounted_folder(tmp_path, monkeypatch, contain, size, name):
    """c refused for ever: "a folder or a file could not be read", and in the sandbox "could not be started": no
    layer can be laid over a folder that has a mount below it."""
    _project_with_a_mount(tmp_path, monkeypatch, "open('%s', 'w').write('by the run\\n')\n" % name)
    env = dict(_assistant_in_the_project(tmp_path, "python3 job.py", contain), **size)
    with _session(tmp_path, "local.txt", env=env) as w:
        _commit_after_the_run(w, tmp_path)
        assert _committed(tmp_path, name) == "by the run\n", _screen(w) + _trace(tmp_path)[-3000:]


# @scenario SC-ai-mounted-folder-3
@needs("unshare", "git")
@pytest.mark.parametrize("answer, runs, holds", [("y", "ran\n", "by the run\n"), ("n", "", "kept\n")], ids=["yes", "no"])
def test_his_hook_is_asked_about_in_a_project_with_a_mounted_folder(tmp_path, monkeypatch, answer, runs, holds):
    """No private copy can be made there, so the hook runs on his files, and only when he says so."""
    _project_with_a_mount(tmp_path, monkeypatch, "open('keep.txt', 'w').write('by the run\\n')\n")
    ran = tmp_path / "starter" / "ran"
    ran.write_text("")
    hook = tmp_path / ".git" / "hooks" / "pre-commit"
    hook.parent.mkdir(exist_ok=True)
    hook.write_text("#!/bin/sh\necho ran >> '%s'\n" % ran)
    hook.chmod(0o755)
    env = dict(_assistant_in_the_project(tmp_path, "python3 job.py", ""), **SMALL)
    with _session(tmp_path, "local.txt", env=env) as w:
        _commit_after_the_run(w, tmp_path, answer)
        assert _committed(tmp_path, "keep.txt") == holds, _screen(w) + _trace(tmp_path)[-3000:]
    assert ran.read_text() == runs


# @scenario SC-ai-mounted-folder-4
@needs("unshare", "git")
def test_on_his_own_files_a_file_tracked_in_an_ignored_folder_is_committed(tmp_path, monkeypatch):
    """git keeps a file the user added with -f; a new one in that folder stays out of the commit."""
    _project_with_a_mount(tmp_path, monkeypatch,
                          "open('gen/g.c', 'w').write('by the run\\n')\nopen('gen/new.o', 'w').write('o')\n")
    (tmp_path / ".gitignore").write_text(IGNORED + "gen/\n")
    (tmp_path / "gen").mkdir()
    (tmp_path / "gen" / "g.c").write_text("kept\n")
    for words in (["add", "-f", "gen/g.c", ".gitignore"], ["commit", "-qm", "two"]):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tmp_path), *words], check=True)
    hook = tmp_path / ".git" / "hooks" / "pre-commit"
    hook.parent.mkdir(exist_ok=True)
    hook.write_text("#!/bin/sh\nexit 0\n")
    hook.chmod(0o755)
    env = dict(_assistant_in_the_project(tmp_path, "python3 job.py", ""), **SMALL)
    with _session(tmp_path, "local.txt", env=env) as w:
        _commit_after_the_run(w, tmp_path, "y")
        assert _committed(tmp_path, "gen/g.c") == "by the run\n", _screen(w) + _trace(tmp_path)[-3000:]
    listed = host_git.run(["-C", str(tmp_path), "ls-files", "gen"], check=True, capture_output=True, text=True).stdout
    assert listed.split() == ["gen/g.c"]


# @scenario SC-ai-mounted-folder-2
@needs("unshare", "git")
@pytest.mark.parametrize("size", [SMALL, LARGE], ids=["small", "large"])
@pytest.mark.parametrize("contain", ["none", ""], ids=["bare", "sandbox"])
def test_attributes_planted_below_the_mount_reach_no_commit(tmp_path, monkeypatch, contain, size):
    """The run plants a filter beside the file it changed there: nothing is committed, and the pane names it."""
    _project_with_a_mount(tmp_path, monkeypatch,
                          "open('mnt/a.txt', 'w').write('by the run\\n')\n"
                          "open('mnt/.gitattributes', 'w').write('* filter=shout\\n')\n")
    env = dict(_assistant_in_the_project(tmp_path, "python3 job.py", contain), **size)
    with _session(tmp_path, "local.txt", env=env) as w:
        _commit_after_the_run(w, tmp_path)
        assert _committed(tmp_path, "mnt/a.txt") == "kept\n", _screen(w)
        assert "commit attributes asked=2 refused=1" in _trace(tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
