"""An approval never covers text the user was not shown.

Under the ask dial the pane asks "APPROVE?  <command>" and y runs the command.
The pane cannot scroll while it waits for the answer, so a command whose first
rows lie above the top of the pane, or whose end is cut by the question's own
line, was approved by a y that covered text nobody had read.  The question is
now put only when the whole of it, with its keys line, is in view; otherwise
nothing is asked, nothing runs, and the pane and the model get one sentence
that names the size.
"""
import os
import subprocess

import pytest
from wpe_driver import WpeSession, WPE_BIN, wait_screen

SEED = "int main(void){return 0;}\n"
TURN_S = 12
REFUSED_WORDS = "bytes, more than the question can show; it was not run"
# The keys line is the question's last row, so it is on the screen whenever a
# question is waiting, even one whose first rows have scrolled off the top.
ASKED = "y = allow"
# A command whose question is longer than the 80x30 pane shows, yet shorter
# than the 629 bytes the old question line held: its start was above the pane.
ABOVE_PANE_BYTES = 620
# The measured case: the tail starts at byte 727, past what the old line held.
HIDDEN_TAIL_BYTES = 802


def _ai_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"autonomous coding agent" in out
    except Exception:
        return False


pytestmark = pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")


def _command(size, seen, tail):
    """A shell command of exactly `size` bytes: one file first, one last, and
    nothing between them that does anything."""
    head = "printf A > %s;" % seen
    end = " printf ZQXTAIL > %s" % tail
    filler = size - len(head) - len(end)
    assert filler >= 0
    return head + (" true;" * (filler // 6)) + (" " * (filler % 6)) + end


def _env(tmp_path, reply, policy="ask"):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": policy,
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
    }


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _run_command_turn(tmp_path, size, answer):
    """Ask the agent for a command of `size` bytes under ask; press `answer`
    when the question appears.  Return (asked, screen, trace)."""
    cmd = _command(size, "seen", "tail")
    assert len(cmd) == size
    env = _env(tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key("\033g"); s.key("g")
        s.key("go"); s.key("\r", delay=1.0)
        asked = wait_screen(s, ASKED, tmo=TURN_S)
        if asked and answer:
            s.key(answer, delay=1.0)
        else:
            wait_screen(s, "bytes", tmo=TURN_S)
        s._drain(1.5)
        screen = "\n".join(s.display(drain=0))
    return asked, screen, _trace(tmp_path)


# @scenario SC-ai-agent-17
def test_a_command_that_fits_the_pane_is_asked_and_runs_on_y(tmp_path):
    asked, screen, txt = _run_command_turn(tmp_path, 120, "y")
    assert asked, screen
    assert (tmp_path / "seen").exists() and (tmp_path / "tail").exists()
    assert "approval refused" not in txt, txt


# @scenario SC-ai-agent-17
def test_a_command_starting_above_the_pane_is_refused_and_nothing_runs(tmp_path):
    asked, screen, txt = _run_command_turn(tmp_path, ABOVE_PANE_BYTES, "y")
    assert not asked, "the question was put:\n" + screen
    assert "the command is %d bytes" % ABOVE_PANE_BYTES in screen, screen
    assert REFUSED_WORDS in txt, txt
    assert not (tmp_path / "seen").exists(), "the command ran"
    assert not (tmp_path / "tail").exists(), "the tail ran"
    assert "TOOL ERROR: the command is %d bytes" % ABOVE_PANE_BYTES in txt, txt


# @scenario SC-ai-agent-17
def test_a_tail_the_question_hid_is_not_run_by_y(tmp_path):
    asked, screen, txt = _run_command_turn(tmp_path, HIDDEN_TAIL_BYTES, "y")
    assert not (tmp_path / "tail").exists(), "y ran the tail nobody was shown"
    assert not asked, "the question was put:\n" + screen
    assert "the command is %d bytes" % HIDDEN_TAIL_BYTES in screen, screen
    assert not (tmp_path / "seen").exists(), "the command ran"
    assert "TOOL ERROR: the command is %d bytes" % HIDDEN_TAIL_BYTES in txt, txt
    assert "agent done" in txt, txt


# @scenario SC-ai-agent-17
def test_a_refused_command_does_not_wait_for_a_key(tmp_path):
    """Nothing is asked, so the run goes on to the model's next turn by itself."""
    asked, screen, txt = _run_command_turn(tmp_path, HIDDEN_TAIL_BYTES, None)
    assert not asked, screen
    assert "agent done" in txt, txt


# @scenario SC-ai-agent-17
def test_a_write_under_ask_still_shows_its_box_not_the_refusal(tmp_path):
    long_name = "d" * 150 + ".txt"
    env = _env(tmp_path, "TOOL write_file %s\nalpha\n@@END@@TURN@@DONE ok" % long_name)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key("\033g"); s.key("g")
        s.key("go"); s.key("\r", delay=1.0)
        shown = wait_screen(s, "alpha", tmo=TURN_S)
        screen = "\n".join(s.display(drain=0))
        s.key("n", delay=1.0)
    assert shown, screen
    assert "more than the question can show" not in screen, screen
    assert "approval refused" not in _trace(tmp_path)
