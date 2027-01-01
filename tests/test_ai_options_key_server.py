"""A key goes only to the server it was typed for, and Options > AI stores key and address together.

What a user expects of a key: it reaches the server they typed it for and no other.  A named provider never
borrows the unnamed key file or the key variable, a new address does not inherit the old one's key, a key file
is written only when the settings that name its address were saved, and "Save current as..." under the active
name moves address, model and key at once.  The stand-in servers record every key they were sent.
"""
import json
import os
import resource
import shlex
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest

import wpe_driver
from build_config import requires
from find_stand_in import Server
from host_tools import limit_running, needs
from loopback_room import ROOM_NEEDS, Room
from wpe_driver import WpeSession, box_says, wait_until

SEED = "int main(void){return 0;}\n"
KEY = "sk-typed-for-one-server"
SAVED = "sk-saved-for-one"
UNNAMED = "sk-of-the-unnamed-file"
SEEN_WAIT_S = 12.0
QUIET = "http://127.0.0.1:1/v1"                  # nothing is ever asked there
LONG_NAME = "a-very-long-provider-name"
NEW_PORT = "127.0.0.1:2"
NEW_URL = "http://%s/v1" % NEW_PORT               # nothing is asked there either

pytestmark = [requires("enable-ai")]


class Refusing:
    """A server on 127.0.0.1 that wants a key it does not get: every request is answered 401."""

    def __init__(self):
        self.sent = []                           # the Authorization header of each request
        self.seen = []                           # and all its headers, names in lower case
        self.moved_to = None                     # an address to send every request on to, in place of the 401
        outer = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def refuse(self):
                outer.seen.append({k.lower(): v for k, v in self.headers.items()})
                outer.sent.append(self.headers.get("Authorization", ""))
                self.rfile.read(int(self.headers.get("Content-Length", 0)))
                body = json.dumps({"error": {"message": "Invalid API Key"}}).encode()
                self.send_response(307 if outer.moved_to else 401)
                if outer.moved_to:
                    self.send_header("Location", outer.moved_to + "/chat/completions")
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
        _type_endpoint(s, NEW_URL)
        _type_key(s)
        if button == "ok":
            s.key("\033o", delay=1.0)
        else:
            _save_as(s, 0, "mine")
        screen = _answer_box(s)                  # past the box that says the settings were not saved
        written = sorted(p.name for p in config.folder.glob("openai-api-key*"))
        _cancel(s)
        _open_dialog(s)
        again = "\n".join(s.screen.display)
        _cancel(s)
    assert written == [], written
    assert NEW_PORT in screen, "the typed address is gone from the dialog:\n" + screen
    assert NEW_PORT not in again, "Cancel did not put the session back:\n" + again


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("old", ["loose", "read-only-file", "link"])
def test_the_key_file_after_ok(tmp_path, server, old):
    config = Config(tmp_path, endpoint=server.url)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.write_text(SAVED + "\n")
    path = config.key_path()
    if old == "link":
        path.symlink_to(elsewhere)
    else:
        path.write_text(SAVED + "\n")
        path.chmod(0o644 if old == "loose" else 0o400)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        s.key("\033o", delay=1.0)
        if old == "link":
            _box(s, "openai-api-key")
            _box(s, NOTHING)
            _answer_box(s)
            _cancel(s)
        else:
            _await(s, lambda t: "AI settings" not in t, "the closed settings")
    assert sorted(p.name for p in config.folder.glob("*api-key*")) == ["openai-api-key"]
    if old == "link":
        assert path.is_symlink() and elsewhere.read_text() == SAVED + "\n"
        return
    assert not path.is_symlink() and path.stat().st_mode & 0o7777 == 0o600
    assert path.read_text() == "%s\n# for %s\n" % (KEY, server.url)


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
    assert "mark Local server or Other server" in _words(refusal), refusal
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


# Orders of picking, typing and going back, each asked before and after a restart.

RUB_KEY = "\x05" + "\x7f" * 60                    # the end of the key field, then rub it out


@pytest.fixture
def other():
    stand_in = Refusing()
    yield stand_in
    stand_in.stop()


@pytest.fixture
def room(tmp_path, monkeypatch):
    """The row's editor starts where only the row's own stand-ins listen."""
    made = Room()
    monkeypatch.setattr(wpe_driver, "WPE_BIN", made.program(tmp_path / "room", wpe_driver.WPE_BIN))
    yield made
    made.close()


def _click_backend(s, name):
    """Mark the backend @name in the open dialog with the mouse."""
    screen = s.screen.display
    row = next(i for i, line in enumerate(screen) if ") " + name in line)
    at = "%d;%d" % (screen[row].index(") " + name) + 1, row + 1)      # the cell inside the brackets, from 1
    s.key("\033[<0;%sM" % at, delay=0.2)
    s.key("\033[<0;%sm" % at, delay=0.4)
    _await(s, lambda t: "(*) " + name in t, "the mark on " + name)


def _take_listed_server(s, model):
    """Alt-M, and the found server that lists @model."""
    s.key("\033m", delay=0.5)
    _await(s, lambda t: model in t, "the server's model")
    s.key("\r", delay=0.8)
    return _await(s, lambda t: "127.0.0.1:8080" in t and model in t, "the picked server")


# @scenario SC-ai-options-key-server
def test_pick_type_change_the_address_and_go_back(tmp_path, server, other):
    config = Config(tmp_path, providers=[("two", server.url)], keys=[("two", SAVED)])
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _pick(s, 0)
        _type_key(s, RUB_KEY + KEY)
        _type_endpoint(s, other.url)
        _type_endpoint(s, server.url)
        _ok(s)
        _asked(s, server)
    assert server.got(KEY) and not server.got(SAVED), server.sent
    del server.sent[:]
    _ask_after_start(tmp_path, _env(config), server)
    assert server.got(KEY) and config.key("two") == KEY, server.sent
    assert other.sent == [], other.sent


# @scenario SC-ai-options-key-server
def test_a_provider_he_comes_back_to_has_the_address_and_the_key_he_typed(tmp_path, server, other):
    """The key came back beside the provider's old address, and Ok saved it over the one that was good there."""
    config = Config(tmp_path, active="two", providers=[("one", server.url), ("two", QUIET)], keys=[("one", SAVED)])
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _pick(s, 0)
        _type_endpoint(s, other.url)
        _type_key(s, RUB_KEY + KEY)
        _pick(s, 1)
        _pick(s, 0)
        _await(s, lambda t: other.url in t and KEY in t, "the address and the key typed for one")
        _ok(s)
        _asked(s, other)
    assert other.got(KEY) and config.key("one") == KEY, other.sent
    assert server.sent == [], server.sent


# @scenario SC-ai-options-key-server
def test_a_provider_looked_at_in_between_leaves_the_saved_key_of_the_first(tmp_path, server):
    config = Config(tmp_path, active="one", endpoint=server.url, providers=[("one", server.url), ("two", QUIET)],
                    keys=[("one", SAVED)])
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _pick(s, 1)
        _pick(s, 0)
        _ok(s)
        _asked(s, server)
    assert server.got(SAVED) and config.key("one") == SAVED, server.sent


# @scenario SC-ai-options-key-server
def test_a_key_left_for_its_server_is_there_when_the_address_comes_back(tmp_path, server, other):
    config = Config(tmp_path, endpoint=server.url)
    with _start(tmp_path, _env(config)) as s:
        _open_dialog(s)
        _type_key(s)
        _ok(s)
        _open_dialog(s)
        _type_endpoint(s, other.url)
        _ok(s)
        screen = _ask(s)
        assert other.sent and not other.got(KEY), other.sent
        assert "is for " + server.hostport in _words(screen), screen
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _ok(s)
        _asked(s, server)
    assert server.got(KEY), server.sent
    del server.sent[:]
    _ask_after_start(tmp_path, _env(config), server)
    assert server.got(KEY), server.sent


# @scenario SC-ai-options-key-server
@needs(*ROOM_NEEDS)
def test_a_key_typed_before_a_server_was_taken_from_the_list_is_kept_and_the_bar_says_for_whom(tmp_path, room):
    srv = Server(room, ["found-listed"], port=8080)
    srv.start()
    try:
        config = Config(tmp_path, endpoint="http://localhost:11434")
        with _start(tmp_path, _env(config)) as s:
            _open_dialog(s)
            _type_key(s)
            _take_listed_server(s, "found-listed")
            _ok(s)
            _await(s, lambda t: "The key typed stays with localhost:11434" in t, "the word on whose the key is")
    finally:
        srv.stop()
    assert config.key_path().read_text() == "%s\n# for http://localhost:11434\n" % KEY
    assert srv.asked and not any(KEY in sent for sent in srv.authorization), srv.authorization


# @scenario SC-ai-options-key-server
@needs(*ROOM_NEEDS)
def test_a_claude_key_does_not_go_to_a_server_taken_from_the_list_before(tmp_path, room):
    srv = Server(room, ["found-listed"], port=8080)
    srv.start()
    try:
        config = Config(tmp_path)
        with _start(tmp_path, _env(config)) as s:
            _open_dialog(s)
            _type_endpoint(s, "")
            _take_listed_server(s, "found-listed")
            _click_backend(s, "Claude API")
            _type_key(s)
            _ok(s)                                # nothing is asked here: the address is the maker's own
    finally:
        srv.stop()
    assert (config.folder / "anthropic-api-key").read_text() == KEY + "\n# for https://api.anthropic.com\n"


# @scenario SC-ai-options-key-server
def test_the_variable_is_not_copied_into_a_file_by_save_current_as(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add("AIKeyAddress : OPENAI_API_KEY|" + server.url)
    with _start(tmp_path, _env(config, VARIABLE)) as s:
        _open_dialog(s)
        _save_as(s, 0, "mine")
        screen = _await(s, lambda t: "OPENAI_API_KEY is not copied" in _words(t) or "(saved)" in t, "the save")
        assert "OPENAI_API_KEY is not copied" in _words(screen), screen
        s.key("\r", delay=0.5)
        _await(s, lambda t: "(saved)" in t, "the saved profile")
        _cancel(s)
    holds = [p.name for p in config.folder.iterdir() if p.is_file() and VARIABLE in p.read_text()]
    assert holds == [], screen


# @scenario SC-ai-options-key-server
def test_ok_says_where_the_variable_goes_when_the_backend_was_marked_in_the_dialog(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add("AIBackend : 0")
    config.add(NOBODY)
    with _start(tmp_path, _env(config, VARIABLE)) as s:
        _open_dialog(s)
        _click_backend(s, "Other server (URL)")
        _ok(s)
        _await(s, lambda t: "OPENAI_API_KEY now goes to " + server.hostport in _words(t), "where the variable goes")
        _asked(s, server)
    assert server.got(VARIABLE), server.sent


# @scenario SC-ai-options-key-server
def test_an_address_of_the_environment_is_not_confirmed_for_later_by_ok(tmp_path, server):
    config = Config(tmp_path, endpoint=QUIET)
    config.add(NOBODY)
    with _start(tmp_path, _env(config, VARIABLE, XWPE_AI_ENDPOINT=server.url)) as s:
        _open_dialog(s)
        _ok(s)
        _asked(s, server)
    assert server.got(VARIABLE), server.sent
    assert NOBODY in config.lines() and "AIEndpoint : " + QUIET in config.lines(), config.lines()


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("active", [None, "one"], ids=["unnamed", "named"])
def test_a_key_file_of_an_older_xwpe_goes_on_working(tmp_path, server, active):
    providers = [("one", server.url)] if active else []
    config = Config(tmp_path, endpoint=server.url, active=active, providers=providers, keys=[(active, SAVED)])
    with _start(tmp_path, _env(config)) as s:
        _asked(s, server)
        assert server.got(SAVED), server.sent
        _open_dialog(s)
        _ok(s)
    del server.sent[:]
    _ask_after_start(tmp_path, _env(config), server)
    assert server.got(SAVED) and config.key_path(active).read_text() == SAVED + "\n", server.sent


# @scenario SC-ai-options-key-server
def test_an_address_an_old_version_moved_gets_the_key_once_it_is_typed(tmp_path, server, other):
    config = Config(tmp_path, endpoint=server.url, active="one", providers=[("one", other.url)],
                    keys=[("one", SAVED)])
    with _start(tmp_path, _env(config)) as s:
        _asked(s, server)
        assert not server.got(SAVED), server.sent
        _open_dialog(s)
        _pick(s, 0)
        _ok(s)
        _asked(s, other)
        assert not other.got(SAVED), other.sent
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _type_key(s, RUB_KEY + KEY)
        _ok(s)
        _asked(s, server)
    assert server.got(KEY), server.sent


# @scenario SC-ai-options-key-server
def test_a_name_without_a_profile_keeps_its_key_at_its_address(tmp_path, server, other):
    config = Config(tmp_path, endpoint=server.url, active="ghost", keys=[("ghost", SAVED)])
    with _start(tmp_path, _env(config)) as s:
        _asked(s, server)
        _open_dialog(s)
        _type_endpoint(s, other.url)
        _ok(s)
        _asked(s, other)
    _ask_after_start(tmp_path, _env(config), other)
    assert server.got(SAVED) and not other.got(SAVED), (server.sent, other.sent)


# @scenario SC-ai-options-key-server
def test_a_server_that_sends_the_request_elsewhere_does_not_pass_the_key_on(tmp_path, server, other):
    server.moved_to = other.url
    config = Config(tmp_path, endpoint=server.url)
    with _start(tmp_path, _env(config, VARIABLE)) as s:
        s.key("\033a", delay=0.6)
        s.key("a", delay=0.8)
        s.key("hi", delay=0.3)
        s.key("\r", delay=0.5)
        _await(s, lambda t: server.sent and "Invalid API Key" in t, "the words of the answer")
    assert server.got(VARIABLE) and other.sent == [], other.sent


# @scenario SC-ai-options-key-server
def test_a_claude_refusal_says_again_that_the_key_stayed_behind(tmp_path, server):
    config = Config(tmp_path, endpoint=server.url)
    config.add("AIBackend : 2")
    screen = _ask_after_start(tmp_path, _env(config, ANTHROPIC_API_KEY=KEY), server)
    assert "Invalid API Key; ANTHROPIC_API_KEY was not sent to " + server.hostport in _words(screen), screen


BOX = "Message"                                  # the title of the box that says why nothing was saved
NOTHING = "Nothing was saved."
UNTIL_QUIT = "until you quit"                    # the question where the settings file is locked
NO_PID = 4999999                                 # above the highest number a process can have
FULL_ROOM = 10                                  # a full disk: no file takes more bytes than this


def _files(config):
    """Every file of the config folder with its bytes; a link with the place it names and what is there."""
    found = {}
    for path in sorted(config.folder.iterdir()):
        if path.is_symlink():
            found[path.name] = (os.readlink(str(path)), path.read_bytes() if path.exists() else None)
        elif path.is_file() and path.name.startswith(("xwperc", "openai-api-key", "anthropic-api-key")):
            found[path.name] = path.read_bytes()
    return found


def _box(s, phrase):
    assert wait_until(s, lambda: box_says(s.screen.display, BOX, phrase), tmo=SEEN_WAIT_S), "no box says %r" % phrase


def _answer_box(s):
    """Enter takes the box, and a second one: about a copy that was kept, or the question whether the settings
    hold until he quits, whose Enter is No.  The settings dialog is under them, with what was typed."""
    s.key("\r", delay=0.8)
    if box_says(s.screen.display, BOX, "whole in") or box_says(s.screen.display, BOX, UNTIL_QUIT):
        s.key("\r", delay=0.8)
    return _await(s, lambda t: BOX not in t and "AI settings" in t, "the settings dialog again")


def _new_address_and_key(s, url, button, name="mine"):
    """In the open dialog: another address, another key, and Ok or "Save current as..."."""
    _type_endpoint(s, url)
    _type_key(s)
    if button == "ok":
        s.key("\033o", delay=1.0)
    else:
        _save_as(s, 0, name)


def _leave_little_room(s):
    """From now on the running editor, and only it, can write no file longer than FULL_ROOM bytes."""
    limit_running(s.proc.pid, resource.RLIMIT_FSIZE, FULL_ROOM)


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("button", ["ok", "save-as"])
def test_a_refused_key_file_changes_nothing(tmp_path, server, button):
    config = Config(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.write_text(SAVED + "\n")
    config.key_path("mine" if button == "save-as" else None).symlink_to(elsewhere)
    before = _files(config)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _new_address_and_key(s, server.url, button)
        _box(s, "openai-api-key")
        _box(s, NOTHING)
        screen = _answer_box(s)
        during = _files(config)
        _cancel(s)
    assert during == before and _files(config) == before, (before, during, _files(config))
    assert server.hostport in screen, "the typed address is gone from the dialog:\n" + screen
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        again = "\n".join(s.screen.display)
        _cancel(s)
    assert server.hostport not in again and server.sent == [], (again, server.sent)


# @scenario SC-ai-options-key-not-replaced
@needs("fact:bind-mount", "unshare")
def test_a_key_file_that_cannot_be_replaced_is_said_after_the_settings_were_saved(tmp_path, monkeypatch):
    """The key file is a mount of its own, as in a container that is handed its secrets: it takes no other file in
    its place, which shows only when the settings are on the disk.  The box says both halves."""
    config = Config(tmp_path, keys=[(None, SAVED)])
    starter = tmp_path / "starter" / "wpe"
    starter.parent.mkdir()
    starter.write_text("#!/bin/sh\nexec unshare -Urm /bin/sh -c 'mount --bind \"$0\" \"$0\" && exec \"$@\"' %s %s \"$@\"\n"
                       % (shlex.quote(str(config.key_path())), shlex.quote(os.path.abspath(wpe_driver.WPE_BIN))))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))
    env = config.env()
    env["XWPE_TEST_TOOLS"] = "unshare mount"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_dialog(s)
        _new_address_and_key(s, NEW_URL, "ok")
        _box(s, "openai-api-key")
        _box(s, "The settings were saved, the key was not.")
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: BOX not in "\n".join(s.screen.display), tmo=SEEN_WAIT_S), s.screen.display
    files = _files(config)
    assert files["openai-api-key"].decode().startswith(SAVED), files
    assert NEW_PORT.encode() in files["xwperc"], files
    assert KEY.encode() not in b"".join(files.values()), files


# @scenario SC-ai-options-key-server
@pytest.mark.skipif(os.geteuid() == 0, reason="root writes into a read only folder")
@pytest.mark.parametrize("button", ["ok", "save-as"])
@pytest.mark.parametrize("why", ["read_only_folder", "full_folder"])
def test_nothing_is_saved_in_a_read_only_or_full_folder(tmp_path, server, why, button):
    config = Config(tmp_path, keys=[(None, SAVED)])
    before = _files(config)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
            _open_dialog(s)
            if why == "read_only_folder":
                config.folder.chmod(0o500)
            else:
                _leave_little_room(s)
            _new_address_and_key(s, server.url, button)
            _box(s, "api-key")
            _box(s, NOTHING)
            screen = _answer_box(s)
            during = _files(config)
            _cancel(s)
    finally:
        config.folder.chmod(0o700)
    assert during == before, (before, during)
    assert server.hostport in screen, screen


# @scenario SC-ai-options-key-server
@pytest.mark.skipif(os.geteuid() == 0, reason="root writes a read only file")
@pytest.mark.parametrize("locked", ["file", "folder"])
def test_with_a_locked_settings_file_he_may_use_the_settings_until_he_quits(tmp_path, server, locked):
    config = Config(tmp_path)
    before = _files(config)
    place, back = (config.folder, 0o700) if locked == "folder" else (config.folder / "xwperc", 0o600)
    place.chmod(0o500 if locked == "folder" else 0o400)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
            _open_dialog(s)
            _new_address_and_key(s, server.url, "ok")
            s.key("\r", delay=0.8)
            _box(s, UNTIL_QUIT)
            s.key("y", delay=0.8)
            _await(s, lambda t: "AI settings" not in t, "the closed settings")
            _ask(s)
            during = _files(config)
    finally:
        place.chmod(back)
    assert during == before, (before, during)
    assert server.got(KEY), server.sent


# @scenario SC-ai-options-key-server
def test_the_typed_key_survives_a_refused_save_as(tmp_path, server):
    config = Config(tmp_path)
    in_the_way = config.key_path("mine")
    in_the_way.symlink_to(tmp_path / "elsewhere")
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _new_address_and_key(s, server.url, "save-as")
        _box(s, NOTHING)
        _answer_box(s)
        _ok(s)
    assert config.key() == KEY, "Ok after the refusal saved no key and said nothing: %r" % config.key()
    assert "AIEndpoint : " + server.url in config.lines(), config.lines()


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("button", ["ok", "save-as"])
def test_a_profile_the_file_cannot_hold_changes_nothing(tmp_path, button):
    config = Config(tmp_path, active="one", providers=[("one", QUIET)], keys=[("one", SAVED)])
    before = _files(config)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, NEW_URL + "|x")
        _type_key(s, "\x05" + "\x7f" * 40 + KEY)
        if button == "ok":
            s.key("\033o", delay=1.0)
        else:
            _save_as(s, 1, "mine")
        _box(s, NOTHING)
        screen = _answer_box(s)
        during = _files(config)
        _cancel(s)
    assert during == before, (before, during)
    assert NEW_PORT in screen, screen


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("name", [None, "one"], ids=["unnamed", "named"])
def test_an_end_between_the_two_files_sends_the_old_key_nowhere_new(tmp_path, server, name):
    providers = [("one", QUIET)] if name else []
    config = Config(tmp_path, active=name, providers=providers, keys=[(name, SAVED)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, server.url)
        _type_key(s, "\x05" + "\x7f" * 40 + KEY)
        _ok(s)
    assert config.key(name) == KEY and "AIEndpoint : " + server.url in config.lines(), config.lines()
    config.key_path(name).write_text(SAVED + "\n")      # as if it had ended before the key took its place
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _ask(s)
    assert server.sent and not server.got(SAVED), server.sent


# @scenario SC-ai-options-key-server
def test_the_start_removes_a_key_an_ended_editor_left_beside_its_place(tmp_path):
    config = Config(tmp_path, keys=[(None, SAVED)])
    old = config.key_path().stat().st_mtime - 3600
    left = [config.folder / ("%s.xwpe-new.%d.0" % (leaf, NO_PID))
            for leaf in ("openai-api-key", "openai-api-key-never-saved", "anthropic-api-key")]
    alive = config.folder / ("openai-api-key.xwpe-new.%d.0" % os.getpid())
    young = config.folder / ("openai-api-key.xwpe-new.%d.1" % NO_PID)
    own = config.folder / "openai-api-key-notes.xwpe-new.txt"
    for path in left + [alive, young, own]:
        path.write_text(KEY + "\n")
        if path != young:
            os.utime(str(path), (old, old))
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _cancel(s)
    assert [p.name for p in left if p.exists()] == []
    assert alive.exists() and young.exists() and own.exists() and config.key() == SAVED


PASTE_BEGIN, PASTE_END = "\033[200~", "\033[201~"  # what a terminal puts round a paste


def _enter_key(s, how, key):
    """Put @key into the key field, over what it shows: letter by letter, or as one terminal paste."""
    _type_key(s, key if how == "typed" else PASTE_BEGIN + key + PASTE_END)


def _one_with_a_saved_key(tmp_path, endpoint):
    return Config(tmp_path, endpoint=endpoint, active="one", providers=[("one", endpoint)], keys=[("one", SAVED)])


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("button", ["ok", "save-as"])
@pytest.mark.parametrize("how", ["typed", "pasted"])
def test_the_same_key_entered_again_for_a_new_address_is_sent_there(tmp_path, server, other, how, button):
    config = _one_with_a_saved_key(tmp_path, server.url)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_endpoint(s, other.url)
        _enter_key(s, how, SAVED)
        if button == "save-as":
            _save_as(s, 1, "one")
        _ok(s)
        _asked(s, other)
    assert other.got(SAVED) and not server.got(SAVED), (server.sent, other.sent)
    moved = [line for line in config.lines() if line.startswith("AIProvider : one|%s|" % other.url)]
    assert config.key("one") == SAVED and moved, config.lines()


def _walk_through_the_key(s):
    """Into the key field, along it both ways, a click in it, and out again with Tab."""
    s.key("\033k", delay=0.3)
    for moved in ("\033[H", "\033[C", "\033[F", "\033[D"):
        s.key(moved, delay=0.1)
    screen = s.screen.display
    row = next(i for i, line in enumerate(screen) if "API key (Alt-K):" in line)
    at = "%d;%d" % (screen[row].index("API key (Alt-K):") + 20, row + 1)     # a cell of the field, from 1
    s.key("\033[<0;%sM" % at, delay=0.2)
    s.key("\033[<0;%sm" % at, delay=0.3)
    s.key("\t", delay=0.3)


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("seen", ["shown", "walked-through", "opened-again", "erased-at-the-end"])
def test_a_key_only_looked_at_is_not_sent_to_a_new_address(tmp_path, server, other, seen):
    config = _one_with_a_saved_key(tmp_path, server.url)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        if seen == "opened-again":
            _walk_through_the_key(s)
            _ok(s)
            _open_dialog(s)
        _type_endpoint(s, other.url)
        if seen == "walked-through":
            _walk_through_the_key(s)
        if seen == "erased-at-the-end":            # Delete past the last letter takes nothing away
            s.key("\033k", delay=0.3)
            s.key("\033[F", delay=0.1)
            s.key("\033[3~", delay=0.3)
        _ok(s)
        _asked(s, other)
    assert not other.got(SAVED), other.sent
    assert config.key_path("one").read_text().split("\n")[0] == SAVED


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("button", ["ok", "cancel"])
def test_a_key_typed_before_leaves_the_next_key_shown_untyped(tmp_path, server, other, button):
    config = Config(tmp_path, endpoint=server.url, active="one", providers=[("one", server.url), ("two", server.url)],
                    keys=[("one", SAVED), ("two", UNNAMED)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _enter_key(s, "typed", SAVED)
        if button == "cancel":
            _cancel(s)
            _open_dialog(s)
        _pick(s, 1)
        _type_endpoint(s, other.url)
        _ok(s)
        _asked(s, other)
    assert not other.got(UNNAMED) and not other.got(SAVED), other.sent


# @scenario SC-ai-options-key-server
@pytest.mark.parametrize("how", ["typed", "pasted"])
def test_a_key_entered_again_after_the_address_was_already_taken_goes_with_it(tmp_path, server, other, how):
    config = Config(tmp_path, endpoint=server.url, active="one", providers=[("one", server.url)])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        _ok(s)
        _open_dialog(s)
        _type_endpoint(s, other.url)
        _ok(s)
        _open_dialog(s)
        _enter_key(s, how, KEY)
        _ok(s)
        _asked(s, other)
    assert other.got(KEY) and not server.got(KEY), (server.sent, other.sent)
