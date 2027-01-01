"""With the OpenAI-compatible backend and nothing in Endpoint, the key that lists models looks for servers.

A user who has just started llama.cpp, LM Studio or vLLM on this machine should not have to know which port it
listens on.  The key asks the usual ports of the loopback together, each for at most a second, and what answers
is a row of the picker he knows: "llama.cpp at http://127.0.0.1:8080/v1 (qwen4-35b-a3b)".  Nothing is asked
before the key is pressed, nothing is set before a row is chosen, and the user's key is not sent to what is
found.  A field that still holds the default address is asked first, and the same look follows when nothing
answers there; an address the user typed is never looked past.

Every row runs the editor in a loopback room (tests/loopback_room.py): a server that runs on this machine is
out of its reach whatever the editor does.  Most rows name the ports to look at with the test seam
XWPE_AI_FIND_PORTS; the rows about the usual ports take those.
"""
import os
import re

import pytest

import wpe_driver
from build_config import requires
from find_stand_in import FLOOD_BYTES_MAX, NotAServer, Server, free_port
from host_tools import needs
from loopback_room import ROOM_NEEDS, Room
from wpe_driver import WpeSession, rows_without_a_side, wait_until

SEED = "int main(void){return 0;}\n"
MODEL = "qwen4-35b-a3b"
KEY_FIELD = "\033u"            # Alt-U: the Endpoint field
SEAM = "XWPE_AI_FIND_PORTS"
READ_ONLY = 0o400
SECRET = "k-secret-of-the-configured-server"
OLLAMA_BACKEND = 0
OPENAI_BACKEND = 1
SEEN_WAIT_S = 8.0
NOTHING = "No model server on this machine answered"
LOOKING = "looking for a server on this machine"
USUAL_PORTS = (8080, 1234, 8000, 11434, 20128)     # llama.cpp, LM Studio, vLLM, Ollama, OmniRoute
DEFAULT_PORT = 11434                        # the port of the address a new configuration holds
DEFAULT_ENDPOINT = "http://localhost:%d" % DEFAULT_PORT

pytestmark = [requires("enable-ai"), needs(*ROOM_NEEDS)]


@pytest.fixture(autouse=True)
def room(tmp_path, monkeypatch):
    """The row's editor starts in a room of its own."""
    made = Room()
    monkeypatch.setattr(wpe_driver, "WPE_BIN", made.program(tmp_path / "room", wpe_driver.WPE_BIN))
    yield made
    made.close()


@pytest.fixture
def servers(room):
    made = []

    def make(*a, **kw):
        srv = Server(room, *a, **kw)
        srv.start()
        made.append(srv)
        return srv
    yield make
    for srv in made:
        srv.stop()


@pytest.fixture
def others(room):
    made = []

    def make(kind, port=0):
        srv = NotAServer(room, kind, port)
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


def _between_sides(text, title, line):
    """Whether the row of @line has the left and the right side of the box whose title row holds @title."""
    rows = text.split("\n")
    top = next(y for y, row in enumerate(rows) if title in row)
    row = next(y for y, line_ in enumerate(rows) if line in line_)
    return not rows_without_a_side(rows, top, rows[top].index(title), [row])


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
    assert _between_sides(screen, "Servers on this machine", "llama.cpp at"), screen
    assert _between_sides(screen, "Servers on this machine", "vLLM at"), screen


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
    # The deadline the editor gave up at, in its own words: a wall clock of the row would count the load too.
    trace = (tmp_path / "ai.trace").read_text()
    assert "no answer from 127.0.0.1:%d within 1 s" % slow.port in trace, trace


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
    assert _between_sides(looking, "q Model q", said), looking      # ... between the box's two sides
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


# @scenario SC-ai-options-find
def test_the_usual_ports_are_the_ones_asked(tmp_path, servers):
    """No seam: llama.cpp's, LM Studio's, vLLM's, Ollama's and OmniRoute's ports, each with a stand-in."""
    models = ("one", "two", "three", "four", "five")
    stands = [servers([m], port=p) for p, m in zip(USUAL_PORTS, models)]
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "Servers on this machine (%d)" % len(USUAL_PORTS) in screen, screen
    for port, model in zip(USUAL_PORTS, models):
        assert "http://127.0.0.1:%d/v1 (%s)" % (port, model) in screen, screen
    assert [srv.asked for srv in stands] == [["/v1/models"]] * len(USUAL_PORTS),[srv.asked for srv in stands]


# @scenario SC-ai-options-find
def test_ollama_with_an_empty_endpoint_lists_the_local_ollama_as_before(tmp_path, servers):
    """Guard: an Ollama that answers at its usual address is listed in its own protocol, and nobody else is asked."""
    other = servers(["one"], port=USUAL_PORTS[0])
    ollama = servers(["local-llama"], port=DEFAULT_PORT)
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, backend=OLLAMA_BACKEND)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, lambda t: "local-llama" in t)
    assert "Servers on this machine" not in screen and LOOKING not in screen, screen
    assert ollama.asked == ["/api/tags"] and other.asked == [], (ollama.asked, other.asked)


def _untouched(tmp_path, backend=OPENAI_BACKEND):
    """The settings of a user who never wrote in Endpoint: the field holds the default address."""
    return {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, DEFAULT_ENDPOINT, backend)}


# @scenario SC-ai-options-find-default
def test_the_default_address_that_nothing_answers_at_leads_to_the_servers_that_do(tmp_path, servers):
    """A user of llama.cpp who never touched Endpoint: the key that lists models finds the server, and the row
    taken sets its address."""
    srv = servers([MODEL], port=USUAL_PORTS[0])
    url = "http://127.0.0.1:%d/v1" % srv.port
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path)) as s:
        _open_dialog(s)
        screen = _ask(s, _listed)
        s.key("\r", delay=0.3)
        _await(s, lambda t: not _listed(t) and url in t, "the chosen address in the field")
    assert "%s (%s)" % (url, MODEL) in screen, screen


# @scenario SC-ai-options-find-default
def test_the_default_address_that_answers_is_listed_as_it_always_was(tmp_path, servers):
    """Guard: with Ollama up nothing else is asked."""
    ollama = servers(["local-llama"], port=DEFAULT_PORT)
    other = servers(["bystander-model"], port=USUAL_PORTS[0])
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path)) as s:
        _open_dialog(s)
        screen = _ask(s, lambda t: "local-llama" in t)
    assert "Servers on this machine" not in screen, screen
    assert ollama.asked == ["/v1/models"] and other.asked == [], (ollama.asked, other.asked)


# @scenario SC-ai-options-find-default
def test_the_default_address_that_refuses_the_list_is_not_looked_past(tmp_path, servers):
    """Guard: what answers, even with a refusal, keeps its own words."""
    servers(["local-llama"], port=DEFAULT_PORT, status=401)
    other = servers(["bystander-model"], port=USUAL_PORTS[0])
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path)) as s:
        _open_dialog(s)
        screen = _ask(s, lambda t: "HTTP 401" in t)
    assert "Servers on this machine" not in screen and other.asked == [], (other.asked, screen)


# @scenario SC-ai-options-find-default
def test_the_default_address_and_no_server_anywhere_says_what_to_start(tmp_path):
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path)) as s:
        _open_dialog(s)
        said = _words(_ask(s, _nothing))
    assert NOTHING in said and "port 8080, 1234, 8000, 11434 or 20128" in said, said


# @scenario SC-ai-options-find-default
def test_an_address_the_user_typed_is_never_looked_past(tmp_path, servers):
    """The same port as the default, written another way, is the user's own: nothing answers there, the words
    say so and how to look around, and no other port is asked."""
    other = servers(["bystander-model"], port=USUAL_PORTS[0])
    typed = "http://127.0.0.1:%d" % DEFAULT_PORT
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, typed)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        said = _words(_ask(s, lambda t: "Nothing answered" in t))
    assert "127.0.0.1:%d" % DEFAULT_PORT in said and "empty Endpoint" in said, said
    assert "look for servers on this computer" in said, said
    assert other.asked == [], other.asked


# @scenario SC-ai-options-find-default
def test_a_new_configuration_with_no_ollama_there_finds_the_local_server(tmp_path, servers):
    """Settings nobody touched, no Ollama, llama.cpp running: Alt-M, Enter, Ok, and it is the server in use."""
    srv = servers(["bystander-model"], port=USUAL_PORTS[0])
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path, OLLAMA_BACKEND)) as s:
        _open_dialog(s)
        _ask(s, _listed)
        s.key("\r", delay=0.3)
        _await(s, lambda t: not _listed(t) and "127.0.0.1:%d/v1" % srv.port in t, "the chosen address")
        _ok(s)
    saved = _saved(tmp_path)
    assert "AIBackend : 1" in saved and "AIEndpoint : http://127.0.0.1:%d/v1" % srv.port in saved, saved


def _ok(s):
    s.key("\033o", delay=0.4)
    _await(s, lambda t: "AI settings" not in t, "the end of the dialog")


def _saved(tmp_path):
    return (tmp_path / "home" / ".config" / "xwpe" / "xwperc").read_text()


# @scenario SC-ai-options-protocol
@pytest.mark.parametrize("tags,backend,then,asked", [
    ("ollama", 0, 0, ["/api/tags"]), ("both", 0, 1, ["/api/tags", "/v1/models"]),
    ("none", 0, 1, ["/api/tags", "/v1/models"]), ("error-200", 0, 1, ["/api/tags", "/v1/models"]),
    ("ollama", 1, 1, ["/v1/models"]), ("only", 1, 0, ["/v1/models", "/api/tags"])],
    ids=["ollama", "llama.cpp", "gateway", "lm-studio", "saved-as-openai", "ollama-api-only"])
def test_the_list_of_models_tells_which_protocol_the_server_speaks(tmp_path, servers, tags, backend, then, asked):
    """The user names an address; what answers there decides how it is asked from then on, and Ok keeps it."""
    srv = servers([MODEL], tags=tags)
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, "http://127.0.0.1:%d" % srv.port, backend)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _ask(s, lambda t: MODEL in t)
        s.key("\r", delay=0.4)
        _ok(s)
    assert srv.asked[:len(asked)] == asked and "AIBackend : %d\n" % then in _saved(tmp_path), (srv.asked, _saved(tmp_path))


# @scenario SC-ai-options-protocol
def test_a_gateway_that_wants_a_key_is_named_and_lists_its_models_once_the_key_is_typed(tmp_path, servers):
    """OmniRoute's shape: no list without a key, whatever is asked; the key goes to it when it was typed for it."""
    srv = servers([MODEL], tags="none", key=SECRET)
    url = "http://127.0.0.1:%d" % srv.port
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, url, OLLAMA_BACKEND)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        said = _words(_ask(s, lambda t: "HTTP 401" in t))
        before = list(srv.authorization)
        s.key("\033", delay=0.5)
        s.key("\033k", delay=0.3)
        s.key(SECRET, delay=0.4)
        _ask(s, lambda t: MODEL in t)
    assert "127.0.0.1:%d" % srv.port in said and "Ollama" not in said, said
    assert not any(before) and srv.authorization[-1] == "Bearer " + SECRET, srv.authorization


# @scenario SC-ai-options-protocol
def test_a_key_of_another_server_does_not_go_with_the_second_question(tmp_path, servers):
    srv = servers([MODEL], tags="none")
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, "http://127.0.0.1:%d" % srv.port, OLLAMA_BACKEND),
           "OPENAI_API_KEY": SECRET}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _ask(s, lambda t: MODEL in t)
    assert len(srv.asked) == 2 and not any(srv.authorization), (srv.asked, srv.authorization)


# @scenario SC-ai-options-find-answered
def test_a_server_that_wants_a_key_has_its_row_beside_one_that_lists_models(tmp_path, servers):
    """llama.cpp and a gateway run together: both are rows, and taking the gateway's says to type its key."""
    llama, gateway = servers([MODEL]), servers(["x"], key=SECRET)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [llama.port, gateway.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
        s.key("\033[B", delay=0.3)
        s.key("\r", delay=0.5)
        _await(s, lambda t: "wants a key: type it" in t, "what to do")
        s.key("\r", delay=0.4)
        after = _await(s, lambda t: "wants a key: type it" not in t, "the dialog behind the box")
    assert MODEL in screen and "http://127.0.0.1:%d/v1 (wants a key)" % gateway.port in screen, screen
    assert "127.0.0.1:%d/v1" % gateway.port in after and not any(gateway.authorization), after


# @scenario SC-ai-options-find-default
@pytest.mark.parametrize("gateway", [False, True], ids=["llama.cpp", "wants-a-key"])
def test_an_ollama_without_models_does_not_hide_the_other_servers(tmp_path, servers, gateway):
    """Settings nobody touched, an Ollama with nothing in it, and the server he uses beside it: both are rows."""
    servers([], port=DEFAULT_PORT)
    other = servers([MODEL], port=USUAL_PORTS[4 if gateway else 0], key=SECRET if gateway else None)
    url = "http://127.0.0.1:%d/v1" % other.port
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path, OLLAMA_BACKEND)) as s:
        _open_dialog(s)
        screen = _ask(s, lambda t: _listed(t) or "ollama pull" in t)
        s.key("\033[B", delay=0.3)
        s.key("\r", delay=0.5)
        hint = _await(s, lambda t: not _listed(t) and "ollama pull" in t, "how to get a model")
        s.key("\r", delay=0.5)
        after = _await(s, lambda t: "ollama pull" not in t, "the dialog behind the box")
    assert "%s (%s)" % (url, "wants a key" if gateway else MODEL) in screen, screen
    assert "Ollama at %s (no models: ollama pull <name>)" % DEFAULT_ENDPOINT in screen, screen
    assert "Ollama at %s" % DEFAULT_ENDPOINT in hint and DEFAULT_ENDPOINT in after, (hint, after)
    assert not any(other.authorization), other.authorization


# @scenario SC-ai-options-find-default
def test_an_ollama_without_models_alone_says_how_to_get_one(tmp_path, servers):
    servers([], port=DEFAULT_PORT)
    with WpeSession(str(tmp_path), SEED, env_extra=_untouched(tmp_path, OLLAMA_BACKEND)) as s:
        _open_dialog(s)
        said = _words(_ask(s, lambda t: "q Model q" in t and "ollama pull" in t))
    assert said.startswith("Ollama at %s has no models. Install one with: ollama pull <name>" % DEFAULT_ENDPOINT), said


# @scenario SC-ai-options-protocol
@pytest.mark.parametrize("backend", [OLLAMA_BACKEND, OPENAI_BACKEND], ids=["ollama", "openai"])
def test_a_typed_address_that_wants_a_key_says_where_to_type_it_and_a_refused_key_says_so(tmp_path, servers, backend):
    srv = servers([MODEL], tags="none", key=SECRET)
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, "http://127.0.0.1:%d" % srv.port, backend)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        without = _words(_ask(s, lambda t: "HTTP 401" in t))
        s.key("\033", delay=0.5)
        s.key("\033k", delay=0.3)
        s.key("wrong-key", delay=0.4)
        wrong = _words(_ask(s, lambda t: "HTTP 401" in t))
    assert "It wants a key: type it in API key (Alt-K)" in without and "refused" not in without, without
    assert "The key was refused" in wrong and "API key (Alt-K)" in wrong and "wants a key" not in wrong, wrong


# @scenario SC-ai-options-protocol
def test_an_ollama_in_trouble_keeps_its_protocol(tmp_path, servers):
    """An error of the server itself does not tell which protocol it speaks: nothing else is asked."""
    srv = servers([MODEL], status=503)
    env = {"XWPE_AI_ENABLE": "1", "HOME": _config(tmp_path, "http://127.0.0.1:%d" % srv.port, OLLAMA_BACKEND)}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _ask(s, lambda t: "HTTP 503" in t)
    assert srv.asked == ["/api/tags"], srv.asked


def _type_endpoint(s, url):
    _empty_endpoint(s)
    s.key(url, delay=0.4)


def _question(s):
    """Open the chat and ask something."""
    s.key("\033a", delay=0.4)
    s.key("c", delay=0.8)
    s.key("hello", delay=0.4)
    s.key("\r", delay=0.4)


def _asked_in(s, srv):
    """The path the question itself went to; the model's window (/api/show) may be read before it."""
    def chats():
        return [path for path in srv.posted if path != "/api/show"]
    assert wait_until(s, chats, tmo=SEEN_WAIT_S), "\n".join(s.display())
    return chats()[0]


def _settings_with_a_model(tmp_path, endpoint=DEFAULT_ENDPOINT, more=""):
    env = _untouched(tmp_path, OLLAMA_BACKEND)
    with open(os.path.join(env["HOME"], ".config", "xwpe", "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIBackend : 0\nAIEndpoint : %s\nAIPolicy : ask\nAIModel : %s\n%s" % (
            endpoint, MODEL, more))
    return env


# @scenario SC-ai-options-protocol
def test_a_new_address_confirmed_without_its_list_is_asked_once_which_protocol_it_speaks(tmp_path, servers):
    """He types the address of his llama.cpp at a port of his own and presses Ok: the first question already goes
    out in its protocol, the model stays the one he named, and the settings keep what was learnt."""
    srv = servers(["another-model"], tags="both")
    with WpeSession(str(tmp_path), SEED, env_extra=_settings_with_a_model(tmp_path)) as s:
        _open_dialog(s)
        _type_endpoint(s, "http://127.0.0.1:%d" % srv.port)
        _ok(s)
        _question(s)
        assert _asked_in(s, srv) == "/v1/chat/completions" and "/api/tags" in srv.asked, (srv.posted, srv.asked)
    saved = _saved(tmp_path)
    assert "AIBackend : 1\n" in saved and "AIModel : %s\n" % MODEL in saved, saved


# @scenario SC-ai-options-protocol
def test_what_was_learnt_is_not_saved_where_the_settings_hold_until_he_quits(tmp_path, servers):
    """His settings file is read-only and he said yes to "until you quit": the question goes out in the server's
    protocol, and no box comes up behind it about a file he knows he cannot write."""
    srv = servers([MODEL], tags="both")
    env = _settings_with_a_model(tmp_path)
    folder = tmp_path / "home" / ".config" / "xwpe"
    before = _saved(tmp_path)
    (folder / "xwperc").chmod(READ_ONLY)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _type_endpoint(s, "http://127.0.0.1:%d" % srv.port)
        s.key("\033o", delay=0.8)
        _await(s, lambda t: "q Message q" in t, "the word that nothing was saved")
        s.key("\r", delay=0.6)
        _await(s, lambda t: "Use these settings until you" in t, "the question")
        s.key("y", delay=0.6)
        _await(s, lambda t: "AI settings" not in t, "the end of the dialog")
        _question(s)
        assert _asked_in(s, srv) == "/v1/chat/completions", srv.posted
        s._drain(0.5)
        screen = "\n".join(s.display())
    assert "q Message q" not in screen and "q Error q" not in screen, screen
    assert _saved(tmp_path) == before


# @scenario SC-ai-options-protocol
def test_saved_settings_are_not_asked_which_protocol_they_mean(tmp_path, servers):
    """Guard: the settings of an earlier version send their first question as they always did."""
    srv = servers([MODEL], tags="both")
    env = _settings_with_a_model(tmp_path, "http://127.0.0.1:%d" % srv.port)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _question(s)
        assert _asked_in(s, srv) == "/api/chat" and "/api/tags" not in srv.asked, (srv.posted, srv.asked)


# @scenario SC-ai-options-protocol
def test_a_provider_saved_from_an_ollama_comes_back_as_one(tmp_path, servers):
    """Save current as..., another start with other settings, the provider picked: it is asked as an Ollama."""
    srv = servers([MODEL], tags="only")
    url = "http://127.0.0.1:%d" % srv.port
    with WpeSession(str(tmp_path), SEED, env_extra=_settings_with_a_model(tmp_path, url)) as s:
        _open_dialog(s)
        s.key("\033v", delay=0.5)
        s.key("\r", delay=0.6)
        s.key("mybox\r", delay=0.8)
        _await(s, lambda t: "Save provider as" not in t and "mybox" in t, "the saved provider")
    line = "AIProvider : mybox|%s|%s||ollama\n" % (url, MODEL)
    saved = _saved(tmp_path)
    assert line in saved, saved
    path = tmp_path / "home" / ".config" / "xwpe" / "xwperc"
    path.write_text("[Programming]\nAIBackend : 1\nAIEndpoint : http://127.0.0.1:9/v1\nAIPolicy : ask\n" + line)
    env = {"XWPE_AI_ENABLE": "1", "HOME": str(tmp_path / "home")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        s.key("\033v", delay=0.5)
        s.key("\r", delay=0.6)
        _await(s, lambda t: "mybox" in t and url in t, "the picked provider")
        _ok(s)
    saved = _saved(tmp_path)
    assert "AIBackend : 0\n" in saved and line in saved, saved


def _said_of_the_look(tmp_path, ports):
    """Ask with an empty Endpoint and return the words of the box that says why there is no list."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, ports)) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        return _words(_ask(s, lambda t: "q Model q" in t and LOOKING not in t))


# @scenario SC-ai-options-find-answered
def test_a_server_that_wants_a_key_is_named_with_where_to_type_it(tmp_path, servers):
    """One server answered, with a refusal: the box does not say that none did.  A web server on an earlier
    port, which only does not know the path, does not take its place."""
    page = servers(["none"], status=404)
    locked = servers([MODEL], owned_by="vllm", status=401)
    said = _said_of_the_look(tmp_path, [page.port, locked.port])
    assert NOTHING not in said, said
    assert "http://127.0.0.1:%d/v1 answered, but gave no model: HTTP 401 from 127.0.0.1:%d:" % (
        locked.port, locked.port) in said, said
    assert "wants a key" in said and "in Endpoint (Alt-U)" in said and "in API key (Alt-K)" in said, said


# @scenario SC-ai-options-find-answered
@pytest.mark.parametrize("null", [False, True], ids=["empty", "null"])
def test_a_server_with_no_model_is_named_with_how_to_get_one(tmp_path, servers, null):
    """An Ollama with nothing pulled answers its list empty, or null."""
    srv = servers([], null=null)
    said = _said_of_the_look(tmp_path, [srv.port])
    assert NOTHING not in said, said
    assert "http://127.0.0.1:%d/v1 answered, but gave no model: it lists none" % srv.port in said, said
    assert "ollama pull <model>" in said, said


# @scenario SC-ai-options-find-answered
def test_a_name_of_blanks_is_not_a_model(tmp_path, servers):
    srv = servers(["   ", "alpha"])
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "/v1 (alpha)" in screen, screen


def _cancel_and_reopen(s):
    """Esc closes the picker's box already closed by the caller; here Esc leaves the dialog, then it is opened
    again, which shows what the session holds."""
    s.key("\033", delay=0.3)
    _await(s, lambda t: "AI settings" not in t, "the closed settings")
    _open_dialog(s)
    return _screen(s)


# @scenario SC-ai-options-find-cancel
def test_cancel_takes_back_the_server_and_the_model_picked_in_the_dialog(tmp_path, servers):
    srv = servers([MODEL])
    url = "http://127.0.0.1:%d/v1" % srv.port
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        _ask(s, _listed)
        s.key("\r", delay=0.3)
        _await(s, lambda t: not _listed(t) and url in t, "the chosen address in the field")
        again = _cancel_and_reopen(s)
    assert url not in again and MODEL not in again, again


# @scenario SC-ai-options-find-cancel
def test_cancel_takes_back_a_typed_address_that_was_asked_for_its_models(tmp_path, servers):
    """Alt-M commits the field to ask that server; Cancel takes the commit back."""
    srv = servers(["typed-model"])
    typed = "http://127.0.0.1:%d" % srv.port
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [free_port()])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        s.key(typed, delay=0.3)
        _ask(s, lambda t: "typed-model" in t)
        s.key("\r", delay=0.3)
        _await(s, lambda t: "q Model q" not in t and "typed-model" in t, "the model on its button")
        again = _cancel_and_reopen(s)
    assert typed not in again and "typed-model" not in again, again


def _box_of(rows, title):
    """The frame whose title row holds @title, as (top row, column inside its title, bottom row or None)."""
    top = next(y for y, row in enumerate(rows) if title in row)
    at = rows[top].index(title)
    left = rows[top].rfind("l", 0, at + 1)
    bottom = next((y for y in range(top + 1, len(rows)) if rows[y][left] == "m"), None)
    return top, left, bottom


def _whole_frame(text, title):
    """Whether the box has both sides on every row between its corners, and both bottom corners."""
    rows = text.split("\n")
    top, left, bottom = _box_of(rows, title)
    if bottom is None:
        return False
    right = rows[top].find("k", left)
    return rows[bottom][right] == "j" and not rows_without_a_side(rows, top, left + 1, range(top + 1, bottom))


SMALL = {"cols": 40, "rows": 12}


# @scenario SC-ai-options-find-small
def test_on_a_small_screen_the_waiting_line_of_the_look_stays_inside_its_box(tmp_path, servers):
    slow = servers(["slow-model"], holds=True)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [slow.port]), **SMALL) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        s.key("\033m", delay=0.05)
        looking = _await(s, lambda t: "q Model q" in t and "looking" in t, "the waiting line", turn_s=0.1)
    assert "(Esc cancels)" in looking and _whole_frame(looking, "q Model q"), looking


# @scenario SC-ai-options-find-small
def test_on_a_small_screen_the_waiting_line_keeps_the_port_and_the_way_out(tmp_path, servers):
    """The server the settings name, which may take five seconds; Enter meanwhile says it has not come."""
    slow = servers(["slow-model"], holds=True)
    at = "127.0.0.1:%d" % slow.port
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [free_port()], endpoint="http://" + at),
                    **SMALL) as s:
        _open_dialog(s)
        s.key("\033m", delay=0.05)
        _await(s, lambda t: "q Model q" in t, "the waiting box", turn_s=0.1)
        s.key("\r", delay=0.05)
        waiting = _await(s, lambda t: "(Esc cancels)" in t and "list" in t, "the word that it has not come",
                         turn_s=0.1)
        s.key("\033", delay=0.3)
    assert "%s (Esc cancels)" % at.split("127.")[1] in waiting, waiting
    assert _whole_frame(waiting, "q Model q"), waiting


# @scenario SC-ai-options-find-small
def test_on_a_small_screen_the_keys_of_the_list_stay_inside_its_box(tmp_path, servers):
    srv = servers([MODEL])
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port]), **SMALL) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, lambda t: "Servers on this" in t and "http://" in t)
    assert "Esc cancel" in screen and _whole_frame(screen, "Servers on this"), screen
    assert "http://127.0.0.1:%d/" % srv.port in screen, screen


# @scenario SC-ai-options-find-small
def test_a_row_too_long_for_its_box_keeps_the_maker_while_the_port_fits(tmp_path, servers):
    """A long model name is what gives way first: the maker stands as long as the address's port is shown."""
    srv = servers(["qwen4-35b-a3b-instruct-with-a-very-long-quantisation-name-q8_0-gguf"])
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, [srv.port])) as s:
        _open_dialog(s)
        _empty_endpoint(s)
        screen = _ask(s, _listed)
    assert "llama.cpp at http://127.0.0.1:%d/v1 (qwen4" % srv.port in screen and "q8_0" not in screen, screen


# @scenario SC-ai-options-find-default
@needs("fact:port-rules")
def test_the_default_address_refused_inside_the_connect_leads_to_the_servers_too(tmp_path, room, servers):
    """Where the connect fails at once the listing never begins, and the look takes its place from there."""
    room.refuse_at_once(DEFAULT_PORT)
    srv = servers([MODEL], port=USUAL_PORTS[0])
    env = dict(_untouched(tmp_path), XWPE_AI_TRACE=str(tmp_path / "ai.trace"))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        screen = _ask(s, _listed)
    assert "http://127.0.0.1:%d/v1 (%s)" % (srv.port, MODEL) in screen, screen
    trace = (tmp_path / "ai.trace").read_text()
    assert "err=cannot connect to localhost:%d (Permission denied)" % DEFAULT_PORT in trace, trace
