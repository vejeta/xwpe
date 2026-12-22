"""A workspace that is too wide to protect does not start a run.

A workspace of "/" (or a folder above the user's home, such as /home) would be
shown writable with everything in it, including what the sandbox keeps out of
reach.  The run does not start: the editor says the workspace is too wide and
asks for a project folder, for the assistant's own commands and for a hosted
command alike.

No row touches a real "/": each makes a home inside its own folder and opens the
editor on the folder that holds that home, which is "above the home" as "/home"
is for a real user.  A control row shows a project folder beside it still runs.
"""
import pytest

from build_config import requires
from host_tools import needs
from contain_support import run_for_results

from wpe_driver import WpeSession, ALT, pane_text_with_history

import test_ai_contain_egress as egress
import test_ai_contain_host_home as hosted
from test_ai_contain_face import face   # the fixture that runs xwpe-contain as a lane does

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

EXIT_REFUSED = 69          # the face's number for a start the sandbox refused
SAID_TOO_WIDE ="too wide to protect"
SAID_NEXT = "open a project folder and start again"
SAID_WHY = "holds your home and the homes of other users"


def _homes(tmp_path):
    """A home with a credential in it, inside the row's own folder."""
    home = tmp_path / "home"
    (home / ".ssh").mkdir(parents=True)
    (home / ".ssh" / "id_marker").write_text("a key\n")
    return home


def _touch_command(folder):
    """A command that leaves a file in @folder when it runs."""
    return "touch %s/ran.txt" % folder


# @scenario SC-ai-contain-wide-root-tool
def test_a_run_whose_workspace_holds_the_home_is_refused_with_its_reason_and_nothing_runs(tmp_path):
    home = _homes(tmp_path)
    results, trace, done = run_for_results(
        tmp_path, [_touch_command(tmp_path)], env_extra={"HOME": str(home)}, workspace=tmp_path)
    assert done, trace
    assert not (tmp_path / "ran.txt").exists(), "a command ran with a workspace that holds the home"
    assert SAID_TOO_WIDE in results[0] and SAID_NEXT in results[0] and SAID_WHY in results[0], \
        "the run was not refused with the sentence: %s" % results[0]
    assert str(tmp_path) in results[0], "the sentence does not name the workspace: %s" % results[0]


# @scenario SC-ai-contain-wide-root-tool-control
def test_a_project_folder_beside_the_home_still_runs(tmp_path):
    home = _homes(tmp_path)
    work = tmp_path / "work"
    work.mkdir()
    results, trace, done = run_for_results(
        tmp_path, [_touch_command(work)], env_extra={"HOME": str(home)}, workspace=work)
    assert done, trace
    assert (work / "ran.txt").exists(), "a project folder did not run: %s" % results
    assert SAID_TOO_WIDE not in results[0], results[0]


# @scenario SC-ai-contain-wide-root-tool-link
def test_a_link_to_the_folder_that_holds_the_home_is_judged_by_where_it_leads(tmp_path):
    home = _homes(tmp_path)
    folder = tmp_path / "start"
    folder.mkdir()
    link = folder / "up"
    link.symlink_to(tmp_path)
    results, trace, done = run_for_results(
        folder, [_touch_command(tmp_path)], env_extra={"HOME": str(home)}, workspace=link)
    assert done, trace
    assert not (tmp_path / "ran.txt").exists(), "a command ran with a link to the folder that holds the home"
    assert SAID_TOO_WIDE in results[0], results[0]


# @scenario SC-ai-contain-wide-root-engine
def test_an_engine_whose_workspace_holds_the_home_is_refused_and_never_starts(tmp_path):
    home = _homes(tmp_path)
    listener = egress.Listener()
    env = egress._stub_session_env(tmp_path, "env", listener, HOME=str(home))
    try:
        with WpeSession(str(tmp_path), egress.SEED, env_extra=env) as s:
            s.key(ALT.AI); s.key("a")
            s.key("look something up"); s.key("\r", delay=1.0)
            s._drain(3.0)
            pane = "\n".join(pane_text_with_history(s, [SAID_TOO_WIDE, SAID_NEXT]) + s.display())
    finally:
        listener.close()
    assert "started=1" not in egress._read(tmp_path / "stub.out"), "the engine started in a workspace that holds the home"
    assert SAID_TOO_WIDE in pane and SAID_NEXT in pane, "the pane never said the workspace is too wide:\n" + pane


# @scenario SC-ai-contain-wide-root-chat
def test_the_claude_cli_chat_engine_shows_the_whole_refusal(tmp_path):
    home = _homes(tmp_path)
    listener = egress.Listener()
    env = egress._stub_session_env(tmp_path, "env", listener, HOME=str(home))
    try:
        with WpeSession(str(tmp_path), egress.SEED, env_extra=env) as s:
            s.key(ALT.AI); s.key("a")
            s.key("look something up"); s.key("\r", delay=1.0)
            s._drain(3.0)
            pane = "\n".join(pane_text_with_history(s, [SAID_WHY]) + s.display())
    finally:
        listener.close()
    assert "started=1" not in egress._read(tmp_path / "stub.out"), "the chat engine started in a workspace that holds the home"
    assert SAID_WHY in pane, "the pane did not carry the refusal sentence:\n" + pane
    assert "could not start the claude CLI" not in pane, "the fixed words hid the refusal:\n" + pane


# @scenario SC-ai-contain-wide-root-face
def test_the_command_line_refuses_a_workspace_that_holds_the_home_and_runs_nothing(tmp_path, face):
    _homes(tmp_path)                    # the face's home is tmp_path/home: the workspace holds it
    done = face(["--workspace", str(tmp_path), "--", "touch", str(tmp_path / "ran.txt")])
    assert not (tmp_path / "ran.txt").exists(), "the command ran with a workspace that holds the home"
    assert done.returncode == EXIT_REFUSED, "exit %d, stderr: %s" % (done.returncode, done.stderr)
    assert SAID_TOO_WIDE in done.stderr and SAID_NEXT in done.stderr and SAID_WHY in done.stderr, done.stderr


# @scenario SC-ai-contain-wide-root-host
@requires("enable-ai-agent-host")      # the hosted command is the agent host's; a build without it has none
def test_a_hosted_command_whose_workspace_holds_the_home_is_refused_and_nothing_starts(tmp_path):
    run = hosted.Run(tmp_path, home=tmp_path / "home", open_as=tmp_path, wait_for_report=False,
                     needles=[SAID_TOO_WIDE, SAID_NEXT])
    assert run.report is None, "the hosted command started with a workspace that holds the home"
    assert SAID_TOO_WIDE in run.pane and SAID_NEXT in run.pane, \
        "the pane never said the workspace is too wide:\n" + run.pane
