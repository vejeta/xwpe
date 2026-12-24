"""Hosted engine: what it gets when its session ends.

An engine keeps its conversation in files of its own and writes the last of it when its input ends.  At rest it
gets that moment, whoever ends the session: Esc at the prompt, or the editor's own end.  One that does not go is
killed, so the editor never waits long for it, and one in the middle of a turn is ended at once, so it changes no
file after he ended it.
"""
import os
import signal
import textwrap
import time

import pytest

import gui_owner
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

pytestmark = requires("enable-ai-agent-host")

ESC = "\033"
QUIT = "\033x"
GRACE_S = 2                 # WPE_CHILD_END_GRACE_MS

# A turn that ends (or, with "busy", one that goes on), then the end of the input: a last line on the output, half
# a second of work, and the note.  "deaf" stays after its input ended.  The beat says that it is still there.
ENGINE = textwrap.dedent('''\
    import json, os, sys, threading, time
    KIND, SIDE = %(kind)r, %(side)r
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def beat():
        while True:
            with open(os.path.join(SIDE, "beat"), "a") as fh:
                fh.write(".")
            time.sleep(0.1)
    threading.Thread(target=beat, daemon=True).start()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "FIRSTBLOCK"}]}})
    if KIND != "busy":
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    while sys.stdin.readline():
        pass
    emit({"type": "system", "subtype": "bye"})
    time.sleep(0.5)
    with open(os.path.join(SIDE, "saved"), "w") as fh:
        fh.write("conversation")
    while KIND == "deaf":
        time.sleep(1)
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


def _start(s, trace, at_rest):
    s.key(ALT.AI, delay=0.5)
    s.key("g", delay=0.5)
    s.key("go", "\r", delay=0.5)
    assert wait_screen(s, "FIRSTBLOCK", tmo=20), "\n".join(s.display())
    if at_rest:
        assert wait_until(s, lambda: "host result is_error=0" in trace.read_text(), 20), trace.read_text()
    s._drain(1.0)


def _gone(side):
    """The engine beats no more."""
    before = (side / "beat").stat().st_size
    time.sleep(gui_owner.scaled(0.5))
    return (side / "beat").stat().st_size == before


# @scenario SC-ai-agent-53d
@pytest.mark.parametrize("how", ["esc", "quit", "signal"])
def test_an_engine_at_rest_writes_down_its_conversation(tmp_path, how):
    session, side = _session(tmp_path, "polite")
    with session as s:
        _start(s, tmp_path / "ai.trace", True)
        if how == "esc":
            s.key(ALT.AI, delay=0.5)
            s.key("g", delay=0.8)
            s.key(ESC, delay=0.8)
            assert wait_screen(s, "session ended", tmo=10), "\n".join(s.display())
            assert wait_until(s, (side / "saved").exists, 10), "the engine was gone before it had saved anything"
        else:
            if how == "quit":
                s.key(QUIT, delay=1.0)
            else:
                os.kill(s.proc.pid, signal.SIGTERM)
            deadline = time.time() + gui_owner.scaled(10)
            while not (side / "saved").exists() and time.time() < deadline:
                s._drain(0.2)
            assert (side / "saved").exists(), "the editor's end took the engine before it had saved anything"
    assert _gone(side)


# @scenario SC-ai-agent-53e
def test_an_engine_that_stays_is_killed_and_the_editor_does_not_wait_long(tmp_path):
    session, side = _session(tmp_path, "deaf")
    with session as s:
        _start(s, tmp_path / "ai.trace", True)
        began = time.time()
        s.key(QUIT, delay=0.2)
        assert wait_until(s, lambda: s.proc.poll() is not None, 15), "the editor did not end"
        took = time.time() - began
    assert (side / "saved").exists()
    assert took < gui_owner.scaled(GRACE_S + 3), "the editor's end took %.1f s" % took
    assert _gone(side), "the engine outlived the editor"


# @scenario SC-ai-agent-53f
def test_an_engine_in_a_turn_is_ended_at_once(tmp_path):
    """Its window is closed while it works: nothing of it goes on for a moment more."""
    session, side = _session(tmp_path, "busy")
    with session as s:
        _start(s, tmp_path / "ai.trace", False)
        s.key(QUIT, delay=0.2)
        assert wait_until(s, lambda: s.proc.poll() is not None, 15), "the editor did not end"
    assert not (side / "saved").exists(), "an engine at work went on after the end"
    assert _gone(side)
