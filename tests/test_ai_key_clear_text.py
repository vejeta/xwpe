"""An API key crosses plain http:// only to this machine or a private network.

Local model servers started with --api-key live on 127.x or a LAN address, so
there the key is sent as before.  To any other host over http:// the request is
not made: the pane says the key goes only over https:// to that host and how
to fix it.  http:// without a key is still allowed everywhere.

The real OpenAI-style backend is used.  The allowed row points it at a stub
server on 127.0.0.1 that records the request headers.  The refused rows point
it at a name that never resolves (".invalid" is reserved), so a refusal that
shows the key line, and not a name-lookup or connect error, proves no
connection was tried; no real network is involved.
"""
import json
import os
import re
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

from build_config import requires
from wpe_driver import WpeSession, wait_until

pytestmark = requires("enable-ai")

KEY = "sk-stub-KEY-0123456789"
NO_SUCH_HOST = "xwpe-no-such-host.invalid"
REFUSAL = "goes only over https://"
SEEN_WAIT_S = 6


def _recording_server():
    """/v1/models lists one model; every request's Authorization header is kept."""
    seen = []

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _note(self):
            seen.append((self.command, self.path,
                         self.headers.get("Authorization")))

        def do_GET(self):
            self._note()
            b = json.dumps({"object": "list", "data": [{"id": "m"}]}).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_POST(self):
            self._note()
            self.rfile.read(int(self.headers.get("Content-Length", 0)))
            b = json.dumps({"error": {"message": "stub: no answer"}}).encode()
            self.send_response(404)
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1], seen


def _screen_text(s):
    """The screen as one line of words, so a sentence wrapped over rows reads whole."""
    return re.sub(r"\s+", " ", "\n".join(s.display(drain=0)))


def _box_text(rows, titles):
    """The words inside the first box titled one of @titles, its rows joined
    as one line, so a sentence wrapped over the box's rows reads whole
    without its frame."""
    found = [(i, r.index(" %s " % t)) for i, r in enumerate(rows)
             for t in titles if (" %s " % t) in r]
    if not found:
        return ""
    top, at = found[0]
    left = rows[top].rfind("l", 0, at)
    right = rows[top].find("k", at)
    inside = []
    for r in rows[top + 1:]:
        if r[left:left + 1] == "m":
            break
        inside.append(r[left + 1:right])
    return re.sub(r"\s+", " ", " ".join(inside)).strip()


def _ask(tmp_path, endpoint, key, done):
    """Ask one question with the OpenAI-style backend and wait until done(text)
    holds for the screen; return the screen text."""
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : %s\n"
                 "AIModel : m\nAIPolicy : ask\n" % endpoint)
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": key}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env, filename="t.c") as s:
        s.key("\033a", delay=0.6)
        s.key("a", delay=0.8)
        for ch in "hello":
            s.key(ch, delay=0.02)
        s.key("\r", delay=0.5)
        reached = wait_until(s, lambda: done(_screen_text(s)), tmo=SEEN_WAIT_S)
        text = _screen_text(s)
        assert reached, "the awaited state never came:\n" + text
        return text


# @scenario SC-ai-chat-73
def test_key_is_sent_over_http_to_this_machine(tmp_path):
    srv, port, seen = _recording_server()
    try:
        disp = _ask(tmp_path, "http://127.0.0.1:%d/v1" % port, KEY,
                    lambda text: any(m == "POST" for m, _p, _a in seen))
    finally:
        srv.shutdown()
    assert ("POST", "/v1/chat/completions", "Bearer " + KEY) in seen, \
        "the key did not reach the local server: %r\n%s" % (seen, disp)
    assert REFUSAL not in disp, "a local server was refused the key:\n" + disp


# @scenario SC-ai-chat-74
def test_key_is_refused_over_http_to_a_public_name(tmp_path):
    disp = _ask(tmp_path, "http://%s/v1" % NO_SUCH_HOST, KEY,
                lambda text: REFUSAL in text)
    assert REFUSAL in disp and NO_SUCH_HOST in disp, \
        "no line saying the key goes only over https://:\n" + disp
    assert "Use an https:// endpoint" in disp, "the fix is not named:\n" + disp
    assert "cannot connect" not in disp and "resolve" not in disp, \
        "a connection was tried before the key was refused:\n" + disp
    assert KEY not in disp, "the key itself is on the screen:\n" + disp


# @scenario SC-ai-chat-75
def test_http_to_a_public_name_without_a_key_is_still_tried(tmp_path):
    disp = _ask(tmp_path, "http://%s/v1" % NO_SUCH_HOST, "",
                lambda text: "cannot connect" in text or "resolve" in text)
    assert REFUSAL not in disp, "a request without a key was refused:\n" + disp
    assert "cannot connect" in disp or "resolve" in disp, \
        "no connection was tried for a request without a key:\n" + disp


# @scenario SC-ai-chat-76
def test_model_list_with_a_key_typed_in_the_dialog_is_refused_over_http(tmp_path):
    """Alt-M in Options > AI lists models with the key just typed (Alt-K)
    before it is saved; to a public http:// host that list is not asked."""
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : http://%s/v1\n"
                 "AIPolicy : ask\n" % NO_SUCH_HOST)
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)                 # Options > AI
        s.key("\033k", delay=0.5)             # Alt-K -> API key field
        for ch in KEY:
            s.key(ch, delay=0.02)
        s.key("\033m", delay=0.8)             # Alt-M -> list the models
        reached = wait_until(s, lambda: REFUSAL in _screen_text(s)
                             or "resolve" in _screen_text(s), tmo=SEEN_WAIT_S)
        disp = _screen_text(s)
        rows = s.display(drain=0)
    assert reached, "the model list said nothing:\n" + disp
    assert REFUSAL in disp, \
        "the model list was asked of a public http:// host with the key:\n" + disp
    assert "resolve" not in disp, \
        "a connection was tried before the key was refused:\n" + disp
    box = _box_text(rows, ("Message", "Error"))
    assert REFUSAL in box, "no box over the dialog says why:\n" + "\n".join(rows)
    assert "remove the API key for a server that needs none" in box, \
        "the box cut the line before the fix it names:\n" + "\n".join(rows)
