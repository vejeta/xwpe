"""One conversation for each folder: a run keeps the one it began in.

The editor kept one conversation in memory for every folder.  A run in folder A, then a chat opened and
asked in folder B, and the run's end wrote B's talk into A's file: A's own earlier talk and the run's goal
were gone and what A had read was forgotten.  Each folder now has its own conversation in memory, and a
run, a chat or a plan holds the one it began in, from its start to its save.
"""
import glob
import json
import os
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import host_git
import pytest
from build_config import requires
from gui_owner import REVIEW_SETTLED
from mode_premise import folder_mode_is_obeyed
from wpe_driver import (WpeSession, ALT, wait_trace, wait_until, wait_screen, pane_text_with_history,
                        wait_box_keys, active_window_title, wait_answering_asks)

pytestmark = requires("enable-ai")

POLL_S = 30
REVIEW_POLL_S = 90
F6 = "\033[17~"                 # next window
SEED = "int main(void){return 0;}\n"
GOAL_A = "goal of the run in folder A"
EARLIER_A = "earlier talk in folder A"
ASK_B = "question asked in folder B"
ANSWER_A = "DONE the run in A is finished"
ANSWER_B = "the answer given in folder B"


def _chunk(delta, finish=None):
    choice = {"index": 0, "delta": delta, "finish_reason": finish}
    return "data: %s\n\n" % json.dumps({"id": "c", "object": "chat.completion.chunk", "choices": [choice]})


def _usage():
    return "data: %s\n\n" % json.dumps({"choices": [], "usage": {"prompt_tokens": 50, "completion_tokens": 9, "total_tokens": 59}})


def text_turn(text):
    return [_chunk({"content": text}), _chunk({}, "stop"), _usage(), "data: [DONE]\n\n"]


class Held(list):
    """A turn that is sent and then waits until the server is told to let it end."""


class Stand(threading.Thread):
    """A server of the OpenAI shape: each request gets the next scripted turn and its body is kept."""

    def __init__(self, turns):
        super().__init__(daemon=True)
        self.turns = list(turns)
        self.bodies = []
        self.seen = threading.Event()
        self.release = threading.Event()
        outer = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                self.send_response(404)
                self.send_header("Content-Length", "0")
                self.end_headers()

            def do_POST(self):
                ln = int(self.headers.get("Content-Length", 0))
                body = self.rfile.read(ln).decode("utf-8", "replace") if ln else ""
                outer.bodies.append(json.loads(body))
                outer.seen.set()
                turn = outer.turns.pop(0) if outer.turns else text_turn("DONE nothing left")
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Connection", "close")
                self.end_headers()
                for line in turn:
                    self.wfile.write(line.encode())
                    self.wfile.flush()
                if isinstance(turn, Held):
                    outer.release.wait(60)
                    for line in text_turn(ANSWER_A):
                        self.wfile.write(line.encode())
                        self.wfile.flush()

        self._srv = ThreadingHTTPServer(("127.0.0.1", 0), H)

    @property
    def url(self):
        return "http://127.0.0.1:%d/v1" % self._srv.server_address[1]

    def run(self):
        self._srv.serve_forever()

    def stop(self):
        self.release.set()
        self._srv.shutdown()
        self._srv.server_close()


def _env(tmp_path, srv):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "openai", "XWPE_AI_ENDPOINT": srv.url,
            "XWPE_AI_MODEL": "m", "XWPE_AI_POLICY": "auto", "XWPE_AI_TOOL_FORM": "text",
            "XDG_STATE_HOME": str(tmp_path / "state"), "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


def _sessions(tmp_path):
    """{place: text of the conversation} for every saved conversation of a folder (the talk with a hosted engine is
    kept on its own, in a file named for the engine: it is no folder's conversation)."""
    found = {}
    for path in glob.glob(str(tmp_path / "state" / "xwpe" / "ai" / "*.session")):
        if os.path.basename(path).startswith("hosted-"):
            continue
        data = json.load(open(path))
        found[data["place"]] = json.dumps(data["messages"]) + " read=" + data.get("read", "")
    return found


def _kept(tmp_path, folder, needle):
    """A check for wait_until: the saved conversation of @folder holds @needle."""
    def holds():
        return any(str(folder) in place and needle in text for place, text in _sessions(tmp_path).items())
    return holds


def _agent(s, goal):
    s.key(ALT.AI)
    s.key("g")
    s.key(goal)
    s.key("\r", delay=1.0)


def _chat_in_other_folder(s, question):
    """Go to the window of the other folder's file, and ask the chat there."""
    s.key(F6, delay=0.6)
    s.key(ALT.AI)
    s.key("a")
    s.key(question)
    s.key("\r", delay=1.0)


def _two_folders(tmp_path):
    a = tmp_path / "A"
    b = tmp_path / "B"
    a.mkdir()
    b.mkdir()
    (b / "b.c").write_text(SEED)
    return a, b


# @scenario SC-ai-session-1
def test_a_run_in_one_folder_never_writes_the_talk_of_another(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            _chat_in_other_folder(s, ASK_B)
            srv.seen.clear()
            srv.release.set()                # the run ends; B's question was queued behind it and starts now
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S), \
                (tmp_path / "ai.trace").read_text()
            assert wait_until(s, srv.seen.is_set, POLL_S), "the chat in B never asked the server:\n" + "\n".join(s.display())
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), "B's talk was never kept"
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    in_b = [text for place, text in kept.items() if str(b) in place]
    assert in_a, "nothing was saved for folder A: %r" % list(kept)
    assert GOAL_A in in_a[0] and "run in A is finished" in in_a[0], in_a[0]
    assert ASK_B not in in_a[0], "folder B's question was written into A's conversation: " + in_a[0]
    assert in_b and ASK_B in in_b[0] and GOAL_A not in in_b[0], in_b


# @scenario SC-ai-session-2
def test_what_a_run_read_is_kept_with_its_own_folder(tmp_path):
    """The run reads a file; the chat of folder B is opened meanwhile; A's file says what A had read."""
    a, b = _two_folders(tmp_path)
    (a / "notes.txt").write_text("notes\n")
    srv = Stand([text_turn("TOOL read_file notes.txt"), Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_trace(s, tmp_path / "ai.trace", "agent tool=read_file", POLL_S), \
                (tmp_path / "ai.trace").read_text()
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), "the run never went on"
            _chat_in_other_folder(s, ASK_B)
            srv.release.set()
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), "B's talk was never kept"
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    in_b = [text for place, text in kept.items() if str(b) in place]
    assert in_a and "read=file notes.txt" in in_a[0], in_a
    assert in_b and "notes.txt" not in in_b[0], "B's conversation says it read what A read: %r" % in_b


# @scenario SC-ai-session-3
def test_clear_conversation_while_a_run_goes_on_is_refused_and_changes_nothing(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})])])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            s.key(F6, delay=0.6)
            s.key(ALT.AI)
            s.key("n", delay=0.8)
            srv.release.set()
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S)
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    assert in_a and GOAL_A in in_a[0] and "run in A is finished" in in_a[0], kept


# @scenario SC-ai-session-4
def test_esc_while_the_run_waits_behind_another_still_keeps_the_goal(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})])])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            s.key("\x1b", delay=1.0)             # Esc: cancel the run
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=cancelled", POLL_S), \
                (tmp_path / "ai.trace").read_text()
            assert wait_until(s, _kept(tmp_path, a, GOAL_A), POLL_S), "the cancelled run kept nothing"
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    assert in_a and GOAL_A in in_a[0], "a cancelled run lost its goal: %r" % kept


def _outside(tmp_path):
    """A folder beside the workspaces with two files in it, for reads that go outside them."""
    out = tmp_path / "outside"
    out.mkdir()
    (out / "x.txt").write_text("the first outside file\n")
    (out / "y.txt").write_text("the second outside file\n")
    return out


# @scenario SC-ai-session-6
def test_a_folder_opened_for_reading_in_one_folder_is_not_open_in_another(tmp_path):
    """A run in A reads outside its workspace and the user opens that folder ("f this folder").  The chat of folder B
    reads a file of the same outside folder: it asks, because the folder was opened for A's conversation only."""
    a, b = _two_folders(tmp_path)
    out = _outside(tmp_path)
    srv = Stand([text_turn("TOOL read_file %s" % (out / "x.txt")), Held([_chunk({"content": "working\n"})]),
                 text_turn("TOOL read_file %s" % (out / "y.txt")), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_screen(s, "f this folder", POLL_S), "no read box in A:\n" + "\n".join(s.display())
            s.key("f", delay=0.8)
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), "the run never went on"
            _chat_in_other_folder(s, ASK_B)
            srv.release.set()
            assert wait_screen(s, "f this folder", POLL_S), \
                "B read the folder A opened without being asked:\n" + "\n".join(s.display())
            s.key("n", delay=0.5)
    finally:
        srv.stop()
    assert any("the second outside file" in json.dumps(body) for body in srv.bodies) is False, \
        "the second file was read for B without a question"


# @scenario SC-ai-session-7
def test_the_long_result_of_one_folders_command_is_not_readable_from_another(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([text_turn("TOOL run_command seq 1 40000"), Held([_chunk({"content": "working\n"})]),
                 text_turn("TOOL read_result 1:5-6"), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), "the run never went on"
            _chat_in_other_folder(s, ASK_B)
            srv.release.set()
            assert wait_until(s, lambda: len(srv.bodies) >= 4, POLL_S), "B's chat never read its result"
    finally:
        srv.stop()
    last = json.dumps(srv.bodies[-1])
    assert "has no kept result number 1" in last, last[-400:]


# @scenario SC-ai-session-8
def test_a_plan_in_one_folder_keeps_its_own_folders_talk(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(ALT.AI)
            s.key("f")
            s._drain(0.5)
            s.key(GOAL_A)
            s.key("\r", delay=1.0)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the plan never asked the server"
            _chat_in_other_folder(s, ASK_B)
            srv.release.set()
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), "B's talk was never kept"
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    assert in_a and GOAL_A in in_a[0] and ASK_B not in in_a[0], kept


def _host_stub(tmp_path, workspace, request):
    """A `claude` on PATH that is the stand-in of the hosted engine: it asks the editor once for @request
    (a tool and its input) and writes the editor's answer to perm_resp.txt in @workspace."""
    source = os.path.join(os.path.dirname(os.path.abspath(__file__)), "host_stub_perm.py")
    bindir = tmp_path / "hostbin"
    bindir.mkdir()
    stub = bindir / "host_stub_perm.py"             # beside the stand-in: the engine's sandbox reads this folder
    stub.write_text(open(source).read())
    script = bindir / "claude"
    script.write_text("#!/bin/sh\nexec python3 '%s' \"$@\"\n" % stub)
    script.chmod(0o755)
    (workspace / "stub_request.json").write_text(json.dumps(request))
    return str(bindir)


# @scenario SC-ai-session-10
@requires("enable-ai-agent-host")
def test_a_folder_opened_in_a_chat_is_not_open_to_the_hosted_engine_and_its_talk_is_not_kept(tmp_path):
    """The hosted engine keeps its own session and speaks for no folder's conversation: the folder the chat of A
    opened for reading is asked about again when the engine reads in it, and the run's goal is in no saved file."""
    a, b = _two_folders(tmp_path)
    out = _outside(tmp_path)
    bindir = _host_stub(tmp_path, a, {"tool": "Read", "input": {"file_path": str(out / "y.txt")}})
    srv = Stand([text_turn("TOOL read_file %s" % (out / "x.txt")), text_turn(ANSWER_B)])
    srv.start()
    env = _env(tmp_path, srv)
    env.update({"PATH": bindir + ":" + os.environ.get("PATH", ""), "XWPE_AI_CONTAIN_PATH_ALLOW": bindir,
                "XWPE_AI_AGENT_ENGINE": "claude-code"})
    try:
        with WpeSession(str(a), SEED, env_extra=env) as s:
            s.key(ALT.AI)
            s.key("a")
            s.key("read the outside file")
            s.key("\r", delay=1.0)
            assert wait_screen(s, "f this folder", POLL_S), "no read box in the chat:\n" + "\n".join(s.display())
            s.key("f", delay=0.8)
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), "the chat never went on"
            s.key("\033", delay=0.6)                  # leave the chat
            s.key(ALT.AI)
            s.key("g")
            s.key(GOAL_A)
            s.key("\r", delay=1.0)
            assert wait_screen(s, "f this folder", POLL_S), \
                "the engine read the folder the chat opened without being asked:\n" + "\n".join(s.display())
            s.key("n", delay=0.8)
    finally:
        srv.stop()
    assert not [p for p, text in _sessions(tmp_path).items() if GOAL_A in text], \
        "a hosted run's goal was kept in a folder's conversation (today it is not)"


# @scenario SC-ai-session-11
def test_a_save_as_into_another_folder_during_a_run_does_not_move_the_runs_talk(tmp_path):
    """The window of the run is saved under a name in another folder while the run goes on: the run's talk is kept
    in the file of the folder it began in."""
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})])])
    srv.start()
    try:
        with WpeSession(str(a), SEED, env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            s.key(ALT.FILE, delay=0.6)
            s.key("a", delay=0.8)                       # File > Save as
            s.key("\033n", delay=0.4)                   # the dialog's Name field
            s.key("../B/moved.c", delay=0.4)              # the dialog starts in A's folder; a short name fits its field
            assert wait_screen(s, "moved.c", POLL_S), "the Save As dialog never showed the name:\n" + "\n".join(s.display())
            s.key("\r", delay=1.0)                      # Enter in the Name field takes the name
            s.key("\r", delay=1.0)                      # and the next one saves
            assert wait_until(s, (b / "moved.c").exists, POLL_S), "the Save As never happened:\n" + "\n".join(s.display())
            srv.release.set()
            assert wait_until(s, _kept(tmp_path, a, ANSWER_A), POLL_S), \
                "A's talk was never kept:\n" + "\n".join(s.display()) + "\n" + repr(_sessions(tmp_path))
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    assert not [p for p, text in kept.items() if str(b) in p and GOAL_A in text], \
        "the run's talk moved to the folder the window was saved in: %r" % kept
    assert (b / "moved.c").exists(), "the Save As never happened, so the row proved nothing"


# @scenario SC-ai-session-12
def test_an_open_chat_keeps_what_it_read_whatever_is_cleared_in_another_folder(tmp_path):
    """B's chat read a file and its pane stays open.  A Clear in folder A must not take what B read away: B's next
    save still says it read the file, so B's next network request asks."""
    a, b = _two_folders(tmp_path)
    (b / "notes.txt").write_text("notes the chat reads\n")       # B's own: a relative read in B's chat is read there
    srv = Stand([text_turn("TOOL read_file notes.txt"), text_turn("DONE B has read"), text_turn("DONE two")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a")
            s.key("read the notes")
            s.key("\r", delay=1.0)
            assert wait_until(s, _kept(tmp_path, b, "read=file notes.txt"), POLL_S), \
                "B's chat read nothing:\n" + "\n".join(s.display()) + "\n" + repr(_sessions(tmp_path))
            s.key(F6, delay=0.6)                         # A's window, B's chat still armed
            s.key(ALT.AI)
            s.key("n", delay=0.8)                        # Clear conversation in A
            s.key(F6, delay=0.6)                         # back to B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # and to its chat pane
            s.key("a second question")
            s.key("\r", delay=1.0)
            assert wait_until(s, _kept(tmp_path, b, "a second question"), POLL_S), "B's second question was not kept"
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_b = [text for place, text in kept.items() if str(b) in place]
    assert in_b and "read=file notes.txt" in in_b[0], "B lost what it read: %r" % in_b


# @scenario SC-ai-session-13
def test_the_end_of_a_run_does_not_take_the_chat_of_another_folder_or_its_half_typed_line(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # B's chat is armed
            s.key("a half typed line of B", delay=0.4)   # and its line is not sent yet
            srv.seen.clear()
            srv.release.set()                            # the run in A ends
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S)
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # back to B's chat pane: its half typed line is still there
            s.key("\r", delay=1.0)                       # now B's line is sent
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), \
                "B's line was lost or went elsewhere:\n" + "\n".join(s.display())
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    in_b = [text for place, text in kept.items() if str(b) in place]
    assert in_a and "a half typed line of B" not in in_a[0], in_a
    assert in_b and "a half typed line of B" in in_b[0], in_b


# @scenario SC-ai-session-14
def test_the_oldest_folder_at_rest_is_the_one_let_go_and_it_says_so_when_it_comes_back(tmp_path):
    folders = []
    for i in range(7):
        d = tmp_path / ("d%d" % i)
        d.mkdir()
        (d / "f.c").write_text(SEED)
        folders.append(d)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "an answer", "XDG_STATE_HOME": str(tmp_path / "state"),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    order = [0, 1, 2, 3, 4, 5, 0, 1, 6, 0, 2]      # six fill the table; 0 and 1 are used again, so 2 is the oldest
    letgo = "let go to make room"
    with WpeSession(str(folders[0]), SEED, filename="f.c",
                    args=tuple(str(d / "f.c") for d in folders[1:]), env_extra=env) as s:
        at = 0
        said = []
        for turn, i in enumerate(order):
            for _ in range((i - at) % 7):
                s.key(F6, delay=0.5)
            at = i
            s.key(ALT.AI)
            s.key("a")
            s.key("question %d turn %d" % (i, turn))
            s.key("\r", delay=0.8)
            asked = "question %d turn %d" % (i, turn)
            assert wait_until(s, _kept(tmp_path, folders[i], asked), POLL_S), asked + " was never kept"
            said.append(letgo in "\n".join(s.display()))
            s.key("\x1b", delay=0.4)
    # Folder 0 comes back after 6 opened (it was used again, so it was not let go): nothing is said; folder 2 was.
    assert said[-2] is False, "folder 0 was let go, not the oldest one"
    assert said[-1] is True, "folder 2 came back without a word"


def _same_name_in_both(tmp_path):
    """Folder A (where the editor starts) and folder B each hold a notes.txt, with different words."""
    a, b = _two_folders(tmp_path)
    (a / "notes.txt").write_text("the notes of folder A\n")
    (b / "notes.txt").write_text("the notes of folder B\n")
    (b / "only_in_b.txt").write_text("b\n")
    return a, b


# @scenario SC-ai-session-15
def test_a_relative_read_in_a_chat_is_read_in_the_chats_own_folder(tmp_path):
    a, b = _same_name_in_both(tmp_path)
    srv = Stand([text_turn("TOOL read_file notes.txt"), text_turn("DONE read")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window: the chat is asked there
            s.key(ALT.AI)
            s.key("a")
            s.key("read the notes")
            s.key("\r", delay=1.0)
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), "the chat never read"
    finally:
        srv.stop()
    result = json.dumps(srv.bodies[1])
    assert "the notes of folder B" in result and "the notes of folder A" not in result, \
        "the chat of B read another folder's file: " + result[-300:]


# @scenario SC-ai-session-16
def test_a_run_in_one_folder_reads_lists_runs_and_writes_in_that_folder(tmp_path):
    a, b = _same_name_in_both(tmp_path)
    srv = Stand([text_turn("TOOL read_file notes.txt"), text_turn("TOOL list_dir ."),
                 text_turn("TOOL run_command pwd"), text_turn("TOOL write_file made.txt\nmade here\n@@END"),
                 text_turn("DONE all four")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window: the run is asked there
            _agent(s, GOAL_A)
            assert wait_answering_asks(s, tmp_path / "ai.trace",
                                       lambda: "agent end reason=" in (tmp_path / "ai.trace").read_text(), POLL_S), \
                (tmp_path / "ai.trace").read_text()
    finally:
        srv.stop()
    said = json.dumps(srv.bodies[-1])
    assert "the notes of folder B" in said and "the notes of folder A" not in said, said[-600:]
    assert "only_in_b.txt" in said, "the listing was not of B: " + said[-600:]
    # The command is told its folder with a slash at the end inside a sandbox, and with none where there is no sandbox.
    ran_in = str(b).rstrip("/")
    assert ran_in + "/\\n" in said or ran_in + "\\n" in said, "the command did not run in B: " + said[-600:]
    assert (b / "made.txt").exists() and not (a / "made.txt").exists(), "the file was written in the wrong folder"


# @scenario SC-ai-session-17
def test_a_folder_that_cannot_be_entered_refuses_the_step_and_names_the_folder(tmp_path):
    a, b = _same_name_in_both(tmp_path)
    folder_mode_is_obeyed(str(b), 0)                     # a user the mode keeps nobody out of (root) skips the row
    srv = Stand([text_turn("TOOL read_file notes.txt"), text_turn("TOOL run_command pwd"),
                 text_turn("TOOL write_file made.txt\nmade here\n@@END"), text_turn("DONE refused")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window
            os.chmod(str(b), 0)                          # the folder can no longer be entered
            try:
                _agent(s, GOAL_A)
                assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S), \
                    (tmp_path / "ai.trace").read_text()
            finally:
                os.chmod(str(b), 0o755)
    finally:
        srv.stop()
    said = json.dumps(srv.bodies[-1])
    assert "cannot be entered" in said and str(b).rstrip("/") in said, said[-500:]
    assert not (a / "made.txt").exists(), "the step ran in the editor's own folder instead"


# @scenario SC-ai-session-18
def test_a_run_in_b_after_a_chat_in_a_is_checkpointed_and_reviewed_in_b(tmp_path):
    """Both folders are repositories.  The chat of A is open; a run in B writes B/sub/deep.txt.  The checkpoint is
    B's: the review lists the file (it said "no files changed" when it was taken of A), and r takes it away."""
    a, b = _two_folders(tmp_path)
    (b / "sub").mkdir()                                  # the write tool makes no folder
    (b / "sub" / "deep.txt").write_text("what was committed\n")
    for folder, name in ((a, "t.c"), (b, "b.c")):
        (folder / name).write_text(SEED)
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "init", "-q"], cwd=folder, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "add", "-A"], cwd=folder, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "commit", "-q", "-m", "seed"], cwd=folder,
                     check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # A command changes the file, so the checkpoint has to be the folder's own to know it (write_file records its own).
    srv = Stand([text_turn("an answer in A"), text_turn("TOOL run_command echo changed > sub/deep.txt"),
                 text_turn("DONE changed")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), cols=160, rows=40, env_extra=_env(tmp_path, srv)) as s:
            s.key(ALT.AI)
            s.key("a")
            s.key("a question in A")
            s.key("\r", delay=1.0)
            assert wait_until(s, lambda: len(srv.bodies) >= 1, POLL_S), "the chat in A never asked"
            s.key("\x1b", delay=0.5)                     # leave the chat
            s.key(F6, delay=0.6)                         # B's window
            _agent(s, GOAL_A)
            # The run, its git rounds and the review take a quarter of a minute alone and more under load.
            assert wait_trace(s, tmp_path / "ai.trace", "changeset n=", REVIEW_POLL_S), \
                "the review of the run in B listed nothing:\n" + (tmp_path / "ai.trace").read_text()[-1500:]
            wait_box_keys(s, tmp_path / "ai.trace", REVIEW_SETTLED, REVIEW_POLL_S)
            assert (b / "sub" / "deep.txt").read_text() == "changed\n", "the run did not change the file in B"
            s.key("r", delay=1.0)                        # restore what the run changed
            assert wait_until(s, lambda: (b / "sub" / "deep.txt").read_text() == "what was committed\n", POLL_S), \
                "r did not give the file back:\n" + "\n".join(s.display())
    finally:
        srv.stop()
    assert "changeset n=1" in (tmp_path / "ai.trace").read_text(), "the review did not list the file the run changed"


# @scenario SC-ai-session-19
def test_a_question_asked_from_a_window_goes_into_that_windows_folders_conversation(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # B's chat is open and idle
            s.key(F6, delay=0.6)                         # A's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # asked again, from A's window
            s.key(ASK_B)
            s.key("\r", delay=1.0)
            assert wait_until(s, _kept(tmp_path, a, ANSWER_B), POLL_S), \
                "the question was not kept for A:\n" + "\n".join(s.display()) + repr(_sessions(tmp_path))
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    assert not [p for p, text in kept.items() if str(b) in p and ASK_B in text], \
        "a question asked from A went into B's conversation: %r" % kept


# @scenario SC-ai-session-20
def test_the_chat_stays_with_its_folder_while_its_answer_is_coming(tmp_path):
    """B's chat asked, its answer still coming; the chat is asked again from A's window.  It stays with B: the answer
    is B's, and A's file holds nothing of it."""
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "B's answer "})])])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)
            s.key(ASK_B)
            s.key("\r", delay=1.0)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the chat in B never asked"
            s.key(F6, delay=0.6)                         # A's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # asked again while B's answer comes
            srv.release.set()
            assert wait_until(s, _kept(tmp_path, b, ANSWER_A), POLL_S), \
                "B's answer was not kept for B:\n" + "\n".join(s.display()) + repr(_sessions(tmp_path))
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_b = [text for place, text in kept.items() if str(b) in place]
    assert in_b and ASK_B in in_b[0], in_b
    assert not [p for p, text in kept.items() if str(a) in p and (ASK_B in text or ANSWER_A in text)], \
        "B's talk went into A's conversation: %r" % kept


# @scenario SC-ai-session-21
def test_a_run_in_a_does_not_hold_the_chat_when_a_question_is_asked_from_b(tmp_path):
    """A's chat is open and idle, a run goes on in A, and the chat is asked from B's window: the question is B's, it
    waits behind the run and goes into B's file."""
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # A's chat is open and idle
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)
            s.key(ASK_B)
            s.key("\r", delay=1.0)
            srv.release.set()
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), \
                "B's question was not kept for B:\n" + "\n".join(s.display()) + repr(_sessions(tmp_path))
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    assert not [p for p, text in kept.items() if str(a) in p and ASK_B in text], \
        "B's question went into A's conversation: %r" % kept


# @scenario SC-ai-session-22
def test_a_queued_question_says_where_it_takes_the_chat_and_the_follow_up_under_its_answer_is_its_folders(tmp_path):
    """A run in A, B's question queued behind it, back in A's window: when the queue starts B's question the pane says
    "the chat is now about B", and the follow-up typed under B's answer is B's, not A's."""
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B), text_turn("the follow-up answer")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            _chat_in_other_folder(s, ASK_B)              # B's question waits behind the run
            s.key(F6, delay=0.6)                         # back in A's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # the chat is about A now
            srv.release.set()                            # the run ends, B's question starts
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), "B's question never ran"
            pane = "\n".join(pane_text_with_history(s, ["the chat is now about"]))
            assert "the chat is now about" in pane, "the queue moved the chat to B without a word:\n" + pane
            assert pane.rsplit("the chat is now about", 1)[1].startswith(" " + str(b)), \
                "the last notice names another folder than B:\n" + pane
            s.key("a follow-up under B's answer")        # typed under B's answer: it is about B
            s.key("\r", delay=1.0)
            assert wait_until(s, _kept(tmp_path, b, "a follow-up under B's answer"), POLL_S), \
                "the follow-up did not go to B:\n" + "\n".join(s.display()) + repr(_sessions(tmp_path))
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    assert not [p for p, text in kept.items() if str(a) in p and "a follow-up under B's answer" in text], kept


# @scenario SC-ai-session-23
def test_a_queued_question_waits_for_a_line_half_typed_in_the_chat(tmp_path):
    """A's chat holds a half typed line when the run ends: B's question, queued behind the run, waits until the line is
    sent; the line goes to A and B's question follows it."""
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn("the answer to A's line"), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            _chat_in_other_folder(s, ASK_B)              # B's question waits behind the run
            s.key(F6, delay=0.6)                         # back in A's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # the chat is about A
            s.key("a line begun in A", delay=0.4)        # half typed
            srv.release.set()                            # the run ends: B's question would start
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S)
            pane = "\n".join(pane_text_with_history(s, ["waits until the line you are typing is sent"]))
            assert "waits until the line you are typing is sent" in pane, "the pane did not say it waits:\n" + pane
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # back to the chat pane, its line still there
            s.key("\r", delay=1.0)                       # send it
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), \
                "B's question never followed:\n" + "\n".join(s.display()) + repr(_sessions(tmp_path))
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for p, text in kept.items() if str(a) in p]
    assert in_a and "a line begun in A" in in_a[0] and ASK_B not in in_a[0], in_a
    in_b = [text for p, text in kept.items() if str(b) in p]
    assert in_b and ASK_B in in_b[0] and "a line begun in A" not in in_b[0], in_b


# @scenario SC-ai-session-24
def test_a_line_typed_after_the_chats_window_was_saved_elsewhere_goes_to_the_folder_the_chat_named(tmp_path):
    """The chat is asked from B's window; B's file is saved as C/moved.c; the chat's pane is back in front and a line is
    typed in it: it goes to the folder the pane named, B's, not to the folder the window moved to."""
    a, b = _two_folders(tmp_path)
    c = tmp_path / "C"
    c.mkdir()
    srv = Stand([text_turn(ANSWER_B), text_turn("the follow-up answer")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)
            s.key(ASK_B)
            s.key("\r", delay=1.0)
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), "B's question never ran"
            s.key(F6, delay=0.6)                         # A's window
            s.key(F6, delay=0.6)                         # B's window; the chat's pane stays armed
            s.key(ALT.FILE, delay=0.6)
            s.key("a", delay=0.8)                        # File > Save as
            s.key("\033n", delay=0.4)
            s.key("../C/moved.c", delay=0.4)              # the dialog starts in B's folder
            assert wait_screen(s, "moved.c", POLL_S), "the Save As dialog never showed the name:\n" + "\n".join(s.display())
            s.key("\r", delay=1.0)
            s.key("\r", delay=1.0)
            assert wait_until(s, (c / "moved.c").exists, POLL_S), "the Save As never happened"
            s.key(F6, delay=0.6)                         # the next window: the chat's pane, its input row armed
            s.key("a follow-up after the Save As")
            assert wait_screen(s, "a follow-up after the Save As", POLL_S), \
                "the line did not land in the chat's input row:\n" + "\n".join(s.display())
            s.key("\r", delay=1.0)
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), "the follow-up never asked the server"
    finally:
        srv.stop()
    asked = json.dumps(srv.bodies[1])
    assert ASK_B in asked, "the follow-up did not carry B's talk: " + asked[-400:]


@pytest.mark.parametrize("how", ["erased", "esc", "runs"])
# @scenario SC-ai-session-26
def test_a_queued_question_starts_when_the_waited_for_line_is_erased_or_the_chat_left(tmp_path, how):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            _chat_in_other_folder(s, ASK_B)              # B's question waits behind the run
            s.key(F6, delay=0.6)                         # back in A's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # the chat is about A
            s.key("/runs" if how == "runs" else "HALF", delay=0.4)       # half typed
            srv.release.set()                            # the run ends: B's question would start
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S)
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # the pane again, its line still there
            if how == "erased":
                s.key("\x7f\x7f\x7f\x7f", delay=0.6)     # four Backspaces: nothing else
            elif how == "runs":
                s.key("\r", delay=0.6)                   # the line is a command that starts no turn
            else:
                s.key("\x1b", delay=0.6)                 # Esc: leave the chat
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), \
                "B's question never started:\n" + "\n".join(s.display()) + repr(_sessions(tmp_path))
    finally:
        srv.stop()


# @scenario SC-ai-session-27
def test_closing_the_pane_says_a_waiting_question_was_dropped(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})]), text_turn(ANSWER_B)])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            _chat_in_other_folder(s, ASK_B)              # B's question waits behind the run
            s.key(F6, delay=0.6)
            s.key(ALT.AI)
            s.key("a", delay=0.6)
            s.key("HALF", delay=0.4)
            s.key("\x17", delay=0.6)                     # Ctrl-W: the pane closes under the question
            assert wait_until(s, lambda: any("the queued question was dropped: its window was closed" in r
                                             for r in s.display()), POLL_S), "\n".join(s.display())
            srv.release.set()
    finally:
        srv.stop()


# @scenario SC-ai-session-25
def test_a_line_typed_after_the_chats_window_was_closed_goes_to_the_folder_the_chat_named(tmp_path):
    """The chat is asked from B's window, which is then closed; C's file is open in another window and may take its
    place in the window numbering.  A line typed in the chat's pane goes to B's folder, the one the pane named."""
    a, b = _two_folders(tmp_path)
    c = tmp_path / "C"
    c.mkdir()
    (c / "c.c").write_text(SEED)
    srv = Stand([text_turn(ANSWER_B), text_turn("the follow-up answer")])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"), str(c / "c.c")), env_extra=_env(tmp_path, srv)) as s:
            s.key(F6, delay=0.6)                         # B's window
            s.key(ALT.AI)
            s.key("a", delay=0.6)
            s.key(ASK_B)
            s.key("\r", delay=1.0)
            assert wait_until(s, _kept(tmp_path, b, ANSWER_B), POLL_S), "B's question never ran"
            s.key(F6, delay=0.6)                         # from the pane to A's window
            s.key(F6, delay=0.6)                         # B's window
            s.key("\x17", delay=0.8)                     # Ctrl-W: close it
            for _ in range(4):                           # round to the chat's pane
                s.key(F6, delay=0.5)
                if active_window_title(s.display()).text.startswith("AI"):
                    break
            s.key("a line after B was closed")
            s.key("\r", delay=1.0)
            assert wait_until(s, lambda: len(srv.bodies) >= 2, POLL_S), \
                "the line never reached the server:\n" + "\n".join(s.display())
    finally:
        srv.stop()
    asked = json.dumps(srv.bodies[1])
    assert ASK_B in asked and "a line after B was closed" in asked, "the line did not carry B's talk: " + asked[-400:]


# @scenario SC-ai-session-9
def test_quitting_in_the_middle_of_a_run_keeps_its_goal_in_its_own_folder(tmp_path):
    a, b = _two_folders(tmp_path)
    srv = Stand([Held([_chunk({"content": "working\n"})])])
    srv.start()
    try:
        with WpeSession(str(a), SEED, args=(str(b / "b.c"),), env_extra=_env(tmp_path, srv)) as s:
            _agent(s, GOAL_A)
            assert wait_until(s, srv.seen.is_set, POLL_S), "the run never asked the server"
            s.key("\033x", delay=1.0)             # Alt-X: quit the editor in the middle of the run
            assert wait_screen(s, "The assistant is at work"), "the quit did not ask"
            s.key("q", delay=0.5)                 # Quit
            s.ended_within(POLL_S)
    finally:
        srv.stop()
    kept = _sessions(tmp_path)
    in_a = [text for place, text in kept.items() if str(a) in place]
    assert in_a and GOAL_A in in_a[0], "quitting in the middle lost the run's goal: %r" % kept
    assert not [p for p in kept if str(b) in p and GOAL_A in kept[p]], kept


# @scenario SC-ai-session-5
def test_seven_folders_in_turn_each_keep_their_own_talk(tmp_path):
    """Six slots in memory, seven folders: the one let go is loaded again from its file, and no talk crosses."""
    folders = []
    for i in range(7):
        d = tmp_path / ("d%d" % i)
        d.mkdir()
        (d / "f.c").write_text(SEED)
        folders.append(d)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "an answer", "XDG_STATE_HOME": str(tmp_path / "state"),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(folders[0]), SEED, filename="f.c",
                    args=tuple(str(d / "f.c") for d in folders[1:]), env_extra=env) as s:
        for turn in range(2):                       # twice round: the first folder is loaded again from its file
            for i in range(7):
                s.key(ALT.AI)
                s.key("a")
                s.key("question %d round %d" % (i, turn))
                s.key("\r", delay=0.8)
                asked = "question %d round %d" % (i, turn)
                assert wait_until(s, _kept(tmp_path, folders[i], asked), POLL_S), asked + " was never kept"
                s.key("\x1b", delay=0.4)             # leave the chat
                s.key(F6, delay=0.5)                 # the next window
    kept = _sessions(tmp_path)
    assert len(kept) == 7, list(kept)
    for place, text in kept.items():
        mine = [i for i in range(7) if str(tmp_path / ("d%d" % i)) in place]
        assert len(mine) == 1, place
        for other in range(7):
            asked = "question %d round" % other
            assert (asked in text) == (other == mine[0]), (place, text)
