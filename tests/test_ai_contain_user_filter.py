"""The checkpoint works with a filter program that is installed only below the user's home.

git-lfs is often a single file the user put into a folder of their own that is on their
PATH, and `git lfs install` names it in ~/.gitconfig by its bare name, as required.  The
checkpoint's git runs in the sandbox with an empty home, so it has to be shown that
program, or it ends with "external filter failed" and only the open files are kept.

The stand-in below does what git-lfs's clean does as far as the sandbox is concerned: it
stores the content under .git/lfs and gives git a short pointer.  The homes are made up.
"""
from pathlib import Path

import pytest
from build_config import requires
from host_tools import bash_speaks, needs

from contain_support import home_outside_emptied
from test_ai_contain_d185_commit import _session
from test_ai_contain_git_escapes import _host, _repo
from wpe_driver import pane_logical_lines, pane_says, read_pane

pytestmark = [requires("enable-ai"), needs("git"), needs("fact:namespaces")]

CHECKPOINT_BY_GIT = "checkpoint git ref="
SYSTEM_PATH = "/usr/local/bin:/usr/bin:/bin"          # no folder of the real user's home
LINKED = ".local/bin/git-lfs"
STAND_IN = ("#!/bin/sh\n"
            "[ \"$1\" = clean ] || exec cat\n"
            "store=$(git rev-parse --git-dir)/lfs/objects\n"
            "mkdir -p \"$store\" && cat > \"$store/$$\" || exit 2\n"
            "printf 'pointer '; cksum <\"$store/$$\"\n")
# The driver is not named "lfs": where the git-lfs package set itself up, the system's git settings
# hold filter.lfs.process, which git takes before the clean command below.  The stand-in does not
# speak that protocol, so git would fail on such a machine whatever the sandbox showed.
DRIVER = "lfslike"
SETTINGS = ("[filter \"%s\"]\n\tclean = git-lfs clean -- %%f\n\tsmudge = git-lfs smudge -- %%f\n\trequired = true\n"
            "[user]\n\tname = t\n\temail = t@t\n" % DRIVER)


def _home_with_git_lfs(request, where, link_to=None):
    """A made-up home whose only git-lfs is @where (below it), or a link there to @link_to (below it too)."""
    home = Path(home_outside_emptied(request))
    program = home / (link_to or where)
    program.parent.mkdir(parents=True)
    program.write_text(STAND_IN)
    program.chmod(0o755)
    if link_to:
        (home / where).parent.mkdir(parents=True, exist_ok=True)
        (home / where).symlink_to(program)
    (home / ".gitconfig").write_text(SETTINGS)
    return home


def _run_with_a_changed_file(tmp_path, home, where, more=None):
    """A run in a repository whose a.dat goes through the filter and is changed; (the pane's lines, the trace).
    The length of the home's name moves the pane's wrap, so its rows are joined into lines."""
    env = {"HOME": str(home), "XDG_CONFIG_HOME": "", "GIT_CONFIG_NOSYSTEM": "1",
           "PATH": "%s:%s" % ((home / where).parent, SYSTEM_PATH)}
    env.update(more or {})
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.dat filter=%s\n" % DRIVER)
    (ws / "a.dat").write_text("first\n")
    for line in (("add", "-A"), ("commit", "-q", "-m", "data")):
        status, out = _host(ws, home, *line, extra=env)
        assert status == 0, "the premise: the user's own git does not work: " + out
    (ws / "a.dat").write_text("second, not committed\n")
    seen = {}

    def look(s, trace):
        seen["pane"] = "\n".join(pane_logical_lines(read_pane(s)))
        seen["path"] = "the editor's PATH: %s\n" % s.exec_path

    _, trace = _session(tmp_path, ws, "printf 'int x;\\n' > t.c && echo ok", look, more=env)
    return seen["path"] + seen["pane"], trace


# @scenario SC-ai-contain-user-filter
@pytest.mark.parametrize("where", [".local/bin/git-lfs", "bin/git-lfs"], ids=["local-bin", "home-bin"])
def test_the_checkpoint_runs_the_git_lfs_of_the_users_own_folder(tmp_path, request, where):
    """The user's own git takes the changed file through the filter, and so does the checkpoint's."""
    pane, trace = _run_with_a_changed_file(tmp_path, _home_with_git_lfs(request, where), where)
    assert CHECKPOINT_BY_GIT in trace, trace[-1500:] + pane


# @scenario SC-ai-contain-user-filter-link
def test_a_git_lfs_that_is_a_link_to_another_folder_is_named_and_works_once_listed(tmp_path, request):
    """A link that leaves its folder's tree is not followed: the pane says which filter failed,
    the folder and the key that shows it, and with the folder listed there the checkpoint is git's."""
    home = _home_with_git_lfs(request, LINKED, "opt/git-lfs/git-lfs")
    (tmp_path / "one").mkdir()
    (tmp_path / "two").mkdir()
    pane, trace = _run_with_a_changed_file(tmp_path / "one", home, LINKED)
    assert CHECKPOINT_BY_GIT not in trace, "the premise: the link is followed"
    assert pane_says(pane, "git could not save the workspace"), pane
    assert pane_says(pane, "git said: fatal: a.dat: clean filter '%s' failed" % DRIVER), pane
    assert pane_says(pane, "(PATH link git-lfs)") and pane_says(pane, "AIContainRead"), pane + trace[-1500:]
    pane, trace = _run_with_a_changed_file(tmp_path / "two", home, LINKED,
                                           {"XWPE_AI_CONTAIN_READ": str(home / "opt" / "git-lfs")})
    assert CHECKPOINT_BY_GIT in trace, trace[-1500:] + pane


# @scenario SC-ai-contain-user-filter-link-spanish
def test_a_git_lfs_behind_a_link_is_named_where_the_shell_speaks_spanish(tmp_path, request):
    """Where sh is bash, "git-lfs: orden no encontrada" is all a Spanish desktop reads of it."""
    home = _home_with_git_lfs(request, LINKED, "opt/git-lfs/git-lfs")
    (home / ".gitconfig").write_text(SETTINGS.replace("clean = git-lfs clean -- %f", "clean = bash -c 'git-lfs clean'"))
    pane, trace = _run_with_a_changed_file(tmp_path, home, LINKED, bash_speaks("es_ES.UTF-8"))
    assert CHECKPOINT_BY_GIT not in trace, "the premise: the link is followed"
    assert pane_says(pane, "(PATH link git-lfs)") and pane_says(pane, "AIContainRead"), pane + trace[-1500:]
