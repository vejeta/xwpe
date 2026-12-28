"""With the OpenAI-compatible backend and nothing in Endpoint, the key that lists models looks for servers.

A user who has just started llama.cpp, LM Studio or vLLM on this machine should not have to know which port it
listens on.  The key asks the usual ports of the loopback together, each for at most a second, and what answers
is a row of the picker he knows: "llama.cpp at http://127.0.0.1:8080/v1 (qwen4-35b-a3b)".  Nothing is asked
before the key is pressed, nothing is set before a row is chosen, and the user's key is not sent to what is
found.  A test cannot take the usual ports (a real server may hold them and must not be asked), so the ports are
named by the test seam XWPE_AI_FIND_PORTS and the stand-ins listen on the ports it names.  The rows about the
usual ports themselves run the editor in a host whose only network is its own loopback.
"""
import os
import re
import shlex
import sys

import pytest

import wpe_driver
from build_config import requires
from find_stand_in import FLOOD_BYTES_MAX, NotAServer, Server, free_port
from host_tools import loopback_only_editor, needs
from wpe_driver import WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
MODEL = "qwen4-35b-a3b"
KEY_FIELD = "\033u"            # Alt-U: the Endpoint field
SEAM = "XWPE_AI_FIND_PORTS"
SECRET = "k-secret-of-the-configured-server"
OLLAMA_BACKEND = 0
OPENAI_BACKEND = 1
SEEN_WAIT_S = 8.0
NOTHING = "No model server on this machine answered"
LOOKING = "looking for a server on this machine"
STAND_IN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "find_stand_in.py")

pytestmark = requires("enable-ai")


@pytest.fixture
def servers():
    made = []

    def make(*a, **kw):
        srv = Server(*a, **kw)
        srv.start()
        made.append(srv)
        return srv
    yield make
    for srv in made:
        srv.stop()


@pytest.fixture
def others():
    made = []

    def make(kind):
        srv = NotAServer(kind)
        srv.start()
        made.append(srv)
        return srv
    yield make
    for srv in made:
        srv.stop()


def _config(tmp_path, endpoint="", backend=OPENAI_BACKEND):
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : %d\nAIEndpoint : %s\nAIPolicy : ask\n" % (backend, endpoint))
    return home


def _env(tmp_path, ports, endpoint="", **more):
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, endpoint), SEAM: ",".join(str(p) for p in ports),
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(more)
    return env


def _screen(s):
    return "\n".join(s.display())


def _words(text):
    """What the picker's box says, its wrapped lines joined: the dialog around it left out."""
    rows = text.split("\n")
    top = next(i for i, row in enumerate(rows) if "q Model q" in row)
    at = rows[top].index("q Model q")
    left = rows[top].rfind("l", 0, at)
    right = rows[top].find("k", at)
    inside = []
    for row in rows[top + 1:]:
        if row[left:left + 1] == "m":
            break
        inside.append(row[left + 1:right])
    return re.sub(r"\s+", " ", " ".join(inside)).strip()


def _await(s, done, what, turn_s=None):
    """Wait until @done holds for the screen and return that screen, the one it was seen on."""
    seen = []

    def ready():
        seen[:] = ["\n".join(s.screen.display)]
        return done(seen[0])
    kw = {"turn_s": turn_s} if turn_s else {}
    assert wait_until(s, ready, tmo=SEEN_WAIT_S, **kw), what + " never came:\n" + "".join(seen)
    return seen[0]


def _open_dialog(s):
    s.key("\033o", delay=0.5)
    s.key("i", delay=0.6)
    _await(s, lambda t: "AI settings" in t, "the AI settings")


def _empty_endpoint(s):
    s.key(KEY_FIELD, delay=0.3)
    for _ in range(60):
        s.key("\x08", delay=0.01)


def _ask(s, done):
    """Alt-M, the key that lists models; return the screen once @done holds for it."""
    s.key("\033m", delay=0.3)
    return _await(s, done, "the awaited state")


def _listed(t):
    return "Servers on this machine (" in t


def _nothing(t):
    return "No model server" in t


# @scenario SC-ai-options-find
def test_the_key_that_lists_models_lists_the_servers_that_answer_on_this_machine(tmp_path, servers):
    """Two servers answer, two ports are closed: one row for each server that answers, named for what its list
    says it is, with its address and its model, in the order of the ports."""
    llama = servers(["alpha"])
    other = servers(["opt", "second"], owned_by="vllm", meta=False)
    ports = [free_port(), llama.port, free_port(), other.port]
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, ports)) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    first = screen.find("llama.cpp at http://127.0.0.1:%d/v1 (alpha)" % llama.port)
    second = screen.find("vLLM at http://127.0.0.1:%d/v1 (opt, +1 more)" % other.port)
    assert 0 <= first < second, screen
    assert "Servers on this machine (2)" in screen, screen


# @scenario SC-ai-options-find
def test_nothing_is_asked_before_the_key_is_pressed(tmp_path, servers):
    srv = servers([MODEL])
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        s._drain(1.0)
        before = list(srv.asked)
        _ask(s, _listed)
    assert before == [] and srv.asked == ["/v1/models"], (before, srv.asked)


# @scenario SC-ai-options-find
def test_when_nothing_answers_the_reason_says_what_to_start_and_where_to_type_the_address(tmp_path):
    ports = [free_port(), free_port()]
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, ports)) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        said = _words(_ask(s, _nothing))
    assert NOTHING in said and "port %d or %d" % tuple(ports) in said, said
    assert "llama-server" in said and "Ollama" in said and "in Endpoint" in said, said


# @scenario SC-ai-options-find
def test_what_holds_a_port_and_is_no_model_server_is_left_out(tmp_path, servers, others):
    """A web page, a socket that accepts and never speaks, an answer and headers without end: none is a row,
    the server beside them is, and the editor does not take all that the endless ones send."""
    real = servers([MODEL])
    held = [others(k) for k in ("page", "endless-body", "endless-head")]
    silent = others("silent")
    for ports in ([held[0].port, silent.port, held[1].port, real.port], [held[2].port, real.port]):
        work = tmp_path / str(ports[0])
        work.mkdir()
        with WpeSession(str(work), SEED, env_extra=_env(work, ports)) as s:
            _open_dialog(s)
            _empty_endpoint(s)
            screen = _ask(s, _listed)
            assert "Servers on this machine (1)" in screen and "(%s)" % MODEL in screen, screen
            s.key("\033", delay=0.3)
            _await(s, lambda t: not _listed(t), "the closed picker")
    for flood in held[1:]:
        assert flood.left.wait(SEEN_WAIT_S), "the %s answer is still being read" % flood.kind
        assert flood.sent < FLOOD_BYTES_MAX // 4, (flood.kind, flood.sent)


# @scenario SC-ai-options-find
def test_a_server_that_does_not_answer_in_a_second_is_left_out(tmp_path, servers):
    quick = servers(["alpha"])
    slow = servers(["slow-model"], holds=True)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [slow.port, quick.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "(alpha)" in screen and "slow-model" not in screen, screen


# @scenario SC-ai-options-find
def test_esc_ends_the_look_and_leaves_the_dialog(tmp_path, servers):
    slow = servers(["slow-model"], holds=True)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [slow.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        s.key("\033m", delay=0.05)
        looking = _await(s, lambda t: LOOKING in t, "the waiting line", turn_s=0.1)   # it stands for one second
        s.key("\033", delay=0.3)
        after = _await(s, lambda t: "was cancelled" in t, "the word that it was cancelled")
    said = LOOKING + " ... (Esc cancels)"
    rows = looking.split("\n")
    at = next(i for i, row in enumerate(rows) if said in row)
    # The box is as wide as its line: its bottom right corner stands behind the last word.
    assert rows[at + 1].rfind("j") >= rows[at].index(said) + len(said), looking
    assert LOOKING not in after and "AI settings" in after, after


# @scenario SC-ai-options-find
def test_a_row_chosen_sets_the_endpoint_and_the_model_and_a_row_not_chosen_sets_nothing(tmp_path, servers):
    srv = servers([MODEL])
    url = "http://127.0.0.1:%d/v1" % srv.port
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        _ask(s, _listed)
        s.key("\033", delay=0.3)                                # Esc: the picker closes, nothing is chosen
        cancelled = _await(s, lambda t: not _listed(t), "the closed picker")
        _ask(s, _listed)
        s.key("\r", delay=0.3)                                  # Enter: the first row
        chosen = _await(s, lambda t: not _listed(t) and url in t, "the chosen address in the field")
    assert url not in cancelled and MODEL not in cancelled, cancelled
    assert MODEL in chosen, chosen


# @scenario SC-ai-options-find
def test_the_users_key_is_not_sent_to_what_is_found(tmp_path, servers):
    """The settings name a server of this machine, which may have the key; the user empties the field to look
    around, and what is found gets none."""
    srv = servers([MODEL])
    env = _env(tmp_path, [srv.port], endpoint="http://127.0.0.1:%d/v1" % free_port(), OPENAI_API_KEY=SECRET)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        _ask(s, _listed)
    assert srv.asked and not any(srv.authorization), srv.authorization


# @scenario SC-ai-options-find
def test_a_server_that_listens_at_the_ipv6_loopback_only_is_found(tmp_path, servers):
    srv = servers([MODEL], host="::1")
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "http://[::1]:%d/v1 (%s)" % (srv.port, MODEL) in screen, screen


# @scenario SC-ai-options-find
def test_a_server_that_answers_at_both_loopback_addresses_has_one_row(tmp_path, servers):
    v4 = servers([MODEL])
    v6 = servers([MODEL], host="::1", port=v4.port)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [v4.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "Servers on this machine (1)" in screen and "http://127.0.0.1:%d/v1" % v4.port in screen, screen
    assert "[::1]" not in screen and v6.port == v4.port, screen


# @scenario SC-ai-options-find
def test_a_proxy_of_the_environment_gets_none_of_the_questions(tmp_path, servers):
    srv = servers([MODEL])
    proxy = servers(["proxy-model"])
    at = "http://127.0.0.1:%d" % proxy.port
    env = _env(tmp_path, [srv.port], http_proxy=at, HTTP_PROXY=at, all_proxy=at, no_proxy="")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "(%s)" % MODEL in screen and proxy.asked == [], (proxy.asked, screen)


# @scenario SC-ai-options-find
def test_a_field_with_an_address_lists_that_server_as_it_always_did(tmp_path, servers):
    """Guard: only an empty Endpoint looks around."""
    named = servers(["named-model"])
    bystander = servers(["bystander-model"])
    env = _env(tmp_path, [bystander.port], endpoint="http://127.0.0.1:%d" % named.port)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        screen = _ask(s, lambda t: "named-model" in t)
    assert "Servers on this machine" not in screen, screen
    assert bystander.asked == [], bystander.asked


def _own_host(tmp_path, monkeypatch, *served):
    """Start the editor in a host of its own loopback where each "PORT:MODEL" of @served listens.
    Return the file the stand-ins write what they were asked to."""
    folder = tmp_path / "own-loopback"
    folder.mkdir()
    log, ready = str(folder / "asked"), str(folder / "ready")
    real = os.path.abspath(wpe_driver.WPE_BIN)
    serve = " ".join(shlex.quote(w) for w in (sys.executable, STAND_IN, log, ready) + served)
    start = folder / "serve-then-edit"
    os.mkfifo(ready)                  # reading it waits until the stand-ins listen
    start.write_text("#!/bin/sh\n%s >/dev/null 2>&1 &\nread up < %s\nexec %s \"$@\"\n"
                     % (serve, shlex.quote(ready), shlex.quote(real)))
    start.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", loopback_only_editor(folder, str(start)))
    return log


def _asked(log):
    if not os.path.exists(log):
        return []
    with open(log) as fh:
        return sorted(fh.read().splitlines())


# @scenario SC-ai-options-find
@needs("fact:stub-host")
def test_the_usual_ports_are_the_ones_asked(tmp_path, monkeypatch):
    """No seam: llama.cpp's, LM Studio's, vLLM's and Ollama's ports, each with a stand-in in a host of its own."""
    log = _own_host(tmp_path, monkeypatch, "8080:one", "1234:two", "8000:three", "11434:four")
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "Servers on this machine (4)" in screen, screen
    for port, model in ((8080, "one"), (1234, "two"), (8000, "three"), (11434, "four")):
        assert "http://127.0.0.1:%d/v1 (%s)" % (port, model) in screen, screen
    assert _asked(log) == sorted("%d /v1/models" % p for p in (8080, 1234, 8000, 11434)), _asked(log)


# @scenario SC-ai-options-find
@needs("fact:stub-host")
def test_ollama_with_an_empty_endpoint_lists_the_local_ollama_as_before(tmp_path, monkeypatch):
    """Guard: the Ollama backend does not look around: it asks its own usual address for its own list."""
    log = _own_host(tmp_path, monkeypatch, "8080:one", "11434:local-llama")
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, backend=OLLAMA_BACKEND)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, lambda t: "local-llama" in t)
    assert "Servers on this machine" not in screen and LOOKING not in screen, screen
    assert _asked(log) == ["11434 /api/tags"], _asked(log)
