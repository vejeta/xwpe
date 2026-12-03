"""An approval never covers text the user was not shown.

Under the ask dial the pane asks "APPROVE?  <command>" and y runs the command.
The pane cannot scroll while it waits for the answer, so a command whose first
rows lie above the top of the pane, or whose end is cut by the question's own
line, was approved by a y that covered text nobody had read.  The question is
put in the pane only when the whole of it, with its keys line, is in view;
otherwise it is asked in the paging box, which takes y only after its last row
was on the screen (tests/test_ai_tool_line_asked.py holds the paging rows).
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


BOX_TITLE = "Allow this command?"


def _asked_in_box(tmp_path, size, answer):
    """Ask for a command of `size` bytes under ask, wait for the paging box,
    press `answer`.  Return (the box's screen, the trace)."""
    cmd = _command(size, "seen", "tail")
    env = _env(tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key("\033g"); s.key("g")
        s.key("go"); s.key("\r", delay=1.0)
        assert wait_screen(s, BOX_TITLE, tmo=TURN_S), "\n".join(s.display(drain=0))
        screen = "\n".join(s.display(drain=0))
        s.key(answer, delay=1.0)
        wait_screen(s, "bytes", tmo=TURN_S)
        s._drain(1.5)
    return screen, _trace(tmp_path)


# @scenario SC-ai-agent-17
def test_a_command_starting_above_the_pane_is_asked_in_the_box_and_runs_on_y(tmp_path):
    screen, txt = _asked_in_box(tmp_path, ABOVE_PANE_BYTES, "y")
    assert "(%d bytes)" % ABOVE_PANE_BYTES in screen, screen
    assert "ZQXTAIL" in "".join(ch for ch in screen if ch.isalnum()), \
        "y was taken with the tail of the command off screen:\n" + screen
    assert "approval refused" not in txt, txt
    assert (tmp_path / "seen").exists() and (tmp_path / "tail").exists(), "y did not run the command shown"


# @scenario SC-ai-agent-17
def test_a_tail_the_old_question_hid_is_in_the_box_before_y_runs_it(tmp_path):
    screen, txt = _asked_in_box(tmp_path, HIDDEN_TAIL_BYTES, "y")
    assert "ZQXTAIL" in "".join(ch for ch in screen if ch.isalnum()), \
        "y was taken with the tail of the command off screen:\n" + screen
    assert (tmp_path / "tail").exists(), "y did not run the command shown"
    assert "agent done" in txt, txt


# @scenario SC-ai-agent-17
def test_a_command_asked_in_the_box_and_denied_runs_nothing(tmp_path):
    screen, txt = _asked_in_box(tmp_path, HIDDEN_TAIL_BYTES, "n")
    assert not (tmp_path / "seen").exists(), "the command ran"
    assert not (tmp_path / "tail").exists(), "the tail ran"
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
