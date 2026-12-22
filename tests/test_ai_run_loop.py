"""A plan's study and a hosted engine's turn that go round in circles are told, then stopped.

The built-in agent's run is stopped when it asks for the same read again and
again (test_ai_agent_loop.py).  The multi-file plan studies the workspace
with the same read tools and the hosted engine runs its own, and both end the
same way: a read asked again with nothing changed is said, the fourth call in
a row ends the run with a line that says why, and a file that changed since it
was read is read again.  The scripted model arrives MOCK_DELAY_MS after its
request, so a row can change a file between two of its calls.

The hosted rows need a build with --enable-ai-agent-host; they skip otherwise.
"""
import re
import textwrap

from build_config import requires
import gui_owner
from wpe_driver import WpeSession, ALT, wait_screen, wait_trace, pane_rows

SEED = "int a = 1;\n"
POLL_S = 40
PREFIX = "[Multi-file edit]"
MOCK_DELAY_MS = 2500

pytestmark = requires("enable-ai")


def _plan_env(tmp_path, turns, delay=None):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    if delay:
        env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", delay))
    return env


def _trace(tmp_path):
    return gui_owner.trace_text(tmp_path / "ai.trace")


def _words(s):
    """The pane's text as one line of single-spaced words."""
    return " ".join(" ".join(pane_rows(s.display())).split())


def _start_plan(s, task):
    s.key(ALT.AI)
    s.key("f")
    s._drain(0.5)
    s.key(task)
    s.key("\r", delay=0.8)


def _last_messages(trace):
    return re.findall(r"mock request bytes=\d+ last=(.*)", trace)


def _run_plan(tmp_path, turns, change=None):
    """Study on the scripted turns; with @change, call it once the model has
    its first answer, then wait for the end of the run."""
    (tmp_path / "a.txt").write_text("one\n")
    env = _plan_env(tmp_path, turns, MOCK_DELAY_MS if change else None)
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        _start_plan(s, "study the notes")
        if change:
            assert wait_trace(s, tmp_path / "ai.trace", "mock request", POLL_S, 2), _trace(tmp_path)
            change()
        assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S, 1), _trace(tmp_path)
        words = _words(s)
    return _trace(tmp_path), words


# @scenario SC-ai-agent-128
def test_a_plan_that_asks_for_the_same_read_is_told_then_stopped(tmp_path):
    trace, words = _run_plan(tmp_path, ["TOOL read_file a.txt"] * 8 + ["@@PLAN-DONE never reached"])
    assert trace.count("plan tool=read_file") == 4, trace
    assert trace.count("agent skip tool=read_file arg=a.txt") == 2, trace
    assert "agent end reason=loop" in trace, trace
    assert any("you already ran this exact read_file" in m for m in _last_messages(trace)), trace
    assert "[AI] the run is repeating read_file a.txt - stopped (loop)" in words, words
    assert PREFIX + " skipped a repeated read_file a.txt" in words, words


# @scenario SC-ai-agent-128
def test_a_plan_reads_a_file_again_when_it_changed(tmp_path):
    def user_edits():
        (tmp_path / "a.txt").write_text("changed by the user\n")
    trace, words = _run_plan(tmp_path, ["TOOL read_file a.txt"] * 2 + ["just prose, no plan"], user_edits)
    assert "agent skip" not in trace, trace
    assert trace.count("plan tool=read_file") == 2, trace
    assert any("changed by the user" in m for m in _last_messages(trace)), trace


# @scenario SC-ai-agent-128
def test_a_plan_studying_different_files_is_not_stopped(tmp_path):
    (tmp_path / "b.txt").write_text("two\n")
    (tmp_path / "c.txt").write_text("three\n")
    turns = ["TOOL read_file a.txt", "TOOL read_file b.txt", "TOOL read_file c.txt",
             "TOOL list_dir .", "just prose, no plan"]
    trace, words = _run_plan(tmp_path, turns)
    assert "agent skip" not in trace, trace
    assert "agent end reason=loop" not in trace, trace


# The fake engine asks for the same Read again and again and then waits for the
# interrupt the editor sends; it records what it received.
MOCK_HOST_LOOP = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user turn
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    for i in range(%(calls)d):
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": "t%%d" %% i, "name": "Read",
             "input": {"file_path": "t.c"}}]}})
    for line in sys.stdin:
        o = json.loads(line)
        if o.get("type") == "control_request" and \\
           o.get("request", {}).get("subtype") == "interrupt":
            with open("interrupt.txt", "w") as fh:
                fh.write(line)
            emit({"type": "result", "subtype": "success", "is_error": False,
                  "result": "interrupted"})
            break
''')


def _host_run(tmp_path, calls):
    mock = tmp_path / "mock_loop.py"
    mock.write_text(MOCK_HOST_LOOP % {"calls": calls})
    trace = tmp_path / "h.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_POLICY": "auto", "XWPE_AI_HOST_CMD": "python3 %s" % mock,
           "XWPE_AI_TRACE": str(trace)}
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("read it again"); s.key("\r", delay=0.8)
        if calls >= 4:
            assert wait_screen(s, "stopped (loop)", tmo=12), "\n".join(s.display())
            assert wait_screen(s, "turn interrupted", tmo=8), "\n".join(s.display())
        else:
            assert wait_trace(s, trace, "host tool=Read", 12, calls), gui_owner.trace_text(trace)
        words = _words(s)
    return gui_owner.trace_text(trace), words


needs_host = requires("enable-ai-agent-host")


# @scenario SC-ai-agent-128
@needs_host
def test_a_hosted_turn_that_asks_for_the_same_read_is_told_then_stopped(tmp_path):
    trace, words = _host_run(tmp_path, 4)
    assert trace.count("host repeat tool=Read") == 3, trace
    assert "host end reason=loop" in trace, trace
    assert "host interrupt sent" in trace, trace
    assert "[AI] the run is repeating Read t.c - stopped (loop)" in words, words
    assert (tmp_path / "interrupt.txt").exists(), "the engine never received the interrupt"


# @scenario SC-ai-agent-128
@needs_host
def test_a_hosted_turn_with_fewer_repeats_is_left_alone(tmp_path):
    trace, words = _host_run(tmp_path, 3)
    assert trace.count("host repeat tool=Read") == 2, trace
    assert "host end reason=loop" not in trace, trace
    assert "host interrupt" not in trace, trace
