"""A notice about a command stands before the line that says the command runs.

While a command runs the pane's last line is "[agent] running run_command ... (result follows)".
A note said after it made the last row of the pane a warning while the run was still going: a user, and
a program that reads the pane, took it for the end of the run.  Such a note is said first.
"""
import os

import pytest
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_trace, pane_text_with_history

POLL_S = 25
SEED = "int main(void){return 0;}\n"
NOTE = "not shown to the command"
NO_GIT = "No git checkpoint"
RUNNING = "running run_command"
SYSTEM_PATH = "/usr/local/bin:/usr/bin:/bin"

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]


# @scenario SC-ai-agent-173
def test_the_path_link_note_is_said_before_the_running_line(tmp_path):
    work = tmp_path / "work"          # the link's target and its folder are both outside the workspace
    work.mkdir()
    real = tmp_path / "elsewhere"
    real.mkdir()
    tool = real / "mytool"
    tool.write_text("#!/bin/sh\necho hi\n")
    tool.chmod(0o755)
    links = tmp_path / "links"
    links.mkdir()
    os.symlink(str(tool), str(links / "mytool"))
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "TOOL run_command echo hi@@TURN@@DONE ok",
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "PATH": "%s:%s" % (links, SYSTEM_PATH),
           "HOME": str(tmp_path)}        # the link's target lies in the home folder, which a command is not shown
    with WpeSession(str(work), SEED, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g", delay=0.5)
        s.key("run it")
        s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S)
        text = pane_text_with_history(s, [NO_GIT, RUNNING])
    joined = "\n".join(text)
    assert NO_GIT in joined and RUNNING in joined, joined
    assert joined.index(NO_GIT) < joined.index(RUNNING), \
        "the warning stands below the line that says the command runs:\n" + joined
    # The command asked for no program behind a link: the trace has the note, with this row's own link, not the pane.
    trace = (tmp_path / "ai.trace").read_text(errors="replace")
    assert NOTE in trace and "(PATH link mytool)" in trace, trace[-1500:]
    assert NOTE not in joined, joined
