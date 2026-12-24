"""The talk with a hosted engine is kept for its folder, under X11.

Backend parity for tests/test_ai_host_talk.py: the record is the editor's shared owner, so the rows hold that the same
things happen under the GUI backend: a talk is kept and /resume goes on with its session word, "Clear conversation"
takes it away, and an engine that says it does not know the session ends the talk (its words are counted in the
trace, the session word never shown).  The same module runs under the native Wayland backend through
tests/wayland/test_ai_host_talk.py.  Self-skips if the graphical harness, --enable-ai or --enable-ai-agent-host is
missing.
"""
import glob
import json
import os
import tempfile

import pytest

from build_config import requires_gui
from conftest import wait_for

WAIT_S = 30.0
POLL_S = 0.2
TRACE_NAME = "ai.trace"            # relative: the editor runs in the row's folder
WORD = "11111111-1111-4111-8111-111111111111"
RESUME_FLAG = "--resume " + WORD
# A stand-in named `claude` that the editor starts with its own flags.  It answers with the flags it was given, and
# says it does not know the session when asked to go on with it while a file named unknown.flag lies in its folder.
STAND_IN = r'''#!/usr/bin/env python3
import json, os, sys
if "--resume" in sys.argv and os.path.exists("unknown.flag"):
    sys.stderr.write("No conversation found with session ID: 11111111\n")
    sys.exit(1)


def emit(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


for line in sys.stdin:
    try:
        text = json.loads(line)["message"]["content"]
        text = text if isinstance(text, str) else text[0]["text"]
    except Exception:
        continue
    emit({"type": "system", "subtype": "init", "session_id": "11111111-1111-4111-8111-111111111111"})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "ANSWER argv=%s to: %s" % (" ".join(sys.argv[1:]), text)}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "ok"})
'''
BIN_DIR = tempfile.mkdtemp(prefix="hosttalk_gui.")
with open(os.path.join(BIN_DIR, "claude"), "w") as _fh:
    _fh.write(STAND_IN)
os.chmod(os.path.join(BIN_DIR, "claude"), 0o755)
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "edits", "XWPE_AI_WEB": "0",
       "XWPE_AI_TRACE": TRACE_NAME, "XDG_STATE_HOME": "", "XDG_CONFIG_HOME": "",
       "PATH": BIN_DIR + os.pathsep + os.environ.get("PATH", ""), "XWPE_AI_CONTAIN_PATH_ALLOW": BIN_DIR}


def _folder(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _trace(xwpe):
    try:
        with open(os.path.join(_folder(xwpe), TRACE_NAME)) as fh:
            return fh.read()
    except OSError:
        return ""


def _talks(xwpe):
    """The talks with a hosted engine of the folder, as parsed JSON, whatever they hold."""
    found = []
    for path in glob.glob(os.path.join(_folder(xwpe), ".local", "state", "xwpe", "ai", "*.session")):
        with open(path) as fh:
            data = json.load(fh)
        if data.get("engine"):
            found.append(data)
    return found


def _text(xwpe):
    return json.dumps(_talks(xwpe))


def _goal(xwpe, goal):
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type(goal)
    xwpe.key("Return", delay=1.0)


def _first_talk(xwpe):
    _goal(xwpe, "first goal of the gui talk")
    wait_for(lambda: "ANSWER argv=" in _text(xwpe), "the talk to be kept", WAIT_S, poll=POLL_S,
             state_fn=lambda: _trace(xwpe)[-400:] or "(no trace)")


# @scenario SC-ai-agent-51
@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_hosted_talk_is_kept_with_its_session_word_and_not_shown_in_the_trace_under_x11(xwpe):
    _first_talk(xwpe)
    (talk,) = [t for t in _talks(xwpe) if t.get("messages")]
    assert talk["cli_session"] == WORD, "the talk does not keep the engine's session word"
    assert talk["record"]["words"], "the record does not hold the word with its name"
    assert WORD not in _trace(xwpe), "the session word reached the trace"


# @scenario SC-ai-agent-51
@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_second_goal_of_the_same_session_is_added_to_the_same_talk_under_x11(xwpe):
    _first_talk(xwpe)
    _goal(xwpe, "second goal of the gui talk")
    wait_for(lambda: "second goal of the gui talk" in _text(xwpe), "the second goal to be kept", WAIT_S, poll=POLL_S,
             state_fn=lambda: _trace(xwpe)[-400:] or "(no trace)")
    (talk,) = [t for t in _talks(xwpe) if t.get("messages")]
    names = [m["tid"] for m in talk["messages"]]
    assert len(names) >= 4 and names == sorted(names, key=lambda n: int(n.split("-")[0], 16)), \
        "the turns are not named in the order of their birth: %r" % names


# @scenario SC-ai-agent-51
@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_clear_conversation_takes_the_hosted_talk_away_under_x11(xwpe):
    _first_talk(xwpe)
    xwpe.key("alt+a")
    xwpe.key("n", delay=1.0)
    wait_for(lambda: not any(t.get("messages") or t.get("cli_session") for t in _talks(xwpe)),
             "the clear to take the talk away", WAIT_S, poll=POLL_S, state_fn=lambda: _text(xwpe)[-400:])
    assert all(t["record"].get("cleared") for t in _talks(xwpe)), "the clear has no name of its own in the record"
