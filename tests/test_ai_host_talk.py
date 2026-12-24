"""A talk with a hosted engine is kept for its folder, and goes on only when the user resumes it himself.

The goal and the answers of a hosted engine's turns are kept in a record of their own: the engine's name in it, its
own session word, the turns.  It is written with the same owner and the same care as the built-in conversation of
the folder (the state folder, its mode, its turn limit), and it is a different conversation: the built-in chat and
agent of the folder never receive these turns, and another engine never reads them.  The next hosted start says the
talk is there; typing `/resume` as the task starts the engine with its own session word, any other task starts a
new session.  The engine here is a stand-in (XWPE_AI_HOST_CMD).  Needs a build with --enable-ai-agent-host.
"""
import glob
import json
import os

from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen, wait_until

pytestmark = requires("enable-ai-agent-host")

TEXT = "int main(void){return 0;}\n"
ENGINE_SCRIPT = r'''
import json, sys
SESSION_WORD = {"one": "11111111-1111-4111-8111-111111111111", "two": "22222222-2222-4222-8222-222222222222"}
log = open("argv.txt", "a")
log.write(" ".join(sys.argv[1:]) + "\n"); log.flush()
n = 0
for line in sys.stdin:
    try:
        text = json.loads(line)["message"]["content"]
        text = text if isinstance(text, str) else text[0]["text"]
    except Exception:
        continue
    n += 1
    sys.stdout.write(json.dumps({"type": "system", "subtype": "init", "session_id": SESSION_WORD[ENGINE_TAG]}) + "\n")
    sys.stdout.write(json.dumps({"type": "assistant", "message": {"content": [
        {"type": "text", "text": "ANSWER-%d to: %s" % (n, text)}]}}) + "\n")
    sys.stdout.write(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": "ok"}) + "\n")
    sys.stdout.flush()
'''
ONE_WORD = "11111111-1111-4111-8111-111111111111"
GOAL = "first goal of the talk"
SECOND = "a goal of a new session"
RESUME = "/resume"
WAIT_S = 20


def _engine(ws, tag):
    path = ws / ("engine_%s.py" % tag)
    path.write_text(ENGINE_SCRIPT.replace("ENGINE_TAG", repr(tag)))
    return path


def _env(ws, tag):
    """Engine "one" is a stand-in named `claude` that the editor starts with its own flags, --resume among them;
    engine "two" is another program, the user's own command (XWPE_AI_HOST_CMD), so another engine by its name."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "edits",
           "XWPE_AI_WEB": "0", "XWPE_AI_TRACE": str(ws / ("h_%s.trace" % tag))}
    script = _engine(ws, tag)
    if tag == "one":
        bindir = ws / "bin"
        bindir.mkdir(exist_ok=True)
        claude = bindir / "claude"
        claude.write_text("#!/usr/bin/env python3\n" + script.read_text())
        claude.chmod(0o755)
        env["PATH"] = str(bindir) + ":" + os.environ.get("PATH", "")
        env["XWPE_AI_CONTAIN_PATH_ALLOW"] = str(bindir)
    else:
        env["XWPE_AI_HOST_CMD"] = "python3 %s" % script
    return env


def _session(s, goal, answer):
    """Start the hosted engine on @goal and wait for its answer in the pane."""
    s._drain(0.5)
    s.key(ALT.AI)
    s.key("g")
    s._drain(0.5)
    s.key(goal)
    s.key("\r", delay=0.8)
    assert wait_screen(s, answer, tmo=WAIT_S), "no answer %s:\n%s" % (answer, "\n".join(s.display()))


def _kept_files(ws):
    """Every conversation file of the state folder as parsed JSON, with its path."""
    found = []
    for path in glob.glob(str(ws / ".local" / "state" / "xwpe" / "ai" / "*.session")):
        with open(path) as fh:
            found.append((path, json.load(fh)))
    return found


def _talk_of_the_engine(ws):
    return [(p, d) for p, d in _kept_files(ws) if d.get("engine")]


def _first_run(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=_env(ws, "one")) as s:
        _session(s, GOAL, "ANSWER-1")
        assert wait_until(s, lambda: _talk_of_the_engine(ws), WAIT_S, what="the hosted talk to be kept")
    return ws


# @scenario SC-ai-agent-51
def test_the_goal_and_the_answer_of_a_hosted_engine_are_kept_with_its_session_word(tmp_path):
    ws = _first_run(tmp_path)
    (path, talk), = _talk_of_the_engine(ws)
    texts = [m["content"] for m in talk["messages"]]
    assert any(GOAL in t for t in texts), talk
    assert any("ANSWER-1" in t for t in texts), talk
    assert talk["cli_session"] == ONE_WORD, talk
    assert os.stat(path).st_mode & 0o077 == 0, "the record is readable by others: %o" % os.stat(path).st_mode


# @scenario SC-ai-agent-51
def test_the_built_in_conversation_of_the_folder_never_holds_the_hosted_turns(tmp_path):
    ws = _first_run(tmp_path)
    for path, data in _kept_files(ws):
        if data.get("engine"):
            continue
        assert GOAL not in json.dumps(data), "the built-in conversation took a hosted turn: " + path
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra={"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
                    "XWPE_AI_MOCK_REPLY": "built-in reply"}) as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key("a")
        s.key("hello")
        s.key("\r", delay=1.0)
        assert wait_screen(s, "built-in reply", tmo=WAIT_S)
        screen = "\n".join(s.display())
    assert GOAL not in screen and "ANSWER-1" not in screen, "the chat showed the hosted talk:\n" + screen
    built_in = [d for p, d in _kept_files(ws) if not d.get("engine")]
    assert built_in and all(GOAL not in json.dumps(d) for d in built_in)


# @scenario SC-ai-agent-51
def test_resume_starts_the_engine_with_its_own_session_and_any_other_task_a_new_one(tmp_path):
    ws = _first_run(tmp_path)
    (ws / "argv.txt").unlink()
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=_env(ws, "one")) as s:
        _session(s, RESUME, "ANSWER-1")
    assert "--resume " + ONE_WORD in (ws / "argv.txt").read_text(), (ws / "argv.txt").read_text()
    (ws / "argv.txt").unlink()
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=_env(ws, "one")) as s:
        _session(s, SECOND, "ANSWER-1")
    assert "--resume" not in (ws / "argv.txt").read_text(), "a new task took the kept session"


# @scenario SC-ai-agent-51
def test_another_engine_never_gets_the_kept_session_whatever_the_task_says(tmp_path):
    ws = _first_run(tmp_path)
    (ws / "argv.txt").unlink()
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=_env(ws, "two")) as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key(RESUME)
        s.key("\r", delay=0.8)
        assert wait_screen(s, "no talk with this engine", tmo=WAIT_S), \
            "the pane does not say the other engine has no talk:\n" + "\n".join(s.display())
    assert not (ws / "argv.txt").exists(), "another engine was started on the kept session"


# @scenario SC-ai-agent-51
def test_with_no_state_folder_nothing_is_kept_and_the_pane_says_so(tmp_path):
    """The owner that keeps the built-in conversation keeps this one: where it cannot make its folder (the state
    folder would be below a regular file) it keeps nothing and says so."""
    ws = tmp_path
    blocker = ws / "blocker"
    blocker.write_text("a file, not a folder\n")
    env = _env(ws, "one")
    env["XDG_STATE_HOME"] = str(blocker / "state")
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=env) as s:
        _session(s, GOAL, "ANSWER-1")
        assert wait_screen(s, "conversation", tmo=WAIT_S), \
            "the pane does not say that nothing is kept:\n" + "\n".join(s.display())
    assert not glob.glob(str(blocker / "**" / "*.session"), recursive=True)
    assert not _talk_of_the_engine(ws)


# @scenario SC-ai-agent-51
def test_the_next_start_of_the_same_engine_says_a_talk_is_kept(tmp_path):
    ws = _first_run(tmp_path)
    (ws / "argv.txt").unlink()
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=_env(ws, "one")) as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key(SECOND)
        s.key("\r", delay=0.8)
        assert wait_screen(s, "/resume", tmo=WAIT_S), "the start does not say a talk is kept:\n" + "\n".join(s.display())
