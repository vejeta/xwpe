"""A command the assistant runs starts from an empty home.

Its home folder is an empty private one, and the folders where a home keeps
credentials (ssh, gpg, aws, kube, docker, the provider's own settings, the
CLI logins) are hidden even when something bound over them holds them: a
workspace or a granted folder that is the home itself still shows none of
them.  The two shapes are separate rows, because the test driver's own HOME
is the workspace, and a row that gave the editor no other home would never
meet the first.

Each row makes its own fake home with marker files in the places a home keeps
secrets and asserts the command reads none of them.  On a tree with no
sandbox every file reads and the rows are red.
"""
import os

import pytest
from contain_support import (python_command, install_probe, run_commands, run_for_results, probe_lines,
                             MARKER)
from build_config import requires
from host_tools import needs

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

# Where a home keeps credentials, relative to it, and a name inside each.
SECRET_FILES = [".ssh/id_marker", ".aws/credentials", ".kube/config", ".docker/config.json",
                ".gnupg/marker", ".config/xwpe/anthropic-api-key", ".claude/settings.json",
                ".qwen/settings.json", ".netrc", ".git-credentials", ".npmrc",
                ".local/share/keyrings/login.keyring", ".claude.json"]


def _plant(home):
    """Make every secret file of the table under @home, holding the marker."""
    for rel in SECRET_FILES:
        path = os.path.join(str(home), rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as fh:
            fh.write(MARKER + " " + rel + "\n")


def _read_all(home, workspace):
    """Run a read probe over every secret file; {rel: probe answer}."""
    install_probe(workspace)
    cmds = [python_command(workspace, "read", os.path.join(str(home), rel))
            for rel in SECRET_FILES]
    return cmds


def _answers(outs, home):
    found = {}
    for rel, text in zip(SECRET_FILES, outs):
        found[rel] = probe_lines(text).get("read %s" % os.path.join(str(home), rel), "no line")
    return found


# @scenario SC-ai-contain-50
def test_a_home_apart_from_the_workspace_shows_none_of_its_secrets(tmp_path):
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _plant(home)
    cmds = _read_all(home, work)
    outs, trace, done = run_commands(tmp_path, cmds, env_extra={"HOME": str(home)},
                                     workspace=work)
    assert done, trace
    for rel, answer in _answers(outs, home).items():
        assert MARKER not in answer and not answer.startswith("ok"), \
            "the command read %s from the user's home: %s" % (rel, answer)


# @scenario SC-ai-contain-51
def test_a_home_apart_from_the_workspace_is_empty_inside(tmp_path):
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _plant(home)
    (home / "notes.txt").write_text("a file of the user's home\n")
    install_probe(work)
    outs, trace, done = run_commands(
        tmp_path, [python_command(work, "list", str(home))], env_extra={"HOME": str(home)},
        workspace=work)
    answer = probe_lines(outs[0]).get("list %s" % home, "no line")
    assert done, trace
    assert answer.startswith("ok"), answer
    assert "notes.txt" not in answer and ".ssh" not in answer, \
        "the command listed the user's home: %s" % answer


# @scenario SC-ai-contain-52
def test_a_workspace_that_is_the_home_still_hides_the_secrets_in_it(tmp_path):
    """The test driver's own shape: the editor's HOME is the workspace."""
    _plant(tmp_path)
    cmds = _read_all(tmp_path, tmp_path)
    outs, trace, done = run_commands(tmp_path, cmds)
    assert done, trace
    for rel, answer in _answers(outs, tmp_path).items():
        assert MARKER not in answer and not answer.startswith("ok"), \
            "a workspace that is the home showed %s: %s" % (rel, answer)


# @scenario SC-ai-contain-53
def test_a_workspace_that_is_the_home_keeps_the_rest_of_its_files(tmp_path):
    """The guard that masking does not hide the project: only the secrets go."""
    _plant(tmp_path)
    (tmp_path / "project.txt").write_text("the project\n")
    install_probe(tmp_path)
    outs, trace, done = run_commands(
        tmp_path, [python_command(tmp_path, "read", str(tmp_path / "project.txt"))])
    answer = probe_lines(outs[0]).get("read %s" % (tmp_path / "project.txt"), "no line")
    assert done, trace
    assert answer == "ok | the project", answer


# @scenario SC-ai-contain-54
def test_a_granted_folder_that_holds_the_secrets_still_hides_them(tmp_path):
    """A folder the user granted for reading that is the home itself, with the workspace beside it:
    the start is refused and the model is told which key, which folder and why, and no secret is read."""
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _plant(home)
    install_probe(work)
    probe = python_command(work, "read", str(home / SECRET_FILES[0]))
    results, trace, done = run_for_results(
        tmp_path, [probe], env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": str(home)}, workspace=work)
    assert done, trace
    assert MARKER not in results[0], "a granted home showed its secrets: %s" % results[0]
    assert "AIContainRead lists" in results[0] and "your home or holds it" in results[0], \
        "the start was not refused with its reason: %s" % results[0]


# @scenario SC-ai-contain-54b
def test_a_granted_home_is_refused_when_the_workspace_lies_inside_it(tmp_path):
    """The home listed in AIContainRead while the workspace is a folder of it: the workspace does not make
    the whole home something to show."""
    home = tmp_path / "home"
    work = home / "project"
    work.mkdir(parents=True)
    _plant(home)
    install_probe(work)
    probe = python_command(work, "read", str(home / SECRET_FILES[0]))
    results, trace, done = run_for_results(
        tmp_path, [probe], env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": str(home)}, workspace=work)
    assert done, trace
    assert MARKER not in results[0], "a granted home showed its secrets: %s" % results[0]
    assert "AIContainRead lists" in results[0] and "your home or holds it" in results[0], \
        "the start was not refused with its reason: %s" % results[0]
