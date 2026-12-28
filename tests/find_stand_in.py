"""Stand-ins on the loopback for the rows that look for servers on this machine.

``Server`` is a model server: it lists the models it is given, in the shape llama.cpp's server (owned_by
llamacpp, a meta with the window) or another maker's gives, can hold its answer back, and records what it was
asked and with what key.  ``NotAServer`` holds a port and is no model server: a web page, a socket that accepts and
never speaks, an answer or headers without end.

Run as a program it serves inside a host whose only network is the loopback, where the rows can take the
usual ports: ``find_stand_in.py LOG READY PORT:MODEL ...`` writes "port path" for each request to LOG and
writes a line into the fifo READY when it listens.
"""
import json
import socket
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

WINDOW = 65536
FLOOD_BYTES_MAX = 64 * 1024 * 1024     # what an endless answer sends before it gives up and stays open
FLOOD_BLOCK = 64 * 1024


class _Ipv6Server(ThreadingHTTPServer):
    address_family = socket.AF_INET6


class Server(threading.Thread):
    """Lists @models; @holds keeps the answer back until the stand-in stops; @port 0 takes any free one;
    @host "::1" listens there."""

    def __init__(self, models, owned_by="llamacpp", meta=True, holds=False, port=0, host="127.0.0.1", log=None):
        super().__init__(daemon=True)
        self.asked = []
        self.authorization = []
        self.release = threading.Event()
        outer = self
        entries = [{"id": m, "object": "model", "owned_by": owned_by, **({"meta": {"n_ctx": WINDOW}} if meta else {})}
                   for m in models]

        class H(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *a):
                pass

            def do_GET(self):
                outer.asked.append(self.path)
                outer.authorization.append(self.headers.get("Authorization", ""))
                if log:
                    log("%d %s" % (outer.port, self.path))
                if holds:
                    outer.release.wait()
                    return
                if self.path == "/api/tags":
                    answer = {"models": [{"name": m} for m in models]}
                else:
                    answer = {"object": "list", "data": entries}
                body = json.dumps(answer).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        kind = _Ipv6Server if ":" in host else ThreadingHTTPServer
        self.httpd = kind((host, port), H)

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
    """Holds a free port and is no model server.  @kind: "page", "silent", "endless-body", "endless-head".

    ``sent`` counts what an endless answer got out, and ``left`` is set when the client has gone."""

    PAGE = b"<html><body><h1>It works!</h1></body></html>"

    def __init__(self, kind):
        super().__init__(daemon=True)
        self.kind = kind
        self.sent = 0
        self.asked = threading.Event()
        self.left = threading.Event()
        self.held = []
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(4)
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
    """A port nobody listens on now."""
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def main(argv):
    """Serve each PORT:MODEL of @argv after LOG and READY, until the namespace ends."""
    log_path, ready_path, servers = argv[0], argv[1], argv[2:]

    def log(line):
        with open(log_path, "a") as fh:
            fh.write(line + "\n")

    for spec in servers:
        port, model = spec.split(":", 1)
        Server([model], port=int(port), log=log).start()
    with open(ready_path, "w") as fh:
        fh.write("ready\n")
    threading.Event().wait()


if __name__ == "__main__":
    main(sys.argv[1:])
