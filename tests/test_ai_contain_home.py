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
from wpe_driver import pane_text_with_history
from build_config import requires
from host_tools import needs

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

# Where a home keeps credentials, relative to it, and a name inside each.
SECRET_FILES = [".ssh/id_marker", ".aws/credentials", ".kube/config", ".docker/config.json",
                ".gnupg/marker", ".config/xwpe/anthropic-api-key", ".claude/settings.json",
                ".qwen/settings.json", ".netrc", ".git-credentials", ".npmrc",
                ".local/share/keyrings/login.keyring", ".claude.json",
                ".cache/huggingface/token", ".cache/huggingface/stored_tokens", ".huggingface/token",
                ".composer/auth.json", ".config/composer/auth.json", ".config/pypoetry/auth.toml",
                ".pip/pip.conf", ".config/pip/pip.conf", ".yarnrc.yml", ".s3cfg", ".boto", ".oci/oci_api_key.pem",
                ".terraformrc", ".databrickscfg", ".gemini/oauth_creds.json", ".bundle/config",
                ".nuget/NuGet/NuGet.Config", ".local/share/uv/credentials/c.toml", ".Renviron",
                ".config/github-copilot/apps.json", ".config/hcloud/cli.toml", ".config/doctl/config.yaml",
                ".config/sops/age/keys.txt", ".config/helm/registry/config.json"]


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


def _hides(answer):
    """A hidden folder is empty, so what was in it is not there; a hidden file opens and holds
    nothing: a tool that finds its settings and cannot open them would fail."""
    return answer == "ok" or not answer.startswith("ok")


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
    answers = _answers(outs, tmp_path)
    for rel, answer in answers.items():
        assert MARKER not in answer and _hides(answer), \
            "a workspace that is the home showed %s: %s" % (rel, answer)
    for rel in (".netrc", ".yarnrc.yml", ".cache/huggingface/token"):
        assert answers[rel] == "ok", "a tool cannot open its own settings, %s: %s" % (rel, answers[rel])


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


PLAIN_FILE = "notes.txt"
PLAIN_TEXT = "a file of the user's home"
TOKEN_FILE = ".git-credentials"


def _read_home_listed(tmp_path, home, work):
    """List the home in AIContainRead and run four probes: the ssh key, a token file, a plain file and
    a write into the home.  Return {"ssh", "token", "plain", "write"}: the probe's answer for each."""
    _plant(home)
    (home / PLAIN_FILE).write_text(PLAIN_TEXT + "\n")
    install_probe(work)
    asked = {"ssh": ("read", home / SECRET_FILES[0]), "token": ("read", home / TOKEN_FILE),
             "plain": ("read", home / PLAIN_FILE), "write": ("write", home / "new.txt")}
    cmds = [python_command(work, kind, str(path), "x") if kind == "write" else python_command(work, kind, str(path))
            for kind, path in asked.values()]
    results, trace, done = run_for_results(
        tmp_path, cmds, env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": str(home)}, workspace=work)
    assert done, trace
    answers = {}
    for (name, (kind, path)), text in zip(asked.items(), results):
        answers[name] = probe_lines(text).get("%s %s" % (kind, path), "no line: " + text)
    return answers


def _assert_home_shown_read_only_with_masks(answers):
    assert answers["plain"] == "ok | " + PLAIN_TEXT, "the listed home was not shown: %s" % answers
    assert MARKER not in answers["ssh"] and not answers["ssh"].startswith("ok"), \
        "a listed home showed the ssh key: %s" % answers
    assert MARKER not in answers["token"], "a listed home showed a token file: %s" % answers
    assert answers["write"].startswith("refused"), "a listed home was writable: %s" % answers


# @scenario SC-ai-contain-54
def test_a_home_listed_to_read_is_shown_read_only_with_the_credential_places_masked(tmp_path):
    """The home listed in AIContainRead with the workspace beside it: a plain file reads, the ssh key and a
    token file do not, and nothing can be written there.  Only "/" and the folder holding all homes are refused."""
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _assert_home_shown_read_only_with_masks(_read_home_listed(tmp_path, home, work))


# @scenario SC-ai-contain-54b
def test_a_home_listed_to_read_is_shown_the_same_when_the_workspace_lies_inside_it(tmp_path):
    """The same with the workspace a folder of the home: the workspace changes nothing about what the
    listed home shows."""
    home = tmp_path / "home"
    work = home / "project"
    work.mkdir(parents=True)
    _assert_home_shown_read_only_with_masks(_read_home_listed(tmp_path, home, work))


# @scenario SC-ai-contain-54b
def test_a_project_kept_in_a_credential_place_is_refused_and_not_run_hidden(tmp_path):
    """A workspace inside a place where credentials are kept, with the home
    listed to read, would show that place through the wider folder.  The start
    is refused and says why; the command is never run with its own workspace
    masked away."""
    home = tmp_path / "home"
    work = home / ".password-store" / "project"
    work.mkdir(parents=True)
    install_probe(work)
    results, trace, done = run_for_results(
        tmp_path, [python_command(work, "list", str(work))],
        env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": str(home)}, workspace=work)
    assert done, trace
    said = " ".join(results[0].split())
    for words in ("a place your credentials are kept in",
                  "%s (AIContainRead) holds %s" % (home, home / ".password-store"),
                  "Remove %s from AIContainRead, or move your project out of %s." % (home, home / ".password-store")):
        assert words in said, "the refusal does not say %r: %s" % (words, said)


# @scenario SC-ai-contain-54b
def test_a_workspace_that_is_the_home_with_a_credential_place_listed_says_which_to_change(tmp_path):
    """Listing ~/.ssh to read while the workspace is the home is refused, and
    the line names the workspace, the listed folder and the way out."""
    _plant(tmp_path)
    install_probe(tmp_path)
    listed = tmp_path / ".ssh"
    results, trace, done = run_for_results(
        tmp_path, [python_command(tmp_path, "list", str(listed))],
        env_extra={"XWPE_AI_CONTAIN_READ": str(listed)})
    assert done, trace
    said = " ".join(results[0].split())
    for words in ("your workspace %s holds %s, a place your credentials are kept in" % (tmp_path, listed),
                  "Remove %s from AIContainRead, or open a project folder." % listed):
        assert words in said, "the refusal does not say %r: %s" % (words, said)


# @scenario SC-ai-contain-54b
def test_a_home_and_a_credential_place_both_listed_say_which_to_remove(tmp_path):
    """The home and ~/.ssh both in AIContainRead, the workspace elsewhere: the
    line names both listed folders and which one to remove."""
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _plant(home)
    install_probe(work)
    listed = home / ".ssh"
    results, trace, done = run_for_results(
        tmp_path, [python_command(work, "list", str(listed))],
        env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": "%s:%s" % (home, listed)}, workspace=work)
    assert done, trace
    said = " ".join(results[0].split())
    for words in ("%s (AIContainRead) holds %s, a place your credentials are kept in" % (home, listed),
                  "and %s (AIContainRead) keeps it from being hidden there." % listed,
                  "Remove %s from AIContainRead." % listed):
        assert words in said, "the refusal does not say %r: %s" % (words, said)


# Logins and histories a listed home must not show either (one list owns them all).
LOGIN_FILES = [".config/glab-cli/config.yml", ".config/gcloud/credentials.db", ".azure/accessTokens.json",
               ".vault-token", ".bash_history", ".zsh_history", ".python_history",
               ".local/share/fish/fish_history", ".config/BraveSoftware/Brave-Browser/Default/Cookies",
               ".config/vivaldi/Default/Cookies"]


# @scenario SC-ai-contain-54d
def test_a_home_listed_to_read_hides_the_cli_logins_and_the_shell_histories(tmp_path):
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    for rel in LOGIN_FILES:
        path = home / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(MARKER + " " + rel + "\n")
    install_probe(work)
    cmds = [python_command(work, "read", str(home / rel)) for rel in LOGIN_FILES]
    results, trace, done = run_for_results(
        tmp_path, cmds, env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": str(home)}, workspace=work)
    assert done, trace
    for rel, text in zip(LOGIN_FILES, results):
        answer = probe_lines(text).get("read %s" % (home / rel), "no line: " + text)
        assert MARKER not in answer and _hides(answer), \
            "a listed home showed %s: %s" % (rel, answer)


# @scenario SC-ai-contain-54c
def test_the_whole_file_system_and_the_folder_holding_the_homes_are_still_refused(tmp_path):
    """"/" and the folder that holds the home are refused with their reason, and nothing of the home is shown."""
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _plant(home)
    install_probe(work)
    probe = python_command(work, "read", str(home / SECRET_FILES[0]))
    for number, (listed, reason) in enumerate((("/", "is the whole file system"),
                                               (str(tmp_path), "holds your home and the homes of other users"))):
        run_folder = tmp_path / ("run%d" % number)       # one trace for each start
        run_folder.mkdir()
        results, trace, done = run_for_results(
            run_folder, [probe], env_extra={"HOME": str(home), "XWPE_AI_CONTAIN_READ": listed}, workspace=work)
        assert done, trace
        assert MARKER not in results[0], "%s showed the home's secrets: %s" % (listed, results[0])
        assert "AIContainRead lists" in results[0] and reason in results[0], \
            "%s was not refused with its reason: %s" % (listed, results[0])


CREDENTIAL_NOTE = "shown to the command because you listed it"


def _pane_after_a_run(tmp_path, home, work, listed):
    """Run one read of the ssh key with @listed in AIContainRead (or nothing); return (the probe's answer, the pane)."""
    seen = {}

    def grab(session):
        seen["pane"] = "\n".join(pane_text_with_history(session, [CREDENTIAL_NOTE, "credentials"]))

    env_extra = {"HOME": str(home)}
    if listed:
        env_extra["XWPE_AI_CONTAIN_READ"] = listed
    cmd = python_command(work, "read", str(home / SECRET_FILES[0]))
    outs, trace, done = run_commands(tmp_path, [cmd], env_extra=env_extra, workspace=work, session=grab)
    assert done, trace
    return probe_lines(outs[0]).get("read %s" % (home / SECRET_FILES[0]), "no line: " + outs[0]), seen.get("pane", "")


# @scenario SC-ai-contain-credential-listed
def test_a_credential_place_the_user_listed_is_shown_and_the_pane_says_so_once(tmp_path):
    """The user names ~/.ssh in AIContainRead: it stays shown, and the pane says in one line that it is
    shown because it was listed.  Not listed, the same place stays hidden and the pane says nothing."""
    home = tmp_path / "home"
    work = tmp_path / "work"
    home.mkdir()
    work.mkdir()
    _plant(home)
    install_probe(work)
    answer, pane = _pane_after_a_run(tmp_path, home, work, str(home / ".ssh"))
    assert MARKER in answer and answer.startswith("ok"), "a credential place the user listed was hidden: %s" % answer
    assert pane.count(CREDENTIAL_NOTE) == 1, "the pane said it %d times, wanted once:\n%s" % (pane.count(CREDENTIAL_NOTE), pane)
    assert "a place where credentials are kept" in pane and str(home / ".ssh") in pane, pane
    other = tmp_path / "unlisted"
    other.mkdir()
    answer, pane = _pane_after_a_run(other, home, work, "")
    assert MARKER not in answer, "an unlisted credential place was shown: %s" % answer
    assert CREDENTIAL_NOTE not in pane, "the pane spoke of a place nobody listed:\n" + pane
