"""The names the hosted command uses for a folder keep what the folder shows, and no more.

A folder the command may use is mounted once, at its real path, after one gate.
A name that reaches it (through a link, with a "..", inside the emptied home) is
a link or an empty folder laid after the masks, so it shows exactly what the real
folder shows: never a second copy that a mask did not cover, never the home.

Every row here gives the command a home outside the folders the sandbox empties
(tests/contain_support.home_outside_emptied): a home under /tmp is hidden anyway,
and a row about the empty home would pass without the home being emptied.  The
stand-in engine of test_ai_contain_host_home reports what it saw and did.
"""
import os
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs

import test_ai_contain_host_home as base
from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

ERR = "ERR:"


def _plant(home, files=None, links=None):
    """Files and links in a home before the editor starts: {relative path: text}, {relative path: target}."""
    for rel, text in (files or {}).items():
        path = Path(home) / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    for rel, target in (links or {}).items():
        path = Path(home) / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to(target)


def _credentials(home):
    """The places a home keeps credentials in, with a secret in each."""
    _plant(home, {".config/gh/hosts.yml": "GH-TOKEN", ".config/other.txt": "other",
                  ".ssh/id": "SSH-KEY"})


def _read(run, path):
    return run.report["read"][str(path)]


def _config_env(home):
    """The editor's configuration home follows HOME, whatever the runner's own variable says."""
    return {"XDG_CONFIG_HOME": str(Path(home) / ".config")}


# @scenario SC-ai-contain-hv-r1
def test_a_listed_link_to_a_folder_that_holds_a_credential_place_shows_it_masked(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    link = tmp_path / "cfglink"
    link.symlink_to(home / ".config")
    probes = {"read": [str(link / "gh" / "hosts.yml"), str(link / "other.txt")]}
    run = Run(tmp_path, probes=probes, home=home, env_more={"XWPE_AI_HOST_READ": str(link), **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert _read(run, link / "gh" / "hosts.yml").startswith(ERR), \
        "a listed link showed a credential place the masks hide: %s" % run.report["read"]
    assert _read(run, link / "other.txt") == "other", run.report["read"]


# @scenario SC-ai-contain-hv-r2
def test_a_link_to_the_home_on_the_command_line_leads_to_the_empty_home(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    link = tmp_path / "homelink"
    link.symlink_to(home)
    probes = {"read": [str(link / "secret.txt"), str(link / ".ssh" / "id")]}
    run = Run(tmp_path, probes=probes, home=home, command_args=base._quote(link), env_more=_config_env(home))
    assert run.report, "the hosted command never ran:\n" + run.pane
    listing = run.report["argv"][str(link)]
    assert isinstance(listing, list), "the name leads nowhere: %s" % listing
    assert ".ssh" not in listing and "secret.txt" not in listing, "the real home shows through a link: %s" % listing
    assert _read(run, link / "secret.txt").startswith(ERR) and _read(run, link / ".ssh" / "id").startswith(ERR)


# @scenario SC-ai-contain-hv-r3
def test_a_listed_link_inside_the_emptied_home_is_found_at_its_name(tmp_path, request):
    home = Path(home_outside_emptied(request))
    data = tmp_path / "data"
    data.mkdir()
    (data / "n.txt").write_text("data-n")
    _plant(home, links={"datalink": str(data)})
    name = home / "datalink" / "n.txt"
    run = Run(tmp_path, probes={"read": [str(name)]}, home=home,
              env_more={"XWPE_AI_HOST_READ": str(home / "datalink"), **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert _read(run, name) == "data-n", "a name inside the emptied home was not kept: %s" % run.report["read"]


# @scenario SC-ai-contain-hv-r4
def test_a_listed_credential_folder_refuses_the_start_with_its_reason(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    run = Run(tmp_path, probes={"read": [str(home / ".ssh" / "id")]}, home=home,
              env_more={"XWPE_AI_HOST_READ": str(home / ".ssh"), **_config_env(home)}, wait_for_report=False,
              needles=["AIHostRead lists", "credentials"])
    assert run.report is None, "the hosted command started with a credential folder listed"
    assert "AIHostRead lists" in run.pane and "credentials" in run.pane and str(home / ".ssh") in run.pane, \
        "the pane never said which key, which folder and why:\n" + run.pane


# @scenario SC-ai-contain-hv-r4-link
def test_a_listed_link_to_a_credential_folder_is_refused_at_the_real_folder(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    link = tmp_path / "sshlink"
    link.symlink_to(home / ".ssh")
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(link), **_config_env(home)},
              wait_for_report=False, needles=["credentials"])
    assert run.report is None, "the hosted command started with a link to a credential folder listed"
    assert "credentials" in run.pane and str(home / ".ssh") in run.pane, run.pane


# @scenario SC-ai-contain-hv-r5
def test_a_listed_folder_in_the_credential_config_is_refused(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(home / ".config" / "gh"), **_config_env(home)},
              wait_for_report=False, needles=["AIHostRead lists", "credentials"])
    assert run.report is None
    assert "AIHostRead lists" in run.pane and "credentials" in run.pane, run.pane


# @scenario SC-ai-contain-hv-r6
def test_a_listed_link_is_writable_at_its_name_and_a_path_folder_inside_it_stays_writable(tmp_path, request):
    home = Path(home_outside_emptied(request))
    folder = tmp_path / "wfolder"
    (folder / "bin").mkdir(parents=True)
    link = tmp_path / "wlink"
    link.symlink_to(folder)
    probes = {"write": [str(link), str(folder / "bin")]}
    path = "%s:%s:%s" % (home / ".local" / "bin", folder / "bin", os.environ.get("PATH", "/usr/bin:/bin"))
    run = Run(tmp_path, probes=probes, home=home,
              env_more={"XWPE_AI_HOST_WRITE": str(link), "PATH": path, **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["write"][str(link)] == "ok", run.report["write"]
    assert (folder / "written.txt").exists(), "nothing reached the real folder through the link name"
    assert run.report["write"][str(folder / "bin")] == "ok", \
        "a PATH folder inside a writable listed folder was made read-only: %s" % run.report["write"]


# @scenario SC-ai-contain-hv-r6-both
def test_the_same_folder_in_both_keys_stays_read_only(tmp_path, request):
    home = Path(home_outside_emptied(request))
    folder = tmp_path / "both"
    folder.mkdir()
    run = Run(tmp_path, probes={"write": [str(folder)]}, home=home,
              env_more={"XWPE_AI_HOST_READ": str(folder), "XWPE_AI_HOST_WRITE": str(folder), **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["write"][str(folder)] == "ERR:EROFS", run.report["write"]


# @scenario SC-ai-contain-hv-r6-word
def test_a_path_in_the_home_on_the_command_line_is_not_shown_unless_listed(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _plant(home, {"proj/run.py": "print('run')"})
    script = home / "proj" / "run.py"
    run = Run(tmp_path, home=home, command_args=base._quote(script),
              probes={"read": [str(script), str(script.parent)]},
              env_more={"XWPE_UI_TRACE": str(tmp_path / "ui.trace"), **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert _read(run, script).startswith(ERR), "a path in the home named on the command line was shown: %s" % run.report["read"]
    assert _read(run, script.parent) == "ERR:ENOENT", \
        "the folder of a path in the home was shown: %s" % run.report["read"]
    trace = (tmp_path / "ui.trace").read_text()
    assert "contain name not shown: %s is in your home and is not listed" % script.parent in trace, \
        "the owner did not say why the name was not shown:\n" + trace


# @scenario SC-ai-contain-hv-r7
def test_two_path_entries_through_one_link_both_start_the_command(tmp_path, request):
    home = Path(home_outside_emptied(request))
    real = tmp_path / "T"
    (real / "sub").mkdir(parents=True)
    (real / "t.txt").write_text("t")
    (real / "sub" / "s.txt").write_text("s")
    link = tmp_path / "l"
    link.symlink_to(real)
    path = "%s:%s:%s" % (link, link / "sub", os.environ.get("PATH", "/usr/bin:/bin"))
    args = "%s %s" % (base._quote(link), base._quote(link / "sub"))
    run = Run(tmp_path, home=home, command_args=args, env_more={"PATH": path, **_config_env(home)})
    assert run.report, "the hosted command did not start with two PATH entries through one link:\n" + run.pane
    assert run.report["argv"][str(link)] == ["sub", "t.txt"], run.report["argv"]
    assert run.report["argv"][str(link / "sub")] == ["s.txt"], run.report["argv"]


# @scenario SC-ai-contain-hv-r8
def test_a_path_folder_in_the_home_that_is_a_link_runs_its_tool_by_name(tmp_path, request):
    home = Path(home_outside_emptied(request))
    target = tmp_path / "bin2"
    target.mkdir()
    tool = target / "mytool"
    tool.write_text("#!/bin/sh\necho toolok\n")
    tool.chmod(0o755)
    _plant(home, links={"mybin": str(target)})
    path = "%s:/usr/bin:/bin" % (home / "mybin")
    run = Run(tmp_path, home=home, env_more={"PATH": path, **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["tool"] == "toolok", "a PATH folder that is a link in the home was lost: %s" % run.report


# @scenario SC-ai-contain-hv-r13
def test_a_workspace_the_command_names_through_a_link_is_the_same_folder(tmp_path, request):
    home = Path(home_outside_emptied(request))
    ws = tmp_path / "ws"
    link = tmp_path / "wslink"
    link.symlink_to(ws)
    run = Run(tmp_path, home=home, ws=ws, command_args=base._quote(link), probes={"write": [str(link)]},
              env_more=_config_env(home))
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["write"][str(link)] == "ok", run.report
    assert (ws / "written.txt").exists(), "a write at the link's name did not reach the real workspace"


# @scenario SC-ai-contain-hv-r14
def test_the_home_listed_is_shown_read_only_with_the_credential_places_masked(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _credentials(home)
    probes = {"read": [str(home / "secret.txt"), str(home / ".ssh" / "id"), str(home / ".config" / "gh" / "hosts.yml"),
                       str(home / ".config" / "other.txt")],
              "write": [str(home)]}
    run = Run(tmp_path, home=home, ws=home / "proj", probes=probes,
              env_more={"XWPE_AI_HOST_READ": str(home), **_config_env(home)})
    assert run.report, "the hosted command never started with the home listed:\n" + run.pane
    assert _read(run, home / "secret.txt").strip() == "the user's login", "the listed home was not shown: %s" % run.report["read"]
    assert _read(run, home / ".config" / "other.txt") == "other", run.report["read"]
    assert _read(run, home / ".ssh" / "id").startswith(ERR), "the ssh key was shown: %s" % run.report["read"]
    assert _read(run, home / ".config" / "gh" / "hosts.yml").startswith(ERR), "a token file was shown: %s" % run.report["read"]
    assert run.report["write"][str(home)] == "ERR:EROFS", "the listed home was writable: %s" % run.report["write"]


# @scenario SC-ai-contain-hv-r15
def test_a_toolchain_home_with_a_credentials_file_still_runs_its_tool_and_hides_the_file(tmp_path, request):
    home = Path(home_outside_emptied(request))
    tool = home / ".cargo" / "bin" / "mytool"
    _plant(home, {".cargo/credentials.toml": "CARGO-TOKEN", ".cargo/registry.txt": "registry"})
    tool.parent.mkdir(parents=True, exist_ok=True)
    tool.write_text("#!/bin/sh\necho toolok\n")
    tool.chmod(0o755)
    secret = home / ".cargo" / "credentials.toml"
    cache = home / ".cargo" / "registry.txt"
    path = "%s:/usr/bin:/bin" % tool.parent
    run = Run(tmp_path, home=home, probes={"read": [str(secret), str(cache)]},
              env_more={"PATH": path, **_config_env(home)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["tool"] == "toolok", "the tool under ~/.cargo was lost: %s" % run.report
    assert _read(run, cache) == "registry", "the toolchain home was not shown: %s" % run.report["read"]
    assert _read(run, secret) == "", "the credentials file is not an empty one: %s" % run.report["read"]
