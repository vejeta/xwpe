"""A key goes only to the server it was typed for, and Options > AI stores key and address together.

What a user expects of a key: it reaches the server they typed it for and no other.  A named provider never
borrows the unnamed key file or the key variable, a new address does not inherit the old one's key, a key file
is written only when the settings that name its address were saved, and "Save current as..." under the active
name moves address, model and key at once.  The stand-in servers record every key they were sent.
"""
import json
import os
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest

import wpe_driver
from build_config import requires
from find_stand_in import Server
from host_tools import needs
from loopback_room import ROOM_NEEDS, Room
from wpe_driver import WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
KEY = "sk-typed-for-one-server"
SAVED = "sk-saved-for-one"
UNNAMED = "sk-of-the-unnamed-file"
SEEN_WAIT_S = 12.0
QUIET = "http://127.0.0.1:1/v1"                  # nothing is ever asked there
LONG_NAME = "a-very-long-provider-name"

pytestmark = [requires("enable-ai")]


class Refusing:
    """A server on 127.0.0.1 that wants a key it does not get: every request is answered 401."""

    def __init__(self):
        self.sent = []                           # the Authorization header of each request
        self.seen = []                           # and all its headers, names in lower case
        outer = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def refuse(self):
                outer.seen.append({k.lower(): v for k, v in self.headers.items()})
                outer.sent.append(self.headers.get("Authorization", ""))
                self.rfile.read(int(self.headers.get("Content-Length", 0)))
                body = json.dumps({"error": {"message": "Invalid API Key"}}).encode()
                self.send_response(401)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            do_GET = do_POST = refuse

        self.httpd = HTTPServer(("127.0.0.1", 0), H)
        self.url = "http://127.0.0.1:%d/v1" % self.httpd.server_address[1]
        self.hostport = "127.0.0.1:%d" % self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def got(self, key):
        return any(key in header for header in self.sent)

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


@pytest.fixture
def server():
    stand_in = Refusing()
    yield stand_in
    stand_in.stop()


class Config:
    """The row's own config folder: the settings file and the key files beside it."""

    def __init__(self, tmp_path, endpoint=QUIET, active=None, providers=(), keys=()):
        self.home = tmp_path / "home"
        self.folder = self.home / ".config" / "xwpe"
        self.folder.mkdir(parents=True)
        lines = ["[Programming]", "AIBackend : 1", "AIEndpoint : " + endpoint, "AIModel : model-before",
                 "AIPolicy : ask"]
        lines += ["AIProvider : %s|%s|%s-model|" % (name, url, name) for name, url in providers]
        if active:
            lines.append("AIProviderName : " + active)
        (self.folder / "xwperc").write_text("\n".join(lines) + "\n")
        for name, key in keys:
            self.key_path(name).write_text(key + "\n")

    def env(self, key_variable=""):
        return {"XWPE_AI_ENABLE": "1", "HOME": str(self.home), "OPENAI_API_KEY": key_variable}

    def lines(self):
        return (self.folder / "xwperc").read_text().splitlines()

    def key_path(self, provider=None):
        return self.folder / ("openai-api-key" + ("-" + provider if provider else ""))

    def key(self, provider=None):
        """The text of a provider's key file, or None when there is none."""
        path = self.key_path(provider)
        return path.read_text().split("\n")[0].strip() if path.exists() else None

    def add(self, line):
        with (self.folder / "xwperc").open("a") as fh:
            fh.write(line + "\n")


def _await(s, done, what):
    seen = []

    def ready():
        seen[:] = ["\n".join(s.screen.display)]
        return done(seen[0])
    assert wait_until(s, ready, tmo=SEEN_WAIT_S), what + " never came:\n" + "".join(seen)
    return seen[0]


def _open_dialog(s):
    s.key("\033o", delay=0.5)
    s.key("i", delay=0.6)
    _await(s, lambda t: "AI settings" in t, "the AI settings")


def _type_key(s, key=KEY):
    s.key("\033k", delay=0.3)
    s.key(key, delay=0.3)


def _type_endpoint(s, url):
    s.key("\033u", delay=0.3)
    s.key("\x05", delay=0.1)                     # the end of the field, then rub the old address out
    s.key("\x7f" * 60, delay=0.3)
    s.key(url, delay=0.3)


def _pick(s, row):
    """Alt-V and the @row-th entry of the provider list, counted from the first."""
    s.key("\033v", delay=0.3)
    _await(s, lambda t: "AI providers" in t, "the provider list")
    for _ in range(row):
        s.key("\033[B", delay=0.1)
    s.key("\r", delay=0.3)


def _save_as(s, row, name):
    _pick(s, row)                                # "[ + Save current as... ]" is the last row
    s.key(name, delay=0.3)
    s.key("\r", delay=0.8)


def _ok(s):
    s.key("\033o", delay=0.8)
    _await(s, lambda t: "AI settings" not in t, "the closed settings")


def _cancel(s):
    s.key("\033", delay=0.8)
    _await(s, lambda t: "AI settings" not in t, "the closed settings")


def _ask(s):
    """Alt-A a, a question; returns the screen once the server's refusal is on it."""
    s.key("\033a", delay=0.6)
    s.key("a", delay=0.8)
    s.key("hi", delay=0.3)
    s.key("\r", delay=0.5)
    return _await(s, lambda t: "Invalid API Key" in t, "the server's refusal")


def _words(screen):
    """The screen's text as one line, so a sentence the pane wrapped is found whole: the frame's two columns and
    the mark of a wrapped line are left out."""
    return " ".join(" ".join(line[1:-1].strip(" |") for line in screen.splitlines()).split())


# @scenario SC-ai-options-key-server
def test_a_key_typed_with_no_provider_is_not_sent_to_the_provider_picked_next(tmp_path, server):
    config = Config(tmp_path, providers=[("two", server.url)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        _pick(s, 0)
        _ok(s)
        screen = _ask(s)
    assert server.sent and not server.got(KEY), server.sent
    assert "no key is saved for two" in _words(screen), screen


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("variable", ["", UNNAMED], ids=["unnamed-file", "key-variable"])
def test_a_named_provider_with_no_key_of_its_own_gets_no_other(tmp_path, server, variable):
    config = Config(tmp_path, endpoint=server.url, active="two", providers=[("two", server.url)],
                    keys=[(None, UNNAMED)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env(variable)) as s:
        screen = _ask(s)
    assert server.sent and not server.got(UNNAMED), server.sent
    assert "no key is saved for two" in _words(screen) and "API key field" in _words(screen), screen


# @scenario SC-ai-options-key-server
def test_the_saved_key_of_a_provider_is_not_sent_to_an_address_typed_over_its_own(tmp_path, server):
    config = Config(tmp_path, endpoint=QUIET, active="one", providers=[("one", QUIET)], keys=[("one", SAVED)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _ok(s)
        screen = _ask(s)
    assert server.sent and not server.got(SAVED), server.sent
    assert "the key saved for one is for 127.0.0.1:1" in _words(screen), screen
    assert "AIProvider : one|%s|one-model|" % QUIET in config.lines() and config.key("one") == SAVED


# @scenario SC-ai-options-key-server
def test_a_key_typed_with_a_new_address_moves_the_provider_to_it_at_ok(tmp_path, server):
    config = Config(tmp_path, active="one", providers=[("one", QUIET)], keys=[("one", SAVED)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _type_key(s, "\x05" + "\x7f" * 40 + KEY)
        _ok(s)
        _ask(s)
    assert server.got(KEY) and config.key("one") == KEY, (server.sent, config.key("one"))
    assert "AIProvider : one|%s|one-model|" % server.url in config.lines(), config.lines()


# @scenario SC-ai-options-key-server
def test_a_session_key_does_not_follow_a_later_change_of_address(tmp_path, server):
    config = Config(tmp_path, active="one", providers=[("one", QUIET)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        _ok(s)
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _ok(s)
        _ask(s)
    assert server.sent and not server.got(KEY), server.sent


# @scenario SC-ai-options-key-server
def test_save_current_as_under_the_active_name_takes_address_and_key_and_cancel_keeps_them(tmp_path, server):
    config = Config(tmp_path, active="one", providers=[("one", QUIET)], keys=[("one", SAVED)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _type_key(s, "\x05" + "\x7f" * 40 + KEY)
        _save_as(s, 1, "one")
        _cancel(s)
        lines = config.lines()
        _ask(s)
    assert "AIEndpoint : " + server.url in lines, lines
    assert "AIProvider : one|%s|model-before|" % server.url in lines and "AIProviderName : one" in lines, lines
    assert config.key("one") == KEY and server.got(KEY) and not server.got(SAVED), server.sent


# @scenario SC-ai-options-key-server
def test_save_current_as_does_not_move_a_saved_key_to_another_address(tmp_path, server):
    config = Config(tmp_path, active="one", providers=[("one", QUIET)], keys=[("one", SAVED)])
    before = config.lines()
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _save_as(s, 1, "one")
        _await(s, lambda t: "type the key for this address" in _words(t), "why it was not saved")
        s.key("\r", delay=0.5)
        _cancel(s)
    assert config.lines() == before and config.key("one") == SAVED, config.lines()


def _unwritable(config, how):
    """Put the settings file out of reach of a save: read only, or a folder in its place."""
    settings = config.folder / "xwperc"
    if how == "read-only":
        settings.chmod(0o444)
        return
    settings.unlink()
    settings.mkdir()


# @scenario SC-ai-options-key-server
@pytest.mark.skipif(os.geteuid() == 0, reason="root writes a read only file")
@pytest.mark.parametrize("how", ["read-only", "a-folder"])
@pytest.mark.parametrize("button", ["ok", "save-as"])
def test_no_key_file_is_written_when_the_settings_were_not_saved(tmp_path, how, button):
    config = Config(tmp_path)
    _unwritable(config, how)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        s.key("\r", delay=0.5)                   # a box about the settings file, if the start showed one
        _open_dialog(s)
        _type_key(s)
        if button == "ok":
            s.key("\033o", delay=1.0)
        else:
            _save_as(s, 0, "mine")
        s.key("\r", delay=0.8)                   # the box that says the settings were not saved
        written = sorted(p.name for p in config.folder.glob("openai-api-key*"))
    assert written == [], written


# @scenario SC-ai-options-key-server
def test_a_long_provider_name_keeps_the_word_saved_whole(tmp_path):
    config = Config(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _save_as(s, 0, LONG_NAME)
        screen = _await(s, lambda t: "(saved)" in t, "the whole word")
        _cancel(s)
    assert "a-very-long" in screen and "... (saved)" in screen, screen


# @scenario SC-ai-options-key-server
@needs(*ROOM_NEEDS)
def test_a_server_taken_from_the_list_does_not_get_the_active_provider_s_key(tmp_path, monkeypatch):
    room = Room()
    monkeypatch.setattr(wpe_driver, "WPE_BIN", room.program(tmp_path / "room", wpe_driver.WPE_BIN))
    srv = Server(room, ["found-listed"], port=8080)
    srv.start()
    try:
        config = Config(tmp_path, endpoint="http://127.0.0.1:7777/v1", active="one",
                        providers=[("one", "http://127.0.0.1:7777/v1")], keys=[("one", SAVED)])
        with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
            _open_dialog(s)
            _type_endpoint(s, "")
            s.key("\033m", delay=0.3)
            _await(s, lambda t: "found-listed" in t, "the server's model")
            s.key("\r", delay=0.8)
            picked = _await(s, lambda t: "127.0.0.1:8080" in t and "found-listed" in t, "the picked server")
            assert SAVED not in picked, "the key field still holds the key of the server before:\n" + picked
            _ok(s)
            _open_dialog(s)
            asked_before = len(srv.asked)
            s.key("\033m", delay=0.3)            # listing the new address carries no key either
            _await(s, lambda t: len(srv.asked) > asked_before, "the second listing")
    finally:
        srv.stop()
        room.close()
    assert srv.asked and not any(SAVED in sent for sent in srv.authorization), srv.authorization


VARIABLE = "sk-of-the-variable"
NOBODY = "AIKeyAddress : OPENAI_API_KEY|"         # settings of this xwpe in which the variable was never confirmed
HELD = "OPENAI_API_KEY was not sent to "
# Nothing of the caller's own keys or addresses reaches a row.
NO_OUTSIDE_KEYS = {name: "" for name in (
    "OPENAI_API_KEY_FILE", "OPENAI_BASE_URL", "ANTHROPIC_API_KEY",
    "ANTHROPIC_API_KEY_FILE", "ANTHROPIC_BASE_URL", "ANTHROPIC_WORKSPACE_ID", "ANTHROPIC_WORKSPACE_ID_FILE")}


def _env(config, variable="", **more):
    env = dict(NO_OUTSIDE_KEYS)
    env.update(config.env(variable))
    env.update(more)
    return env


def _start(tmp_path, env):
    return WpeSession(str(tmp_path), SEED, env_extra=env)


def _asked(s, server):
    """Ask once and wait for the request and the server's refusal of it."""
    before = len(server.sent)
    _ask(s)
    assert wait_until(s, lambda: len(server.sent) > before, tmo=SEEN_WAIT_S), "the question never arrived"


def _ask_after_start(tmp_path, env, server):
    with _start(tmp_path, env) as s:
        screen = _ask(s)
    assert server.sent, "the question never arrived"
    return screen


# @scenario SC-ai-options-key-server
def test_a_named_provider_never_gets_the_variable(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url, active="one", providers=[("one", server.url)])
    _ask_after_start(tmp_path, _env(config, VARIABLE, XWPE_AI_ENDPOINT=server.url, OPENAI_BASE_URL=server.url),
                     server)
    assert not server.got(VARIABLE), server.sent


# @scenario SC-ai-options-key-server
def test_the_variable_goes_where_an_old_file_sent_it(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    with _start(tmp_path, _env(config, VARIABLE)) as s:
        _asked(s, server)
        _open_dialog(s)
        _ok(s)                                    # a save writes the line
    assert server.got(VARIABLE), server.sent
    assert "AIKeyAddress : OPENAI_API_KEY|" + server.url in config.lines(), config.lines()
    del server.sent[:]
    _ask_after_start(tmp_path, _env(config, VARIABLE), server)
    assert server.got(VARIABLE), server.sent


# @scenario SC-ai-options-key-server
def test_the_variable_waits_for_ok(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add(NOBODY)
    with _start(tmp_path, _env(config, VARIABLE)) as s:
        screen = _ask(s)
        assert server.sent and not server.got(VARIABLE), server.sent
        assert HELD + server.hostport in _words(screen) and "Ok in Options > AI" in _words(screen), screen
        _open_dialog(s)
        before = len(server.sent)
        s.key("\033m", delay=0.5)                 # a list asked before Ok carries no key either
        assert wait_until(s, lambda: len(server.sent) > before, tmo=SEEN_WAIT_S), "the list was never asked"
        assert not server.got(VARIABLE), server.sent
        s.key("\r", delay=0.5)                    # the box that says the list was refused
        _ok(s)
        _asked(s, server)
    assert server.got(VARIABLE), server.sent
    assert "AIKeyAddress : OPENAI_API_KEY|" + server.url in config.lines(), config.lines()


# @scenario SC-ai-options-key-server
def test_a_typed_key_wins_over_the_noted_variable(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add("AIKeyAddress : OPENAI_API_KEY|" + server.url)
    with _start(tmp_path, _env(config, VARIABLE)) as s:
        _open_dialog(s)
        _type_key(s)
        _ok(s)
    _ask_after_start(tmp_path, _env(config, VARIABLE), server)
    assert server.got(KEY) and not server.got(VARIABLE), server.sent
    assert config.key_path().read_text() == "%s\n# for %s\n" % (KEY, server.url)


# @scenario SC-ai-options-key-server
def test_a_folder_cannot_confirm_an_address(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add(NOBODY)
    (tmp_path / "xwperc").write_text("[Programming]\nAIKeyAddress : OPENAI_API_KEY|%s\n" % server.url)
    _ask_after_start(tmp_path, _env(config, VARIABLE), server)
    assert not server.got(VARIABLE), server.sent


# @scenario SC-ai-options-key-server
def test_an_old_unnamed_file_stays_with_its_address(tmp_path, server):
    other = Refusing()
    try:
        config = Config(tmp_path, endpoint=server.url, keys=[(None, UNNAMED)])
        with _start(tmp_path, _env(config)) as s:
            _open_dialog(s)
            _type_endpoint(s, other.url)
            _ok(s)
        _ask_after_start(tmp_path, _env(config), other)
        assert not other.got(UNNAMED), other.sent
        with _start(tmp_path, _env(config)) as s:
            _open_dialog(s)
            _type_endpoint(s, server.url)
            _ok(s)
        _ask_after_start(tmp_path, _env(config), server)
        assert server.got(UNNAMED), server.sent
    finally:
        other.stop()


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("kept", ["variable", "variable-file", "key-file"])
def test_a_claude_key_stays_away_from_another_provider(tmp_path, server, kept):
    config = Config(tmp_path, endpoint=server.url)
    config.add("AIBackend : 2")
    more = {"ANTHROPIC_WORKSPACE_ID": "wrkspc_of_the_key"}
    if kept == "variable":
        more["ANTHROPIC_API_KEY"] = KEY
    elif kept == "variable-file":
        (tmp_path / "claude-key").write_text(KEY + "\n")
        more["ANTHROPIC_API_KEY_FILE"] = str(tmp_path / "claude-key")
    else:
        (config.folder / "anthropic-api-key").write_text(KEY + "\n")
    screen = _ask_after_start(tmp_path, _env(config, **more), server)
    assert not any("x-api-key" in h or "anthropic-workspace-id" in h for h in server.seen), server.seen
    assert "only to api.anthropic.com" in _words(screen), screen


# The dialog's half: what Options > AI takes for typed, keeps, empties and refuses.
NO_ADDRESS = "The key had no address: type it again"


def _mark_claude(s):
    """In a dialog just opened: Tab into the Backend radios, down to Claude API, Space."""
    s.key("\t", delay=0.35)
    for _ in range(3):
        s.key("\033[B", delay=0.35)
    s.key(" ", delay=0.35)
    _await(s, lambda t: "(*) Claude API" in t, "the mark on Claude API")


# @scenario SC-ai-options-key-server
def test_a_stored_key_shown_in_the_field_is_not_taken_for_one_typed_for_a_new_address(tmp_path, server):
    other = Refusing()
    try:
        config = Config(tmp_path, endpoint=server.url)
        with _start(tmp_path, _env(config)) as s:
            _open_dialog(s)
            _type_key(s)
            _ok(s)
            _asked(s, server)
            _open_dialog(s)
            _type_endpoint(s, other.url)
            _ok(s)
            _ask(s)
            assert wait_until(s, lambda: other.sent, tmo=SEEN_WAIT_S), "the new address was never asked"
        assert server.got(KEY) and not other.got(KEY), (server.sent, other.sent)
        assert config.key_path().read_text() == "%s\n# for %s\n" % (KEY, server.url)
    finally:
        other.stop()


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("then", ["ok", "pick"])
def test_a_key_typed_with_a_blank_endpoint_is_not_saved_and_the_bar_says_so(tmp_path, then):
    config = Config(tmp_path, providers=[("two", QUIET)])
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _type_endpoint(s, "")
        _type_key(s)
        if then == "pick":
            _pick(s, 0)
        _ok(s)
        _await(s, lambda t: NO_ADDRESS in t, "the word that the key had no address")
    assert sorted(p.name for p in config.folder.glob("*api-key*")) == []


# @scenario SC-ai-options-key-server
def test_a_server_that_was_marked_claude_never_gets_the_claude_key(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _mark_claude(s)
        _type_key(s)
        _ok(s)                                    # nothing is asked here: the address is the maker's own
    assert (config.folder / "anthropic-api-key").exists() and not config.key_path().exists()
    _ask_after_start(tmp_path, _env(config, XWPE_AI_ENDPOINT=server.url), server)
    assert not any("x-api-key" in h for h in server.seen), server.seen


# @scenario SC-ai-options-key-server
def test_save_current_as_is_refused_under_the_claude_api(tmp_path):
    config = Config(tmp_path)
    before = config.lines()
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _mark_claude(s)
        _type_key(s)
        _pick(s, 0)                               # "[ + Save current as... ]" is the only row
        refusal = _await(s, lambda t: "Not saved" in t or "Save provider as" in t, "an answer to Save as")
        s.key("\r", delay=0.5)
        _cancel(s)
    assert "OpenAI-compatible, mark" in _words(refusal), refusal
    assert config.lines() == before and not list(config.folder.glob("*api-key*")), config.lines()


# @scenario SC-ai-options-key-server
def test_a_key_held_back_is_said_once_for_an_address(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add(NOBODY)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(config, VARIABLE), rows=60) as s:
        _asked(s, server)
        _asked(s, server)
        screen = _await(s, lambda t: t.count("Invalid API Key") >= 2, "the second refusal")
    said = _words(screen)                         # the server's error repeats it, the editor's own line does not
    own = said.count(HELD + server.hostport) - said.count("Invalid API Key; " + HELD)
    assert own == 1, screen
