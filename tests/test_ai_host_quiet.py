"""A hosted engine that goes quiet says its process is alive, and Esc still stops it.

Alt-G g with an external engine runs an agent CLI as a persistent stream-json
session.  A turn can be silent for a long while (the engine reads a large
tree, waits on a slow tool) and be well.  After AIStallNotice seconds
(XWPE_AI_STALL_NOTICE=2 here) without a byte from the engine the pane gets one
row that says the process is alive and how long it has been quiet, and names
Esc.  Any output from the engine starts the silence again, and an engine that
exits leaves no notice behind.  The engine is a deterministic stand-in
(XWPE_AI_HOST_CMD); nothing here reaches a real CLI.

Needs a build with --enable-ai-agent-host; skips otherwise.
"""
import os
import re
import subprocess
import textwrap

import pytest
import gui_owner
from wpe_driver import WpeSession, ALT, WPE_BIN, wait_screen, wait_until

SEED = "int main(void){return 0;}\n"
NOTICE_S = 2             # the notice time at scale 1; the editor is handed it scaled
KEEP_NOTICE_S = 4        # long enough to look at the menu between the key and the next notice
POLL_S = 25
WIDE = 180               # the notice is one wrapped row; a wide terminal keeps a phrase on one line
POKES = 3                # output bursts of the steady engine
GAP_S = 1.2              # between two bursts: shorter than the notice, three of them longer


def _host_build():
    try:
        out = subprocess.run(["strings", os.path.abspath(WPE_BIN)],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"AIHostAdapter text needs AIHostCommand" in out
    except Exception:
        return False


pytestmark = pytest.mark.skipif(not _host_build(),
                                reason="built without --enable-ai-agent-host")

# One text block, then silence until the editor's interrupt request arrives;
# the request is recorded on disk and the turn ends with its usual result.
MOCK_SILENT = textwrap.dedent('''\
    import sys, json, select
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user turn
    emit({"type": "system", "subtype": "init", "session_id": "mock-quiet"})
    emit({"type": "assistant", "message": {"content": [
        {"type": "text", "text": "FIRSTBLOCK before the quiet"}]}})
    r, _, _ = select.select([sys.stdin], [], [], 60)
    if r:
        with open("interrupt.txt", "w") as fh:
            fh.write(sys.stdin.readline())
        emit({"type": "result", "subtype": "success", "is_error": False,
              "result": "interrupted"})
        sys.stdin.readline()
''')

# One text block each time the test pokes the fifo, so the test sets the gaps:
# each gap shorter than the notice, the whole turn longer than it.  Only a
# silence counted from the turn's start would speak.
MOCK_STEADY = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user turn
    emit({"type": "system", "subtype": "init", "session_id": "mock-steady"})
    for i in range(POKES):
        open(%(fifo)r).read()                    # held until the test pokes
        emit({"type": "assistant", "message": {"content": [
            {"type": "text", "text": "STEADY" + str(i)}]}})
    emit({"type": "result", "subtype": "success", "is_error": False,
          "result": "done"})
    sys.stdin.readline()
'''.replace("POKES", str(POKES)))

# The engine reads the turn and exits without a result.
MOCK_EXITS = textwrap.dedent('''\
    import sys
    sys.stdin.readline()                         # the user turn
''')


def _env(mock, trace):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
            "XWPE_AI_HOST_CMD": "python3 %s" % mock, "XWPE_AI_TRACE": str(trace),
            **gui_owner.product_env("XWPE_AI_STALL_NOTICE", NOTICE_S)}


def _screen(s):
    return "\n".join(s.display())


def _task(s, text):
    s.key(ALT.AI); s.key("g"); s._drain(0.5)
    s.key(text); s.key("\r", delay=0.8)


def _poke(fifo):
    """Open the fifo's write end once the engine waits on its read end, then
    close it: the engine's read returns.  False while nobody reads yet (a
    non-blocking open of a fifo with no reader is refused)."""
    try:
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return False
    os.close(fd)
    return True


def _trace(trace):
    return trace.read_text() if trace.exists() else ""


# @scenario SC-ai-runtime-70
def test_a_silent_hosted_turn_says_its_process_is_alive_and_esc_interrupts_it(tmp_path):
    mock = tmp_path / "mock_quiet.py"
    mock.write_text(MOCK_SILENT)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(mock, trace),
                    filename="t.c") as s:
        s._drain(0.5)
        _task(s, "read the whole tree")
        assert wait_screen(s, "FIRSTBLOCK", tmo=8), _screen(s)
        assert wait_until(s, lambda: "(process alive)" in _screen(s), tmo=POLL_S,
                          what="the notice of a quiet engine"), _screen(s)
        screen = _screen(s)
        s.key("\033"); s._drain(0.8)
        assert wait_screen(s, "turn interrupted", tmo=8), _screen(s)
    assert "[agent]" in screen and "Esc" in screen, screen
    assert "Alt-G W keep waiting" in screen, screen
    assert "Alt-G L" not in screen and "stream stopped" not in screen, screen
    assert "interrupt" in (tmp_path / "interrupt.txt").read_text(), "the engine never got the interrupt"
    assert "host wait notice=1" in _trace(trace), _trace(trace)


# @scenario SC-ai-runtime-70
def test_alt_g_w_keeps_waiting_on_a_quiet_hosted_engine(tmp_path):
    mock = tmp_path / "mock_quiet.py"
    mock.write_text(MOCK_SILENT)
    trace = tmp_path / "h.trace"
    env = _env(mock, trace)
    env.update(gui_owner.product_env("XWPE_AI_STALL_NOTICE", KEEP_NOTICE_S))
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        _task(s, "read the whole tree")
        assert wait_until(s, lambda: "(process alive)" in _screen(s), tmo=POLL_S,
                          what="the notice of a quiet engine"), _screen(s)
        s.key(ALT.AI); s.key("w"); s._drain(0.8)
        assert wait_until(s, lambda: "host wait keep=1" in _trace(trace), tmo=8,
                          what="the keep waiting choice"), _trace(trace)
        s.key(ALT.AI, delay=0.6)
        menu = _screen(s)
        s.key("\033", delay=0.4)
        assert "Keep waiting" not in menu, "the notice is put away: its key is not on offer\n" + menu
        assert wait_until(s, lambda: "host wait notice=2" in _trace(trace), tmo=POLL_S,
                          what="the next notice one notice time later"), _trace(trace)
        s.key("\033"); s._drain(0.8)
        assert wait_screen(s, "turn interrupted", tmo=8), _screen(s)
    silences = [int(n) for n in re.findall(r"host wait notice=\d+ silence_s=(\d+)", _trace(trace))[:2]]
    assert silences[1] >= silences[0] + int(gui_owner.product_duration("XWPE_AI_STALL_NOTICE", KEEP_NOTICE_S)), \
        "the second notice came before one notice time after the key: %s" % silences


# The engine asks to run a command, then goes quiet after the answer.
MOCK_ASKS_THEN_QUIET = textwrap.dedent('''\
    import sys, json, select
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user turn
    emit({"type": "system", "subtype": "init", "session_id": "mock-asks"})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "true"}}})
    sys.stdin.readline()                         # the editor's answer
    select.select([sys.stdin], [], [], 60)
''')
BOX_HELD_S = 6           # the permission box is read for longer than the notice time


# @scenario SC-ai-runtime-70
def test_the_time_a_permission_box_was_up_is_not_the_engines_quiet(tmp_path):
    """The user reads the box for longer than the notice time and answers: the engine is quiet from the
    answer on, so no notice follows at once; it comes one notice time after the answer."""
    mock = tmp_path / "mock_asks.py"
    mock.write_text(MOCK_ASKS_THEN_QUIET)
    trace = tmp_path / "h.trace"
    env = _env(mock, trace)
    env["XWPE_AI_POLICY"] = "ask"
    env.update(gui_owner.product_env("XWPE_AI_STALL_NOTICE", KEEP_NOTICE_S))
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        _task(s, "use the tool")
        assert wait_screen(s, "y = allow", tmo=POLL_S), _screen(s)
        s._drain(gui_owner.scaled(BOX_HELD_S))
        s.key("y", delay=0.5)
        s._drain(1.5)                                    # a tick or two after the answer
        early = _trace(trace)
        assert wait_until(s, lambda: "host wait notice=1" in _trace(trace), tmo=POLL_S,
                          what="the notice, once the engine has been quiet"), _trace(trace)
        s.key("\033"); s._drain(0.8)
    assert "host wait notice" not in early, "the box's time counted as the engine's quiet:\n" + early
    silence = int(re.search(r"host wait notice=1 silence_s=(\d+)", _trace(trace)).group(1))
    assert silence < gui_owner.scaled(BOX_HELD_S), "the notice counted the box's time: %d s" % silence


# @scenario SC-ai-runtime-70
def test_output_from_the_hosted_engine_starts_its_silence_again(tmp_path):
    fifo = str(tmp_path / "poke")
    os.mkfifo(fifo)
    mock = tmp_path / "mock_steady.py"
    mock.write_text(MOCK_STEADY % {"fifo": fifo})
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(mock, trace),
                    filename="t.c") as s:
        s._drain(0.5)
        _task(s, "keep talking")
        for i in range(POKES):
            assert wait_until(s, lambda: _poke(fifo), tmo=POLL_S, what="the engine reading its fifo")
            assert wait_screen(s, "STEADY%d" % i, tmo=POLL_S), _screen(s)
            s._drain(GAP_S)
        assert wait_screen(s, "turn complete", tmo=POLL_S), _screen(s)
        screen = _screen(s)
    assert "process alive" not in screen, screen
    assert "host wait notice" not in _trace(trace), _trace(trace)


# @scenario SC-ai-runtime-70
def test_a_hosted_engine_that_exits_leaves_no_notice(tmp_path):
    mock = tmp_path / "mock_exits.py"
    mock.write_text(MOCK_EXITS)
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), SEED, cols=WIDE, env_extra=_env(mock, trace),
                    filename="t.c") as s:
        s._drain(0.5)
        _task(s, "go")
        assert wait_until(s, lambda: "ended" in _screen(s), tmo=POLL_S,
                          what="the end of the session"), _screen(s)
        s._drain(NOTICE_S * 2 + 1)               # longer than the notice would take (both scaled)
        screen = _screen(s)
    assert "process alive" not in screen, screen
    assert "host wait notice" not in _trace(trace), _trace(trace)
