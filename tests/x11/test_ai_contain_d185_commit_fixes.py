"""The review built again after a `c` that made no commit, under the X11/Xft backend.

Backend parity for the commit `c` makes from the reviewed bytes: the editor reads the
files again at `c`, refuses a commit whose file is no longer the one shown, builds the
review again with the typed words kept, and commits the rebuilt rows.  Self-skips if the
X11 harness or --enable-ai is missing.
"""
import os
import pathlib
import subprocess

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner
import host_git

IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
TRACE_SUFFIX = ".ai.trace"
UI_TRACE_SUFFIX = ".ui.trace"
DIALOG_PLACED = "layout placed a dialog"     # the ui trace: a dialog, here the commit message's, is on the screen
HOME_SUFFIX = ".hosthome"


def _env_for(tmp_path):
    """The trace sits outside the workspace (the hooks see the live work tree, so a trace the editor keeps
    writing there while they run would be a change in the files they started from) and beside this row's
    folder, so no other row's trace is read as this one's."""
    return {"XWPE_AI_TRACE": gui_owner.beside_row(tmp_path, TRACE_SUFFIX),
            "XWPE_UI_TRACE": gui_owner.beside_row(tmp_path, UI_TRACE_SUFFIX)}


ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_TEST_ENV_FOR": _env_for,
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c && printf 'b\\n' > log.txt && echo ok@@TURN@@DONE ran it"}
ENV.update(IDENT)


def _host_home(folder):
    """The home git runs with: this row's own, beside its folder."""
    return gui_owner.beside_row(folder, HOME_SUFFIX)


def _git(folder, *args):
    """Run git in @folder as the row's author, with its own home, and return what it printed."""
    return host_git.run(["-C", str(folder), *args], home=_host_home(folder),
                        extra=IDENT, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout


def _trace(folder):
    """The editor's trace so far, or nothing."""
    p = pathlib.Path(gui_owner.beside_row(folder, TRACE_SUFFIX))
    return p.read_text() if p.exists() else ""


def _settled(folder):
    """How many reviews have asked their question: keys typed before that are dropped, so the row
    presses a key only after the review it answers has settled."""
    return _trace(folder).count("changeset review settled")


def _open_message(xwpe, folder):
    """Press c and wait for the box of the commit message: the next key is the box's."""
    ui_trace = gui_owner.beside_row(folder, UI_TRACE_SUFFIX)
    before = gui_owner.trace_text(ui_trace).count(DIALOG_PLACED)
    xwpe.key("c")
    wait_for(lambda: gui_owner.trace_text(ui_trace).count(DIALOG_PLACED) > before, "the box of the commit message", 30)


# @scenario SC-ai-contain-d185-c-review-again-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_v12_the_review_comes_back_under_x11(xwpe):
    """Esc at the message, a refused `c` with typed words, then `c` and Enter commits the rebuilt
    rows with the kept words, without the file he changed meanwhile."""
    folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
    pathlib.Path(_host_home(folder)).mkdir(exist_ok=True)
    _git(folder, "init", "-q")
    (folder / "log.txt").write_text("a\n")
    _git(folder, "add", "t.c", "log.txt")
    _git(folder, "commit", "-q", "-m", "seed")
    head = _git(folder, "rev-parse", "HEAD").strip()
    was = _git(folder, "show", "HEAD:t.c")
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    gui_owner.go_to_the_review(xwpe, lambda: _trace(folder), 60)
    _open_message(xwpe, folder)
    xwpe.key("Escape")
    wait_for(lambda: _settled(folder) >= 2, "the review again after Esc", 30)
    assert _git(folder, "rev-parse", "HEAD").strip() == head
    (folder / "t.c").write_text("int s1;\n")
    _open_message(xwpe, folder)
    xwpe.type("x11 words")
    xwpe.key("Return")
    wait_for(lambda: _settled(folder) >= 3, "the review again after the refusal", 60)
    assert "changed after the review showed it" in _trace(folder)
    assert _git(folder, "rev-parse", "HEAD").strip() == head
    _open_message(xwpe, folder)
    xwpe.key("Return")
    wait_for(lambda: "changeset commit verify same" in _trace(folder), "the commit", 60)
    assert _git(folder, "log", "-1", "--format=%s").strip() == "x11 words"
    assert _git(folder, "show", "HEAD:log.txt") == "b\n", "the run's own file is not in the commit"
    assert _git(folder, "show", "HEAD:t.c") == was, "a file he changed was committed"
    assert (folder / "t.c").read_text() == "int s1;\n"
