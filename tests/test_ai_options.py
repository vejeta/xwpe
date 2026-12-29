"""Options -> AI: the AI settings dialog (enable + backend/model/policy radios).

The dialog is the config home the user chose.  It shows radios for the backend,
the backend's live model list and the permission policy -- each marking the
value in use -- plus an Enable checkbox.  Ok applies the choices to the session
(Save Options persists).  Uses claudecli so the model list is deterministic.
"""
import errno
import os
import re
import pytest
import gui_owner
from build_config import requires
from host_tools import needs
from wpe_driver import (WpeSession, ALT, wait_screen, wait_until, title_row,
                        pane_rows_drawn, pane_logical_lines, wait_sandbox_line,
                        FRAME_TOP_LEFT, FRAME_TOP_RIGHT, rows_without_a_side)

OPENSSL_TIMEOUT_S = 30


pytestmark = requires("enable-ai")

ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "claudecli",
    "XWPE_AI_MODEL": "sonnet",
    "XWPE_AI_POLICY": "ask",
}


# @scenario SC-ai-options-01
# @scenario SC-ai-options-04
# @scenario SC-ai-options-06
def test_ai_options_dialog_renders_current(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(ENV)) as s:
        s.key("\033o", delay=0.5)        # Options menu
        assert "AI" in "\n".join(s.display()), "no AI entry in Options"
        s.key("i", delay=0.6)            # AI -> dialog
        disp = "\n".join(s.display())
        s.key("\033", delay=0.3)
    # backend + policy are radios; the model is a button showing the current
    # choice (the full list lives in the scrollable picker behind it).  The
    # Model field spells out its Alt-M shortcut so the picker is discoverable.
    for want in ("AI settings", "Backend", "Model (Alt-M)", "Permission",
                 "Claude CLI", "Ollama", "sonnet"):
        assert want in disp, "AI dialog missing %r:\n%s" % (want, disp)
    # current backend is the marked radio
    assert "(*) Claude CLI" in disp.replace("  ", " ").replace(" (", " (") \
        or "(*)Claude CLI" in disp.replace(" ", "") \
        or any("(*)" in ln and "Claude CLI" in ln for ln in disp.splitlines()), \
        "current backend not pre-marked:\n" + disp


# @scenario SC-ai-options-19
# @scenario SC-ai-options-20
# @scenario SC-dialog-engine-18
def test_ai_options_model_picker_scrolls_and_selects(tmp_path):
    # Alt-M floats the scrollable model picker; Down + Enter selects a different
    # model and the settings dialog reopens -- centred on screen, with the new
    # model on the button.  claudecli's list is deterministic
    # (default/sonnet/opus/haiku), no network.
    trace = tmp_path / "ai.trace"
    env = dict(ENV); env["XWPE_AI_TRACE"] = str(trace)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        s.key("\033m", delay=0.8)        # Alt-M -> scrollable picker
        pick = "\n".join(s.display())
        assert "Model (" in pick and "available)" in pick, \
            "scrollable model picker did not open:\n" + pick
        assert "PgUp/PgDn" in pick, "picker is not the scrollable overlay:\n" + pick
        # the backend's models are listed -- claudecli's aliases are static, so
        # all four must be offered (they fit, so all show).
        for model in ("default", "sonnet", "opus", "haiku"):
            assert model in pick, "model %r not offered in the picker:\n%s" % (model, pick)
        # the picker floats OVER the settings dialog -- the dialog is NOT erased,
        # its content still frames the picker (Enable above, Connection + Cancel
        # below; "Permission" sits behind the centred picker, so is not a proxy).
        assert "Connection" in pick and "Cancel" in pick, \
            "the settings dialog was erased instead of drawn under the picker:\n" + pick
        s.key("\033[B", delay=0.3)       # Down: sonnet -> opus
        s.key("\r", delay=0.7)           # Enter -> select, dialog reopens
        back = s.display()
        s.key("\033", delay=0.4)         # leave the reopened dialog
    joined = "\n".join(back)
    txt = trace.read_text() if trace.exists() else ""
    assert "model set" in txt, "picking a model was not recorded:\n" + txt
    # the settings dialog is back (picker closed) with the new model on the
    # button, and it is centred on screen -- the "AI settings" title, the radios
    # and Ok/Cancel are all present, not squeezed into a pane.
    assert "AI settings" in joined and "Permission" in joined and "Cancel" in joined, \
        "the settings dialog did not reopen cleanly:\n" + joined
    assert "PgUp/PgDn" not in joined, "the picker did not close:\n" + joined
    assert any("opus" in ln for ln in back), \
        "the Model button did not show the newly picked model:\n" + joined
    # centred: the dialog's left border is indented well off column 0 (it is not
    # jammed into a corner or the bottom AI pane).
    title_row = next((ln for ln in back if "AI settings" in ln), "")
    assert title_row.index("AI settings") > 20, \
        "the dialog is not centred on screen:\n" + joined


OLLAMA_DEFAULT_PORT = 11434   # where the editor looks for Ollama when told no better


# @scenario SC-ai-options-21
def test_model_picker_follows_selected_backend_radio(tmp_path):
    # The exact reported bug: on Claude CLI, switch the Backend radio to another
    # backend, then Alt-M must list THAT backend's models -- not Claude's --
    # WITHOUT pressing Ok first.  The other backend is OpenAI-compatible pointed
    # at a local fake server (no Ollama, no network): its distinctive ids can
    # only come from the backend selected in the radio, and Claude CLI's static
    # aliases (sonnet/opus/haiku) must be absent.
    srv, port = _fake_openai_server(["radio-model-one", "radio-model-two"])
    try:
        home = str(tmp_path / "home")
        os.makedirs(os.path.join(home, ".config", "xwpe"))
        with open(os.path.join(home, ".config", "xwpe", "xwperc"), "w") as fh:
            fh.write("[Programming]\nAIBackend : 4\n"              # saved: Claude CLI
                     "AIEndpoint : http://127.0.0.1:%d\nAIPolicy : ask\n" % port)
        env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=env) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert any("(*) Claude CLI" in ln for ln in s.display()), \
                "the dialog did not open on the saved Claude CLI backend"
            s.key("\t", delay=0.35)          # Enable -> Backend group (on Claude CLI)
            s.key("\033[B", delay=0.35)      # down -> Ollama
            s.key("\033[B", delay=0.35)      # down -> OpenAI-compatible
            s.key(" ", delay=0.35)           # select OpenAI-compatible
            s.key("\033m", delay=1.3)        # Alt-M -> picker for the SELECTED backend
            pick = "\n".join(s.display())
    finally:
        srv.shutdown()
    # the OpenAI-compatible picker title names its endpoint ("Model (N) at <url>")
    assert "Model (" in pick and ("127.0.0.1:%d" % port) in pick, \
        "the picker did not open on the selected backend's endpoint:\n" + pick
    assert "radio-model-one" in pick and "radio-model-two" in pick, \
        "Alt-M did not list the selected backend's models:\n" + pick
    for claude_only in ("sonnet", "opus", "haiku"):
        assert claude_only not in pick, \
            "Alt-M still listed Claude's models after selecting OpenAI-compatible:\n" + pick


# @scenario SC-ai-options-16
def test_ollama_ignores_leftover_openai_endpoint(tmp_path):
    # Regression: the endpoint field is shared, so switching the Backend radio to
    # Ollama leaves an OpenAI base (e.g. Groq's https .../openai/v1) in it.  Ollama
    # serves /api/... at the host root, so that base would 404.  Alt-M must fall
    # back to the local Ollama server (and the picker title must name it).
    # The editor asks "localhost", which is ::1 before 127.0.0.1, so the row
    # takes both addresses of the default Ollama port with stand-ins of its
    # own; when something else already holds either, the row is skipped
    # without a single request to it.  A machine with no IPv6 has no ::1 to
    # hold, and only the IPv4 address is.
    stand_ins = []
    try:
        for host in ("127.0.0.1", "::1"):
            try:
                stand_ins.append(_fake_ollama_server(["stand-in-model"],
                                                     OLLAMA_DEFAULT_PORT, host)[0])
            except OSError as exc:
                if exc.errno == errno.EADDRINUSE:
                    pytest.skip("the default Ollama port is taken on %s: no request is sent to it" % host)
        _leftover_openai_endpoint_row(tmp_path)
    finally:
        for stand_in in stand_ins:
            stand_in.shutdown()
            stand_in.server_close()


def _leftover_openai_endpoint_row(tmp_path):
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\n"
                 "AIEndpoint : https://api.groq.com/openai/v1\nAIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\t", delay=0.35)          # Enable -> Backend group (lands on Claude CLI)
        s.key("\033[B", delay=0.35)      # down -> Ollama
        s.key(" ", delay=0.35)           # select Ollama
        s.key("\033m", delay=2.5)        # Alt-M -> picker (lists from the fixed endpoint)
        s.key("\033", delay=0.6)         # close the picker; the field now shows the fix
        disp = s.display()
    field = next((r for r in disp if "http://" in r or "https://" in r), "")
    assert "localhost:11434" in field, \
        "Ollama did not fall back to the local endpoint:\n" + "\n".join(disp)
    assert "api.groq.com" not in field, \
        "Ollama kept the leftover Groq endpoint:\n" + "\n".join(disp)


# @scenario SC-ai-options-23
def test_model_pick_keeps_other_fields(tmp_path):
    # Picking a model must not disturb other fields.  The in-place redraw after
    # the picker used to re-fire the focused field's accelerator and clear the
    # Enable checkbox; it must stay as the user left it.
    def enable(disp):
        return next((ln for ln in disp if "Enable AI" in ln), "")
    # No XWPE_AI_ENABLE override: the box shows the effective state, so with
    # the override on it would open [X] and Space would untick it.
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(ENV, XWPE_AI_ENABLE="")) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        s.key(" ", delay=0.4)            # toggle Enable (focused first)
        assert "[X]" in enable(s.display()), \
            "the Enable checkbox did not toggle on:\n" + "\n".join(s.display())
        s.key("\033m", delay=0.8)        # Alt-M -> picker (claudecli, static list)
        s.key("\033[B", delay=0.3)       # Down
        s.key("\r", delay=0.7)           # Enter -> pick, dialog repaints in place
        after = enable(s.display())
    assert "[X]" in after, \
        "picking a model cleared the Enable checkbox:\n" + after


# @scenario SC-ai-options-10
# @scenario SC-ai-options-48
def test_ai_options_ok_reads_radios(tmp_path):
    trace = tmp_path / "ai.trace"
    # No XWPE_AI_ENABLE override (see test_model_pick_keeps_other_fields):
    # the box opens [ ], Space ticks it, Ok traces enable=1.
    env = dict(ENV, XWPE_AI_ENABLE=""); env["XWPE_AI_TRACE"] = str(trace)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        s.key(" ", delay=0.3)            # toggle Enable (focused first)
        s.key("\033o", delay=0.6)        # Ok
        s._drain(0.4)
    txt = trace.read_text() if trace.exists() else ""
    line = next((l for l in txt.splitlines() if l.startswith("options backend=")), "")
    assert "backend=claudecli" in line and "model=sonnet" in line \
        and "policy=ask" in line and "enable=1" in line, \
        "AI dialog did not apply the settings:\n" + txt


# @scenario SC-ai-options-46
# @scenario SC-dialog-engine-22
# @scenario SC-dialog-engine-24
# @scenario SC-dialog-engine-25
def test_ai_options_keyboard_navigation(tmp_path):
    # Tab/arrows must move between the radio groups and Space must select -- the
    # widgets carry unique non-zero sw ids so e_opt_kst can focus them (a zero sw
    # made them unreachable).  Tab to the Backend group, arrow to Ollama, select,
    # Ok -- one Ok APPLIES the choice and closes (no second-Ok reopen).
    trace = tmp_path / "ai.trace"
    env = dict(ENV); env["XWPE_AI_TRACE"] = str(trace)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        s.key("\t", delay=0.35)          # Enable -> Backend group
        s.key("\033[B", delay=0.35)      # down -> Ollama
        s.key(" ", delay=0.35)           # select
        s.key("\033o", delay=0.6)        # Ok -> applies Ollama and CLOSES
        s._drain(0.4)
        closed = "AI settings" not in "\n".join(s.display())
    txt = trace.read_text() if trace.exists() else ""
    line = next((l for l in txt.splitlines() if l.startswith("options backend=")), "")
    assert "backend=ollama" in line, \
        "Tab/arrow/Space navigation did not reach/select the Ollama radio:\n" + txt
    assert "reload" not in txt, \
        "Ok reopened the dialog instead of saving on the first Ok:\n" + txt
    assert closed, "Ok did not close the dialog on the first press"


# @scenario SC-ai-options-13
def test_ai_options_backend_change_applies_on_ok(tmp_path):
    # Switching the Backend radio and pressing Ok ONCE applies the new backend
    # (no reopen, no lost choice).  Regression guard for the bug where Ok merely
    # reopened the dialog to "reload models", so a user who did not press Ok a
    # second time kept the old backend.
    trace = tmp_path / "ai.trace"
    env = dict(ENV); env["XWPE_AI_TRACE"] = str(trace)   # starts on claudecli
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        s.key("\t", delay=0.35)          # Backend group
        s.key("\033[B", delay=0.35)      # Ollama
        s.key(" ", delay=0.35)
        s.key("\033o", delay=0.8)        # Ok -> applies + closes
        s._drain(0.4)
        disp = "\n".join(s.display())
    txt = trace.read_text() if trace.exists() else ""
    line = next((l for l in txt.splitlines() if l.startswith("options backend=")), "")
    assert "backend=ollama" in line, \
        "Ok did not apply the switched-to backend:\n" + txt
    assert "AI settings" not in disp, \
        "Ok reopened the dialog instead of applying + closing:\n" + disp


# @scenario SC-ai-options-14
def test_ai_options_backend_persists_across_relaunch(tmp_path):
    # The end-to-end guard for the reported bug: change the backend in Options>AI,
    # press Ok, close xwpe, reopen -- the chosen backend must still be marked.  No
    # XWPE_AI_BACKEND override here, so the saved config is authoritative; the
    # config is seeded on claudecli so switching to Ollama is a real change.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 4\nAIModel : sonnet\nAIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home}     # NB: no XWPE_AI_BACKEND

    # session 1: switch Claude CLI -> Ollama and Ok
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\t", delay=0.35)          # Enable -> Backend group (Claude CLI)
        s.key("\033[B", delay=0.35)      # down -> Ollama
        s.key(" ", delay=0.35)           # select Ollama
        s.key("\033o", delay=0.8)        # Ok -> applies + saves + closes

    # session 2: same HOME -> the Backend radio must show Ollama, not Claude CLI
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        disp = s.display()
    joined = "\n".join(disp)
    assert any("(*) Ollama" in ln for ln in disp) \
        or "(*)Ollama" in joined.replace(" ", ""), \
        "the chosen backend (Ollama) did not persist across relaunch:\n" + joined
    assert not any("(*) Claude CLI" in ln for ln in disp), \
        "the backend reverted to Claude CLI after relaunch:\n" + joined


def _fake_openai_server(models):
    """A throwaway local OpenAI-compatible server: GET /v1/models returns the
    given model ids.  Returns (server, port); call server.shutdown() when done."""
    import threading, json
    from http.server import BaseHTTPRequestHandler, HTTPServer

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path.rstrip("/").endswith("/v1/models"):
                body = json.dumps(
                    {"object": "list", "data": [{"id": m} for m in models]}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            else:
                self.send_response(404)
                self.end_headers()

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


# @scenario SC-ai-options-22
def test_openai_endpoint_lists_from_that_server(tmp_path):
    # The Endpoint field makes OpenAI-compatible usable against ANY server: point
    # it at a local fake OpenAI server and Alt-M lists THAT server's /v1/models --
    # proving the path is not hard-wired to the Ollama endpoint.  No network, no
    # Ollama: the returned ids are distinctive so they cannot come from elsewhere.
    srv, port = _fake_openai_server(["fake-model-alpha", "fake-model-beta"])
    try:
        home = str(tmp_path / "home")
        os.makedirs(os.path.join(home, ".config", "xwpe"))
        with open(os.path.join(home, ".config", "xwpe", "xwperc"), "w") as fh:
            fh.write("[Programming]\nAIBackend : 1\n"
                     "AIEndpoint : http://127.0.0.1:%d\nAIPolicy : ask\n" % port)
        env = {"XWPE_AI_ENABLE": "1", "HOME": home}
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=env) as s:
            s.key("\033o", delay=0.5); s.key("i", delay=0.6)
            s.key("\033m", delay=1.3)         # Alt-M -> picker from the fake server
            pick = "\n".join(s.display())
    finally:
        srv.shutdown()
    assert "fake-model-alpha" in pick and "fake-model-beta" in pick, \
        "OpenAI-compatible did not list the endpoint's own models:\n" + pick
    assert ("127.0.0.1:%d" % port) in pick, \
        "the picker did not name the configured endpoint:\n" + pick


# @scenario SC-ai-options-29
def test_ai_options_endpoint_persists(tmp_path):
    # A non-default Endpoint URL survives Ok + relaunch: the field reads back into
    # AIEndpoint, and neither Ok nor a backend change wipes it.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    url = "http://example.test:9999/v1"
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : %s\nAIPolicy : ask\n" % url)
    env = {"XWPE_AI_ENABLE": "1", "HOME": home}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\033o", delay=0.6)             # Ok (no edits) -> must keep the URL
    saved = open(os.path.join(cfg, "xwperc")).read()
    assert ("AIEndpoint : " + url) in saved, \
        "the endpoint was not preserved through Ok:\n" + saved


def _path_recording_server():
    """A local OpenAI-compatible server that records the exact request path of
    the last GET .../models it served.  Returns (server, port, seen) where
    seen['path'] is that path.  It answers a /models request at ANY prefix."""
    import threading, json
    from http.server import BaseHTTPRequestHandler, HTTPServer
    seen = {"path": None}

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path.endswith("/models"):
                seen["path"] = self.path
                body = json.dumps(
                    {"object": "list", "data": [{"id": "srv-model-1"}]}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            else:
                self.send_response(404)
                self.end_headers()

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1], seen


# @scenario SC-ai-options-24
@pytest.mark.parametrize("suffix,expected", [
    ("",           "/v1/models"),          # bare host -> default /v1 (OpenAI, local)
    ("/v1",        "/v1/models"),           # explicit /v1 (lumo-tamer, OpenAI)
    ("/openai/v1", "/openai/v1/models"),    # Groq
    ("/api/v1",    "/api/v1/models"),       # OpenRouter
])
def test_openai_endpoint_honors_path_prefix(tmp_path, suffix, expected):
    # The OpenAI-compatible path is taken relative to the endpoint's own path, so
    # a base URL may carry the version segment (Groq /openai/v1, OpenRouter
    # /api/v1); a bare host still defaults to /v1.  The fake server records the
    # exact path xwpe requested so the mapping is asserted, not assumed.
    srv, port, seen = _path_recording_server()
    try:
        endpoint = "http://127.0.0.1:%d%s" % (port, suffix)
        home = str(tmp_path / "home")
        cfg = os.path.join(home, ".config", "xwpe")
        os.makedirs(cfg)
        with open(os.path.join(cfg, "xwperc"), "w") as fh:
            fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : %s\nAIPolicy : ask\n"
                     % endpoint)
        env = {"XWPE_AI_ENABLE": "1", "HOME": home}
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=dict(env)) as s:
            s.key("\033o", delay=0.5); s.key("i", delay=0.6)
            s.key("\033m", delay=1.1)
            listed = "srv-model-1" in "\n".join(s.display())
    finally:
        srv.shutdown()
    assert seen["path"] == expected, \
        "endpoint %s requested %r, expected %r" % (endpoint, seen["path"], expected)
    assert listed, "the model from %s was not listed" % endpoint


def _self_signed_https_server(tmp_path, models):
    """A local HTTPS OpenAI server with a fresh self-signed cert for 127.0.0.1
    (like a local Proton bridge).  Returns (server, port, cert_path)."""
    import threading, json, ssl
    from http.server import BaseHTTPRequestHandler, HTTPServer
    cert = str(tmp_path / "cert.pem")
    key = str(tmp_path / "key.pem")
    gui_owner.run_tool(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                        "-keyout", key, "-out", cert, "-days", "2", "-nodes",
                        "-subj", "/CN=127.0.0.1",
                        "-addext", "subjectAltName=IP:127.0.0.1"],
                       OPENSSL_TIMEOUT_S, check=True)

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path.endswith("/models"):
                b = json.dumps({"object": "list",
                                "data": [{"id": m} for m in models]}).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(b)))
                self.end_headers()
                self.wfile.write(b)
            else:
                self.send_response(404)
                self.end_headers()

    srv = HTTPServer(("127.0.0.1", 0), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1], cert


# @scenario SC-ai-options-31
@requires("enable-ai-tls")
@needs("openssl")
def test_aicafile_trusts_a_self_signed_https_endpoint(tmp_path):
    # A local HTTPS bridge (proton-cli serves Proton Lumo on 127.0.0.1 with a
    # self-signed cert) is REJECTED by default -- xwpe verifies certs -- and
    # accepted only when AICAFile points at that cert.  Verification still runs;
    # this is not a blanket skip-verify.
    srv, port, cert = _self_signed_https_server(tmp_path, ["selfsigned-model-1"])
    endpoint = "https://127.0.0.1:%d/v1" % port

    def run(with_cafile):
        home = str(tmp_path / ("home_%d" % with_cafile))
        os.makedirs(os.path.join(home, ".config", "xwpe"))
        conf = ("[Programming]\nAIBackend : 1\nAIEndpoint : %s\n" % endpoint)
        if with_cafile:
            conf += "AICAFile : %s\n" % cert
        conf += "AIPolicy : ask\n"
        with open(os.path.join(home, ".config", "xwpe", "xwperc"), "w") as fh:
            fh.write(conf)
        env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=dict(env)) as s:
            s.key("\033o", delay=0.5); s.key("i", delay=0.6)
            s.key("\033m", delay=3.0)
            return "selfsigned-model-1" in "\n".join(s.display())

    try:
        without = run(0)
        withca = run(1)
    finally:
        srv.shutdown()
    assert not without, \
        "the self-signed endpoint was trusted WITHOUT AICAFile (verify bypassed!)"
    assert withca, \
        "AICAFile did not let xwpe verify and use the self-signed endpoint"


# @scenario SC-ai-options-35
# @scenario SC-ai-options-36
def test_provider_profiles_pick_and_persist(tmp_path):
    # Provider profiles: Options > AI lists saved OpenAI-compatible providers
    # (Alt-V), and picking one loads its endpoint/model and switches the backend
    # to OpenAI-compatible.  The choice AND the provider list persist.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    cfgfile = os.path.join(cfg, "xwperc")
    with open(cfgfile, "w") as fh:
        fh.write("[Programming]\nAIBackend : 0\nAIEndpoint : http://localhost:11434\n"
                 "AIProvider : groq|https://api.groq.com/openai/v1|openai/gpt-oss-120b|\n"
                 "AIProvider : local8080|http://localhost:8080/v1||\n"
                 "AIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\033v", delay=1.0)         # Alt-V -> provider picker
        pick = "\n".join(s.display())
        s.key("\r", delay=0.7)            # pick the first (groq)
        s.key("\033o", delay=0.8)         # Ok
    for want in ("groq", "local8080", "Save current"):
        assert want in pick, "provider picker missing %r:\n%s" % (want, pick)
    saved = open(cfgfile).read()
    assert "AIProviderName : groq" in saved, "active provider not saved:\n" + saved
    assert "AIEndpoint : https://api.groq.com/openai/v1" in saved, \
        "the provider's endpoint was not applied/saved:\n" + saved
    assert ("AIProvider : groq|https://api.groq.com/openai/v1|openai/gpt-oss-120b|"
            in saved and "AIProvider : local8080|" in saved), \
        "the provider list did not persist:\n" + saved


def _auth_recording_server():
    """A local OpenAI server that records the Authorization header of the last
    GET .../models it served.  Returns (server, port, seen)."""
    import threading, json
    from http.server import BaseHTTPRequestHandler, HTTPServer
    seen = {"auth": None}

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path.endswith("/models"):
                seen["auth"] = self.headers.get("Authorization")
                b = json.dumps({"object": "list", "data": [{"id": "m1"}]}).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(b)))
                self.end_headers()
                self.wfile.write(b)
            else:
                self.send_response(404)
                self.end_headers()

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1], seen


# @scenario SC-ai-options-37
def test_provider_uses_its_own_key_file(tmp_path):
    # A per-provider key file (openai-api-key-<name>) is used when that provider
    # is active, so Groq/Proton/... can each carry a distinct key.
    srv, port, seen = _auth_recording_server()
    try:
        ep = "http://127.0.0.1:%d/v1" % port
        home = str(tmp_path / "home")
        cfg = os.path.join(home, ".config", "xwpe")
        os.makedirs(cfg)
        with open(os.path.join(cfg, "xwperc"), "w") as fh:
            fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : %s\n"
                     "AIProviderName : myprov\nAIProvider : myprov|%s||\n"
                     "AIPolicy : ask\n" % (ep, ep))
        with open(os.path.join(cfg, "openai-api-key-myprov"), "w") as fh:
            fh.write("secret-key-123\n")
        env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=dict(env)) as s:
            s.key("\033o", delay=0.5); s.key("i", delay=0.6)
            s.key("\033m", delay=1.5)     # Alt-M -> lists models (sends the key)
    finally:
        srv.shutdown()
    assert seen["auth"] == "Bearer secret-key-123", \
        "the per-provider key file was not used: %r" % seen["auth"]


def test_provider_save_current_as_new(tmp_path):
    # "[ + Save current as... ]" in the provider picker prompts for a name and
    # saves the current endpoint/model as a new profile, which then persists.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    cfgfile = os.path.join(cfg, "xwperc")
    with open(cfgfile, "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\n"
                 "AIEndpoint : https://api.groq.com/openai/v1\nAIModel : gpt-x\n"
                 "AIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\033v", delay=1.0)         # Alt-V -> picker (only the Save entry)
        s.key("\r", delay=0.7)            # pick "[ + Save current as... ]"
        for ch in "mygroq":
            s.key(ch, delay=0.04)         # type the name
        s.key("\r", delay=0.7)            # Enter confirms the name
        s.key("\033o", delay=0.8)         # Ok
    saved = open(cfgfile).read()
    assert "AIProviderName : mygroq" in saved, \
        "the saved provider was not made active:\n" + saved
    assert "AIProvider : mygroq|https://api.groq.com/openai/v1|gpt-x|" in saved, \
        "the current settings were not saved as a named provider:\n" + saved


# @scenario SC-ai-options-30
def test_cafile_field_edits_and_persists(tmp_path):
    # The CA file is editable in the dialog (Alt-C), so a self-signed HTTPS bridge
    # (Proton Lumo) is configurable from the UI without hand-editing xwperc.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    cfgfile = os.path.join(cfg, "xwperc")
    with open(cfgfile, "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\n"
                 "AIEndpoint : https://127.0.0.1:8443/v1\nAIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\033c", delay=0.5)         # Alt-C -> focus the CA file field
        for ch in "/tmp/proton.pem":
            s.key(ch, delay=0.03)
        s.key("\r", delay=0.4)            # commit the field
        s.key("\033o", delay=0.8)         # Ok
    saved = open(cfgfile).read()
    assert "AICAFile : /tmp/proton.pem" in saved, \
        "the CA file typed in the dialog was not saved:\n" + saved


# @scenario SC-ai-options-32
def test_api_key_field_used_by_altm_and_saved(tmp_path):
    # An API key typed in the dialog (Alt-K) is used immediately by Alt-M (so an
    # authenticated endpoint lists its models before the provider is saved), and
    # is persisted to a key file.  On open the field IS pre-filled with the key
    # stored in that file (test_ai_options_contracts.py asserts that); here no
    # key file exists yet, so the field starts empty and the typed key is all
    # the server can see.
    srv, port, seen = _auth_recording_server()
    try:
        home = str(tmp_path / "home")
        cfg = os.path.join(home, ".config", "xwpe")
        os.makedirs(cfg)
        with open(os.path.join(cfg, "xwperc"), "w") as fh:
            fh.write("[Programming]\nAIBackend : 1\n"
                     "AIEndpoint : http://127.0.0.1:%d/v1\nAIPolicy : ask\n" % port)
        env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=dict(env)) as s:
            s.key("\033o", delay=0.5); s.key("i", delay=0.6)
            s.key("\033k", delay=0.5)         # Alt-K -> API key field
            for ch in "typed-key-xyz":
                s.key(ch, delay=0.03)
            s.key("\033m", delay=1.5)         # Alt-M commits the field and lists
            s.key("\033", delay=0.3)          # close the picker
            s.key("\033o", delay=0.8)         # Ok (persists the key)
    finally:
        srv.shutdown()
    assert seen["auth"] == "Bearer typed-key-xyz", \
        "Alt-M did not use the key typed in the dialog: %r" % seen["auth"]
    kf = os.path.join(cfg, "openai-api-key")
    assert os.path.exists(kf) and open(kf).read().split("\n")[0] == "typed-key-xyz", \
        "the typed key was not persisted to a key file"


# @scenario SC-ai-options-34
def test_bracketed_paste_into_key_field(tmp_path):
    # A terminal paste (bracketed-paste mode 2004) of an API key ending in a
    # newline must insert the key cleanly WITHOUT the trailing newline confirming
    # or the paste's control bytes cancelling the dialog.  Regression for "the
    # dialog closes without saving when I paste my key".
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\n"
                 "AIEndpoint : https://x.test/v1\nAIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)
        s.key("\033k", delay=0.5)          # Alt-K -> API key field
        # a bracketed paste: ESC[200~ <key> \n ESC[201~
        s.key("\033[200~gsk_PastedKey42\n\033[201~", delay=0.7)
        assert "AI settings" in "\n".join(s.display()), \
            "the paste closed the dialog (a newline/Esc leaked as a command)"
        s.key("\033o", delay=0.8)          # now confirm with Ok
    kf = os.path.join(cfg, "openai-api-key")
    assert os.path.exists(kf) and open(kf).read().split("\n")[0] == "gsk_PastedKey42", \
        "the pasted key was not inserted cleanly / not saved"


# --- a picker opens at the field that opened it ---------------------------
#
# A list opened from a field of the AI settings dialog drops down from that
# field, as a history or combo list does, instead of centring at the top of
# the screen over the dialog's own title and Enable row.  These rows read the
# box's frame corners off the screen and compare them with the field's own
# row and column, so they say where the box is rather than what a placement
# rule in the source asks for.

MODEL_FIELD_LABEL = "Model (Alt-M)"
PROVIDER_FIELD_LABEL = "Provider (Alt-V)"
NO_PROVIDER_CAPTION = "(none - pick/save)"
DEFAULT_MODEL_CAPTION = "(backend default)"


def _fake_ollama_server(names, port=0, host="127.0.0.1"):
    """A throwaway local Ollama server: GET /api/tags lists ``names``.  An
    empty list is what a fresh Ollama answers.  Port 0 is a free one; a
    ``host`` with a colon ("::1") is an IPv6 address.
    Returns (server, port); call server.shutdown() when done."""
    import socket, threading, json
    from http.server import BaseHTTPRequestHandler, HTTPServer

    class HTTPServer6(HTTPServer):
        address_family = socket.AF_INET6

    tags = json.dumps({"models": [{"name": n} for n in names]}).encode()

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(tags)))
            self.end_headers()
            self.wfile.write(tags)

    serving = HTTPServer6 if ":" in host else HTTPServer
    srv = serving((host, port), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


def _ollama_env(endpoint, model):
    """The environment of a row that points the assistant at a local Ollama."""
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
            "XWPE_AI_ENDPOINT": endpoint, "XWPE_AI_MODEL": model,
            "OPENAI_API_KEY": ""}


def _field_cell(disp, label, caption):
    """(row, column) of a settings dialog field: the screen row its label is
    on and the column the caption answering it starts in.  Both are read off
    the screen, so a row that asserts against them asserts against where the
    field really is."""
    row = next((y for y, r in enumerate(disp) if label in r), -1)
    assert row >= 0, "no %r row on the screen:\n%s" % (label, "\n".join(disp))
    assert caption in disp[row], \
        "the %r row carries no %r caption:\n%s" % (label, caption, disp[row])
    return row, disp[row].index(caption)


LIST_HINT = "Esc cancel"          # on the bottom border of every list box
CLOSE_HINT = "any key closes"     # on the bottom border of the reason box


def _box_frame(disp, title, bottom_hint):
    """(top, bottom, left, right) screen cells of the framed box titled
    ``title``: the corners off its title row, and its bottom border as the row
    carrying ``bottom_hint``, which such a box draws there.  The hint can
    overdraw the bottom corners, so the bottom is found by its words and not
    by a corner glyph."""
    top = title_row(disp, title)
    assert top >= 0, "no box titled %r on the screen:\n%s" % (title, "\n".join(disp))
    at = disp[top].index(" %s " % title)
    left = disp[top].rfind(FRAME_TOP_LEFT, 0, at)
    assert left >= 0, "the box titled %r has no left corner:\n%s" % (title, disp[top])
    right = disp[top].index(FRAME_TOP_RIGHT, at)
    bottom = next((y for y in range(top + 1, len(disp)) if bottom_hint in disp[y]), -1)
    assert bottom >= 0, \
        "the box titled %r has no bottom row carrying %r:\n%s" \
        % (title, bottom_hint, "\n".join(disp))
    return top, bottom, left, right


def _box_body(disp, frame):
    """The box's body rows joined with single spaces, so a phrase the box
    wrapped over two rows is found whole wherever the wrap fell."""
    top, bottom, left, right = frame
    return " ".join(" ".join(r[left + 1:right].split())
                    for r in disp[top + 1:bottom])


def _says(text, phrase):
    """Whether ``text`` holds ``phrase`` once all whitespace is gone from
    both: the box wraps a long reason at its own width, so the phrase a user
    reads may straddle two rows."""
    return re.sub(r"\s+", "", phrase) in re.sub(r"\s+", "", text)


# @scenario SC-ai-options-19
def test_model_picker_list_drops_from_the_model_field(tmp_path):
    # The reported placement: with a server that lists models, Alt-M opened the
    # list centred at the top of the screen, over the dialog's title row and its
    # "[X] Enable AI assistant" row, while the Model field it belongs to sat ten
    # rows lower.  A list a field opens drops down from that field.
    names = ["aa-model", "bb-model", "cc-model"]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "bb-model")) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), \
                "the AI settings dialog did not open"
            opened = s.display(drain=0)
            assert any("(*) Ollama" in r for r in opened), \
                "the dialog did not open on the Ollama backend:\n" + "\n".join(opened)
            s.key("\033m", delay=0.5)
            assert wait_screen(s, "PgUp/PgDn"), "the model list did not open"
            listed = s.display(drain=0)
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    field_row, field_col = _field_cell(opened, MODEL_FIELD_LABEL, "bb-model")
    top, bottom, left, right = _box_frame(listed, "Model (%d)" % len(names),
                                          LIST_HINT)
    assert top == field_row + 1, \
        "the list's top frame is on row %d, not the row below the Model field (%d):\n%s" \
        % (top, field_row + 1, "\n".join(listed))
    assert left + 1 == field_col, \
        "the list's left frame is at column %d, not the Model field's value column %d:\n%s" \
        % (left + 1, field_col, "\n".join(listed))
    assert bottom > top and right > left, "the list box has no body:\n" + "\n".join(listed)
    for name in names:
        assert any(name in r for r in listed[top + 1:bottom]), \
            "the list does not offer %r:\n%s" % (name, "\n".join(listed))
    # the dialog's own rows above the field survive the picker: the title row
    # and the Enable row are byte for byte what they were before Alt-M.
    for label in ("AI settings", "Enable AI assistant"):
        y = next((i for i, r in enumerate(opened) if label in r), -1)
        assert y >= 0, "the dialog has no %r row:\n%s" % (label, "\n".join(opened))
        assert y < top, \
            "the %r row (%d) is not above the list (%d), so this row proves nothing" \
            % (label, y, top)
        assert listed[y] == opened[y], \
            "the list covered the dialog's %r row:\nwas %r\nnow %r" \
            % (label, opened[y], listed[y])


# @scenario SC-ai-options-19
def test_model_picker_list_goes_above_the_field_on_a_short_screen(tmp_path):
    # The same list on a screen too short to hold it below the field goes above
    # it, and still never over the field itself.
    names = ["aa-model", "bb-model", "cc-model"]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "bb-model")) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), \
                "the AI settings dialog did not open"
            s.key("\033m", delay=0.5)
            assert wait_screen(s, "PgUp/PgDn"), "the model list did not open"
            s.resize(80, 16)
            assert wait_screen(s, "PgUp/PgDn"), \
                "the model list went away when the screen grew short"
            short = s.display(drain=0)
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    field_row, field_col = _field_cell(short, MODEL_FIELD_LABEL, "bb-model")
    top, bottom, left, right = _box_frame(short, "Model (%d)" % len(names),
                                          LIST_HINT)
    assert bottom == field_row - 1, \
        "on a 16-row screen the list's bottom frame is on row %d, not the row above the Model field (%d):\n%s" \
        % (bottom, field_row - 1, "\n".join(short))
    assert top < bottom, "the list has no body on the short screen:\n" + "\n".join(short)
    assert left + 1 == field_col, \
        "on the short screen the list's left frame is at column %d, not the Model field's value column %d:\n%s" \
        % (left + 1, field_col, "\n".join(short))
    assert any("bb-model" in r for r in short[top + 1:bottom]), \
        "the list on the short screen offers no model:\n" + "\n".join(short)


# @scenario SC-ai-options-21
def test_empty_model_list_names_the_server_and_the_next_step(tmp_path):
    # The second half of the report: a fresh Ollama answers an empty list, and
    # the box said "no models found" centred on the screen, over the Endpoint
    # field.  It must sit at the Model field and say which server was asked and
    # how to get a model.
    srv, port = _fake_ollama_server([])
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "")) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), \
                "the AI settings dialog did not open"
            opened = s.display(drain=0)
            s.key("\033m", delay=0.5)
            assert wait_screen(s, "any key closes"), \
                "the reason box did not open"
            failed = s.display(drain=0)
            s.key(" ", delay=0.4)
    finally:
        srv.shutdown()
    field_row, field_col = _field_cell(opened, MODEL_FIELD_LABEL,
                                       DEFAULT_MODEL_CAPTION)
    frame = _box_frame(failed, "Model", CLOSE_HINT)
    body = _box_body(failed, frame)
    assert frame[0] == field_row + 1, \
        "the reason box's top frame is on row %d, not the row below the Model field (%d):\n%s" \
        % (frame[0], field_row + 1, "\n".join(failed))
    assert frame[2] + 1 <= field_col, \
        "the reason box starts at column %d, right of the Model field's column %d:\n%s" \
        % (frame[2] + 1, field_col, "\n".join(failed))
    assert _says(body, "Ollama at %s has no models" % endpoint), \
        "the reason box does not name the server that answered empty:\n%r\n%s" \
        % (body, "\n".join(failed))
    assert _says(body, "ollama pull"), \
        "the reason box does not say how to get a model:\n%r\n%s" \
        % (body, "\n".join(failed))


# @scenario SC-ai-options-35
def test_provider_picker_list_drops_from_the_provider_field(tmp_path):
    # The same rule for the dialog's other field picker: Alt-V lists the saved
    # provider profiles, and that list drops down from the Provider field.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : http://localhost:11434\n"
                 "AIProvider : groq|https://api.groq.com/openai/v1|openai/gpt-oss-120b|\n"
                 "AIProvider : local8080|http://localhost:8080/v1||\n"
                 "AIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        assert wait_screen(s, PROVIDER_FIELD_LABEL), \
            "the AI settings dialog did not open"
        opened = s.display(drain=0)
        s.key("\033v", delay=0.5)
        assert wait_screen(s, "AI providers"), "the provider list did not open"
        listed = s.display(drain=0)
        s.key("\033", delay=0.4)
    field_row, field_col = _field_cell(opened, PROVIDER_FIELD_LABEL,
                                       NO_PROVIDER_CAPTION)
    top, bottom, left, right = _box_frame(listed, "AI providers", LIST_HINT)
    assert top == field_row + 1, \
        "the provider list's top frame is on row %d, not the row below the Provider field (%d):\n%s" \
        % (top, field_row + 1, "\n".join(listed))
    assert left + 1 == field_col, \
        "the provider list's left frame is at column %d, not the Provider field's value column %d:\n%s" \
        % (left + 1, field_col, "\n".join(listed))
    for want in ("groq", "local8080", "Save current"):
        assert any(want in r for r in listed[top + 1:bottom]), \
            "the provider list does not offer %r:\n%s" % (want, "\n".join(listed))
    assert rows_without_a_side(listed, top, left + 1, range(top + 1, bottom)) == [], \
        "rows of the provider list have lost a side of the box:\n" + "\n".join(listed)


# @scenario SC-ai-options-21
def test_empty_model_list_also_reaches_the_pane(tmp_path):
    # The reason box closes on any key and is gone.  The AI pane keeps the same
    # line, so a user who closed the box can still read which server was asked
    # and what to do about it once the settings dialog is closed again.
    srv, port = _fake_ollama_server([])
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "")) as s:
            s.key(ALT.AI, delay=0.6)
            s.key("a", delay=0.8)            # the assistant pane, no turn sent
            pane_rows_drawn(s)               # the pane is open and drawn whole
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), \
                "the AI settings dialog did not open over the pane"
            s.key("\033m", delay=0.5)
            assert wait_screen(s, "any key closes"), "the reason box did not open"
            s.key(" ", delay=0.5)            # any key closes it
            s.key("\033", delay=0.6)         # leave the settings dialog
            rows = pane_rows_drawn(s)
    finally:
        srv.shutdown()
    said = "\n".join(pane_logical_lines(rows))
    assert _says(said, "Ollama at %s has no models" % endpoint), \
        "the pane does not name the server that answered empty:\n%s" % said
    assert _says(said, "ollama pull"), \
        "the pane does not say how to get a model:\n%s" % said


def _fake_listing_server(status, body, gate=None):
    """A throwaway local server answering every GET with ``status`` and the
    JSON ``body``.  With ``gate`` (a threading.Event) it holds its answer until
    the row sets it, so the waiting box can be read for as long as it is up.
    Returns (server, port); the row sets the gate, then calls shutdown()."""
    import threading, json
    from http.server import BaseHTTPRequestHandler, HTTPServer

    raw = json.dumps(body).encode()

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if gate is not None:
                gate.wait()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


def _openai_home(tmp_path, endpoint):
    """A HOME whose saved settings point the assistant at an OpenAI-compatible
    server, and the environment that uses it."""
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : %s\n"
                 "AIPolicy : ask\n" % endpoint)
    return {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}


def _open_model_box(s, shown):
    """Options > AI, then Alt-M; returns the screen before and with ``shown``
    on it once the box is up."""
    s.key("\033o", delay=0.5)
    s.key("i", delay=0.6)
    assert wait_screen(s, MODEL_FIELD_LABEL), "the AI settings dialog did not open"
    wait_sandbox_line(s)                 # written when the editor's own check ends: no part of what a row compares
    opened = s.display(drain=0)
    s.key_at_his_pace("\033m", pace=0.5)
    assert wait_screen(s, shown), "the box with %r did not open:\n%s" \
        % (shown, "\n".join(s.display(drain=0)))
    return opened, s.display(drain=0)


# @scenario SC-ai-options-19
@pytest.mark.parametrize("rows", [30, 24])
def test_long_model_list_never_covers_the_field(tmp_path, rows):
    # More models than the room beside the field: the list is cut to the larger
    # of the rows below and above the field and scrolls inside them.  It used to
    # take the screen's height less a margin and, when neither side held it,
    # start at the top, over the dialog's title and the Model field.
    names = ["model-%02d" % i for i in range(30)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", rows=rows,
                        env_extra=_ollama_env(endpoint, names[-1])) as s:
            opened, listed = _open_model_box(s, "PgUp/PgDn")
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    field_row, field_col = _field_cell(opened, MODEL_FIELD_LABEL, names[-1])
    top, bottom, left, right = _box_frame(listed, "Model (%d)" % len(names), LIST_HINT)
    assert top == field_row + 1 or bottom == field_row - 1, \
        "the list (rows %d to %d) is not beside the Model field (row %d):\n%s" \
        % (top, bottom, field_row, "\n".join(listed))
    assert bottom <= rows - 2, \
        "the list reaches the status row:\n" + "\n".join(listed)
    for y in range(0, field_row + 1):
        if top <= y <= bottom:
            continue
        assert listed[y] == opened[y], \
            "the list covered the dialog's row %d:\nwas %r\nnow %r" % (y, opened[y], listed[y])
    assert any(names[-1] in r for r in listed[top + 1:bottom]), \
        "the model in use is not scrolled into the list:\n" + "\n".join(listed)


# @scenario SC-ai-options-21
def test_empty_model_list_opens_no_assistant_window(tmp_path):
    # With no assistant window open, a listing that gave no model must not open
    # one under the dialog or take the focus: typing after the dialog closes
    # still goes into the file.
    srv, port = _fake_ollama_server([])
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "")) as s:
            _open_model_box(s, "any key closes")
            s.key(" ", delay=0.4)            # any key closes the reason box
            s.key("\033", delay=0.6)         # leave the settings dialog
            s.key("zz", delay=0.5)
            saved = s.saved_text()
    finally:
        srv.shutdown()
    assert saved.startswith("zz"), \
        "typing after the dialog did not reach the file:\n%r" % saved[:60]


# @scenario SC-ai-options-21
def test_waiting_box_sits_at_the_model_field(tmp_path):
    # The box that says the list is being fetched is in the place the list and
    # the reason box take, so it does not jump when the server answers.
    import threading
    gate = threading.Event()
    srv, port = _fake_listing_server(200, {"models": []}, gate)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "")) as s:
            opened, waiting = _open_model_box(s, "listing models from")
            gate.set()
            assert wait_screen(s, CLOSE_HINT), "the reason box did not open"
            answered = s.display(drain=0)
            s.key(" ", delay=0.4)
    finally:
        gate.set()
        srv.shutdown()
    field_row, field_col = _field_cell(opened, MODEL_FIELD_LABEL, DEFAULT_MODEL_CAPTION)
    reason = _box_frame(answered, "Model", CLOSE_HINT)
    assert reason[2] + 1 == field_col, \
        "the reason box starts at column %d, not where the waiting box did (%d):\n%s" \
        % (reason[2] + 1, field_col, "\n".join(answered))
    top = title_row(waiting, "Model")
    assert top == field_row + 1, \
        "the waiting box's top frame is on row %d, not under the Model field (%d):\n%s" \
        % (top, field_row + 1, "\n".join(waiting))
    left = waiting[top].rfind(FRAME_TOP_LEFT, 0, waiting[top].index(" Model "))
    assert left + 1 == field_col, \
        "the waiting box starts at column %d, not the field's %d:\n%s" \
        % (left + 1, field_col, "\n".join(waiting))


# @scenario SC-ai-options-21
def test_empty_openai_compatible_list_names_the_server(tmp_path):
    srv, port = _fake_listing_server(200, {"data": []})
    endpoint = "http://127.0.0.1:%d/v1" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_openai_home(tmp_path, endpoint)) as s:
            _, failed = _open_model_box(s, "any key closes")
            s.key(" ", delay=0.4)
    finally:
        srv.shutdown()
    body = _box_body(failed, _box_frame(failed, "Model", CLOSE_HINT))
    assert _says(body, "The server at %s has no model loaded" % endpoint), \
        "the reason box does not name the server that listed nothing:\n%r" % body
    assert not _says(body, "lists no models"), "an empty list is told as a list: %r" % body


# @scenario SC-ai-options-21
@pytest.mark.parametrize("lead", ["", "a", "ab", "abc"])
def test_non_ascii_reason_is_wrapped_on_whole_characters(tmp_path, lead):
    # A refusal whose message has no blanks (Chinese) is broken between
    # characters, never inside one, and loses none.  The leading ASCII moves
    # the row's edge across every byte of a three-byte character.
    message = "密钥无效请检查您的密钥是否正确填写并且尚未过期请重新生成后再试一次"
    shown = lead + message
    srv, port = _fake_listing_server(401, {"error": {"message": shown}})
    endpoint = "http://127.0.0.1:%d/v1" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_openai_home(tmp_path, endpoint)) as s:
            _, failed = _open_model_box(s, "any key closes")
            s.key(" ", delay=0.4)
    finally:
        srv.shutdown()
    top, bottom, _, _ = _box_frame(failed, "Model", CLOSE_HINT)
    seen = "".join(re.findall("[\u4e00-\u9fff]", "\n".join(failed[top:bottom + 1])))
    assert seen == message, \
        "the reason lost or broke characters:\n%r\n%s" % (seen, "\n".join(failed))
    assert "\ufffd" not in "\n".join(failed), "a broken character on the screen"


# @scenario SC-ai-options-21
def test_reason_is_not_cut_on_a_narrow_screen(tmp_path):
    # On 40 columns the reason box is no wider than the screen leaves it and
    # every word of the reason is still there, over more rows.
    srv, port = _fake_ollama_server([])
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "")) as s:
            _open_model_box(s, "any key closes")
            s.resize(40, 24)                 # the dialog itself needs more room
            assert wait_screen(s, CLOSE_HINT), "the reason went away on 40 columns"
            failed = s.display(drain=0)
            s.key(" ", delay=0.4)
    finally:
        srv.shutdown()
    frame = _box_frame(failed, "Model", CLOSE_HINT)
    assert frame[3] <= 39, "the box runs past the screen:\n" + "\n".join(failed)
    body = _box_body(failed, frame)
    for phrase in ("Ollama at %s has no models" % endpoint, "Install one with", "ollama pull"):
        assert _says(body, phrase), \
            "the reason box lost %r on 40 columns:\n%r\n%s" % (phrase, body, "\n".join(failed))


# @scenario SC-ai-options-19
def test_list_on_a_screen_shorter_than_the_dialog_stays_off_the_status_row(tmp_path):
    # The screen is made shorter than the dialog after the list is open: the
    # field is then off the screen, and the list must still end above the
    # status row.
    names = ["aa-model", "bb-model", "cc-model"]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "bb-model")) as s:
            _open_model_box(s, "PgUp/PgDn")
            s.resize(80, 8)
            assert wait_screen(s, "PgUp/PgDn"), "the list went away on a short screen"
            short = s.display(drain=0)
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    top, bottom, _, _ = _box_frame(short, "Model (3)", LIST_HINT)
    assert bottom <= len(short) - 2, \
        "the list reaches the status row:\n" + "\n".join(short)
    assert top >= 1, "the list covers the menu bar:\n" + "\n".join(short)


SGR_PRESS = "\033[<%d;%d;%dM"        # button, 1-based column, 1-based row
SGR_RELEASE = "\033[<0;%d;%dm"
SGR_WHEEL_DOWN = 65


def _click_cell(s, x, y):
    """A left click on the 0-based screen cell (x, y)."""
    s.key(SGR_PRESS % (0, x + 1, y + 1), delay=0.2)
    s.key(SGR_RELEASE % (x + 1, y + 1), delay=0.3)


# @scenario SC-ai-options-19
def test_click_on_a_row_of_the_model_list_chooses_it(tmp_path):
    names = ["model-%02d" % i for i in range(10)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            row = next(y for y, r in enumerate(listed) if "model-04" in r
                       and "Model (" not in r and "available" not in r
                       and MODEL_FIELD_LABEL not in r)
            _click_cell(s, listed[row].index("model-04"), row)
            assert wait_screen(s, "model-04"), "the click did not choose the row"
            closed = s.display(drain=0)
    finally:
        srv.shutdown()
    assert not any(LIST_HINT in r for r in closed), \
        "the list is still open after a click chose a row:\n" + "\n".join(closed)
    assert "model-04" in _model_field_caption_of(closed), \
        "the Model field does not show the clicked model:\n" + "\n".join(closed)


def _model_field_caption_of(disp):
    return next((r for r in disp if MODEL_FIELD_LABEL in r), "")


# @scenario SC-ai-options-19
def test_wheel_moves_the_selection_of_the_model_list(tmp_path):
    names = ["model-%02d" % i for i in range(10)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            top = title_row(listed, "Model (10)")
            s.key(SGR_PRESS % (SGR_WHEEL_DOWN, 20, top + 3), delay=0.3)
            s.key("\r", delay=0.5)           # Enter chooses the selected row
            assert wait_screen(s, "model-03"), "the wheel did not move the selection"
            closed = s.display(drain=0)
    finally:
        srv.shutdown()
    assert "model-03" in _model_field_caption_of(closed), \
        "the Model field does not show the model three rows down:\n" + "\n".join(closed)


# @scenario SC-ai-options-19
def test_click_off_the_model_list_closes_it(tmp_path):
    names = ["model-%02d" % i for i in range(10)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            _click_cell(s, 1, len(listed) - 3)
            assert wait_until(s, lambda: not any(LIST_HINT in r for r in s.display(drain=0))), \
                "a click off the list did not close it:\n" + "\n".join(s.display(drain=0))
            closed = s.display(drain=0)
    finally:
        srv.shutdown()
    assert MODEL_FIELD_LABEL in "\n".join(closed), \
        "the dialog is gone after the list closed:\n" + "\n".join(closed)
    assert names[0] in _model_field_caption_of(closed), \
        "a click off the list changed the model:\n" + "\n".join(closed)


# @scenario SC-ai-options-19
def test_every_model_a_server_lists_is_offered(tmp_path):
    # The list was cut at 32 models with no word about the rest.  200 are
    # listed, and the one in use, the last, is the row marked on opening.
    names = ["model-%03d" % i for i in range(200)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, names[-1])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    top, bottom, _, _ = _box_frame(listed, "Model (200)", LIST_HINT)
    assert any("model-199" in r for r in listed[top + 1:bottom]), \
        "the 200th model is not in the list:\n" + "\n".join(listed)


# @scenario SC-ai-options-35
def test_every_provider_is_offered_and_chosen(tmp_path):
    # Thirty-two providers were all the list held; with more, the row of
    # "Save current as..." took the place of one and chose another.
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    count = 40
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : http://localhost:11434\n")
        for i in range(count):
            fh.write("AIProvider : prov%02d|http://localhost:%d/v1||\n" % (i, 8000 + i))
        fh.write("AIPolicy : ask\n")
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        assert wait_screen(s, PROVIDER_FIELD_LABEL), "the AI settings dialog did not open"
        opened = s.display(drain=0)
        s.key("\033v", delay=0.5)
        assert wait_screen(s, "AI providers"), "the provider list did not open"
        listed = s.display(drain=0)
        for _ in range(count - 1):
            s.key("\033[B", delay=0.05)      # Down to the last provider
        s.key("\r", delay=0.5)
        assert wait_screen(s, "prov%02d" % (count - 1)), \
            "the last provider was not chosen:\n" + "\n".join(s.display(drain=0))
        chosen = s.display(drain=0)
    field_row, _ = _field_cell(opened, PROVIDER_FIELD_LABEL, NO_PROVIDER_CAPTION)
    top, bottom, _, _ = _box_frame(listed, "AI providers", LIST_HINT)
    assert top == field_row + 1 or bottom == field_row - 1, \
        "the long provider list (rows %d to %d) is not beside the Provider field (row %d):\n%s" \
        % (top, bottom, field_row, "\n".join(listed))
    row = next((r for r in chosen if PROVIDER_FIELD_LABEL in r), "")
    assert "prov%02d" % (count - 1) in row, \
        "the Provider field does not show the last provider:\n" + "\n".join(chosen)


SGR_WHEEL_UP = 64


def _traced_env(tmp_path, endpoint, model):
    """The Ollama environment of a row, with the assistant's trace in the row's
    own folder, where `_models_set` reads which model the row chose."""
    env = _ollama_env(endpoint, model)
    env["XWPE_AI_TRACE"] = str(tmp_path / "ai.trace")
    return env


def _models_set(tmp_path):
    """The trace lines saying a model was chosen."""
    try:
        with open(str(tmp_path / "ai.trace"), errors="replace") as fh:
            return [ln for ln in fh if "model set" in ln]
    except OSError:
        return []


def _list_is_open(s):
    return any(LIST_HINT in r for r in s.display(drain=0))


def _held_press(s, x, y):
    """The button goes down on the 0-based cell (x, y) and stays down."""
    s.key(SGR_PRESS % (0, x + 1, y + 1), delay=0.3)


def _release(s, x, y):
    s.key(SGR_RELEASE % (x + 1, y + 1), delay=0.5)


# @scenario SC-ai-options-19
@pytest.mark.parametrize("rows,count,row", [(60, 300, 26), (330, 300, 125)])
def test_click_on_a_tall_list_chooses_the_row_under_it(tmp_path, rows, count, row):
    # Row 27 of a list was read as a click off it (its marker was the Esc key),
    # and a click past row 120 read outside the lookup's table.
    names = ["model-%03d" % i for i in range(count)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", rows=rows,
                        env_extra=_traced_env(tmp_path, endpoint, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            top, bottom, left, _ = _box_frame(listed, "Model (%d)" % count, LIST_HINT)
            assert row < bottom - top - 1, "the row is not shown:\n" + "\n".join(listed)
            _click_cell(s, left + 4, top + 1 + row)
            assert wait_until(s, lambda: not _list_is_open(s)), "the list stayed open"
    finally:
        srv.shutdown()
    assert any("model set model-%03d" % row in ln for ln in _models_set(tmp_path)), \
        "the click chose %r, not row %d" % (_models_set(tmp_path), row)


# @scenario SC-ai-options-19
def test_click_on_the_menu_bar_closes_the_list(tmp_path):
    names = ["model-%02d" % i for i in range(5)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, names[0])) as s:
            opened, _ = _open_model_box(s, "PgUp/PgDn")
            _click_cell(s, 30, 0)
            assert wait_until(s, lambda: not _list_is_open(s)), "the list stayed open"
            closed = s.display(drain=0)
    finally:
        srv.shutdown()
    assert not any(LIST_HINT in r for r in closed), \
        "a click on the menu bar left the list open:\n" + "\n".join(closed)
    assert closed == opened, "the dialog changed:\n" + "\n".join(closed)
    assert not _models_set(tmp_path), "the click chose a model"


# @scenario SC-ai-options-19
def test_press_on_the_menu_bar_released_on_a_row_chooses_nothing(tmp_path):
    names = ["model-%02d" % i for i in range(5)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            top, _, left, _ = _box_frame(listed, "Model (5)", LIST_HINT)
            _held_press(s, 30, 0)
            _release(s, left + 5, top + 4)
    finally:
        srv.shutdown()
    assert not _models_set(tmp_path), "the release on a row chose a model"


# @scenario SC-ai-options-19
def test_click_in_a_scrolled_list_chooses_the_row_shown_there(tmp_path):
    # In a list scrolled down, the first row shown is not row 0.
    names = ["model-%02d" % i for i in range(50)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            top, bottom, left, _ = _box_frame(listed, "Model (50)", LIST_HINT)
            shown = bottom - top - 1
            for _ in range(shown):
                s.key("\033[6~", delay=0.1)          # PgDn to the end
            first = 50 - shown
            assert wait_screen(s, "model-%02d" % first)
            _click_cell(s, left + 4, top + 1)
            assert wait_until(s, lambda: not _list_is_open(s)), "the list stayed open"
    finally:
        srv.shutdown()
    assert any("model set model-%02d" % first in ln for ln in _models_set(tmp_path)), \
        "the click chose %r, not model-%02d" % (_models_set(tmp_path), first)


# @scenario SC-ai-options-19
def test_wheel_up_moves_the_selection_of_the_model_list_back(tmp_path):
    names = ["model-%02d" % i for i in range(10)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, names[5])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            top = title_row(listed, "Model (10)")
            s.key(SGR_PRESS % (SGR_WHEEL_UP, 20, top + 3), delay=0.3)
            s.key("\r", delay=0.5)
            assert wait_until(s, lambda: not _list_is_open(s)), "the list stayed open"
    finally:
        srv.shutdown()
    assert any("model set model-02" in ln for ln in _models_set(tmp_path)), \
        "the wheel up left %r, not model-02" % _models_set(tmp_path)


def _provider_dialog(tmp_path, count):
    """A HOME that saves `count` providers, and the environment of a session
    on it."""
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 1\nAIEndpoint : http://localhost:11434\n")
        for i in range(count):
            fh.write("AIProvider : prov%02d|http://localhost:%d/v1||\n" % (i, 8000 + i))
        fh.write("AIPolicy : ask\n")
    return {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}


def _open_provider_list(s):
    s.key("\033o", delay=0.5)
    s.key("i", delay=0.6)
    assert wait_screen(s, PROVIDER_FIELD_LABEL), "the AI settings dialog did not open"
    s.key("\033v", delay=0.5)
    assert wait_screen(s, "AI providers"), "the provider list did not open"
    return s.display(drain=0)


# @scenario SC-ai-options-35
def test_click_on_a_row_of_the_provider_list_chooses_it(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=_provider_dialog(tmp_path, 6)) as s:
        listed = _open_provider_list(s)
        top, bottom, left, _ = _box_frame(listed, "AI providers", LIST_HINT)
        row = next(y for y in range(top + 1, bottom) if "prov03" in listed[y])
        _click_cell(s, left + 4, row)
        assert wait_screen(s, "prov03"), "the click did not choose the provider"
        chosen = s.display(drain=0)
    caption = next((r for r in chosen if PROVIDER_FIELD_LABEL in r), "")
    assert "prov03" in caption and not any(LIST_HINT in r for r in chosen), \
        "the clicked provider is not the Provider field's:\n" + "\n".join(chosen)


# @scenario SC-ai-options-35
def test_wheel_moves_the_selection_of_the_provider_list(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=_provider_dialog(tmp_path, 8)) as s:
        listed = _open_provider_list(s)
        top = title_row(listed, "AI providers")
        s.key(SGR_PRESS % (SGR_WHEEL_DOWN, 20, top + 3), delay=0.3)
        s.key("\r", delay=0.5)
        assert wait_screen(s, "prov03"), "the wheel did not move the selection"
        chosen = s.display(drain=0)
    caption = next((r for r in chosen if PROVIDER_FIELD_LABEL in r), "")
    assert "prov03" in caption, \
        "the Provider field does not show the provider three rows down:\n" + "\n".join(chosen)


# @scenario SC-ai-options-21
def test_an_answer_that_comes_while_the_button_is_down_stays_open(tmp_path):
    # The click found a waiting box.  The list that arrives while the button is
    # down is not the one the click was for: releasing must not close it.
    import threading
    names = ["model-%02d" % i for i in range(5)]
    gate = threading.Event()
    srv, port = _fake_listing_server(200, {"models": [{"name": n} for n in names]}, gate)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, "")) as s:
            _open_model_box(s, "listing models from")
            _held_press(s, 1, 22)
            gate.set()
            assert wait_screen(s, "PgUp/PgDn"), "the list did not come"
            _release(s, 1, 22)
            still = s.display(drain=0.6)
            s.key("\033", delay=0.4)
    finally:
        gate.set()
        srv.shutdown()
    assert any(LIST_HINT in r for r in still), \
        "the release closed the list that came meanwhile:\n" + "\n".join(still)


# @scenario SC-ai-options-21
def test_a_reason_that_comes_while_the_button_is_down_stays_open(tmp_path):
    import threading
    gate = threading.Event()
    srv, port = _fake_listing_server(200, {"models": []}, gate)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, "")) as s:
            _open_model_box(s, "listing models from")
            _held_press(s, 1, 22)
            gate.set()
            assert wait_screen(s, CLOSE_HINT), "the reason did not come"
            _release(s, 1, 22)
            still = s.display(drain=0.6)
            s.key(" ", delay=0.4)
    finally:
        gate.set()
        srv.shutdown()
    assert any(CLOSE_HINT in r for r in still), \
        "the release closed the reason box that came meanwhile:\n" + "\n".join(still)


# @scenario SC-ai-options-21
def test_a_click_while_the_list_is_awaited_leaves_the_waiting_box(tmp_path):
    import threading
    names = ["model-%02d" % i for i in range(5)]
    gate = threading.Event()
    srv, port = _fake_listing_server(200, {"models": [{"name": n} for n in names]}, gate)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_traced_env(tmp_path, endpoint, "")) as s:
            _open_model_box(s, "listing models from")
            # The editor gives a listing 5 s of its own, so the click is made at the user's pace.
            s.key_at_his_pace(SGR_PRESS % (0, 2, 23), SGR_RELEASE % (2, 23), pace=0.2)
            gate.set()
            assert wait_screen(s, "PgUp/PgDn"), \
                "the click closed the picker that waited for its list:\n" \
                + "\n".join(s.display(drain=0))
            s.key("\033", delay=0.4)
    finally:
        gate.set()
        srv.shutdown()


# @scenario SC-ai-options-21
@pytest.mark.parametrize("body,said", [
    ({"models": None}, "has no models"),
    ({"models": 5}, "unexpected model-list reply"),
    ({"models": "none"}, "unexpected model-list reply"),
    ({"models": {"name": "x"}}, "unexpected model-list reply"),
])
def test_a_list_that_is_not_an_array_is_an_answer_without_a_list(tmp_path, body, said):
    srv, port = _fake_listing_server(200, body)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "")) as s:
            _, failed = _open_model_box(s, CLOSE_HINT)
            reason = _box_body(failed, _box_frame(failed, "Model", CLOSE_HINT))
            s.key(" ", delay=0.4)
            alive = s.display(drain=0)
    finally:
        srv.shutdown()
    assert _says(reason, said), "the reason box says %r, not %r" % (reason, said)
    assert MODEL_FIELD_LABEL in "\n".join(alive), \
        "the editor did not survive the reply:\n" + "\n".join(alive)


def _same_but_the_model(opened, after):
    """The rows of the dialog that differ between two screens, the Model
    field's own row left out: the model is the one thing a click on the list
    changes."""
    return [(a.rstrip(), b.rstrip()) for a, b in zip(opened, after)
            if a != b and MODEL_FIELD_LABEL not in a]


def _double_click(s, x, y):
    """Both clicks of a double click in one read, on the 0-based cell (x, y)."""
    one = SGR_PRESS % (0, x + 1, y + 1) + SGR_RELEASE % (x + 1, y + 1)
    s.key(one + one, delay=0.8)


# @scenario SC-ai-options-19
@pytest.mark.parametrize("what", ["Containment:", "Ok"])
def test_double_click_on_a_list_row_leaves_what_lies_under_it(tmp_path, what):
    # The first click chooses the row and closes the list; the second lands on
    # what the list covered.  Over the Containment marks it changed the safety
    # setting, over the Ok/Cancel row it closed the dialog.
    names = ["model-%02d" % i for i in range(30)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", rows=40,
                        env_extra=_traced_env(tmp_path, endpoint, names[0])) as s:
            opened, listed = _open_model_box(s, "PgUp/PgDn")
            top, bottom, left, right = _box_frame(listed, "Model (30)", LIST_HINT)
            y = next(i for i, r in enumerate(opened)
                     if what in r and MODEL_FIELD_LABEL not in r and i > top)
            x = opened[y].rindex(what) if what == "Ok" else opened[y].index(") Off") - 1
            assert top < y < bottom and left < x < right, \
                "the list does not lie over the %s row:\n%s" % (what, "\n".join(listed))
            _double_click(s, x, y)
            after = s.display(drain=0.6)
    finally:
        srv.shutdown()
    assert _models_set(tmp_path), "the first click did not choose a row"
    assert MODEL_FIELD_LABEL in "\n".join(after), \
        "the dialog is gone after the double click:\n" + "\n".join(after)
    assert not _same_but_the_model(opened, after), \
        "the second click changed the dialog under the list: %r" \
        % _same_but_the_model(opened, after)


SLOW_KEY_MS = 700            # longer than the editor's double-click time
SLOW_CLICKS_SERVED_S = 4.5   # the four mouse reports, each read that slowly, and some


# @scenario SC-ai-options-19
@pytest.mark.parametrize("what,count", [("Containment:", 2), ("Ok", 2), ("Containment:", 3)])
def test_a_double_click_a_slow_editor_takes_late_is_still_one(tmp_path, what, count):
    """The editor takes longer than a double click over each key it reads, as
    on a loaded machine: the second click (and a third) was already sent when
    it had served the first, so it is still that click's double (triple) and
    changes nothing under the list."""
    names = ["model-%02d" % i for i in range(30)]
    srv, port = _fake_ollama_server(names)
    env = _traced_env(tmp_path, "http://127.0.0.1:%d" % port, names[0])
    env["XWPE_TEST_FAULT"] = "key-slow:%d" % SLOW_KEY_MS
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", rows=40,
                        env_extra=env) as s:
            opened, listed = _open_model_box(s, "PgUp/PgDn")
            top = _box_frame(listed, "Model (30)", LIST_HINT)[0]
            y = next(i for i, r in enumerate(opened)
                     if what in r and MODEL_FIELD_LABEL not in r and i > top)
            x = opened[y].rindex(what) if what == "Ok" else opened[y].index(") Off") - 1
            one = SGR_PRESS % (0, x + 1, y + 1) + SGR_RELEASE % (x + 1, y + 1)
            s.key(one * count, delay=SLOW_CLICKS_SERVED_S * count / 2)
            after = s.display(drain=0.6)
    finally:
        srv.shutdown()
    assert _models_set(tmp_path), "the first click did not choose a row"
    assert MODEL_FIELD_LABEL in "\n".join(after), \
        "the dialog is gone after the double click:\n" + "\n".join(after)
    assert not _same_but_the_model(opened, after), \
        "the second click changed the dialog under the list: %r" \
        % _same_but_the_model(opened, after)


# @scenario SC-ai-options-19
def test_two_separate_clicks_still_do_what_they_say(tmp_path):
    # A click that chooses a row, then a click on another row of the dialog
    # at once: the second is a deliberate click and acts.
    names = ["model-%02d" % i for i in range(30)]
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", rows=40,
                        env_extra=_traced_env(tmp_path, endpoint, names[0])) as s:
            opened, listed = _open_model_box(s, "PgUp/PgDn")
            top, _, left, _ = _box_frame(listed, "Model (30)", LIST_HINT)
            y = next(i for i, r in enumerate(opened) if "Containment:" in r)
            x = opened[y].index(") Off") - 1
            _click_cell(s, left + 4, top + 3)        # a row, one up from the others
            assert wait_until(s, lambda: not _list_is_open(s)), "the list stayed open"
            _click_cell(s, x, y)
            assert wait_until(s, lambda: "(*) Off" in "".join(s.display(drain=0))), \
                "the click on the Off mark did nothing:\n" + "\n".join(s.display(drain=0))
    finally:
        srv.shutdown()
    assert _models_set(tmp_path), "the first click did not choose a row"


TWO_BYTE = "\u00e9"                    # a letter of two bytes and one cell
CUT_MARK = "..."


def _model_list_rows(tmp_path, names):
    """The rows of the model list the stand-in server offers ``names`` in,
    read with the list open."""
    srv, port = _fake_ollama_server(names)
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, names[0])) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), "the AI settings dialog did not open"
            s.key("\033m", delay=0.5)
            assert wait_screen(s, "PgUp/PgDn"), "the model list did not open"
            listed = s.display(drain=0)
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    top, bottom, left, right = _box_frame(listed, "Model (%d)" % len(names), LIST_HINT)
    return [r[left + 1:right] for r in listed[top + 1:bottom]], listed


# @scenario SC-ai-options-58
def test_model_picker_row_is_cut_between_letters(tmp_path):
    """A model name of sixty two-byte letters, wider than the box, is cut
    where a letter ends and the cut is marked: no half letter, no escape."""
    rows, listed = _model_list_rows(tmp_path, ["aa-model", TWO_BYTE * 60])
    wide = [r for r in rows if TWO_BYTE in r]
    assert wide, "the wide name is not listed:\n" + "\n".join(listed)
    assert "\\x" not in "".join(rows) and "\ufffd" not in "".join(rows), \
        "a letter was cut in two:\n" + "\n".join(listed)
    assert wide[0].rstrip().endswith(CUT_MARK), \
        "the cut row does not end in the mark:\n" + "\n".join(listed)


def _model_caption_row(tmp_path, model):
    """The row of the settings dialog that carries the Model button, with
    the session's model set to ``model``."""
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=_ollama_env("http://127.0.0.1:1", model)) as s:
        s.key("\033o", delay=0.5)
        s.key("i", delay=0.6)
        assert wait_screen(s, MODEL_FIELD_LABEL), "the AI settings dialog did not open"
        shown = s.display(drain=0)
        s.key("\033", delay=0.4)
    row = next((r for r in shown if MODEL_FIELD_LABEL in r), None)
    assert row is not None, "no Model row:\n" + "\n".join(shown)
    return row, shown


# @scenario SC-ai-options-62
def test_model_button_draws_a_two_byte_name_in_all_its_cells(tmp_path):
    """A model of twenty two-byte letters is twenty cells of the button's
    twenty-four: all of them are on the button, none is cut for its bytes."""
    name = TWO_BYTE * 20
    row, shown = _model_caption_row(tmp_path, name)
    assert name in row, "the caption lost letters of the name:\n" + "\n".join(shown)


# @scenario SC-ai-options-63
def test_model_button_cuts_a_long_name_between_letters(tmp_path):
    """A model name wider than the button is cut where a letter ends and ends
    in the mark; no half letter is shown."""
    row, shown = _model_caption_row(tmp_path, "a" + TWO_BYTE * 40)
    assert "\\x" not in row and "\ufffd" not in row, \
        "a letter was cut in two:\n" + "\n".join(shown)
    assert CUT_MARK in row, "the cut is not marked:\n" + "\n".join(shown)


# @scenario SC-ai-options-64
def test_a_model_picked_in_wide_letters_is_the_whole_caption(tmp_path):
    """The Model button, made for a short ASCII name, takes a name of twenty
    two-byte letters picked from the list, whole."""
    name = TWO_BYTE * 20
    srv, port = _fake_ollama_server(["aa-model", name])
    endpoint = "http://127.0.0.1:%d" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_ollama_env(endpoint, "aa-model")) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), "the AI settings dialog did not open"
            s.key("\033m", delay=0.5)
            assert wait_screen(s, "PgUp/PgDn"), "the model list did not open"
            s.key("\033[B", delay=0.3)
            s.key("\r", delay=0.8)
            back = s.display(drain=0)
            alive = s.alive()
            s.key("\033", delay=0.4)
    finally:
        srv.shutdown()
    assert alive, "the editor did not survive the pick"
    assert any(name in r for r in back), \
        "the button does not carry the picked name:\n" + "\n".join(back)


LONG_WORDS = " ".join("w%03d" % n for n in range(1, 140))
LONG_LETTERS = TWO_BYTE * 500


# @scenario SC-ai-options-61
@pytest.mark.parametrize("message", [LONG_WORDS, LONG_LETTERS],
                         ids=["words", "two-byte-letters"])
def test_listing_reason_is_marked_when_cut(tmp_path, message):
    """A refusal longer than the editor keeps of it is cut where a character
    ends and ends in the mark, so the reader knows it goes on and never sees
    half a letter."""
    srv, port = _fake_listing_server(401, {"error": {"message": message}})
    endpoint = "http://127.0.0.1:%d/v1" % port
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                        env_extra=_openai_home(tmp_path, endpoint)) as s:
            _, failed = _open_model_box(s, CLOSE_HINT)
            s.key(" ", delay=0.4)
    finally:
        srv.shutdown()
    frame = _box_frame(failed, "Model", CLOSE_HINT)
    body = _box_body(failed, frame)
    assert "\\x" not in body and "\ufffd" not in body, \
        "a letter of the reason was cut in two:\n" + "\n".join(failed)
    assert body.rstrip().endswith(CUT_MARK), \
        "the cut reason does not end in the mark:\n" + "\n".join(failed)


# @scenario SC-ai-options-60
def test_provider_picker_row_is_cut_between_letters(tmp_path):
    """A provider named with sixty two-byte letters is cut where a letter
    ends and the cut is marked, as a model name is."""
    env = _provider_dialog(tmp_path, 1)
    cfg = os.path.join(env["HOME"], ".config", "xwpe", "xwperc")
    with open(cfg, "a") as fh:
        fh.write("AIProvider : %s|http://localhost:9000/v1||\n" % (TWO_BYTE * 60))
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        listed = _open_provider_list(s)
        s.key("\033", delay=0.4)
    top, bottom, left, right = _box_frame(listed, "AI providers", "Esc cancel")
    rows = [r[left + 1:right] for r in listed[top + 1:bottom]]
    wide = [r for r in rows if TWO_BYTE in r]
    assert wide, "the wide provider is not listed:\n" + "\n".join(listed)
    assert "\\x" not in "".join(rows) and "\ufffd" not in "".join(rows), \
        "a letter was cut in two:\n" + "\n".join(listed)
    assert wide[0].rstrip().endswith(CUT_MARK), \
        "the cut row does not end in the mark:\n" + "\n".join(listed)


# @scenario SC-ai-options-59
def test_model_picker_counts_a_name_in_the_cells_it_takes(tmp_path):
    """A name of thirty two-byte letters is thirty cells: the box is as wide
    as it needs and the whole name is read."""
    name = TWO_BYTE * 30
    rows, listed = _model_list_rows(tmp_path, ["aa-model", name])
    assert any(name in r for r in rows), \
        "the name is cut although it fits the screen:\n" + "\n".join(listed)
