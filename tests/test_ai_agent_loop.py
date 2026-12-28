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
from build_config import requires
import gui_owner
from wpe_driver import WpeSession, ALT, WPE_BIN, wait_answering_asks, wait_trace

SEED = "int main(void){return 0;}\n"
AGENT_STEPS = 40            # the editor's step limit
STEP_BUDGET_S = 3           # what one step may take: a contained tool with its checkpoint, on a loaded machine
POLL_S = AGENT_STEPS * STEP_BUDGET_S    # a wait that returns at the line it waits for, so a long one costs nothing
WIDE = 220          # columns: a pane line stays on one screen row
NUDGE = "Enough reading: make the change now, or reply DONE with what you found."
PATCH = "TOOL apply_patch a.txt\n<<<<<<< SEARCH\n%s\n=======\n%s\n>>>>>>> REPLACE\n@@END"


pytestmark = requires("enable-ai")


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
        wait_answering_asks(s, tmp_path / "ai.trace", lambda: "agent end reason=" in _trace(tmp_path), POLL_S,
                            what="the run's end")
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


# The reply of the scripted model arrives this long after its request, so a
# row has time to change a file between two of the model's calls.
MOCK_DELAY_MS = 2500


def _run_changing(tmp_path, turns, change):
    """Run the agent on the scripted turns; once the model has its first
    answer (its second request is out) call @change(), then let it end."""
    (tmp_path / "a.txt").write_text("one\n")
    env_extra = _env(tmp_path, turns)
    env_extra.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", MOCK_DELAY_MS))
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env_extra) as s:
        s.key(ALT.AI); s.key("g", delay=0.5)
        s.key("look around"); s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "mock request", POLL_S, 2), _trace(tmp_path)
        change()
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, 1), _trace(tmp_path)
        screen = _screen(s)
    return _trace(tmp_path), screen


# @scenario SC-ai-agent-128
def test_a_file_changed_since_it_was_read_is_read_again(tmp_path):
    def user_edits():
        (tmp_path / "a.txt").write_text("changed by the user\n")
    trace, screen = _run_changing(tmp_path, ["TOOL read_file a.txt"] * 2 + ["DONE ok"], user_edits)
    assert "agent skip" not in trace, trace
    assert trace.count("agent tool=read_file") == 2, trace
    assert any("changed by the user" in m for m in _last_messages(trace)), trace
    assert "agent end reason=done" in trace, trace


# @scenario SC-ai-agent-128
def test_the_same_file_unchanged_is_still_skipped_after_a_delay(tmp_path):
    trace, screen = _run_changing(tmp_path, ["TOOL read_file a.txt"] * 2 + ["DONE ok"], lambda: None)
    assert trace.count("agent skip tool=read_file arg=a.txt") == 1, trace


# @scenario SC-ai-agent-128
def test_the_same_text_asked_under_other_ranges_is_a_repeat(tmp_path):
    turns = ["TOOL read_file a.txt", "TOOL read_file a.txt:1-50",
             "TOOL read_file a.txt:1-60", "TOOL read_file a.txt:1-70", "DONE never reached"]
    trace, screen = _run(tmp_path, turns)
    assert any("(same output as 1 turns ago)" in m for m in _last_messages(trace)), trace
    assert "agent end reason=loop" in trace, trace
    assert "[AI] the run is repeating read_file a.txt:1-70 - stopped (loop)" in screen, screen


# @scenario SC-ai-agent-128
def test_a_long_file_read_in_parts_is_honest_work(tmp_path):
    (tmp_path / "big.txt").write_text("".join("line %d\n" % i for i in range(1, 61)))
    reads = ["TOOL read_file big.txt:%d-%d" % (i * 10 + 1, i * 10 + 10) for i in range(6)]
    trace, screen = _run(tmp_path, reads + ["DONE ok"])
    assert trace.count("agent tool=read_file") == 6, trace
    assert not any("same output" in m for m in _last_messages(trace)), trace
    assert "agent skip" not in trace, trace
    assert "agent end reason=done" in trace, trace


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


# The seconds a command the assistant runs is given: 600 is what AIToolTimeout
# defaults to, 86400 (a day) is the largest value the editor takes.
TOOL_BOUND_DEFAULT_S = 600
TOOL_BOUND_MAX_S = 86400


def _armed_tool_bounds(tmp_path):
    """The bound, in seconds, of every command the assistant itself ran.

    The assistant's own commands are the starts of the `unscoped` family, so a
    git of the checkpoint or of the review round, which another bound holds,
    is not read here.  The owner reads the trace."""
    return gui_owner.armed_bounds(tmp_path / "ai.trace", gui_owner.UNSCOPED_FAMILY)


# @scenario SC-ai-agent-130
@pytest.mark.parametrize("value,want", [
    ("99999999", TOOL_BOUND_DEFAULT_S),          # above the largest value taken
    (str(TOOL_BOUND_MAX_S), TOOL_BOUND_MAX_S),   # the largest value taken
    (str(TOOL_BOUND_MAX_S + 1), TOOL_BOUND_DEFAULT_S),
    ("30s", TOOL_BOUND_DEFAULT_S),               # a unit is not whole seconds
    ("-5", TOOL_BOUND_DEFAULT_S),                # a sign is not whole seconds
    ("", TOOL_BOUND_DEFAULT_S),                  # an empty value is no value
    ("0", TOOL_BOUND_DEFAULT_S),                 # a bound of 0 is not "run for ever"
], ids=["above-the-max", "the-max", "max-plus-one", "a-unit", "negative",
        "empty", "zero"])
def test_a_command_is_armed_with_the_bound_the_value_kept(tmp_path, value, want):
    """AIToolTimeout is read as whole seconds up to a day, and a value that is
    not one (a unit, a sign, an empty string, a number above the largest) keeps
    the 600 s default.  So a mistyped key never leaves a command running for as
    long as it likes, and a number too big for the editor's own arithmetic never
    becomes a deadline that wraps and never fires.  XWPE_AI_TOOL_TIMEOUT for one
    session goes through the same reader.  The values are the row's own text and
    are not stretched by the wait scale: none of them is a wait, and the command
    of the run ends at once under every one of them."""
    turns = ["TOOL run_command echo test", "DONE ok"]
    line = gui_owner.product_option_malformed("AIToolTimeout", value).rstrip("\n")
    trace, _screen = _run(tmp_path, turns, xwperc=[line])
    bounds = _armed_tool_bounds(tmp_path)
    assert bounds, "no command of the run was armed with a bound:\n" + trace
    assert bounds == [want], "AIToolTimeout=%r armed %r s, not %d s:\n%s" % (
        value, bounds, want, trace)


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
