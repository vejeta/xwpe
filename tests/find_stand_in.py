"""Stand-ins on the loopback for the rows that look for servers on this machine.

``Server`` is a model server: it lists the models it is given, in the shape llama.cpp's server (owned_by
llamacpp, a meta with the window) or another maker's gives, can hold its answer back, and records what it was
asked and with what key.  ``NotAServer`` holds a port and is no model server: a web page, a socket that accepts and
never speaks, an answer or headers without end.  Both listen in a loopback room (tests/loopback_room.py),
so an editor under test reaches them and nothing else.
"""
import json
import socket
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

WINDOW = 65536
FLOOD_BYTES_MAX = 64 * 1024 * 1024     # what an endless answer sends before it gives up and stays open
FLOOD_BLOCK = 64 * 1024


class Server(threading.Thread):
    """Lists @models in @room; @holds keeps the answer back until the stand-in stops; @port 0 takes any free
    one; @host "::1" listens there; @status refuses with that HTTP status; @null lists ``"data": null``;
    @key is wanted at /v1/models (401 without it).  @tags is what /api/tags gives: "ollama" its list, "both" that
    and the OpenAI list as llama.cpp does, "error-200" LM Studio's error, "none" a 404, "only" Ollama's list from
    a server that has no /v1/models."""

    def __init__(self, room, models, owned_by="llamacpp", meta=True, holds=False, port=0, host="127.0.0.1",
                 status=200, null=False, tags="ollama", key=None):
        super().__init__(daemon=True)
        self.asked = []
        self.posted = []                       # the paths of the conversations, each refused with a 500
        self.authorization = []
        self.release = threading.Event()
        outer = self
        entries = [{"id": m, "object": "model", "owned_by": owned_by, **({"meta": {"n_ctx": WINDOW}} if meta else {})}
                   for m in models]

        class H(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *a):
                pass

            def do_POST(self):
                self.rfile.read(int(self.headers.get("Content-Length", 0)))
                outer.posted.append(self.path)
                self.send_error(500)

            def do_GET(self):
                outer.asked.append(self.path)
                outer.authorization.append(self.headers.get("Authorization", ""))
                if holds:
                    outer.release.wait()
                    return
                said = status
                listed = {"object": "list", "data": None if null else entries}
                if self.path == "/api/tags" and tags == "none":
                    said, answer = 404, {"error": {"message": "no such path"}}
                elif self.path == "/api/tags" and tags == "error-200":
                    answer = {"error": "Unexpected endpoint or method."}
                elif self.path == "/api/tags":
                    answer = {"models": [{"name": m} for m in models]}
                    if tags == "both":
                        answer.update(listed)
                elif tags == "only":
                    said, answer = 404, {"error": "404 page not found"}
                elif key and self.headers.get("Authorization") != "Bearer " + key:
                    said, answer = 401, {"error": {"message": "Authentication required"}}
                else:
                    answer = listed
                body = json.dumps(answer).encode()
                self.send_response(said)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self.httpd = ThreadingHTTPServer((host, port), H, bind_and_activate=False)
        self.httpd.socket.close()
        self.httpd.socket = room.listen(host, port)
        self.httpd.server_address = self.httpd.socket.getsockname()

    @property
    def port(self):
        return self.httpd.server_address[1]

    def run(self):
        self.httpd.serve_forever()

    def stop(self):
        self.release.set()
        self.httpd.shutdown()
        self.httpd.server_close()


class NotAServer(threading.Thread):
    """Holds a port of @room, any free one for @port 0, and is no model server.  @kind: "page", "silent",
    "endless-body", "endless-head".

    ``sent`` counts what an endless answer got out, and ``left`` is set when the client has gone."""

    PAGE = b"<html><body><h1>It works!</h1></body></html>"

    def __init__(self, room, kind, port=0):
        super().__init__(daemon=True)
        self.kind = kind
        self.sent = 0
        self.asked = threading.Event()
        self.left = threading.Event()
        self.held = []
        self.listener = room.listen("127.0.0.1", port)
        self.port = self.listener.getsockname()[1]

    def run(self):
        if self.kind == "silent":
            return                            # the backlog takes the connection; nobody ever reads it
        try:
            conn, _ = self.listener.accept()
        except OSError:
            return
        self.held.append(conn)
        conn.recv(4096)
        self.asked.set()
        if self.kind == "page":
            conn.sendall(b"HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\n\r\n%s"
                         % (len(self.PAGE), self.PAGE))
            conn.close()
            return
        self._flood(conn)

    def _flood(self, conn):
        head = b"HTTP/1.0 200 OK\r\nContent-Type: application/json\r\n"
        block = b"x" * FLOOD_BLOCK
        if self.kind == "endless-head":
            block = b"X-More: " + b"x" * 1014 + b"\r\n"
            block = block * (FLOOD_BLOCK // len(block))
        try:
            conn.sendall(head + (b"\r\n" if self.kind == "endless-body" else b""))
            while self.sent < FLOOD_BYTES_MAX:
                conn.sendall(block)
                self.sent += len(block)
            conn.recv(1)                      # all sent: the client took it, wait for it to leave
        except OSError:
            pass
        self.left.set()

    def stop(self):
        for conn in self.held:
            conn.close()
        self.listener.close()


def free_port():
    """A port number to name where nothing is to listen: in a room, one no stand-in took."""
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]
