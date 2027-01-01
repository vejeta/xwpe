"""The built-in engine cannot read the user's keys, under X11.

Backend parity for tests/test_ai_contain_engine_home.py: the view of the engine is the editor's shared
owner, so one row holds that an engine started by the graphical editor gets the same empty home with its
own folder.  The same module runs under the native Wayland backend through
tests/wayland/test_ai_contain_engine_keys.py.  Self-skips if the graphical harness, --enable-ai or
--enable-ai-agent-host is missing, or where the system gives no sandbox.
"""
import json
import os
from pathlib import Path

import pytest

from build_config import requires_gui
from conftest import wait_for
from contain_support import home_outside_emptied
from host_tools import needs
from test_ai_contain_engine_home import FOLDER, REPORT, STANDIN, SYSTEM_PATH, logged_in, put

WAIT_S = 30.0
KEY_NAMES = (".ssh/id_x", ".config/xwpe/config", ".netrc", ".config/git/credentials")
HOME = {}          # the row's home, made before the editor's environment is asked for


@pytest.fixture
def engine_home(request):
    """A stand-in home of a user who used the engine, with keys and logins in it."""
    home = Path(home_outside_emptied(request))
    logged_in(home)
    for name in KEY_NAMES:
        put(home / name, "SECRET\n")
    (home / ".Xdefaults").write_text("xwpe.altMask: mod1\n")
    HOME["path"] = home
    return home


def _environment(tmp_path, engine):
    """The editor's environment: the row's home, and a stand-in `claude` that reports what it reads."""
    home = HOME["path"]
    claude = put(home / ".local" / "bin" / "claude", STANDIN)   # outside the workspace, which is @tmp_path here
    claude.chmod(0o755)
    read = [str(home / name) for name in KEY_NAMES + (FOLDER + "/.credentials.json",)]
    (tmp_path / "probes.json").write_text(json.dumps({"read": read}))
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_MODEL": "default", "XWPE_AI_WEB": "0", "HOME": str(home),
           "XDG_CONFIG_HOME": str(home / ".config"), "XDG_STATE_HOME": "", "XWPE_AI_TRACE": "ai.trace",
           "PATH": "%s:%s" % (claude.parent, SYSTEM_PATH)}
    env.update(engine)
    return env


def chat_environment(tmp_path):
    return _environment(tmp_path, {"XWPE_AI_BACKEND": "claudecli"})


def hosted_environment(tmp_path):
    return _environment(tmp_path, {"XWPE_AI_AGENT_ENGINE": "claude-code"})


def _trace(folder):
    path = folder / "ai.trace"
    return path.read_text() if path.exists() else ""


def _keys_are_not_read(xwpe, home, key):
    """Ask the engine once through the pane (@key: chat or hosted agent) and read its report."""
    folder = Path(os.path.dirname(xwpe.srcfile))
    xwpe.key("alt+a")
    xwpe.key(key, delay=0.6)
    xwpe.type("report it")
    xwpe.key("Return", delay=1.0)
    report = folder / REPORT
    wait_for(report.exists, "the engine's report", WAIT_S, state_fn=lambda: _trace(folder)[-800:] or "(no trace)")
    read = json.loads(report.read_text())["read"]
    assert "token-1" in read[str(home / FOLDER / ".credentials.json")], "the stand-in did not get its login: %s" % read
    seen = [name for name in KEY_NAMES if "SECRET" in read[str(home / name)]]
    assert not seen, "the engine read %s" % seen


# @scenario SC-ai-contain-engine-home-keys-x11
@requires_gui("enable-ai", "enable-ai-agent-host")
@needs("fact:namespaces", "fact:open-network")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": chat_environment}], indirect=True)
def test_the_chat_engine_cannot_read_the_users_keys_under_x11(engine_home, xwpe):
    _keys_are_not_read(xwpe, engine_home, "a")


# @scenario SC-ai-contain-engine-home-keys-x11-hosted
@requires_gui("enable-ai", "enable-ai-agent-host")
@needs("fact:namespaces", "fact:open-network")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": hosted_environment}], indirect=True)
def test_the_hosted_engine_cannot_read_the_users_keys_under_x11(engine_home, xwpe):
    _keys_are_not_read(xwpe, engine_home, "g")
