"""The snapshot checkpoint covers a file the agent writes, open in a window or not.

Without git the checkpoint is copies of the files open in windows.  A file
the agent then overwrites that is not open used to be neither listed in the
review nor restored by `r`, while the pane promised both.  The copy is now
taken at the agent's write, so the review lists the file and `r` puts it back.

Unattended (auto) policy, mock backend, a workspace that is not a repository.
"""
import os
import subprocess
import pytest
from wpe_driver import WpeSession, ALT, WPE_BIN, pane_text_with_history, \
    wait_review_answerable, wait_trace
from gui_owner import REVERT_ALL_DONE


def _ai_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"xwpe console editor" in out
    except Exception:
        return False


pytestmark = pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")

WAIT_S = 30
OPEN_TEXT = "int main(void){return 0;}\n"   # t.c, open in the window
OLD_X = "old x\n"                           # x, on disk and not open
NEW_X = "new x\n"
OLD_PATCH_X = "alpha\n"
FRESH = "fresh\n"
TOO_LARGE_BYTES = 4000000           # the most one before image holds
LEFT_OUT = "left out of the checkpoint"
CHANGED_SINCE_START = "changed since the run began"
PATCH_X = ("TOOL apply_patch x\n<<<<<<< SEARCH\nalpha\n=======\nbeta\n"
           ">>>>>>> REPLACE\n@@END")


def _trace_of(tmp_path):
    """Where the run's trace goes: beside the workspace, so it is nobody's change."""
    return tmp_path.parent / (tmp_path.name + ".trace")


def _trace_text(trace):
    return trace.read_text() if trace.exists() else ""


def _agent_env(tmp_path, reply):
    """The mock backend under the unattended policy, tracing and keeping state beside the workspace."""
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(_trace_of(tmp_path)),
            "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state"))}


def _run_and_revert(tmp_path, reply):
    """Run the mock agent over `tmp_path`, wait for its review, answer `r`, wait for the revert.
    Returns the trace text."""
    trace = _trace_of(tmp_path)
    with WpeSession(str(tmp_path), OPEN_TEXT, env_extra=_agent_env(tmp_path, reply),
                    filename="t.c") as s:
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("change x"); s.key("\r", delay=0.8)
        wait_review_answerable(s, trace, WAIT_S)
        s.key("r", delay=0.8)
        assert wait_trace(s, trace, REVERT_ALL_DONE, WAIT_S), _trace_text(trace)
    return _trace_text(trace)


def _run_and_say(tmp_path, reply):
    """Run the mock agent, wait for its review, answer `r` and read the pane for the
    changed-since-the-run-began line.  Returns the pane's text; the revert of a review
    that lists nothing is not waited for."""
    trace = _trace_of(tmp_path)
    with WpeSession(str(tmp_path), OPEN_TEXT, env_extra=_agent_env(tmp_path, reply),
                    filename="t.c") as s:
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("change x"); s.key("\r", delay=0.8)
        wait_review_answerable(s, trace, WAIT_S)
        s.key("r", delay=0.8)
        s._drain(1.0)
        return "\n".join(pane_text_with_history(s, [CHANGED_SINCE_START, "x"]))


# @scenario SC-ai-agent-127
def test_write_file_on_a_file_that_is_not_open_is_listed_and_restored(tmp_path):
    (tmp_path / "x").write_text(OLD_X)
    reply = "TOOL write_file x\n%s@@END@@TURN@@DONE changed x" % NEW_X
    txt = _run_and_revert(tmp_path, reply)
    assert "checkpoint snapshot" in txt, txt
    assert "changeset n=1" in txt, "x was not listed:\n" + txt
    assert (tmp_path / "x").read_text() == OLD_X, "r did not restore x"


# @scenario SC-ai-agent-127
def test_apply_patch_on_a_file_that_is_not_open_is_listed_and_restored(tmp_path):
    (tmp_path / "x").write_text(OLD_PATCH_X)
    txt = _run_and_revert(tmp_path, PATCH_X + "@@TURN@@DONE patched x")
    assert "checkpoint snapshot" in txt, txt
    assert "changeset n=1" in txt, "x was not listed:\n" + txt
    assert (tmp_path / "x").read_text() == OLD_PATCH_X, "r did not restore x"


# @scenario SC-ai-agent-127
def test_a_file_too_large_to_copy_is_said_in_the_pane_before_the_write(tmp_path):
    (tmp_path / "x").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    trace = _trace_of(tmp_path)
    reply = "TOOL write_file x\n%s@@END@@TURN@@DONE changed x" % NEW_X
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state"))}
    with WpeSession(str(tmp_path), OPEN_TEXT, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("change x"); s.key("\r", delay=0.8)
        wait_review_answerable(s, trace, WAIT_S)
        pane = "\n".join(pane_text_with_history(s, [LEFT_OUT, "x"]))
    assert LEFT_OUT in pane, "the pane does not say x was left out:\n" + pane


# @scenario SC-ai-agent-127
def test_a_new_file_the_agent_creates_is_listed_and_removed_by_r(tmp_path):
    reply = "TOOL write_file fresh\n%s@@END@@TURN@@DONE made fresh" % FRESH
    txt = _run_and_revert(tmp_path, reply)
    assert "changeset n=1" in txt, "the new file was not listed:\n" + txt
    assert not (tmp_path / "fresh").exists(), "r left the new file"


# @scenario SC-ai-agent-127
def test_a_workspace_reached_through_a_link_still_gets_its_copy(tmp_path):
    real = tmp_path / "real"
    real.mkdir()
    link = tmp_path / "link"
    link.symlink_to(real)
    (real / "x").write_text(OLD_X)
    reply = "TOOL write_file x\n%s@@END@@TURN@@DONE changed x" % NEW_X
    txt = _run_and_revert(link, reply)
    assert "changeset n=1" in txt, "x was not listed through the link:\n" + txt
    assert (real / "x").read_text() == OLD_X, "r did not restore x"


# @scenario SC-ai-agent-127
def test_a_new_file_written_twice_by_the_agent_is_removed_by_r(tmp_path):
    reply = ("TOOL write_file fresh\n%s@@END@@TURN@@TOOL write_file fresh\nagain\n@@END"
             "@@TURN@@DONE made fresh" % FRESH)
    txt = _run_and_revert(tmp_path, reply)
    assert "changeset n=1" in txt, "the new file was not listed:\n" + txt
    assert not (tmp_path / "fresh").exists(), "r kept the agent's first text of a new file"


# @scenario SC-ai-agent-127
def test_a_file_a_command_created_and_the_agent_wrote_is_removed_by_r(tmp_path):
    reply = ("TOOL run_command printf 'shell\\n' > fresh@@TURN@@"
             "TOOL write_file fresh\n%s@@END@@TURN@@DONE made fresh" % FRESH)
    txt = _run_and_revert(tmp_path, reply)
    assert "changeset n=1" in txt, "the new file was not listed:\n" + txt
    assert not (tmp_path / "fresh").exists(), "r put the command's text back instead of removing the file"


# @scenario SC-ai-agent-127
def test_a_file_a_command_rewrote_before_the_agent_wrote_it_is_not_claimed(tmp_path):
    (tmp_path / "x").write_text(OLD_X)
    reply = ("TOOL run_command printf 'shell\\n' > x@@TURN@@"
             "TOOL write_file x\n%s@@END@@TURN@@DONE changed x" % NEW_X)
    pane = _run_and_say(tmp_path, reply)
    assert CHANGED_SINCE_START in pane, "the pane does not say x changed during the run:\n" + pane
    assert (tmp_path / "x").read_text() == NEW_X, "r put back text that was not the file's own"
