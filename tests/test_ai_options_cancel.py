"""Cancel in Options > AI leaves the settings and the files as they were; a button that saves, saves.

The dialog has buttons that open boxes of their own: Alt-V picks or saves a provider, Alt-A opens the advanced
settings.  What a user picks or types in the main dialog is his only once he presses its Ok, whatever box he
opened meanwhile, the advanced one too.  "Save current as..." is a save he asked for: it stands, and writes
nothing else of what the dialog holds.  The files on disk are the ground truth.
"""
import pytest

import wpe_driver
from build_config import requires
from find_stand_in import Server
from host_tools import needs
from loopback_room import ROOM_NEEDS, Room
from wpe_driver import WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
KEY = "sk-typed-and-not-yet-confirmed"
SEEN_WAIT_S = 8.0
AT = "http://127.0.0.1:1/v1"                     # nothing is ever asked there
ALPHA = "http://127.0.0.1:2/v1"
BETA = "http://127.0.0.1:3/v1"

pytestmark = [requires("enable-ai")]


class Config:
    """The row's own config folder: the settings file and the key files beside it."""

    def __init__(self, tmp_path, extra=(), beta=BETA):
        self.home = tmp_path / "home"
        self.folder = self.home / ".config" / "xwpe"
        self.folder.mkdir(parents=True)
        lines = ["[Programming]", "AIBackend : 1", "AIEndpoint : " + AT, "AIModel : model-before", "AIPolicy : ask",
                 "AIProvider : alpha|%s|alpha-model|" % ALPHA, "AIProvider : beta|%s|beta-model|" % beta]
        (self.folder / "xwperc").write_text("\n".join(lines + list(extra)) + "\n")

    def env(self):
        return {"XWPE_AI_ENABLE": "1", "HOME": str(self.home), "OPENAI_API_KEY": ""}

    def lines(self):
        return (self.folder / "xwperc").read_text().splitlines()

    def key(self, provider=None):
        """The text of a provider's key file, or None when there is none."""
        path = self.folder / ("openai-api-key" + ("-" + provider if provider else ""))
        return path.read_text().split("\n")[0].strip() if path.exists() else None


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


def _type_key(s):
    s.key("\033k", delay=0.3)
    s.key(KEY, delay=0.3)


def _pick(s, row):
    """Alt-V and the @row-th entry of the provider list, counted from the first."""
    s.key("\033v", delay=0.3)
    _await(s, lambda t: "AI providers" in t, "the provider list")
    for _ in range(row):
        s.key("\033[B", delay=0.1)
    s.key("\r", delay=0.3)


def _ok(s):
    s.key("\033o", delay=0.8)
    _await(s, lambda t: "AI settings" not in t, "the closed settings")


def _cancel(s):
    s.key("\033", delay=0.8)
    _await(s, lambda t: "AI settings" not in t, "the closed settings")


def _advanced_fallback(s, name):
    """Alt-A, the model fallback typed, the advanced box's Ok."""
    s.key("\033a", delay=0.3)
    _await(s, lambda t: "Advanced AI settings" in t, "the advanced box")
    s.key("\033m", delay=0.3)
    s.key(name, delay=0.3)
    s.key("\033o", delay=0.8)
    _await(s, lambda t: "Advanced AI settings" not in t and "AI settings" in t, "the main dialog again")


# @scenario SC-ai-options-cancel
def test_cancel_after_ok_in_the_advanced_box_leaves_the_settings_file_as_it_was(tmp_path):
    config = Config(tmp_path)
    before = config.lines()
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _pick(s, 0)
        _await(s, lambda t: ALPHA in t, "alpha's address in the dialog")
        _advanced_fallback(s, "fallback-name")
        at_the_box = config.lines()
        _cancel(s)
        _open_dialog(s)
        s.key("\033a", delay=0.3)
        again = _await(s, lambda t: "Advanced AI settings" in t, "the advanced box again")
    assert at_the_box == before and config.lines() == before, config.lines()
    assert "fallback-name" not in again, again


# @scenario SC-ai-options-cancel
@pytest.mark.parametrize("how", ["picked", "typed-and-saved-as"])
def test_cancel_takes_back_the_address_of_the_session_too(tmp_path, how):
    """The dialog opened again shows what is in force: the address and model before, not the ones left behind."""
    config = Config(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        if how == "picked":
            _pick(s, 0)
        else:
            s.key("\033u", delay=0.3)
            s.key("\x05" + "\x7f" * 40 + ALPHA, delay=0.5)
            _pick(s, 2)                                # "[ + Save current as... ]"
            s.key("mine", delay=0.3)
            s.key("\r", delay=0.8)
        _await(s, lambda t: ALPHA in t, "the new address in the dialog")
        _cancel(s)
        _open_dialog(s)
        again = _await(s, lambda t: "Endpoint (Alt-U)" in t, "the dialog again")
    assert AT in again and "model-before" in again, again


# @scenario SC-ai-options-cancel
def test_ok_of_the_dialog_saves_what_the_advanced_box_holds(tmp_path):
    config = Config(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _advanced_fallback(s, "fallback-name")
        _ok(s)
    assert "AIModelFallback : fallback-name" in config.lines(), config.lines()


# @scenario SC-ai-options-cancel
def test_a_provider_picked_after_a_key_was_typed_writes_no_key_until_ok_and_none_on_cancel(tmp_path):
    config = Config(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        _pick(s, 0)
        _await(s, lambda t: ALPHA in t, "alpha's address in the dialog")
        before_the_end = config.key()
        _cancel(s)
    assert before_the_end is None and config.key() is None and config.key("alpha") is None, (before_the_end,
                                                                                           config.key())


# @scenario SC-ai-options-cancel
def test_ok_writes_the_key_typed_for_the_provider_that_was_left(tmp_path):
    """Picking alpha and then beta again: alpha's key field still holds what was typed for it, and Endpoint the
    address it was typed beside (the settings', not the one the file's provider line has)."""
    config = Config(tmp_path, extra=["AIProviderName : alpha"])
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        _pick(s, 1)
        _await(s, lambda t: BETA in t and KEY not in t, "beta's address and no key of alpha's")
        _pick(s, 0)
        _await(s, lambda t: AT in t and KEY in t, "alpha's typed key beside its address")
        _pick(s, 1)
        _await(s, lambda t: BETA in t, "beta again")
        _ok(s)
    assert config.key("alpha") == KEY and config.key("beta") is None, (config.key("alpha"), config.key("beta"))


# @scenario SC-ai-options-cancel
def test_save_current_as_writes_the_profile_at_once_says_so_and_stays_after_cancel(tmp_path):
    config = Config(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
        _open_dialog(s)
        _type_key(s)
        _advanced_fallback(s, "fallback-name")         # still to be confirmed: the save leaves it out
        _pick(s, 2)                                    # "[ + Save current as... ]"
        s.key("mine", delay=0.3)
        s.key("\r", delay=0.8)
        _await(s, lambda t: "mine (saved)" in t, "the word that it is saved")
        at_once = config.lines(), config.key("mine")
        _cancel(s)
    profile = "AIProvider : mine|%s|model-before|" % AT
    assert profile in at_once[0] and at_once[1] == KEY, at_once
    lines = config.lines()
    assert profile in lines and config.key("mine") == KEY and config.key() is None, lines
    assert "AIProviderName : mine" not in lines, lines
    assert not any("fallback-name" in line for line in lines), lines


# @scenario SC-ai-options-cancel
@needs(*ROOM_NEEDS)
def test_a_key_typed_for_one_provider_is_not_sent_to_the_one_picked_next(tmp_path, monkeypatch):
    room = Room()
    monkeypatch.setattr(wpe_driver, "WPE_BIN", room.program(tmp_path / "room", wpe_driver.WPE_BIN))
    srv = Server(room, ["beta-listed"])
    srv.start()
    try:
        config = Config(tmp_path, beta="http://127.0.0.1:%d/v1" % srv.port)
        with WpeSession(str(tmp_path), SEED, env_extra=config.env()) as s:
            _open_dialog(s)
            _type_key(s)
            _pick(s, 1)
            _await(s, lambda t: str(srv.port) in t, "beta's address in the dialog")
            s.key("\033m", delay=0.3)
            _await(s, lambda t: "beta-listed" in t, "beta's list")
    finally:
        srv.stop()
        room.close()
    assert srv.asked and not any(KEY in sent for sent in srv.authorization), srv.authorization
