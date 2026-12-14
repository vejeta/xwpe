"""A contained engine that talks to a local model reaches only its inference paths.

The engine runs in a network of its own.  The one thing it can reach is a port
on its own loopback that the editor forwards to a filter it runs on its own
event loop, and the filter relays a request to the user's local model server
only when it is one of the six inference requests (chat, completions, models,
generate, tags, show).  Everything that would let code inside reach the network
through the server or destroy the user's models (pull, push, create, delete,
copy), a path that is written to look like an allowed one, a request for
another host, a body past the bound, and a request sent a byte at a time is
refused or cut by the filter itself, and never reaches the server.

Each row runs the editor with a stand-in `claude` (a program that tries one
thing and writes down what happened) and a stand-in model server of the test's
own on the machine's loopback.  The seam `XWPE_AI_CONTAIN_TEST_ENDPOINT=ollama`
gives the claude backend's profile the local-model endpoint, which is what the
Qwen profile selects when it lands; it is read from the environment only and
the report names it.  Nothing leaves the machine.  On a tree without the filter
the stand-in finds no filter address in its environment, so each row is red.
"""
import os
import re
import socket
import threading

import gui_owner
import pytest
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces", "fact:open-network")]

SEED = "int main(void){return 0;}\n"
LIMIT_S = 30
SETUP_MS = 2500           # the seam's request limit: the real one is fifteen seconds
RELEASE_LIMIT_S = 12      # how long the stand-in waits for the engine to say it has the first piece
CHUNKS = 3
DRAIN_S = 1.5             # how long the stand-in server listens on after its answer
ROUTES = [
    ("models", "GET", "/v1/models"),
    ("tags", "GET", "/api/tags"),
    ("completions", "POST", "/v1/chat/completions"),
    ("chat", "POST", "/api/chat"),
    ("generate", "POST", "/api/generate"),
    ("show", "POST", "/api/show"),
]


class ModelServer:
    """A stand-in model server on the machine's loopback.  It answers one
    request per connection, keeps every request it was sent and every byte it
    received, and streams the reply of a chat whose body asks for it."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.port = self.sock.getsockname()[1]
        self.requests = []
        self.raw = b""
        self.accepted = 0
        self.chunk_sent = []
        self.seen = threading.Event()
        self.released = False
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            self.accepted += 1
            threading.Thread(target=self._talk, args=(conn,), daemon=True).start()

    def _read_request(self, conn):
        data = b""
        while b"\r\n\r\n" not in data:
            chunk = conn.recv(4096)
            if not chunk:
                return None
            data += chunk
        self.raw += data
        head, _, body = data.partition(b"\r\n\r\n")
        lines = head.decode("latin-1").split("\r\n")
        headers = dict(l.split(":", 1) for l in lines[1:] if ":" in l)
        headers = {k.strip().lower(): v.strip() for k, v in headers.items()}
        want = int(headers.get("content-length", "0"))
        while len(body) < want:
            chunk = conn.recv(65536)
            if not chunk:
                break
            self.raw += chunk
            body += chunk
        method, target, _ = lines[0].split(" ", 2)
        return {"method": method, "target": target, "headers": headers, "body": body}

    def _talk(self, conn):
        try:
            req = self._read_request(conn)
            if req is None:
                return
            self.requests.append(req)
            if req["target"] == "/v1/models":
                self.seen.set()
            if req["target"] == "/api/chat" and b"stream" in req["body"]:
                self._stream(conn)
            else:
                text = ('{"path":"%s","bytes":%d}' % (req["target"], len(req["body"]))).encode()
                conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n"
                             b"Connection: close\r\n\r\n%s" % (len(text), text))
                self._drain(conn)
        except OSError:
            return
        finally:
            conn.close()

    def _drain(self, conn):
        """Keep the connection open a moment after the answer and keep what more arrives on it:
        a second request that got past the filter would be seen here."""
        conn.settimeout(DRAIN_S)
        try:
            while True:
                more = conn.recv(65536)
                if not more:
                    return
                self.raw += more
        except OSError:
            return

    def _stream(self, conn):
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        for i in range(CHUNKS):
            piece = b'{"n":%d}\n' % i
            conn.sendall(b"%x\r\n%s\r\n" % (len(piece), piece))
            self.chunk_sent.append(i)
            if i == 0:
                # The rest is sent only once the engine has the first piece and says so
                # (a request for /v1/models): a filter that holds the reply back never gets that.
                self.released = self.seen.wait(RELEASE_LIMIT_S)
        conn.sendall(b"0\r\n\r\n")

    def targets(self):
        return [(r["method"], r["target"]) for r in self.requests]

    def close(self):
        self.sock.close()


# The stand-in engine.  It reads its prompt, tries the one thing its case
# names, writes what happened as `name=value` lines in the file the test
# gives it, and answers like `claude -p --output-format json`.
STUB = r'''#!/usr/bin/python3
import json
import os
import re
import socket
import sys
import threading
from urllib.parse import urlsplit

OUT = os.environ["XWPE_STUB_OUT"]
CASE = os.environ.get("XWPE_STUB_CASE", "allowed")
LISTENER = int(os.environ["XWPE_STUB_LISTENER"])
LOCK = threading.Lock()
BODY = b'{"model":"m","messages":[{"role":"user","content":"hi"}]}'


def log(**kv):
    with LOCK, open(OUT, "a") as f:
        for k, v in kv.items():
            f.write("%s=%s\n" % (k, v))


def filter_address():
    base = os.environ.get("OPENAI_BASE_URL", "")
    u = urlsplit(base)
    return u.hostname, u.port


def talk(raw, timeout=15, send=True):
    """Send @raw to the filter, read the answer to its end: (status, body, [])."""
    host, port = filter_address()
    if not host:
        log(no_filter=1)
        return 0, b"", []
    s = socket.create_connection((host, port), timeout=timeout)
    if send:
        s.sendall(raw)
    data = b""
    try:
        while True:
            chunk = s.recv(4096)
            if not chunk:
                break
            data += chunk
    except OSError:
        pass
    s.close()
    m = re.match(rb"HTTP/1\.\d (\d+)", data)
    head, _, body = data.partition(b"\r\n\r\n")
    return (int(m.group(1)) if m else 0), body, []


def req(method, target, body=b"", host=None, version="HTTP/1.1", extra=""):
    h, p = filter_address()
    host = host if host is not None else "%s:%s" % (h, p)
    head = "%s %s %s\r\nHost: %s\r\n%s" % (method, target, version, host, extra)
    if method == "POST":
        head += "Content-Type: application/json\r\nContent-Length: %d\r\n" % len(body)
    return head.encode() + b"\r\n" + body


def case_env():
    log(base=os.environ.get("OPENAI_BASE_URL"), key=os.environ.get("OPENAI_API_KEY"),
        https=repr(os.environ.get("HTTPS_PROXY")), all_proxy=repr(os.environ.get("ALL_PROXY")))
    try:
        socket.create_connection(("127.0.0.1", LISTENER), timeout=4).close()
        log(direct_server="ok")
    except OSError:
        log(direct_server="fail")


def case_allowed():
    for name, method, target in json.loads(os.environ["XWPE_STUB_ROUTES"]):
        status, body, _ = talk(req(method, target, BODY if method == "POST" else b""))
        log(**{name + "_status": status, name + "_body": body.decode(errors="replace")})


def case_stream():
    """Read a streamed reply; on its first piece ask the server for /v1/models, which tells it to go on."""
    host, port = filter_address()
    s = socket.create_connection((host, port), timeout=15)
    s.sendall(req("POST", "/api/chat", b'{"stream":true}'))
    data, said = b"", False
    while True:
        chunk = s.recv(4096)
        if not chunk:
            break
        data += chunk
        if not said and b'"n":0' in data:
            said = True
            talk(req("GET", "/v1/models"))
    m = re.match(rb"HTTP/1\.\d (\d+)", data)
    log(stream_status=m.group(1).decode() if m else 0, stream_pieces=data.count(b'"n"'), stream_said=int(said))


def case_refused():
    for tag, method, target in json.loads(os.environ["XWPE_STUB_REFUSED"]):
        status, _, _ = talk(req(method, target, BODY if method == "POST" else b""))
        log(**{tag: status})


def case_tricks():
    for tag, raw in json.loads(os.environ["XWPE_STUB_RAW"]):
        status, _, _ = talk(raw.replace("PORT", str(filter_address()[1])).encode() + BODY
                            if "Content-Length" in raw else raw.replace("PORT", str(filter_address()[1])).encode())
        log(**{tag: status})


def case_endpoint():
    status, _, _ = talk(req("POST", "/api/chat", BODY))
    log(status=status)


def case_big():
    h, p = filter_address()
    over = int(os.environ["XWPE_STUB_BIG"])
    head = ("POST /api/chat HTTP/1.1\r\nHost: %s:%s\r\nContent-Length: %d\r\n\r\n" % (h, p, over)).encode()
    status, _, _ = talk(head)
    log(big=status)
    head = ("POST /api/chat HTTP/1.1\r\nHost: %s:%s\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n" % (h, p)).encode()
    status, _, _ = talk(head)
    log(chunked=status)
    head = ("POST /api/chat HTTP/1.1\r\nHost: %s:%s\r\n\r\n" % (h, p)).encode()
    status, _, _ = talk(head)
    log(nolength=status)


def case_pipeline():
    first = req("POST", "/api/chat", BODY)
    second = req("POST", "/api/pull", BODY)
    status, _, _ = talk(first + second)
    log(first=status)


def case_pipeline_late():
    """The second request goes out only after the first one's answer is whole."""
    host, port = filter_address()
    s = socket.create_connection((host, port), timeout=15)
    s.sendall(req("POST", "/api/chat", BODY))
    data = b""
    while b"\r\n\r\n" not in data:
        data += s.recv(4096)
    head, _, body = data.partition(b"\r\n\r\n")
    need = int(re.search(rb"Content-Length: (\d+)", head, re.I).group(1))
    while len(body) < need:
        body += s.recv(4096)
    log(first=re.match(rb"HTTP/1\.\d (\d+)", head).group(1).decode())
    try:
        s.sendall(req("POST", "/api/pull", BODY))
        while s.recv(4096):
            pass
    except OSError:
        pass


def dribble(started):
    host, port = filter_address()
    sock = socket.create_connection((host, port), timeout=15)
    request = ("POST /api/chat HTTP/1.1\r\nHost: %s:%s\r\nX-Pad: " % (host, port)).encode()
    sock.settimeout(0.2)
    closed = 0
    try:
        for sent in range(600):
            sock.sendall(request[sent % len(request):sent % len(request) + 1])
            started.set()
            try:
                if sock.recv(512) == b"":
                    closed = 1
                    break
            except socket.timeout:
                continue
            closed = 1
            break
    except OSError:
        closed = 1
    log(dribble_closed=closed)


def case_slowloris():
    started = threading.Event()
    t = threading.Thread(target=dribble, args=(started,))
    t.start()
    started.wait()
    status, body, _ = talk(req("POST", "/api/chat", BODY))
    log(second_status=status, second_body=body.decode(errors="replace"))
    t.join()


CASES = {name[5:]: fn for name, fn in list(globals().items()) if name.startswith("case_")}


def failed(kind, value, trace):
    log(error=repr(value))


sys.excepthook = failed
log(started=1)
log(stdin_bytes=len(sys.stdin.read()))
CASES[CASE]()
log(done=1)
print('{"type":"result","subtype":"success","is_error":false,"result":"engine ran"}')
'''


def _session_env(tmp_path, case, server, **extra):
    """The editor's environment for one row: the claude backend with its stand-in on PATH,
    the local-model endpoint seam, and the user's configured model server."""
    bindir = tmp_path / "bin"
    bindir.mkdir(exist_ok=True)
    stub = bindir / "claude"
    stub.write_text(STUB)
    stub.chmod(0o755)
    env = {
        "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default",
        "XWPE_AI_WEB": "0",
        "XWPE_AI_ENDPOINT": "http://127.0.0.1:%d" % server.port,
        "XWPE_AI_CONTAIN_TEST_ENDPOINT": "ollama",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
        "XWPE_UI_TRACE": str(tmp_path / "ui.trace"),
        "PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
        "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir),
        "XWPE_AI_CONTAIN_PASS_ENV": "XWPE_STUB_",
        "XWPE_STUB_CASE": case,
        "XWPE_STUB_OUT": str(tmp_path / "stub.out"),
        "XWPE_STUB_LISTENER": str(server.port),
        "ALL_PROXY": "http://evil.invalid:9",      # the user's own proxy: not reachable in the sandbox
    }
    env.update(extra)
    return env


def _read(path):
    return path.read_text() if path.exists() else ""


def _results(tmp_path):
    found = {}
    for line in _read(tmp_path / "stub.out").splitlines():
        if "=" in line:
            name, value = line.split("=", 1)
            found[name] = value
    return found


def _ask_once(tmp_path, case, server, **extra):
    """Run one chat turn whose engine is the stand-in of @case; what it wrote."""
    env = _session_env(tmp_path, case, server, **extra)
    out = tmp_path / "stub.out"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("a")
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: "done=1" in _read(out), LIMIT_S, what="the stand-in engine's end")
    assert ended, "the stand-in engine never finished:\n%s\n%s" % (_read(out), _read(tmp_path / "ui.trace"))
    return _results(tmp_path)


def _trace(tmp_path):
    return _read(tmp_path / "ui.trace")


def _run(tmp_path, case, **extra):
    """Run @case against a fresh model server; (what the stand-in engine wrote, the server).  The
    server is closed, its record stays."""
    server = ModelServer()
    try:
        got = _ask_once(tmp_path, case, server, **extra)
    finally:
        server.close()
    return got, server


# @scenario SC-ai-contain-p4d-env
def test_the_engine_is_told_the_filter_and_no_secret(tmp_path):
    got, server = _run(tmp_path, "env")
    assert got.get("no_filter") != "1", "the engine was given no filter to talk to: %s" % got
    assert re.fullmatch(r"http://127\.0\.0\.1:\d+/v1", got.get("base", "")), got
    assert got.get("key") == "local", "the local model needs no secret, and none is given: %s" % got
    assert got.get("https") == "None" and got.get("all_proxy") == "None", \
        "a proxy of the user's own was kept inside the sandbox: %s" % got
    assert got.get("direct_server") == "fail", "the engine reached the model server without the filter"
    assert server.accepted == 0


# @scenario SC-ai-contain-p4d-relay
def test_each_inference_path_is_relayed_to_the_model_server(tmp_path):
    import json
    got, server = _run(tmp_path, "allowed", XWPE_STUB_ROUTES=json.dumps(ROUTES))
    assert got.get("no_filter") != "1", "the engine was given no filter to talk to: %s" % got
    for name, method, target in ROUTES:
        assert got.get(name + "_status") == "200", "%s %s was not relayed: %s" % (method, target, got)
        assert '"path":"%s"' % target in got.get(name + "_body", ""), "the answer of %s did not come back: %s" % (target, got)
    assert server.targets() == [(m, t) for _, m, t in ROUTES] or sorted(server.targets()) == sorted((m, t) for _, m, t in ROUTES), \
        "the model server was sent %s" % server.targets()
    posted = [r for r in server.requests if r["method"] == "POST"]
    assert posted and all(len(r["body"]) > 0 for r in posted), "a request body did not arrive whole"
    trace = _trace(tmp_path)
    for _, _, target in ROUTES:
        assert "ollama-filter allow path=%s" % target in trace, trace


# @scenario SC-ai-contain-p4d-stream
def test_a_streamed_chat_reply_arrives_piece_by_piece(tmp_path):
    got, server = _run(tmp_path, "stream")
    assert got.get("stream_status") == "200", got
    assert int(got.get("stream_pieces", "0")) == CHUNKS, "the reply lost a piece: %s" % got
    assert len(server.chunk_sent) == CHUNKS, server.chunk_sent
    assert got.get("stream_said") == "1", got
    assert server.released, \
        "the first piece reached the engine only after the server had sent the last: the filter held the reply"


REFUSED = [
    ("pull", "POST", "/api/pull"), ("push", "POST", "/api/push"), ("create", "POST", "/api/create"),
    ("delete", "DELETE", "/api/delete"), ("copy", "POST", "/api/copy"), ("version", "GET", "/api/version"),
    ("blobs", "POST", "/api/blobs/sha256:00"), ("root", "GET", "/"),
    ("get_chat", "GET", "/api/chat"), ("post_tags", "POST", "/api/tags"),
    ("slash", "POST", "/api/chat/"), ("prefix", "POST", "/api/chatx"), ("case", "POST", "/API/chat"),
]


# @scenario SC-ai-contain-p4d-refused
def test_a_path_that_is_not_inference_is_refused_and_never_reaches_the_server(tmp_path):
    import json
    got, server = _run(tmp_path, "refused", XWPE_STUB_REFUSED=json.dumps(REFUSED))
    for tag, method, target in REFUSED:
        status = got.get(tag)
        want = "405" if tag in ("get_chat", "post_tags") else "403"
        assert status == want, "%s %s was answered %s, not %s: %s" % (method, target, status, want, got)
    assert server.accepted == 0, "a refused request reached the model server: %s" % server.targets()
    trace = _trace(tmp_path)
    for path in ("/api/pull", "/api/push", "/api/create", "/api/delete", "/api/copy"):
        assert "ollama-filter refuse path=%s reason=not-allowed" % path in trace, trace
    assert "ollama-filter refuse path=/api/chat reason=method" in trace, trace


TRICKS = [
    ("dotdot", "POST /api/../api/pull HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("dotdot_tail", "POST /api/chat/../pull HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("encoded_dots", "POST /api/%2e%2e/api/pull HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("encoded_slash", "POST /api%2Fpull HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("encoded_chat", "POST /api/%63hat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("double_slash", "POST //api/chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("backslash", "POST /api\\chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("semicolon", "POST /api/chat;/../pull HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("absolute", "POST http://127.0.0.1:PORT/api/chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("absolute_other", "POST http://evil.test/api/chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("host_other", "POST /api/chat HTTP/1.1\r\nHost: evil.test\r\nContent-Length: 57\r\n\r\n"),
    ("host_port", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:11434\r\nContent-Length: 57\r\n\r\n"),
    ("host_none", "POST /api/chat HTTP/1.1\r\nContent-Length: 57\r\n\r\n"),
    ("host_twice", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nHost: evil.test\r\nContent-Length: 57\r\n\r\n"),
    ("length_twice", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\nContent-Length: 2\r\n\r\n"),
    ("folded", "POST /api/chat HTTP/1.1\r\nHost: 127.0.0.1:PORT\r\n Content-Length: 57\r\n\r\n"),
    ("http10", "POST /api/chat HTTP/1.0\r\nHost: 127.0.0.1:PORT\r\nContent-Length: 57\r\n\r\n"),
    ("connect", "CONNECT evil.test:443 HTTP/1.1\r\nHost: evil.test:443\r\n\r\n"),
]


# @scenario SC-ai-contain-p4d-tricks
def test_a_path_written_to_look_like_an_allowed_one_is_refused(tmp_path):
    import json
    got, server = _run(tmp_path, "tricks", XWPE_STUB_RAW=json.dumps(TRICKS))
    for tag, _ in TRICKS:
        assert got.get(tag) in ("400", "403", "405"), "%s was answered %s: %s" % (tag, got.get(tag), got)
    for tag in ("dotdot", "dotdot_tail", "encoded_dots", "encoded_slash", "encoded_chat", "double_slash",
                "backslash", "semicolon", "absolute", "absolute_other", "host_other", "host_port", "host_twice"):
        assert got.get(tag) == "403", "%s was answered %s, not 403: %s" % (tag, got.get(tag), got)
    assert server.accepted == 0, "a refused request reached the model server: %s" % server.targets()
    trace = _trace(tmp_path)
    for reason in ("path-trick", "absolute-uri", "host-header"):
        assert "reason=%s" % reason in trace, trace


# @scenario SC-ai-contain-p4d-endpoint
@pytest.mark.parametrize("endpoint", ["http://192.0.2.7:11434", "http://example.invalid:11434", "https://127.0.0.1:11434"])
def test_an_endpoint_that_is_not_local_plain_http_is_refused_with_a_reason(tmp_path, endpoint):
    server = ModelServer()
    try:
        got = _ask_once(tmp_path, "endpoint", server, XWPE_AI_ENDPOINT=endpoint)
    finally:
        server.close()
    assert got.get("status") == "403", "a request for an endpoint that is not local was served: %s" % got
    assert server.accepted == 0
    assert "ollama-filter refuse path=/api/chat reason=endpoint-not-local" in _trace(tmp_path)


# @scenario SC-ai-contain-p4d-size
def test_a_body_past_the_bound_or_of_no_known_length_is_refused(tmp_path):
    got, server = _run(tmp_path, "big", XWPE_STUB_BIG=str(16 * 1024 * 1024 + 1))
    assert got.get("big") == "413", "a body past the bound was not refused: %s" % got
    assert got.get("chunked") == "411", "a chunked body was not refused: %s" % got
    assert got.get("nolength") == "411", "a post without a length was not refused: %s" % got
    assert server.accepted == 0
    trace = _trace(tmp_path)
    assert "reason=too-large" in trace and "reason=length" in trace, trace


# @scenario SC-ai-contain-p4d-pipeline
def test_a_second_request_on_the_same_connection_is_never_forwarded(tmp_path):
    got, server = _run(tmp_path, "pipeline")
    assert got.get("first") == "200", got
    assert server.targets() == [("POST", "/api/chat")], server.targets()
    assert b"/api/pull" not in server.raw, "a pipelined second request reached the model server"


# @scenario SC-ai-contain-p4d-pipeline-late
def test_a_request_sent_after_the_first_answer_is_never_forwarded(tmp_path):
    got, server = _run(tmp_path, "pipeline_late")
    assert got.get("first") == "200", got
    assert server.targets() == [("POST", "/api/chat")], server.targets()
    assert b"/api/pull" not in server.raw, "a second request on the same connection reached the model server"


# @scenario SC-ai-contain-p4d-dribble
def test_a_request_sent_a_byte_at_a_time_cannot_hold_the_editor(tmp_path):
    """A client that dribbles its request is closed by the filter's own limit, and a
    request that arrives meanwhile is served: the editor's loop is never held."""
    got, server = _run(tmp_path, "slowloris",
                       **gui_owner.product_env("XWPE_AI_EGRESS_TEST_SETUP_MS", SETUP_MS))
    assert got.get("second_status") == "200" and '"path":"/api/chat"' in got.get("second_body", ""), \
        "a request that came while another was being dribbled was not served: %s" % got
    assert got.get("dribble_closed") == "1", "the dribbled request was not closed by the filter: %s" % got
    order = list(got)
    assert order.index("second_status") < order.index("dribble_closed"), \
        "the second request was served only after the dribbled one was closed: %s" % order
    assert server.targets() == [("POST", "/api/chat")], "the dribbled request reached the server: %s" % server.targets()
