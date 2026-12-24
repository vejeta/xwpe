"""Esc during the wait for the command the user just stopped, under X11/Xft.

The terminal row is tests/test_ai_contain_lease_wait.py.  A command of the assistant that ignores the end
signals leaves orphans in its group (no sandbox), so the review that follows the stop has a command to wait
for: after the usual second the lease's box is up, and Esc ends the start as stopped (status 143), not as a command
that could not run.  The same module runs under native Wayland through tests/wayland/test_ai_contain_lease_wait.py.
The traces sit beside the row's folder, as in the sibling modules.
"""
import os
import pathlib
import signal
import subprocess

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner
import host_git

TRACE_NAME = "../lw-ai.trace"
UI_NAME = "../lw-ui.trace"
FIFO_NAME = "../lw-quiet.fifo"
IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": TRACE_NAME,
       "XWPE_UI_TRACE": UI_NAME, "XWPE_AI_CONTAIN_FORCE": "none",
       "XWPE_UI_HOLD": "lease-wait-quiet=" + FIFO_NAME,
       # No timer for the wait's bound: it ends only when the group is empty.  The end ladder leaves its SIGKILL out
       # once, so the busy loop lives, and the group is not empty, until the row ends it by its process number.
       "XWPE_TEST_FAULT": "lease-no-bound:1,child-no-kill:1",
       # the command writes the file, leaves a busy loop that ignores the end signals in its group, says its number
       # and waits; the cpu limit ends the loop if the row does not
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c; ulimit -t 60; trap '' TERM HUP INT; "
                             "(while :; do :; done) & echo $! > ready; wait@@TURN@@DONE ran it"}
ENV.update(IDENT)
STOPPED = "agent tool cancelled"
BOX_OPEN = gui_owner.box_open_line(gui_owner.LEASE_BOX)
BOX_CLOSED = gui_owner.box_closed_line(gui_owner.LEASE_BOX)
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
        self.fifo_path = (self.folder / FIFO_NAME).resolve()
        if not self.fifo_path.exists():
            os.mkfifo(self.fifo_path)

    def loop_pid(self):
        """The process number the command wrote for its busy loop, or None until it is there."""
        try:
            return int((self.folder / "ready").read_text().strip())
        except (OSError, ValueError):
            return None

    def end_the_loop(self):
        """The row's own end of the busy loop, by its exact process number; the ended loop is reaped."""
        pid = self.loop_pid()
        if pid:
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        try:
            while os.waitpid(-1, os.WNOHANG)[0]:
                pass
        except ChildProcessError:
            pass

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
    """The task's command is stopped and stays; the review's first question waits, the box opens, Esc answers it as
    stopped (143), and the keys typed before the box are given back."""
    row = Row(xwpe)
    try:
        _steps(xwpe, row)
    finally:
        row.end_the_loop()


def _steps(xwpe, row):
    """The row's steps; the busy loop of the stopped command is ended by the caller, also when a step fails."""
    for path in (row.ai_path, row.ui_path):
        path.unlink(missing_ok=True)
    (row.folder.parent / "hosthome").mkdir(exist_ok=True)
    _git(row.folder, "init", "-q")
    _git(row.folder, "add", "t.c")
    _git(row.folder, "commit", "-q", "--no-verify", "-m", "seed")
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: row.loop_pid() is not None, "the command to say it is there", WAIT_S)
    xwpe.key("Escape", delay=0.2)
    wait_for(lambda: STOPPED in row.ai(), "the task stopped", WAIT_S)
    # The editor holds the quiet second of the wait for the row: what is typed now is typed before the box.
    wait_for(lambda: gui_owner.box_quiet_held_line(gui_owner.LEASE_BOX) in row.after_the_stop(),
             "the quiet second held", WAIT_S)
    xwpe.type_now("ab")      # no settle: the stopped command's end ladder is running, and Esc must come before its kill
    fd = os.open(row.fifo_path, os.O_RDWR)
    try:
        os.write(fd, b"x")
    finally:
        os.close(fd)
    wait_for(lambda: BOX_OPEN in row.after_the_stop(), "the waiting box", WAIT_S)
    xwpe.key("Escape", delay=0.3)
    wait_for(lambda: BOX_CLOSED in row.after_the_stop(), "the box closed", WAIT_S)
    # The start's answer is traced after the box's close line, not with it: read it when it is there.
    wait_for(lambda: "reply=unanswered" in row.after_the_stop(), "the start's answer", WAIT_S)
    unanswered = [l for l in row.after_the_stop().splitlines() if "reply=unanswered" in l]
    assert unanswered and "status=143" in unanswered[0], unanswered
    assert "keys release lease-wait" in row.ui() and "back=2" in row.ui(), row.ui()[-600:]
