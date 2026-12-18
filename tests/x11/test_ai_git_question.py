"""A checkpoint whose git got no answer is said, under the X11/Xft backend.

The terminal row is in tests/test_ai_git_question.py, which reads the sentence from the pane.  A graphical row
cannot read the screen, so it reads the editor's trace line that the same code writes just before it draws
the sentence, and shows that the pane painted.  The same module runs under the native Wayland backend through
tests/wayland/test_ai_git_question.py.  Self-skips if the graphical harness or --enable-ai is missing.
"""
import os
import pathlib
import subprocess

import pytest
from conftest import changed_pixels, wait_for
from git_questions import refused
import gui_owner
import host_git

IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
TRACE_SUFFIX = ".ai.trace"
HOME_SUFFIX = ".hosthome"


def _env_for(tmp_path):
    """The trace sits outside the workspace (a trace the editor keeps writing there would be a change of the
    run in the review) and beside this row's folder, so no other row's trace is read as this one's."""
    return {"XWPE_AI_TRACE": gui_owner.beside_row(tmp_path, TRACE_SUFFIX)}


ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_TEST_ENV_FOR": _env_for,
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c && echo ok@@TURN@@DONE ran it"}
ENV.update(IDENT)
ENV.update(refused("ignored"))
SANDBOX_REFUSED_TRACE = "checkpoint through git not run: the sandbox refused the start"
PANE_MIN_PIXELS = 1500
TRACE_WAIT_S = 60


def _host_home(folder):
    """The home git runs with: this row's own, beside its folder."""
    return gui_owner.beside_row(folder, HOME_SUFFIX)


def _git(folder, *args):
    """Run git in @folder as the row's author, with its own home."""
    env = dict(os.environ)
    env.update(IDENT)
    env["HOME"] = _host_home(folder)
    env.pop("GIT_DIR", None)
    host_git.run(["-C", str(folder), *args], env=env, check=True,
                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def _trace(folder):
    """The editor's trace so far, or nothing."""
    p = pathlib.Path(gui_owner.beside_row(folder, TRACE_SUFFIX))
    return p.read_text() if p.exists() else ""


# @scenario SC-ai-agent-99
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_refused_ignored_question_is_said_under_x11(xwpe):
    """git-refused:ignored: the checkpoint says the sandbox could not be started, takes copies, and the pane paints."""
    folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
    pathlib.Path(_host_home(folder)).mkdir(exist_ok=True)
    _git(folder, "init", "-q")
    _git(folder, "add", "t.c")
    _git(folder, "commit", "-q", "-m", "seed")
    before = xwpe.screenshot()
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: SANDBOX_REFUSED_TRACE in _trace(folder), "the checkpoint to say the sandbox refused", TRACE_WAIT_S)
    wait_for(lambda: changed_pixels(before, xwpe.screenshot()) > PANE_MIN_PIXELS, "the pane with the sentence to paint", 20)
    assert "checkpoint git ref=" not in _trace(folder)
    assert xwpe.proc.poll() is None, "xwpe died at the refused question"
