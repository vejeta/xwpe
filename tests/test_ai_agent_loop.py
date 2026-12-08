"""An agent run that goes round in circles is told, then stopped.

A local model that cannot find what it looks for asks for the same read
again and again, or reads for twenty turns and never writes.  A read that
repeats one made before anything was written is not run again (the pane and
the model both say so), the fourth call of the same kind ends the run with
`reason=loop`, eight reads and no write earn one nudge in the next request,
and a command is never skipped: it runs again after every write, and a
repeat with the same output only says so.  AIAgentMaxSteps sets how many
tool calls a run may make.  The deterministic backend traces the last
message of every request it is sent.
"""
import os
import re
import subprocess

import pytest
from wpe_driver import WpeSession, ALT, WPE_BIN, wait_trace

SEED = "int main(void){return 0;}\n"
POLL_S = 40
WIDE = 220          # columns: a pane line stays on one screen row
NUDGE = "Enough reading: make the change now, or reply DONE with what you found."
PATCH = "TOOL apply_patch a.txt\n<<<<<<< SEARCH\n%s\n=======\n%s\n>>>>>>> REPLACE\n@@END"


def _ai_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"autonomous coding agent" in out
    except Exception:
        return False


pytestmark = pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")


def _env(tmp_path, turns):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns), "XWPE_AI_POLICY": "auto",
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _screen(s):
    return "\n".join(s.display())


def _run(tmp_path, turns, xwperc=None, env=None):
    """Run the agent on the scripted turns; return (trace, screen) once it ended."""
    (tmp_path / "a.txt").write_text("one\n")
    if xwperc:
        cfg = tmp_path / ".config" / "xwpe"
        cfg.mkdir(parents=True, exist_ok=True)
        (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in xwperc))
    env_extra = _env(tmp_path, turns)
    env_extra.update(env or {})
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env_extra) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key("look around"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, 1), _trace(tmp_path)
        screen = _screen(s)
    return _trace(tmp_path), screen


def _last_messages(trace):
    """What the last message of each request the backend saw said, in order."""
    return re.findall(r"mock request bytes=\d+ last=(.*)", trace)


# @scenario SC-ai-agent-128
def test_a_repeated_read_is_skipped_and_the_pane_says_so(tmp_path):
    trace, screen = _run(tmp_path, ["TOOL read_file a.txt"] * 2 + ["DONE ok"])
    assert trace.count("agent skip tool=read_file arg=a.txt") == 1, trace
    assert "[agent] skipped a repeated read_file a.txt" in screen, screen
    told = "(you already ran this exact read_file; nothing has been written since; take the next step)"
    assert any(told in m for m in _last_messages(trace)), trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-128
def test_the_fourth_call_of_the_same_read_ends_the_run_as_a_loop(tmp_path):
    trace, screen = _run(tmp_path, ["TOOL read_file a.txt"] * 8 + ["DONE never reached"])
    assert trace.count("agent tool=read_file") == 4, trace
    assert trace.count("agent skip tool=") == 2, trace
    assert "agent end reason=loop" in trace, trace
    assert "[AI] the run is repeating read_file a.txt - stopped (loop)" in screen, screen


# @scenario SC-ai-agent-128
def test_a_write_makes_the_same_read_new_again(tmp_path):
    turns = ["TOOL read_file a.txt", PATCH % ("one", "two"), "TOOL read_file a.txt", "DONE ok"]
    trace, screen = _run(tmp_path, turns)
    assert "agent skip" not in trace, trace
    assert trace.count("agent tool=read_file") == 2, trace
    assert (tmp_path / "a.txt").read_text() == "two\n", trace


# @scenario SC-ai-agent-128
def test_edit_test_edit_test_runs_the_command_twice_and_skips_nothing(tmp_path):
    turns = [PATCH % ("one", "two"), "TOOL run_command echo test",
             PATCH % ("two", "three"), "TOOL run_command echo test", "DONE ok"]
    trace, screen = _run(tmp_path, turns)
    assert trace.count("agent tool=run_command arg=echo test") == 2, trace
    assert "agent skip" not in trace, trace
    assert not any("same output" in m for m in _last_messages(trace)), trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-128
def test_a_command_is_never_skipped_but_names_an_output_it_printed_before(tmp_path):
    turns = ["TOOL run_command echo test", "TOOL run_command echo test", "DONE ok"]
    trace, screen = _run(tmp_path, turns)
    assert trace.count("agent tool=run_command arg=echo test") == 2, trace
    assert "agent skip" not in trace, trace
    assert any("(same output as 1 turns ago)" in m for m in _last_messages(trace)), trace


# @scenario SC-ai-agent-129
def test_eight_reads_and_no_write_earn_one_nudge_in_the_next_request(tmp_path):
    reads = ["TOOL read_file f%d.txt" % i for i in range(8)]
    trace, screen = _run(tmp_path, reads + ["DONE ok"])
    last = _last_messages(trace)
    nudged = [i for i, m in enumerate(last) if NUDGE in m]
    assert nudged == [8], "the nudge came in requests %s: %s" % (nudged, trace)
    assert trace.count("agent nudge") == 1, trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-129
def test_reads_with_a_write_among_them_earn_no_nudge(tmp_path):
    turns = ["TOOL read_file f%d.txt" % i for i in range(4)] + [PATCH % ("one", "two")]
    turns += ["TOOL read_file g%d.txt" % i for i in range(5)] + ["DONE ok"]
    trace, screen = _run(tmp_path, turns)
    assert not any(NUDGE in m for m in _last_messages(trace)), trace


# @scenario SC-ai-agent-130
def test_the_step_limit_is_set_by_aiagentmaxsteps_in_xwperc(tmp_path):
    turns = ["TOOL list_dir d%d" % i for i in range(20)] + ["DONE never reached"]
    trace, screen = _run(tmp_path, turns, xwperc=["AIAgentMaxSteps : 3"])
    assert trace.count("agent tool=list_dir") == 3, trace
    assert "agent end reason=step-limit" in trace, trace
    assert "[AI] reached the step limit" in screen, screen


# @scenario SC-ai-agent-128
def test_a_write_that_failed_leaves_the_read_skippable(tmp_path):
    # The SEARCH text is not in the file, so nothing is written and the
    # workspace is as the first read saw it.
    turns = ["TOOL read_file a.txt", PATCH % ("absent", "two"), "TOOL read_file a.txt", "DONE ok"]
    trace, screen = _run(tmp_path, turns)
    assert (tmp_path / "a.txt").read_text() == "one\n", trace
    assert trace.count("agent skip tool=read_file arg=a.txt") == 1, trace


# @scenario SC-ai-agent-130
@pytest.mark.parametrize("value", ["0", "-3", "abc", "99999", "20 steps"])
def test_a_bad_step_limit_keeps_forty(tmp_path, value):
    turns = ["TOOL list_dir d%d" % i for i in range(45)] + ["DONE never reached"]
    trace, screen = _run(tmp_path, turns, xwperc=["AIAgentMaxSteps : " + value])
    assert trace.count("agent tool=list_dir") == 40, trace
    assert "agent end reason=step-limit" in trace, trace


# @scenario SC-ai-agent-130
def test_the_step_limit_is_set_by_the_environment_for_one_session(tmp_path):
    turns = ["TOOL list_dir d%d" % i for i in range(10)] + ["DONE never reached"]
    trace, screen = _run(tmp_path, turns, env={"XWPE_AI_AGENT_MAX_STEPS": "2"})
    assert trace.count("agent tool=list_dir") == 2, trace
    assert "agent end reason=step-limit" in trace, trace


def _saved_options(tmp_path, xwperc):
    """Open the AI options and press Ok: what Save Options wrote to xwperc."""
    home = tmp_path / "h"
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Programming]\nAIBackend : 1\nAIPolicy : ask\n" +
                                "".join(l + "\n" for l in xwperc))
    env = {"XWPE_AI_ENABLE": "1", "HOME": str(home)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\033o", delay=0.6)
    return (cfg / "xwperc").read_text()


# @scenario SC-ai-agent-130
@pytest.mark.parametrize("xwperc,written", [(["AIAgentMaxSteps : 25"], True),
                                            (["AIAgentMaxSteps : 40"], False),
                                            ([], False)])
def test_save_options_writes_the_step_limit_only_when_it_is_not_forty(tmp_path, xwperc, written):
    saved = _saved_options(tmp_path, xwperc)
    assert ("AIAgentMaxSteps : 25" in saved) == written, saved
    assert written or "AIAgentMaxSteps" not in saved, saved
