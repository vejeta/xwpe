"""An engine reaches its provider only through the editor's proxy.

The Claude CLI backend (and the hosted engine) runs in a network of its own:
the one thing it can reach is a port on its own loopback that the editor
forwards to a proxy it runs on its own event loop.  The proxy tunnels only
`CONNECT <listed host>:443` that carries the session's credential, and it never
connects to an address that is not public.  Every other route inside the
sandbox is a blackhole, so a program that ignores the proxy variables has no
way out.

Each row runs the editor with a stand-in `claude` (a program that tries one
thing and writes down what happened), a listener of the test's own on the
machine's loopback, and the proxy's test seam that sends the one listed name
`api.anthropic.com` to that listener (the seam is read from the environment
only, and the report names it).  Nothing leaves the machine.  On a tree whose
engine is not held the stand-in has no proxy to talk to and reaches the
listener directly, so each row is red there.

The proxy's judgement of addresses and the list is covered by the proxy's own
unit (tests/test_ai_egress.c) and, through the editor's start, by
tests/test_ai_contain.c: the only listed name here is the provider's, so a
name that resolves to a private address needs the user's own list.
"""
import os
import socket
import tempfile
import threading

import gui_owner
import pytest
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces", "fact:open-network")]

SEED = "int main(void){return 0;}\n"
PROVIDER = "api.anthropic.com"
REPLY = "pong"
LIMIT_S = 25
SHORT_MS = 800            # the seam's idle limit: the real one is two minutes
SETUP_MS = 2500           # the seam's request limit: the real one is fifteen seconds
CRED_HEX = 32


class Listener:
    """A TCP listener of the test's own on the machine's loopback: it counts
    the connections it takes, keeps what each sent, and answers `ping`."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self.accepted = 0
        self.received = b""
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            self.accepted += 1
            threading.Thread(target=self._talk, args=(conn,), daemon=True).start()

    def _talk(self, conn):
        try:
            while True:
                data = conn.recv(256)
                if not data:
                    return
                self.received += data
                if b"ping" in data:
                    conn.sendall((REPLY + "\n").encode())
        except OSError:
            return

    def close(self):
        self.sock.close()


# The stand-in engine.  It reads its prompt, tries the one thing its case
# names, writes what happened as `name=value` lines in the file the test
# gives it, and answers like `claude -p --output-format json`.
STUB = r'''#!/usr/bin/python3
import base64
import errno
import os
import re
import socket
import sys
import threading
from urllib.parse import urlsplit

OUT = os.environ["XWPE_STUB_OUT"]
CASE = os.environ.get("XWPE_STUB_CASE", "tunnel")
LISTENER = int(os.environ["XWPE_STUB_LISTENER"])
PROVIDER = "api.anthropic.com"
LOCK = threading.Lock()


def log(**kv):
    with LOCK, open(OUT, "a") as f:
        for k, v in kv.items():
            f.write("%s=%s\n" % (k, v))


def proxy_address():
    u = urlsplit(os.environ.get("HTTPS_PROXY", ""))
    return u.hostname, u.port, u.password or ""


def read_status(sock):
    """The status code of the proxy's answer, 0 when it closed with none.  Read to the blank line and not
    past it: under load the host's first words can come in the same piece."""
    head = b""
    while b"\r\n\r\n" not in head:
        try:
            chunk = sock.recv(1)
        except OSError:
            return 0
        if not chunk:
            break
        head += chunk
    m = re.match(rb"HTTP/1\.\d (\d+)", head)
    return int(m.group(1)) if m else 0


def via_proxy(target, credential=True, line=None):
    host, port, password = proxy_address()
    if not host:
        log(no_proxy=1)
        return None, 0
    sock = socket.create_connection((host, port), timeout=15)
    auth = ""
    if credential:
        auth = "Proxy-Authorization: Basic %s\r\n" % base64.b64encode(("x:" + password).encode()).decode()
    first = line if line is not None else "CONNECT %s HTTP/1.1\r\nHost: %s\r\n" % (target, target)
    sock.sendall((first + auth + "\r\n").encode())
    return sock, read_status(sock)


def direct(host, port):
    try:
        socket.create_connection((host, port), timeout=4).close()
        return "ok"
    except OSError as e:
        return "fail"


def direct_why(host, port):
    """How a direct connect ended: `ok`, or `fail:<errno name>` (`none` for a connect that timed out)."""
    try:
        socket.create_connection((host, port), timeout=4).close()
        return "ok"
    except OSError as e:
        return "fail:%s" % errno.errorcode.get(e.errno, "none")


def case_sockets():
    """Try to connect to each listening AF_UNIX socket the test made."""
    for i, path in enumerate(os.environ["XWPE_STUB_SOCKETS"].split(",")):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(4)
        try:
            s.connect(path)
            log(**{"socket%d" % i: "ok"})
        except OSError as e:
            log(**{"socket%d" % i: "fail:%s" % errno.errorcode.get(e.errno, "none")})
        s.close()


def tunnel_and_ping(tag):
    sock, status = via_proxy(PROVIDER + ":443")
    log(**{tag + "_status": status})
    if status == 200:
        sock.sendall(b"ping\n")
        log(**{tag + "_reply": sock.recv(64).decode().strip()})
    return sock


def case_tunnel():
    tunnel_and_ping("tunnel")
    log(direct_listener=direct("127.0.0.1", LISTENER), direct_external=direct_why("198.51.100.7", 443),
        quiet=os.environ.get("CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC"))
    host, port, password = proxy_address()
    log(proxy_host=host, cred_hex=int(bool(re.fullmatch(r"[0-9a-f]{32}", password))),
        http_same=int(os.environ.get("HTTP_PROXY") == os.environ.get("HTTPS_PROXY")),
        lower_same=int(os.environ.get("https_proxy") == os.environ.get("HTTPS_PROXY")),
        no_proxy=repr(os.environ.get("NO_PROXY")), all_proxy=repr(os.environ.get("ALL_PROXY")))


def case_status(target, credential=True):
    sock, status = via_proxy(target, credential)
    log(status=status)


def case_unlisted():
    """Hosts the built-in list does not name: an arbitrary one, the connectors' host and a telemetry host."""
    for tag, target in (("evil", "evil.test:443"), ("connectors", "mcp-proxy.anthropic.com:443"),
                        ("telemetry", "http-intake.logs.us5.datadoghq.com:443")):
        sock, status = via_proxy(target)
        log(**{tag: status})


def case_targets():
    """One CONNECT to each host:port of XWPE_STUB_TARGETS; the status of each, and the
    answer of one that was let through."""
    for i, target in enumerate(os.environ["XWPE_STUB_TARGETS"].split(",")):
        sock, status = via_proxy(target)
        log(**{"target%d" % i: status})
        if status == 200:
            sock.sendall(b"ping\n")
            log(**{"reply%d" % i: sock.recv(64).decode().strip()})
    log(direct_listener=direct("127.0.0.1", LISTENER))


def case_idle():
    sock, status = via_proxy(PROVIDER + ":443")
    log(status=status)
    sock.settimeout(60)             # the row's own wait ends the run long before this
    try:
        data = sock.recv(64)
    except OSError:
        data = b""
    log(idle_closed=1, got=len(data))


def case_malformed():
    for tag, raw in (("garbage", "FOO BAR\r\n"), ("no_target", "CONNECT HTTP/1.1\r\n"),
                     ("space_host", "CONNECT a b:443 HTTP/1.1\r\n"),
                     ("oversize", "CONNECT %s:443 HTTP/1.1\r\nX: %s\r\n" % (PROVIDER, "a" * 6000))):
        sock, status = via_proxy(None, True, line=raw)
        log(**{tag: status})


DRIBBLE_MAX = 600       # bytes; each waits at most 0.2 s for an answer, so a proxy that never closes ends this


def dribble(started):
    """A request sent one byte at a time: the proxy must close it by its own limit."""
    host, port, password = proxy_address()
    sock = socket.create_connection((host, port), timeout=15)
    request = ("CONNECT %s:443 HTTP/1.1\r\nHost: x\r\n" % PROVIDER).encode()
    sock.settimeout(0.2)
    closed = 0
    try:
        for sent in range(DRIBBLE_MAX):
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
    started.wait()                      # the first request is being dribbled: now the second comes
    tunnel_and_ping("second")           # served while the first is still open: its line comes first
    t.join()


def case_env():
    log(https=repr(os.environ.get("HTTPS_PROXY")), http=repr(os.environ.get("HTTP_PROXY")),
        direct_listener=direct("127.0.0.1", LISTENER))


CASES = {
    "tunnel": case_tunnel,
    "nocred": lambda: case_status(PROVIDER + ":443", False),
    "unlisted": case_unlisted,
    "targets": case_targets,
    "port": lambda: case_status(PROVIDER + ":8443"),
    "idle": case_idle,
    "malformed": case_malformed,
    "slowloris": case_slowloris,
    "env": case_env,
    "sockets": case_sockets,
}

def failed(kind, value, trace):
    log(error=repr(value))


sys.excepthook = failed
log(started=1)
log(fd0=os.readlink("/proc/self/fd/0"), fd1=os.readlink("/proc/self/fd/1"))
log(stdin_bytes=len(sys.stdin.read()))     # the prompt the editor wrote must arrive
CASES[CASE]()
log(done=1)
print('{"type":"result","subtype":"success","is_error":false,"result":"engine ran"}')
'''


def _stub_session_env(tmp_path, case, listener, seam_host=PROVIDER, **extra):
    """The editor's environment for one row: the claude backend, the stand-in
    on PATH, the seam that sends @seam_host (the provider's name unless a row
    names its own) to the listener."""
    bindir = tmp_path / "bin"
    bindir.mkdir(exist_ok=True)
    stub = bindir / "claude"
    stub.write_text(STUB)
    stub.chmod(0o755)
    env = {
        "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default",
        "XWPE_AI_WEB": "0",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
        "XWPE_UI_TRACE": str(tmp_path / "ui.trace"),
        "PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
        "XWPE_AI_CONTAIN_PATH_ALLOW": str(bindir),
        "XWPE_AI_CONTAIN_PASS_ENV": "XWPE_STUB_",
        "XWPE_STUB_CASE": case,
        "XWPE_STUB_OUT": str(tmp_path / "stub.out"),
        "XWPE_STUB_LISTENER": str(listener.port),
        "XWPE_AI_EGRESS_TEST_UPSTREAM": "%s=127.0.0.1:%d" % (seam_host, listener.port),
        "ALL_PROXY": "http://evil.invalid:9",      # the user's own proxy: not reachable in the sandbox
    }
    env.update(extra)
    return env


def _read(path):
    return path.read_text() if path.exists() else ""


def _results(tmp_path):
    """What the stand-in wrote: {name: value}."""
    found = {}
    for line in _read(tmp_path / "stub.out").splitlines():
        if "=" in line:
            name, value = line.split("=", 1)
            found[name] = value
    return found


def _ask_once(tmp_path, case, listener, settle=0.0, workdir=None, seam_host=PROVIDER, **extra):
    """Run one chat turn whose engine is the stand-in of @case; what it wrote.
    @workdir is the folder the editor starts in (the scratch folder unless a row
    names one)."""
    env = _stub_session_env(tmp_path, case, listener, seam_host=seam_host, **extra)
    out = tmp_path / "stub.out"
    with WpeSession(str(workdir or tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("a")
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: "done=1" in _read(out), LIMIT_S, what="the stand-in engine's end")
        s._drain(settle)
    assert ended, "the stand-in engine never finished:\n%s\n%s" % (
        _read(out), _read(tmp_path / "ui.trace"))
    return _results(tmp_path)


def _trace(tmp_path):
    return _read(tmp_path / "ui.trace")


# @scenario SC-ai-contain-p4b-tunnel
def test_the_engine_reaches_its_provider_only_through_the_proxy(tmp_path):
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "tunnel", listener)
    finally:
        listener.close()
    assert int(got.get("stdin_bytes", "0")) > 0, "the prompt the editor wrote never reached the engine: %s" % got
    assert got.get("no_proxy") != "1", "the engine was given no proxy to go through"
    assert got.get("tunnel_status") == "200", "the proxy did not open the tunnel: %s" % got
    assert got.get("tunnel_reply") == REPLY, "the provider's answer did not come back: %s" % got
    assert listener.received == b"ping\n", "the listener got %r" % listener.received
    assert listener.accepted == 1, "the listener took a connection that did not come through the proxy"
    assert got.get("direct_listener") == "fail", "the engine reached the listener without the proxy"
    # The default route is a prohibit route, so an outside address is refused at once, with "Permission
    # denied"; a route that only never answers would make this a timeout, which says nothing of whether
    # the way out is closed.
    assert got.get("direct_external") == "fail:EACCES", \
        "an outside address was not refused by the route (a timeout is `fail:none`): %s" % got.get("direct_external")
    assert got.get("quiet") == "1", "the engine was not asked to make no non-essential calls: %s" % got
    assert "egress allow host=%s port=443" % PROVIDER in _trace(tmp_path)


# @scenario SC-ai-contain-p4b-env
def test_the_engine_is_told_the_proxy_and_the_session_credential(tmp_path):
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "tunnel", listener)
    finally:
        listener.close()
    assert got.get("proxy_host") == "127.0.0.1", got
    assert got.get("cred_hex") == "1", "the proxy address has no %d-character credential: %s" % (CRED_HEX, got)
    assert got.get("http_same") == "1" and got.get("lower_same") == "1", \
        "the proxy variables do not agree: %s" % got
    assert got.get("no_proxy") == "''", "NO_PROXY is not empty: a name could go around the proxy: %s" % got
    assert got.get("all_proxy") == "None", \
        "the user's own proxy was kept inside the sandbox, where it is not reachable: %s" % got


# @scenario SC-ai-contain-p4b-407
def test_a_request_without_the_credential_is_answered_407_and_goes_nowhere(tmp_path):
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "nocred", listener)
    finally:
        listener.close()
    assert got.get("status") == "407", "a request with no credential was not refused with 407: %s" % got
    assert listener.accepted == 0, "a request with no credential reached the listener"
    assert "egress refuse" in _trace(tmp_path) and "reason=no-credential" in _trace(tmp_path)


# @scenario SC-ai-contain-p4b-unlisted
def test_a_host_the_list_does_not_name_is_refused(tmp_path):
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "unlisted", listener)
    finally:
        listener.close()
    for tag in ("evil", "connectors", "telemetry"):
        assert got.get(tag) == "403", "an unlisted host (%s) was not refused: %s" % (tag, got)
    assert listener.accepted == 0
    trace = _trace(tmp_path)
    for host in ("evil.test", "mcp-proxy.anthropic.com", "http-intake.logs.us5.datadoghq.com"):
        assert "egress refuse host=%s port=443 reason=not-listed" % host in trace


# @scenario SC-ai-contain-p4b-port
def test_a_port_other_than_443_is_refused(tmp_path):
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "port", listener)
    finally:
        listener.close()
    assert got.get("status") == "403", "port 8443 was not refused: %s" % got
    assert listener.accepted == 0, "a tunnel to another port reached the listener"
    assert "reason=port" in _trace(tmp_path)


# @scenario SC-ai-contain-p4b-idle
def test_a_tunnel_that_goes_quiet_is_closed_by_the_idle_limit(tmp_path):
    listener = Listener()
    try:
        # The real limit is two minutes, longer than the row waits for the engine to end: the tunnel
        # being closed in time is the proof that the limit is the shortened one.
        got = _ask_once(tmp_path, "idle", listener,
                        **gui_owner.product_env("XWPE_AI_EGRESS_TEST_IDLE_MS", SHORT_MS))
    finally:
        listener.close()
    assert got.get("status") == "200", got
    assert got.get("idle_closed") == "1" and got.get("got") == "0", \
        "the quiet tunnel was not closed by the proxy: %s" % got


# @scenario SC-ai-contain-p4b-malformed
def test_a_request_that_is_not_one_is_answered_400_at_once(tmp_path):
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "malformed", listener)
    finally:
        listener.close()
    for tag in ("garbage", "no_target", "space_host"):
        assert got.get(tag) == "400", "%s was not answered 400: %s" % (tag, got)
    # A header block past the proxy's limit is answered 400, or the connection is reset when the
    # client's unread bytes make the close a reset: either way it is never served.  That the answers
    # come at once is the row's wait: the engine ends within its limit, the proxy's own is fifteen seconds.
    assert got.get("oversize") in ("400", "0"), "the oversize request was served: %s" % got
    assert listener.accepted == 0, "a malformed request reached the listener"


# @scenario SC-ai-contain-p4b-dribble
def test_a_request_sent_a_byte_at_a_time_cannot_hold_the_proxy(tmp_path):
    """A client that dribbles its request is closed by the proxy's own limit, and a
    request that arrives meanwhile is served: the editor's loop is never held."""
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "slowloris", listener,
                        **gui_owner.product_env("XWPE_AI_EGRESS_TEST_SETUP_MS", SETUP_MS))
    finally:
        listener.close()
    assert got.get("second_status") == "200" and got.get("second_reply") == REPLY, \
        "a request that came while another was being dribbled was not served: %s" % got
    assert got.get("dribble_closed") == "1", "the dribbled request was not closed by the proxy: %s" % got
    order = list(got)       # the stand-in wrote its lines in the order things happened
    assert order.index("second_reply") < order.index("dribble_closed"), \
        "the second request was served only after the dribbled one was closed: %s" % order


# @scenario SC-ai-contain-p4b-web
def test_while_the_web_switch_is_on_the_engine_has_the_open_network_and_no_proxy(tmp_path):
    """The engine's own WebFetch needs the web, so the switch gives it the open
    network (the machine and its LAN still blackholed); no proxy is named."""
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "env", listener, XWPE_AI_WEB="1")
    finally:
        listener.close()
    assert got.get("https") == "None", "the engine was told a proxy it does not go through: %s" % got
    assert got.get("direct_listener") == "fail", "the engine reached the machine's loopback: %s" % got
    assert listener.accepted == 0


def _notice_shown(tmp_path, web):
    """The text of the screen after one chat turn of the stand-in engine, the web switch @web."""
    listener = Listener()
    env = _stub_session_env(tmp_path, "env", listener, XWPE_AI_WEB=web)
    out = tmp_path / "stub.out"
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            s.key(ALT.AI); s.key("a")
            s.key("look something up"); s.key("\r", delay=1.0)
            assert wait_until(s, lambda: "done=1" in _read(out), LIMIT_S, what="the stand-in engine's end")
            s._drain(1.0)
            return " ".join("\n".join(s.display()).split())
    finally:
        listener.close()


# @scenario SC-ai-contain-p4b-web
def test_the_pane_says_the_network_the_engine_was_started_with(tmp_path):
    """The sentence of the pane about the engine's network is the one of the profile its start uses: the proxy
    with the web switch off, the open network (no proxy, so no egress line) with it on."""
    (tmp_path / "off").mkdir()
    (tmp_path / "on").mkdir()
    off = _notice_shown(tmp_path / "off", "0")
    on = _notice_shown(tmp_path / "on", "1")
    assert "through the editor's proxy" in off, "web off: the pane does not say the proxy:\n" + off
    assert "web switch is on" in on and "through the editor's proxy" not in on, \
        "web on: the pane says the proxy, and the start gives the open network:\n" + on


def _listening_socket(folder):
    """A listening AF_UNIX socket in @folder; the socket, which keeps it open."""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.bind(os.path.join(folder, "s"))
    s.listen(4)
    return s


# @scenario SC-ai-contain-p4b-sockets
def test_the_engine_cannot_reach_a_socket_under_tmp_or_the_runtime_folder(tmp_path):
    """A program of the engine that connects to a socket of the host (the session bus, the user's
    systemd, an X server) can start anything outside the sandbox.  /run, /tmp and /var/tmp are
    empty folders of its own.  (A runtime folder outside /run is hidden by a mask, which the unit
    test of the wrapper's vector covers: the suite's owner does not let a row name its own.)"""
    runtime_root = "/run/user/%d" % os.getuid()
    if not os.path.isdir(runtime_root):
        pytest.skip("this host has no %s to put a runtime folder in" % runtime_root)
    # /var/tmp is emptied like /tmp (one list in the owner); a folder of /tmp itself would be left behind
    # by a run that must not remove anything there.
    listener = Listener()
    sockets = []
    try:
        with tempfile.TemporaryDirectory(dir="/var/tmp") as under_tmp, \
                tempfile.TemporaryDirectory(dir=runtime_root) as under_run:
            folders = [under_tmp, under_run]
            sockets = [_listening_socket(f) for f in folders]
            got = _ask_once(tmp_path, "sockets", listener,
                            XWPE_STUB_SOCKETS=",".join(os.path.join(f, "s") for f in folders))
    finally:
        for s in sockets:
            s.close()
        listener.close()
    assert got.get("socket0", "").startswith("fail"), "a socket under /var/tmp was reachable: %s" % got
    assert got.get("socket1", "").startswith("fail"), "a socket in the runtime folder was reachable: %s" % got


# @scenario SC-ai-contain-p4b-nopasta
def test_where_no_network_of_its_own_can_be_made_the_engine_runs_as_before(tmp_path):
    """With no way to give the engine a network of its own, it is not left with
    none: it runs as it did, with no proxy named, and the report says so."""
    listener = Listener()
    try:
        got = _ask_once(tmp_path, "env", listener, XWPE_AI_CONTAIN_FORCE="no-pasta")
    finally:
        listener.close()
    assert got.get("https") == "None", got
    assert got.get("direct_listener") == "ok", \
        "the engine could not reach the listener, so it had no network at all: %s" % got
