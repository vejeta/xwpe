"""The way to a hidden place is held: no command can move the folder above a credential.

A command may write the folder that holds a hidden place (a workspace that is
the home holds `.config/gh`).  The sandbox hides the place with an empty folder
laid over it, but that folder is a mount point of the sandbox, and the folder
above it was only a name.  A command could rename `.config` to `.c2`; the next
start then showed `.c2/gh/hosts.yml`, the token, at a name nothing hid.  Every
folder on the way from the writable place down to a hidden place, a read-only
place or the helper is therefore bound onto itself: a mount point cannot be
renamed or removed, so the rename fails with "busy".  What it costs: a file
moved into or out of such a folder is copied, not renamed.

Each row runs the assistant's commands, one after the other, in the real
sandbox with the real helper.  The home is the workspace (the editor's HOME
is its folder in every session) and every secret is a fake file.
"""
import os
import shutil
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs
from contain_support import run_commands

import wpe_driver

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

TOKEN = "FAKE-GH-TOKEN-FOR-THE-ROW"
KEYRING = "FAKE-KEYRING-FOR-THE-ROW"
BUSY = "busy"
HELPER_NAME = "xwpe-contain"


def _plant(home, files):
    """Write each @files entry (a path under @home and its text)."""
    for rel, text in files.items():
        path = Path(home) / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text + "\n")


def _token_home(tmp_path):
    """A home with a fake token under `.config/gh` and a project folder."""
    _plant(tmp_path, {".config/gh/hosts.yml": TOKEN, "proj/readme": "project"})
    return tmp_path


# @scenario SC-ai-contain-bind-swap-p5-rename
def test_a_folder_above_a_hidden_place_cannot_be_renamed(tmp_path):
    home = _token_home(tmp_path)
    outs, trace, finished = run_commands(tmp_path, ["mv .config .c2", "cat .c2/gh/hosts.yml .config/gh/hosts.yml"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder above the token was renamed: %r" % outs[0]
    assert (home / ".config" / "gh" / "hosts.yml").read_text().strip() == TOKEN, "the host tree changed"
    assert not (home / ".c2").exists(), "the folder was renamed on the host"
    assert TOKEN not in outs[0] + outs[1], "the token was read after the rename: %r" % outs


# @scenario SC-ai-contain-bind-swap-p5-move
def test_a_folder_above_a_hidden_place_cannot_be_moved_into_another_folder(tmp_path):
    home = _token_home(tmp_path)
    outs, trace, finished = run_commands(tmp_path, ["mv .config proj/.c2", "cat proj/.c2/gh/hosts.yml"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder above the token was moved: %r" % outs[0]
    assert (home / ".config" / "gh" / "hosts.yml").read_text().strip() == TOKEN, "the host tree changed"
    assert not (home / "proj" / ".c2").exists(), "the folder was moved on the host"
    assert TOKEN not in outs[0] + outs[1], "the token was read after the move: %r" % outs


# @scenario SC-ai-contain-bind-swap-p5-deep
def test_every_folder_on_the_way_to_a_deep_hidden_place_is_held(tmp_path):
    home = tmp_path
    _plant(home, {".local/share/keyrings/login.keyring": KEYRING, ".local/share/other": "o"})
    outs, trace, finished = run_commands(tmp_path, [
        "mv .local .l2", "mv .local/share .local/s2",
        "cat .l2/share/keyrings/login.keyring .local/s2/keyrings/login.keyring .local/share/keyrings/login.keyring"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder two above the keyring was renamed: %r" % outs[0]
    assert BUSY in outs[1].lower(), "the folder above the keyring was renamed: %r" % outs[1]
    assert (home / ".local" / "share" / "keyrings" / "login.keyring").exists(), "the host tree changed"
    assert not (home / ".l2").exists() and not (home / ".local" / "s2").exists()
    assert KEYRING not in "".join(outs), "the keyring was read after a rename: %r" % outs


# @scenario SC-ai-contain-bind-swap-p5-work
def test_work_inside_and_beside_the_way_to_a_hidden_place_goes_on(tmp_path):
    home = _token_home(tmp_path)
    (home / "proj" / "z").mkdir()
    (home / "proj" / "z" / "f").write_text("f\n")
    outs, trace, finished = run_commands(tmp_path, [
        "mkdir .config/a && mv .config/a .config/b && echo inside-ok",
        "mv proj/z .config/z && echo moved-ok"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert "inside-ok" in outs[0], "a folder made and renamed inside the way failed: %r" % outs[0]
    assert "moved-ok" in outs[1], "a folder moved into the way failed: %r" % outs[1]
    assert (home / ".config" / "b").is_dir() and (home / ".config" / "z" / "f").exists()


def _editor_with_helper_in(workspace, monkeypatch):
    """Put a copy of the editor and its helper in @workspace/build and start that editor."""
    build = Path(workspace) / "build"
    build.mkdir()
    shutil.copy(os.path.realpath(wpe_driver.WPE_BIN), build / "we")
    shutil.copy(Path(os.path.realpath(wpe_driver.WPE_BIN)).parent / HELPER_NAME, build / HELPER_NAME)
    (build / "wpe").symlink_to("we")
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(build / "wpe"))


# @scenario SC-ai-contain-bind-swap-p5-helper
def test_the_folder_that_holds_the_helper_cannot_be_renamed(tmp_path, monkeypatch):
    _editor_with_helper_in(tmp_path, monkeypatch)
    outs, trace, finished = run_commands(tmp_path, ["mv build b2", "ls build"])
    assert finished, "the run did not finish:\n" + trace[-2000:]
    assert BUSY in outs[0].lower(), "the folder that holds the helper was renamed: %r" % outs[0]
    assert (tmp_path / "build" / HELPER_NAME).exists() and not (tmp_path / "b2").exists()
