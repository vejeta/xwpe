"""Esc in a waiting box is taken at once under X11/Xft.

The box says its seconds again only when they change.  It used to say them at every turn: the display
server answered each paint, the answer woke the wait, and after two wakes with no key the wait stopped
listening until its second ended, so an Esc could wait a whole second.  The row waits, with no clock of its
own, for the box to say its fourth second (the trace line the product writes then), and asks that the wait
never went deaf in that time.  The same module runs under native Wayland through
tests/wayland/test_ai_wait_esc_at_once.py.  The traces sit beside the row's folder, as in the sibling modules.
"""
import os
import pathlib
import subprocess

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner
import host_git

TRACE_NAME = "../esc-ai.trace"
UI_NAME = "../esc-ui.trace"
IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": TRACE_NAME,
       "XWPE_UI_TRACE": UI_NAME,
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c && echo ok@@TURN@@DONE ran it"}
ENV.update(IDENT)
WAIT_S = 60
# A hook of the row's own: it waits until Esc stops it, however many seconds the row takes, names no time and
# takes no processor from the rows beside it.
HOOK = "#!/bin/sh\nexec tail -f /dev/null\n"
FOURTH_SECOND = 4            # the answers to each second's paint must not add up over several seconds


def _git(folder, *args):
    env = dict(os.environ)
    env.update(IDENT)
    env["HOME"] = str(folder.parent / "hosthome")
    env.pop("GIT_DIR", None)
    return host_git.run(["-C", str(folder), *args], env=env, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout


# @scenario SC-ai-wait-esc-at-once-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_esc_in_the_hooks_box_is_taken_at_once_under_x11(xwpe):
    """The hooks box has said its fourth second and the wait never stopped listening for keys; Esc then stops the
    hooks."""
    folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
    ai_path = (folder / TRACE_NAME).resolve()
    (folder.parent / "hosthome").mkdir(exist_ok=True)
    ai_path.unlink(missing_ok=True)

    def ai():
        return ai_path.read_text() if ai_path.exists() else ""

    _git(folder, "init", "-q")
    (folder / ".husky").mkdir()
    (folder / ".husky" / "pre-commit").write_text(HOOK)
    (folder / ".husky" / "pre-commit").chmod(0o755)
    _git(folder, "add", "t.c", ".husky")
    _git(folder, "commit", "-q", "--no-verify", "-m", "seed")
    _git(folder, "config", "core.hooksPath", ".husky")
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: "changeset review settled" in ai(), "the review, with its question asked", WAIT_S)
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=0.5)
    wait_for(lambda: gui_owner.box_open_line(gui_owner.HOOKS_BOX) in ai(), "the hooks' box", WAIT_S)
    wait_for(lambda: gui_owner.box_said_seconds(ai(), gui_owner.HOOKS_BOX, FOURTH_SECOND), "the box's fourth second", WAIT_S)
    assert gui_owner.box_deaf_line(gui_owner.HOOKS_BOX) not in ai(), ai()[-600:]
    xwpe.key("Escape", delay=0.3)
    wait_for(lambda: "changeset hooks stopped" in ai(), "the hooks stopped", WAIT_S)
    assert gui_owner.box_deaf_line(gui_owner.HOOKS_BOX) not in ai(), ai()[-600:]
