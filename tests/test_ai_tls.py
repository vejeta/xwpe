"""Cloud-backend TLS transport, tested against a local HTTPS server.

The OpenAI/Claude backends talk HTTPS and verify the server certificate against
the system trust store plus the hostname (SSL_set1_host).  There is no insecure
bypass, so this test exercises the REAL path: a self-signed "localhost"
certificate is generated, a tiny TLS server streams an OpenAI-style SSE reply,
and xwpe is pointed at it with SSL_CERT_FILE set to that certificate so
verification legitimately succeeds.  A marker token in the reply proves the TLS
handshake, the request, and the SSE framer all work end to end -- no cloud
account, key, or network required.

Skips when the binary was built without TLS (--enable-ai-tls) or openssl is not
available to mint the certificate.
"""
import os
import ssl
import socket
import subprocess
import threading
import pytest
import gui_owner
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT,wait_screen

MARKER = "TLS_MARKER_OK"
SSE_BODY = (
    'data: {"choices":[{"delta":{"content":"%s"}}]}\n\n'
    'data: {"choices":[{"finish_reason":"stop","delta":{}}]}\n\n'
    'data: [DONE]\n\n'
) % MARKER


pytestmark = [
    requires("enable-ai-tls"),
    needs("openssl"),
]


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        if length:
            self.rfile.read(length)
        body = SSE_BODY.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


def _make_cert(dir_):
    cert = os.path.join(dir_, "cert.pem")
    key = os.path.join(dir_, "key.pem")
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
         "-keyout", key, "-out", cert, "-days", "1",
         "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return cert, key


def _serve(cert, key):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    httpd = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    return httpd, httpd.socket.getsockname()[1]


# Seconds the reply gets, on an idle machine, to render (or, for the
# untrusted certificate, to stay away).
REPLY_WAIT_S = 12


def _run(tmp_path, port, trust_cert, expect_reply):
    trace = tmp_path / "ai.trace"
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "openai",
        "XWPE_AI_ENDPOINT": "https://localhost:%d" % port,
        "XWPE_AI_MODEL": "gpt-test",
        "XWPE_AI_TRACE": str(trace),
    }
    if trust_cert:
        env["SSL_CERT_FILE"] = trust_cert       # make the self-signed cert trusted
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        s.key("hello"); s.key("\r", delay=1.0)
        reply_shown = wait_screen(s, MARKER, REPLY_WAIT_S)
        assert reply_shown == expect_reply, \
            "the reply was %s but the row expects it %s:\n%s" % (
                "shown" if reply_shown else "not shown",
                "shown" if expect_reply else "withheld", "\n".join(s.display()))
        return "\n".join(s.display())


def test_openai_over_tls_trusted_cert_streams(tmp_path):
    # With the cert trusted, the handshake verifies and the SSE reply renders.
    cert, key = _make_cert(str(tmp_path))
    httpd, port = _serve(cert, key)
    try:
        disp = _run(tmp_path, port, trust_cert=cert, expect_reply=True)
    finally:
        httpd.shutdown()
    assert MARKER in disp, \
        "the TLS SSE reply did not render (transport/framer/verify):\n" + disp


# A server reached by its IP address, as a LAN model server often is: its
# certificate names the address (an IP SAN), signed by a throwaway CA the
# editor is given through its CA-file setting.  RFC 6066 forbids an address
# in the SNI extension, so the server records what SNI arrived.
CA_SUBJECT = "/CN=xwpe throwaway test CA"
OTHER_ADDRESS = "192.0.2.9"      # an address the server is never reached at


OPENSSL_TIMEOUT_S = 30


def _openssl(*args):
    gui_owner.run_tool(["openssl"] + list(args), OPENSSL_TIMEOUT_S, check=True)


def _make_ca(dir_):
    """A throwaway CA in @dir_: (certificate, key)."""
    cert = os.path.join(dir_, "ca.pem")
    key = os.path.join(dir_, "ca.key")
    _openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key,
             "-out", cert, "-days", "1", "-subj", CA_SUBJECT,
             "-addext", "basicConstraints=critical,CA:TRUE",
             "-addext", "keyUsage=critical,keyCertSign")
    return cert, key


def _make_ip_cert(dir_, ca, address):
    """A server certificate for the IP @address only, signed by @ca: (certificate, key)."""
    tag = address.replace(":", "_").replace(".", "_")
    cert = os.path.join(dir_, "ip-%s.pem" % tag)
    key = os.path.join(dir_, "ip-%s.key" % tag)
    _openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key,
             "-out", cert, "-days", "1", "-subj", "/CN=%s" % address,
             "-CA", ca[0], "-CAkey", ca[1],
             "-addext", "basicConstraints=critical,CA:FALSE",
             "-addext", "subjectAltName=IP:%s" % address)
    return cert, key


class _Server6(ThreadingHTTPServer):
    address_family = socket.AF_INET6


def _serve_recording_sni(cert, key, address):
    """The SSE server on @address; returns (server, port, the SNI names that arrived)."""
    names = []
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)

    def note(_sock, name, _ctx):
        names.append(name)

    ctx.sni_callback = note
    server_class = _Server6 if ":" in address else ThreadingHTTPServer
    httpd = server_class((address, 0), _Handler)
    httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    return httpd, httpd.socket.getsockname()[1], names


def _ask_by_address(tmp_path, address, port, ca_cert, expect_reply):
    """Ask the openai backend at https://ADDRESS:PORT with @ca_cert as its CA file."""
    host = "[%s]" % address if ":" in address else address
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "openai",
        "XWPE_AI_ENDPOINT": "https://%s:%d/v1" % (host, port),
        "XWPE_AI_MODEL": "gpt-test",
        "XWPE_AI_CAFILE": ca_cert,
    }
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.AI); s.key("a", delay=0.6)
        s.key("hello"); s.key("\r", delay=1.0)
        reply_shown = wait_screen(s, MARKER, REPLY_WAIT_S)
        disp = "\n".join(s.display())
    assert reply_shown == expect_reply, \
        "the reply from %s was %s but the row expects it %s:\n%s" % (
            host, "shown" if reply_shown else "not shown",
            "shown" if expect_reply else "withheld", disp)
    return disp


def _bind_or_skip(cert, key, address):
    try:
        return _serve_recording_sni(cert, key, address)
    except OSError:
        pytest.skip("%s cannot be bound here" % address)


# @scenario SC-ai-runtime-71
@pytest.mark.parametrize("address", ["127.0.0.1", "::1"])
def test_tls_to_an_ip_literal_verifies_the_address_and_sends_no_sni(tmp_path, address):
    # The certificate names the address the user typed, so the handshake
    # verifies and the reply streams; the client hello names no server,
    # since an address in SNI is a protocol error some servers refuse.
    ca = _make_ca(str(tmp_path))
    cert, key = _make_ip_cert(str(tmp_path), ca, address)
    httpd, port, names = _bind_or_skip(cert, key, address)
    try:
        _ask_by_address(tmp_path, address, port, ca[0], expect_reply=True)
    finally:
        httpd.shutdown()
    assert names and all(n is None for n in names), \
        "the client hello carried a server name for an IP address: %r" % names


# @scenario SC-ai-runtime-71
@pytest.mark.parametrize("address", ["127.0.0.1", "::1"])
def test_tls_to_an_ip_literal_refuses_a_certificate_for_another_address(tmp_path, address):
    # Same CA, but the certificate names another address: the editor must
    # refuse it, so a trusted CA does not vouch for every server it signed.
    ca = _make_ca(str(tmp_path))
    cert, key = _make_ip_cert(str(tmp_path), ca, OTHER_ADDRESS)
    httpd, port, _names = _bind_or_skip(cert, key, address)
    try:
        disp = _ask_by_address(tmp_path, address, port, ca[0], expect_reply=False)
    finally:
        httpd.shutdown()
    assert "TLS" in disp or "certificate" in disp, \
        "the refusal does not say the handshake failed:\n" + disp


def test_openai_over_tls_untrusted_cert_rejected(tmp_path):
    # The same server, but the cert is NOT trusted: verification must reject the
    # connection so nothing is exchanged.  Guards against the client silently
    # accepting any certificate (a MITM hole).
    cert, key = _make_cert(str(tmp_path))
    httpd, port = _serve(cert, key)
    try:
        disp = _run(tmp_path, port, trust_cert=None, expect_reply=False)
    finally:
        httpd.shutdown()
    assert MARKER not in disp, \
        "an UNTRUSTED certificate was accepted -- TLS verification is not enforced:\n" + disp
