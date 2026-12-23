"""One conversation for each folder: a run keeps the one it began in.

The editor kept one conversation in memory for every folder.  A run in folder A, then a chat opened and
asked in folder B, and the run's end wrote B's talk into A's file: A's own earlier talk and the run's goal
were gone and what A had read was forgotten.  Each folder now has its own conversation in memory, and a
run, a chat or a plan holds the one it began in, from its start to its save.
"""
import glob
import json
import os
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_trace, wait_until, wait_screen

pytestmark = requires("enable-ai")

POLL_S = 30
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
    """{place: text of the conversation} for every saved conversation."""
    found = {}
    for path in glob.glob(str(tmp_path / "state" / "xwpe" / "ai" / "*.session")):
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
            s.key(str(b / "moved.c"), delay=0.4)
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
    (a / "notes.txt").write_text("notes the chat reads\n")       # the editor's own folder: what a relative read is read in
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
            s.key(ALT.AI)
            s.key("a", delay=0.6)                        # back to the chat pane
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
