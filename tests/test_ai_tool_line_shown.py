"""What the assistant shows of a reply or of a tool call is whole, or says how much it left out.

A line of the answer, a thought before a tool call, a plan's plain reply and a command's record are never
cut at a fixed size in the middle of a word: a record longer than the room for it ends with
"... (N bytes)", a checklist step too long for its row ends with "..." and is still ticked by its whole text,
and a checklist longer than the room says how many steps it does not show.  The mock backend answers.
"""
import pytest

from build_config import requires
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_until

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
POLL_S = 40
END_MARK = "ENDOFLINE"
WORDS = 300                          # "word " repeated: a line of about 1500 bytes
LONG_STEP_BYTES = 300
STEP_ROW_ROOM = 199                  # the bytes of a step the checklist row keeps
MANY_STEPS = 33                      # one more than the checklist shows
RECORD_WHOLE = 4096                  # the longest command a record shows whole
BIG_COMMAND = 5000
MID_COMMAND = 3000


def _long_line(head):
    return head + " " + "word " * WORDS + END_MARK


def _env(tmp_path, reply):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _run(tmp_path, reply, key, needles, ends, screen=False):
    """One run of the mock backend started by Alt-A @key, to its end: the pane's logical lines, paged back
    until every phrase of @needles is found (or the whole screen, with @screen, for the checklist's window)."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply), filename="t.c") as s:
        s.key(ALT.AI)
        s.key(key, delay=0.5)
        s.key("task")
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: ends in _trace(tmp_path), POLL_S, what="the run's end"), _trace(tmp_path)[-800:]
        if screen:
            return "\n".join(s.display())
        return "\n".join(pane_text_with_history(s, list(needles)))


# @scenario SC-ai-tool-line-shown-01
def test_d1_a_long_answer_line_is_shown_whole(tmp_path):
    line = _long_line("ANSWER")
    pane = _run(tmp_path, line, "a", [END_MARK], "chat done")
    assert END_MARK in pane, pane[-600:]


# The stand-in of a hosted engine: it answers a turn with one long line, as the engine's stream carries it.
HOSTED_ENGINE = r'''
import json, sys
text = sys.argv[1]
sys.stdin.readline()
print(json.dumps({"type": "system", "subtype": "init", "tools": [], "mcp_servers": []}), flush=True)
print(json.dumps({"type": "assistant", "message": {"content": [{"type": "text", "text": text}]}}), flush=True)
print(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": "done"}), flush=True)
sys.stdin.readline()
'''


# @scenario SC-ai-tool-line-shown-02
@requires("enable-ai-agent-host")
def test_d2_a_long_line_of_a_hosted_engine_is_shown_whole(tmp_path):
    engine = tmp_path / "engine.py"
    engine.write_text(HOSTED_ENGINE)
    env = dict(_env(tmp_path, "unused"), XWPE_AI_AGENT_ENGINE="claude-code",
               XWPE_AI_HOST_CMD="python3 %s '%s'" % (engine, _long_line("HOSTED")))
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g", delay=0.5)
        s.key("task")
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: "HOSTED" in "\n".join(s.display()) or END_MARK in "\n".join(s.display()),
                          POLL_S, what="the engine's line"), _trace(tmp_path)[-800:]
        pane = "\n".join(pane_text_with_history(s, [END_MARK]))
    assert END_MARK in pane, pane[-600:]


# @scenario SC-ai-tool-line-shown-03
def test_d3_a_long_thought_before_a_tool_line_is_shown_whole(tmp_path):
    reply = _long_line("THOUGHT") + "\nTOOL run_command true@@TURN@@DONE ok"
    pane = _run(tmp_path, reply, "g", [END_MARK, "DONE ok"], "agent done")
    assert END_MARK in pane, pane[-600:]


# @scenario SC-ai-tool-line-shown-04
def test_d4_a_plan_reply_of_two_plain_lines_shows_both(tmp_path):
    reply = "FIRSTLINEPLAIN\nSECONDLINEPLAIN"
    pane = _run(tmp_path, reply, "f", ["FIRSTLINEPLAIN", "SECONDLINEPLAIN"], "plan")
    assert "FIRSTLINEPLAIN" in pane and "SECONDLINEPLAIN" in pane, pane[-600:]


# @scenario SC-ai-tool-line-shown-05
@pytest.mark.parametrize("size", [MID_COMMAND, BIG_COMMAND])
def test_d5_a_long_command_record_is_whole_or_says_its_size(tmp_path, size):
    cmd = "echo " + "x" * (size - len("echo ") - len(END_MARK)) + END_MARK
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    needle = "(%d bytes)" % len(cmd)
    needles = [END_MARK] if size <= RECORD_WHOLE else ["..." + " " + needle]
    pane = _run(tmp_path, reply, "g", needles + ["DONE ok"], "agent done")
    if size <= RECORD_WHOLE:
        assert END_MARK in pane, pane[-600:]
    else:
        assert "... " + needle in pane, pane[-600:]


# @scenario SC-ai-tool-line-shown-06
def test_d6_a_long_step_is_cut_with_a_mark_and_still_ticked_by_its_whole_text(tmp_path):
    step = "Step " + "s" * (LONG_STEP_BYTES - len("Step ") - len(END_MARK)) + END_MARK
    reply = "@@TURN@@".join(["TOOL plan\n%s\nsecond step\n@@END" % step, "TOOL step_done %s" % step, "DONE ok"])
    pane = _run(tmp_path, reply, "g", ["1/2 done", "DONE ok"], "agent done")
    assert "1/2 done" in pane, pane[-600:]


# @scenario SC-ai-tool-line-shown-07
def test_d6_a_checklist_longer_than_its_room_says_how_many_steps_it_does_not_show(tmp_path):
    steps = "\n".join("step number %d" % n for n in range(MANY_STEPS))
    reply = "TOOL plan\n%s\n@@END@@TURN@@DONE ok" % steps
    screen = _run(tmp_path, reply, "g", ["DONE ok"], "agent done", screen=True)
    assert "(+1 more steps not shown)" in screen, screen[-900:]
