"""Hosted engine: what it gets when its session ends.

An engine keeps its conversation in files of its own and writes the last of it when its input ends.  At rest it
gets that moment, whoever ends the session: Esc at the prompt, or the editor's own end.  One that does not go is
killed, so the editor never waits long for it, and one in the middle of a turn is ended at once, so it changes no
file after he ended it.
"""
import fcntl
import os
import signal
import textwrap

import pytest

import gui_owner
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

pytestmark = requires("enable-ai-agent-host")

ESC = "\033"
QUIT = "\033x"
GRACE_S = 2                 # WPE_CHILD_END_GRACE_MS
LEAVE_S = 3                 # what the editor's own end takes beside it

# A turn that ends (or, with "busy", one that goes on), then the end of the input: a last line on the output, a
# little work (three programs), and the note.  "deaf" stays after its input ended.  It holds a lock while it lives.
ENGINE = textwrap.dedent('''\
    import fcntl, json, os, signal, subprocess, sys
    KIND, SIDE = %(kind)r, %(side)r
    alive = open(os.path.join(SIDE, "alive"), "w")
    fcntl.flock(alive, fcntl.LOCK_EX)
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "FIRSTBLOCK"}]}})
    if KIND != "busy":
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    while sys.stdin.readline():
        pass
    emit({"type": "system", "subtype": "bye"})
    for i in range(3):
        subprocess.run(["python3", "-c", "pass"])
    with open(os.path.join(SIDE, "saved"), "w") as fh:
        fh.write("conversation")
    while KIND == "deaf":
        signal.pause()
''')


def _session(tmp_path, kind):
    ws, side = tmp_path / "ws", tmp_path / "side"
    ws.mkdir()
    side.mkdir()
    (ws / "engine.py").write_text(ENGINE % {"kind": kind, "side": str(side)})
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(tmp_path / "home"),
           "XWPE_AI_HOST_CMD": "python3 %s" % (ws / "engine.py"), "XWPE_AI_HOST_WRITE": str(side),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    (tmp_path / "home").mkdir()
    return WpeSession(str(ws), "x\n", env_extra=env, filename="t.c"), side


def _start(s, trace, side, at_rest):
    s.key(ALT.AI, delay=0.5)
    s.key("g", delay=0.5)
    s.key("go", "\r", delay=0.5)
    assert wait_screen(s, "FIRSTBLOCK", tmo=20), "\n".join(s.display())
    if at_rest:
        assert wait_until(s, lambda: "host result is_error=0" in trace.read_text(), 20), trace.read_text()
    assert not _is_gone(side), "the engine does not hold its lock: the row could not tell its end"


def _is_gone(side):
    """The engine holds its lock no more."""
    with open(side / "alive") as fh:
        try:
            fcntl.flock(fh, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return False
    return True


def _wait_gone(side):
    gui_owner.wait_for(lambda: _is_gone(side), "the engine's end", 5)


# @scenario SC-ai-agent-53d
@pytest.mark.parametrize("how", ["esc", "quit", "signal"])
def test_an_engine_at_rest_writes_down_its_conversation(tmp_path, how):
    session, side = _session(tmp_path, "polite")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, True)
        if how == "esc":
            s.key(ALT.AI, delay=0.5)
            s.key("g", delay=0.8)
            s.key(ESC, delay=0.8)
            assert wait_screen(s, "session ended", tmo=10), "\n".join(s.display())
        elif how == "quit":
            s.key(QUIT, delay=1.0)
        else:
            os.kill(s.proc.pid, signal.SIGTERM)
        gui_owner.wait_for(lambda: _is_gone(side), "the engine's end", 10)
        assert (side / "saved").exists(), "the engine was ended before it had saved anything"


# @scenario SC-ai-agent-53e
def test_an_engine_that_stays_is_killed_and_the_editor_does_not_wait_long(tmp_path):
    session, side = _session(tmp_path, "deaf")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, True)
        s.key(QUIT, delay=0.2)
        s.ended_within(GRACE_S + LEAVE_S)
    assert (side / "saved").exists()
    _wait_gone(side)


# @scenario SC-ai-agent-53f
def test_an_engine_in_a_turn_is_ended_at_once(tmp_path):
    """Its window is closed while it works: nothing of it goes on for a moment more."""
    session, side = _session(tmp_path, "busy")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, False)
        s.key(QUIT, delay=0.2)
        s.ended_within(GRACE_S + LEAVE_S)
    _wait_gone(side)
    assert not (side / "saved").exists(), "an engine at work went on after the end"
