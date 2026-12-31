"""The web switch turned while a hosted engine runs.

A running engine keeps the tools and the network it was started with, and may run a web tool its own settings
allow without asking the editor.  So a built-in engine that was started with the web on is ended the moment the
switch is turned off, by the path every session ends by: its changes are reviewed, a question that waits is let go,
and /resume starts it again without the web.  A command of the user's own got nothing from the switch and goes on.
Turning the web on is said to take effect with the next session.

The engine is a stand-in named `claude` (or the user's own command), which keeps its notes beside the folder the
editor works in.  Needs --enable-ai-agent-host.
"""
import json
import os

import procinfo
from build_config import requires
from test_ai_typed_through import WAITS, Typist
from wpe_driver import ALT, OwnWaySession, go_to_the_pane, pane_text_with_history, wait_screen, wait_until

pytestmark = requires("enable-ai-agent-host")

WORD = "44444444-4444-4444-8444-444444444444"
TOGGLE_WEB = "\033w"           # Alt-W in Options > AI
DIALOG_OK = "\033o"            # Alt-O
TO_THE_FILE = "\0331"          # Alt-1: the first window
WAIT_S = 15
# mode.txt says what the turn does: "" answers, "half" says a part and never ends, "ask" asks for a Bash command,
# "write" writes a file of the project and answers.
ENGINE = r'''
import json, os, signal, sys
OUT = %r
def emit(o):
    sys.stdout.write(json.dumps(o) + "\n"); sys.stdout.flush()
def note(name, text):
    with open(os.path.join(OUT, name), "a") as fh:
        fh.write(text + "\n")
def say(text):
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": text}]}})
note("argv.txt", " ".join(sys.argv[1:]))
note("pid.txt", str(os.getpid()))
turn = 0
while True:
    if not sys.stdin.readline():
        break
    turn += 1
    mode = open(os.path.join(OUT, "mode.txt")).read()
    tools = ["Read", "WebSearch", "WebFetch"]
    if "--disallowedTools" in sys.argv and mode != "lists":
        tools = ["Read"]
    if mode == "gone":
        sys.exit(3)                                     # it ends by itself before it has named its session
    if mode == "mute":
        signal.pause()                                  # it says nothing at all, and hears no interrupt
    emit({"type": "system", "subtype": "init", "session_id": %r, "tools": tools})
    if mode == "deaf":
        signal.pause()                                  # it gave its session word and hears no interrupt
    if mode == "dies":
        sys.exit(3)                                     # it gave its session word and ends by itself, mid-turn
    if mode == "half":
        say("HALF-AN-ANSWER")
        signal.pause()
    if mode == "ask-later":
        open(os.path.join(OUT, "go"), "rb").read()      # waits until the row lets it go on
        note("let-go.txt", "read")
    if mode.startswith("ask"):
        given = {"command": "echo ASKED-COMMAND"}
        emit({"type": "control_request", "request_id": "r1", "request": {
            "subtype": "can_use_tool", "tool_name": "Bash", "input": given, "tool_use_id": "t1"}})
        reply = sys.stdin.readline()
        if not reply:
            break
        note("answered.txt", reply)
    if mode == "write":
        with open("made-by-the-engine.txt", "w") as fh:
            fh.write("x\n")
    say("TURN-%%d-TEXT" %% turn)
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
signal.pause()        # it does not quit at the end of its input: only a signal, or the grace running out, ends it
'''


class Stand:
    """The folders of a row: the project the editor works in, and the stand-in's own beside it."""

    def __init__(self, tmp_path, web, mode="", own=False):
        self.ws = tmp_path / "ws"
        self.out = tmp_path / "out"
        self.ws.mkdir()
        self.out.mkdir()
        self.trace = self.out / "h.trace"
        self.mode(mode)
        if mode == "ask-later":
            os.mkfifo(str(self.out / "go"))
        home = tmp_path / "home"            # outside the project: the options saved are no change of the engine's
        cfg = home / ".config" / "xwpe"
        cfg.mkdir(parents=True)
        self.xwperc = cfg / "xwperc"
        self.xwperc.write_text("[Programming]\nAIWeb : %s\n" % ("on" if web else "off"))
        script = ENGINE % (str(self.out), WORD)
        self.env = {"HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"),
                    "XDG_STATE_HOME": str(home / "state"), "XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "ask",
                    "XWPE_AI_CONTAIN_FORCE": "none", "XWPE_AI_TRACE": str(self.trace),
                    "XWPE_UI_TRACE": str(self.out / "ui.trace")}
        if own:
            mock = self.out / "own.py"
            mock.write_text(script)
            self.env["XWPE_AI_HOST_CMD"] = "exec python3 %s" % mock
        else:
            folder = self.out / "bin"
            folder.mkdir()
            claude = folder / "claude"
            claude.write_text("#!/usr/bin/env python3\n" + script)
            claude.chmod(0o755)
            self.env["PATH"] = str(folder) + ":" + os.environ.get("PATH", "")

    def mode(self, mode):
        (self.out / "mode.txt").write_text(mode)

    def noted(self, name):
        path = self.out / name
        return path.read_text() if path.exists() else ""

    def traced(self):
        return self.noted("h.trace")

    def editor(self):
        return OwnWaySession(str(self.ws), "int main(void){return 0;}\n", env_extra=self.env, filename="t.c")

    def engine_gone(self):
        pid = int(self.noted("pid.txt").split()[-1])
        return procinfo.run_state(pid) in (procinfo.GONE, procinfo.ZOMBIE)


def _send(s, goal):
    s._drain(0.5)
    s.key(ALT.AI)
    s.key("g")
    s._drain(0.5)
    s.key(goal)
    s.key("\r", delay=0.8)


def _turn_done(s, stand, goal, count=1):
    _send(s, goal)
    assert wait_until(s, lambda: stand.traced().count("host result") >= count, WAIT_S, what="the turn to end"), \
        "\n".join(s.display())


def _turn_the_web(s, stand, to):
    s.key(ALT.OPTIONS)
    s.key("i", delay=1.0)
    assert wait_screen(s, "AI settings"), "the AI settings did not open:\n" + "\n".join(s.display())
    s.key(TOGGLE_WEB, delay=0.5)
    s.key(DIALOG_OK, delay=1.2)
    assert wait_until(s, lambda: "AIWeb : %s" % to in stand.xwperc.read_text(), WAIT_S, what="the switch saved"), \
        stand.xwperc.read_text()


def _ended_and_gone(s, stand):
    assert wait_until(s, lambda: "host end notice=[agent] web access was switched off" in stand.traced(), WAIT_S,
                      what="the session to be ended"), "the session was not ended:\n" + "\n".join(s.display())
    assert wait_until(s, stand.engine_gone, WAIT_S, what="the engine to be gone"), "the engine still runs"
    # The editor's own record of the signals it sends: an engine at rest is otherwise sent none until a grace is over.
    signals = [line for line in stand.noted("ui.trace").splitlines()
               if "child end signal term " in line and line.endswith(" id=%s" % stand.noted("pid.txt").split()[0])]
    assert signals, "the engine was left time to save and quit: it ran on with its network"


# @scenario SC-ai-sandbox-webswitch-1
def test_the_web_switched_off_between_turns_ends_the_session(tmp_path):
    stand = Stand(tmp_path, web=True)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        _turn_the_web(s, stand, "off")
        _ended_and_gone(s, stand)
        pane = "\n".join(pane_text_with_history(s, [
            "web access was switched off, so the session was ended",
            "/resume goes on with the same talk without the web"]))
    assert "web access was switched off, so the session was ended" in pane, pane
    assert "/resume goes on with the same talk without the web" in pane, pane
    assert pane.count("web access was switched off, so the session was ended") == 1, "said more than once:\n" + pane
    assert "Remove it from the engine's own settings" not in pane, "the advice of a refused start:\n" + pane
    assert "could not go on" not in pane, pane


# @scenario SC-ai-sandbox-webswitch-2
def test_the_web_switched_off_in_the_middle_of_a_turn_ends_the_session(tmp_path):
    stand = Stand(tmp_path, web=True, mode="half")
    with stand.editor() as s:
        _send(s, "goal one")
        assert wait_screen(s, "HALF-AN-ANSWER", tmo=WAIT_S), "\n".join(s.display())
        _turn_the_web(s, stand, "off")
        _ended_and_gone(s, stand)
        pane = "\n".join(pane_text_with_history(s, ["/resume goes on with the same talk without the web"]))
        stand.mode("")
        _turn_done(s, stand, "/resume")
    assert "/resume goes on with the same talk without the web" in pane, pane
    second = stand.noted("argv.txt").splitlines()[-1]
    assert "--resume " + WORD in second and "--disallowedTools WebSearch WebFetch" in second, second


def _types_on_until(s, he, stand, happened, what):
    """He types line after line until @happened; else the row says how far the engine and the editor came."""
    def another_line():
        he.line()
        return happened()

    assert wait_until(s, another_line, WAIT_S, what=what), \
        "%s did not come through %d lines typed; engine %s, let go: %r\n%s\n%s" % (
            what, len(he.lines), procinfo.run_state(int(stand.noted("pid.txt").split()[-1])),
            stand.noted("let-go.txt"), stand.traced()[-1500:], "\n".join(s.display()))


# @scenario SC-ai-sandbox-webswitch-3
def test_the_web_switched_off_with_a_question_up_lets_the_question_go(tmp_path):
    stand = Stand(tmp_path, web=True, mode="ask-later")
    with stand.editor() as s:
        _send(s, "goal one")
        assert wait_until(s, lambda: "host send" in stand.traced(), WAIT_S, what="the turn to be sent")
        s.key(TO_THE_FILE, delay=0.8)            # he goes on in his file: the question waits for him
        he = Typist(s)
        he.line()
        (stand.out / "go").write_text("")
        _types_on_until(s, he, stand, lambda: stand.noted("let-go.txt"), "the engine to read that it may go on")
        _types_on_until(s, he, stand, lambda: WAITS in stand.traced(), "the request in the editor")
        he.until(lambda: WAITS in stand.traced(), "the request")   # and some lines more, over the question
        assert "approve question open" not in stand.traced(), "the question took the keys:\n" + "\n".join(s.display())
        _turn_the_web(s, stand, "off")
        _ended_and_gone(s, stand)
        screen = "\n".join(s.display())
    assert "goes on with the same talk" not in stand.traced(), "/resume offered with no answer to go on from"
    assert not stand.noted("answered.txt"), "the question was answered for him: " + stand.noted("answered.txt")
    assert "a question waits for you" not in screen.splitlines()[-1], "the question still stands:\n" + screen


# @scenario SC-ai-sandbox-webswitch-4
def test_the_settings_cannot_be_opened_over_a_question_that_has_the_keys(tmp_path):
    """So the switch is never turned while a permission box is up: the end of the session needs no deferral."""
    stand = Stand(tmp_path, web=True, mode="ask")
    with stand.editor() as s:
        _send(s, "goal one")
        assert wait_until(s, lambda: "host question waits" in stand.traced(), WAIT_S, what="the request"), \
            "\n".join(s.display())
        s._drain(1.0)
        if "approve question open" not in stand.traced():
            s.open_question_by_key()                # it came while his goal's keys were fresh: he goes to it
        assert wait_until(s, lambda: "question settled" in stand.traced(), WAIT_S, what="the question to settle"), \
            "\n".join(s.display())
        s.key(ALT.OPTIONS)
        s.key("i", delay=1.0)
        screen = "\n".join(s.display())
        assert "AI settings" not in screen, "the settings opened over the question:\n" + screen
        assert not stand.noted("answered.txt"), "the question was answered: " + stand.noted("answered.txt")


# @scenario SC-ai-sandbox-webswitch-5
def test_the_web_switched_off_with_changes_still_brings_their_review(tmp_path):
    stand = Stand(tmp_path, web=True, mode="write")
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        assert (stand.ws / "made-by-the-engine.txt").exists()
        _turn_the_web(s, stand, "off")
        _ended_and_gone(s, stand)
        s.key(ALT.AI)
        s.key("o", delay=1.0)
        found = wait_screen(s, "made-by-the-engine.txt", tmo=WAIT_S)
        screen = "\n".join(s.display())
    assert found, "the review of what the ended session changed did not come:\n" + screen


# @scenario SC-ai-sandbox-webswitch-6
def test_resume_after_the_web_was_switched_off_starts_the_engine_without_it(tmp_path):
    stand = Stand(tmp_path, web=True)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        _turn_the_web(s, stand, "off")
        _ended_and_gone(s, stand)
        _turn_done(s, stand, "/resume", count=2)
    first, second = stand.noted("argv.txt").splitlines()
    assert "--disallowedTools" not in first, first
    assert "--resume " + WORD in second, second
    assert "--disallowedTools WebSearch WebFetch" in second, second


# @scenario SC-ai-sandbox-webswitch-7
def test_a_command_of_the_users_own_goes_on_when_the_web_is_switched_off(tmp_path):
    stand = Stand(tmp_path, web=True, own=True)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        _turn_the_web(s, stand, "off")
        pane = "\n".join(pane_text_with_history(
            s, ["your own command keeps its network; Esc at the prompt ends it, AIEgressHosts limits it"]))
        _turn_done(s, stand, "goal two", count=2)
    assert "your own command keeps its network; Esc at the prompt ends it, AIEgressHosts limits it" in pane, \
        "nothing is said at the switch:\n" + pane
    assert len(stand.noted("pid.txt").split()) == 1, "his command was started again"
    assert "web access was switched off" not in stand.traced(), stand.traced()


# @scenario SC-ai-sandbox-webswitch-7
def test_a_command_of_the_users_own_is_told_of_its_web_tools_by_the_switch_as_it_is_now(tmp_path):
    """His command was given neither the web nor a refusal, so the note goes by the switch at each start record."""
    stand = Stand(tmp_path, web=True, own=True)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        assert "of its own" not in stand.traced(), "noted with the web on:\n" + stand.traced()
        _turn_the_web(s, stand, "off")
        _turn_done(s, stand, "goal two", count=2)
    assert "WebSearch of its own" in stand.traced(), "the switch off was not said:\n" + stand.traced()


# @scenario SC-ai-sandbox-webswitch-8
def test_the_web_switched_on_is_said_to_wait_for_the_next_session(tmp_path):
    stand = Stand(tmp_path, web=False)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        _turn_the_web(s, stand, "on")
        pane = "\n".join(pane_text_with_history(s, ["it takes effect with the next session"]))
        _turn_done(s, stand, "goal two", count=2)
    assert "it takes effect with the next session" in pane, pane
    assert len(stand.noted("pid.txt").split()) == 1, "the running engine was ended"


# @scenario SC-ai-sandbox-webswitch-6
def test_a_resumed_talk_cut_by_the_switch_is_not_said_to_have_failed(tmp_path):
    """The session was started by /resume and the switch ends it before that turn does: the user ended it."""
    stand = Stand(tmp_path, web=True)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        _turn_the_web(s, stand, "off")
        _ended_and_gone(s, stand)
        _turn_the_web(s, stand, "on")
        stand.mode("half")
        _send(s, "/resume")
        assert wait_screen(s, "HALF-AN-ANSWER", tmo=WAIT_S), "\n".join(s.display())
        _turn_the_web(s, stand, "off")
        assert wait_until(s, lambda: stand.traced().count("host end notice=[agent] web access") == 2, WAIT_S,
                          what="the second end"), stand.traced()
        pane = "\n".join(pane_text_with_history(s, ["goal one", "HALF-AN-ANSWER"]))
    assert "could not go on" not in pane, pane


# @scenario SC-ai-sandbox-webswitch-7
def test_a_command_of_the_users_own_is_not_told_of_a_next_session(tmp_path):
    stand = Stand(tmp_path, web=False, own=True)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        _turn_the_web(s, stand, "on")
        _turn_done(s, stand, "goal two", count=2)
        pane = "\n".join(pane_text_with_history(s, ["goal one", "TURN-2-TEXT"]))
    assert "it takes effect with the next session" not in pane, "his command gets nothing from the switch:\n" + pane


# @scenario SC-ai-sandbox-webswitch-9
def test_a_web_tool_the_start_refused_is_still_refused_after_the_web_is_switched_on(tmp_path):
    """The record is judged by what the engine was started with: one started without the web must not list it."""
    stand = Stand(tmp_path, web=False)
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        stand.mode("lists")
        _turn_the_web(s, stand, "on")
        _turn_done(s, stand, "goal two", count=2)
    assert "host init refused" in stand.traced(), \
        "a tool the start had refused passed once the switch was turned:\n" + stand.traced()


# @scenario SC-ai-sandbox-webswitch-10
def test_the_web_turned_on_from_the_first_use_notice_is_said_to_wait_too(tmp_path):
    stand = Stand(tmp_path, web=False)
    stand.xwperc.write_text("[Programming]\nAISearchURL : http://127.0.0.1:9/search?q=%s\n")     # never asked
    stand.env.update({"XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "TOOL web_search x@@TURN@@DONE",
                      "XWPE_AI_POLICY": "auto"})     # the search itself asks nothing
    with stand.editor() as s:
        _turn_done(s, stand, "goal one")
        s.key(ALT.AI)
        s.key("a", delay=0.8)
        s.key("news?")
        s.key("\r", delay=1.0)
        assert wait_screen(s, "enable web access", tmo=WAIT_S), "no notice:\n" + "\n".join(s.display())
        assert wait_until(s, lambda: "question settled" in stand.traced(), WAIT_S, what="the notice to settle")
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: "chat web access enabled" in stand.traced(), WAIT_S, what="the yes"), \
            "\n".join(s.display())
        assert wait_until(s, lambda: "chat done" in stand.traced(), WAIT_S, what="the chat's turn to end")
        go_to_the_pane(s)
        pane = "\n".join(pane_text_with_history(s, ["it takes effect with the next session"]))
    assert "it takes effect with the next session" in pane, pane
