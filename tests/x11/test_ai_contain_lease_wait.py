"""Esc during the wait for the command the user just stopped, under X11/Xft.

The terminal row is tests/test_ai_contain_lease_wait.py.  A hook that ignores the end signals leaves orphans
in the command's group (no sandbox), so the review that follows the stop has a command to wait for: after
the usual second the family's box is up, and Esc ends the start as stopped (status 143), not as a command
that could not run.  The same module runs under native Wayland through tests/wayland/test_ai_contain_lease_wait.py.
The traces sit beside the row's folder, as in the sibling modules.
"""
import os
import pathlib
import subprocess

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner
import host_git

TRACE_NAME = "../lw-ai.trace"
UI_NAME = "../lw-ui.trace"
IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": TRACE_NAME,
       "XWPE_UI_TRACE": UI_NAME, "XWPE_AI_CONTAIN_FORCE": "none",
       "XWPE_TEST_FAULT": "lease-no-bound:1",      # no timer for the wait's bound: it ends only when the group is empty
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c && echo ok@@TURN@@DONE ran it"}
ENV.update(IDENT)
STUBBORN = "#!/bin/sh\nulimit -t 60\ntrap '' TERM HUP INT\nwhile :; do :; done\n"      # runs until killed; the cpu limit ends it if the row does not
STOPPED = "changeset hooks stopped"
BOX_OPEN = gui_owner.box_open_line(gui_owner.ROUND_BOX)
BOX_CLOSED = gui_owner.box_closed_line(gui_owner.ROUND_BOX)
WAIT_S = 60


def _git(folder, *args):
    return host_git.run(["-C", str(folder), *args], home=folder.parent / "hosthome",
                        extra=IDENT, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout


class Row:
    """The row's folder and the traces beside it."""

    def __init__(self, xwpe):
        self.folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
        self.ai_path = (self.folder / TRACE_NAME).resolve()
        self.ui_path = (self.folder / UI_NAME).resolve()

    def ai(self):
        return self.ai_path.read_text() if self.ai_path.exists() else ""

    def ui(self):
        return self.ui_path.read_text() if self.ui_path.exists() else ""

    def after_the_stop(self):
        text = self.ai()
        return text.split(STOPPED, 1)[1] if STOPPED in text else ""


# @scenario SC-ai-contain-lease-wait-esc-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_esc_during_the_wait_for_the_stopped_command_ends_the_start_as_stopped_under_x11(xwpe):
    """The hooks are stopped and stay; the review's first question waits, the box opens, Esc answers it as
    stopped (143), and the keys typed before the box are given back."""
    row = Row(xwpe)
    for path in (row.ai_path, row.ui_path):
        path.unlink(missing_ok=True)
    (row.folder.parent / "hosthome").mkdir(exist_ok=True)
    _git(row.folder, "init", "-q")
    (row.folder / ".husky").mkdir()
    (row.folder / ".husky" / "pre-commit").write_text(STUBBORN)
    (row.folder / ".husky" / "pre-commit").chmod(0o755)
    _git(row.folder, "add", "t.c", ".husky")
    _git(row.folder, "commit", "-q", "--no-verify", "-m", "seed")
    _git(row.folder, "config", "core.hooksPath", ".husky")
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: "changeset review settled" in row.ai(), "the review, with its question asked", WAIT_S)
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=0.5)
    wait_for(lambda: gui_owner.box_open_line(gui_owner.HOOKS_BOX) in row.ai(), "the hooks' box", WAIT_S)
    xwpe.key("Escape", delay=0.2)
    wait_for(lambda: gui_owner.box_closed_line(gui_owner.HOOKS_BOX) in row.ai(), "the hooks' box closed", WAIT_S)
    xwpe.type("ab")
    wait_for(lambda: BOX_OPEN in row.after_the_stop(), "the waiting box", WAIT_S)
    xwpe.key("Escape", delay=0.3)
    wait_for(lambda: BOX_CLOSED in row.after_the_stop(), "the box closed", WAIT_S)
    # The start's answer is traced after the box's close line, not with it: read it when it is there.
    wait_for(lambda: "reply=unanswered" in row.after_the_stop(), "the start's answer", WAIT_S)
    unanswered = [l for l in row.after_the_stop().splitlines() if "reply=unanswered" in l]
    assert unanswered and "status=143" in unanswered[0], unanswered
    assert "keys release round-wait" in row.ui() and "back=2" in row.ui(), row.ui()[-600:]
