"""Nothing the user asked for earlier lets the assistant take his keyboard later.

Two ways a switch was once never judged, so that the end of a run took the keyboard from a user who
was typing his own work and sent his line to the model:

* he asked for the chat (Alt-A A) with the server down, so the chat never opened, and a run after it
  ended while he typed in his file;
* he was in Messages himself, reading or typing to his program, when a run ended.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_asked_not_judging.py
"""
import json
import os
import socket
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

import gui_owner
from build_config import requires
from test_ai_queue import SLOW, _start_agent
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
F6 = "\033[17~"          # next window
TYPED_LINES = 6
CHAT_ANSWER_WAIT_S = 4      # how long the stand-in holds a chat answer back
MOCK_DELAY_MS = 9000        # a run that ends while he types


def front(s):
    """The title row of the window in front (the only one with the close button)."""
    rows = [r for r in s.display() if "✕" in r]
    return rows[0] if rows else ""


def type_one_by_one(s, text):
    """Type @text a byte at a time, as a user does."""
    for ch in text:
        os.write(s.input_fd, ch.encode())
        s._read_for(0.12, 0.5)


class Server:
    """An Ollama stand-in: it lists one model and answers a chat slowly; it keeps the chat bodies."""

    def __init__(self, port):
        bodies = self.bodies = []
        stopped = self.stopped = threading.Event()

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _send(self, data):
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                self._send(json.dumps({"models": [{"name": "m", "model": "m"}]}).encode())

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode("utf-8", "replace")
                if "/chat" in self.path:
                    bodies.append(body)
                    stopped.wait(CHAT_ANSWER_WAIT_S)       # the answer comes late; the row's end lets it go
                self._send((json.dumps({"model": "m", "message": {"role": "assistant", "content": "DONE ok"},
                                        "done": True, "done_reason": "stop"}) + "\n").encode())

        self.srv = ThreadingHTTPServer(("127.0.0.1", port), H)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def stop(self):
        self.stopped.set()
        self.srv.shutdown()


def to_the_file(s):
    for _ in range(3):
        if "t.c" in front(s):
            return
        s.key(F6, delay=0.4)


def test_a_chat_asked_while_the_server_was_down_does_not_unjudge_a_later_run(tmp_path):
    """Alt-A A with nothing listening, the server then comes up, an agent run starts and ends while he types
    his code in his file: none of his lines goes out as a chat turn."""
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama", "XWPE_AI_MODEL": "m",
           "XWPE_AI_ENDPOINT": "http://127.0.0.1:%d" % port}
    srv = None
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
            s.key(ALT.AI)
            s.key("a", delay=0.5)
            assert wait_screen(s, "ollama serve", 20), "\n".join(s.display())
            srv = Server(port)
            to_the_file(s)
            _start_agent(s, "TASKONE")
            assert wait_until(s, lambda: srv.bodies, 30, what="the run's request"), "\n".join(s.display())
            to_the_file(s)
            type_one_by_one(s, "".join("call_%02d();\r" % i for i in range(TYPED_LINES)))
            s._read_for(2.0, 3.0)
    finally:
        if srv:
            srv.stop()
    assert srv is not None and len(srv.bodies) == 1, \
        "his code was sent to the model: %d requests" % len(srv.bodies)


@pytest.mark.parametrize("how", ["f6", "program"])
def test_a_user_who_is_in_messages_himself_is_not_taken_to_the_pane(tmp_path, how):
    """He is in Messages, reading or typing to his program, when the run ends: the pane does not take the
    keyboard and none of his lines is sent to the model."""
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    env = dict(SLOW, XWPE_UI_TRACE=trace, XWPE_AI_TRACE=trace + ".ai",
               **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", MOCK_DELAY_MS))
    seed = ('#include <stdio.h>\nint main(void){char b[99];puts("PROGRAM-HERE");fflush(stdout);'
            'while(fgets(b,99,stdin)){printf("got %s",b);fflush(stdout);}return 0;}\n')
    with WpeSession(str(tmp_path), seed, env_extra=env, filename="t.c") as s:
        s.key("\033[20~", delay=1.0)                    # Run: Messages comes up
        assert wait_screen(s, "Messages", 30), "\n".join(s.display())
        s._read_for(2.0, 3.0)
        _start_agent(s, "TASKONE")
        assert wait_screen(s, "working"), "\n".join(s.display())
        if how == "program":
            s.key("\033[20;5~")
            assert wait_screen(s, "PROGRAM-HERE", 30), "\n".join(s.display())
        else:
            for _ in range(4):
                if "Messages" in front(s):
                    break
                s.key(F6, delay=0.4)
        type_one_by_one(s, "".join("line_%02d\r" % i for i in range(16)))
        s._read_for(2.0, 3.0)
        ai = open(trace + ".ai").read()
    sent = [l for l in ai.splitlines() if l.startswith("mock question") and "line_" in l]
    assert not sent, "his lines were sent to the model:\n" + "\n".join(sent)
