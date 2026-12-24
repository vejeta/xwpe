"""Options > AI opens at once: the sandbox's probe runs beside the editor.

The dialog used to ask first what the sandbox can do (bubblewrap, pasta, the
helper and a dozen smaller programs, one after the other), so a user waited
seconds for the title.  Now the dialog is there at once, its sandbox line says
"checking the sandbox..." and is written when the probe's end comes on the
loop; Esc, Ok and every field work meanwhile.  A row holds the probe with a
fifo (the test seam "probe-hold=<fifo>" of XWPE_AI_CONTAIN_FORCE) to see the
screen while the answer is not there.
"""
import os

import pytest

import gui_owner
from build_config import requires
from test_ai_options import _fake_listing_server
from wpe_driver import WpeSession, wait_trace, wait_until

pytestmark = requires("enable-ai")

CHECKING = "checking the sandbox..."
WRITTEN = "options sandbox line written"
WAITS = "options sandbox line waits for the probe"
STARTED = "containment probe started"
TITLE = "AI settings"
ORIG = "int main(void){return 0;}\n"


def _env(tmp_path):
    fifo = tmp_path / "probe.fifo"
    os.mkfifo(str(fifo))
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask",
            "XWPE_AI_CONTAIN_FORCE": "probe-hold=%s" % fifo,
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


def _release(tmp_path):
    """Let the held probe go: the fifo is opened for reading and writing so the row never blocks."""
    fd = os.open(str(tmp_path / "probe.fifo"), os.O_RDWR)
    try:
        os.write(fd, b"x")
    finally:
        os.close(fd)


def _open_options(s):
    s.key("\033o", delay=0.4)
    s.key("i", delay=0.2)


def _screen(s):
    return "\n".join(s.display())


def screen_shows(s, shows, tmo):
    """Wait until @shows (a test of the screen's text) holds."""
    return wait_until(s, lambda: shows(_screen(s)), tmo, what="the screen")


def _trace(tmp_path):
    return gui_owner.trace_text(tmp_path / "ai.trace")


# @scenario SC-ai-options-65
def test_the_dialog_is_there_while_the_probe_is_held_and_its_line_changes_when_let_go(tmp_path):
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        _open_options(s)
        assert screen_shows(s, lambda d: TITLE in d and CHECKING in d, 15), _screen(s)
        assert WAITS in _trace(tmp_path)
        _release(tmp_path)
        assert wait_trace(s, tmp_path / "ai.trace", WRITTEN, 30), _trace(tmp_path)[-400:]
        assert CHECKING not in _screen(s), _screen(s)
        assert TITLE in _screen(s)


def _over_the_dialog(s, over):
    """Put a box over the dialog's sandbox line: the model list, the reason there is none, or Advanced."""
    s.key("\033a" if over == "advanced" else "\033m", delay=0.4)
    shown = {"list": "PgUp/PgDn", "reason": "any key closes", "advanced": "Model fallback"}[over]
    assert screen_shows(s, lambda d: shown in d, 15), _screen(s)


# @scenario SC-ai-options-70
@pytest.mark.parametrize("over", ["list", "reason", "advanced"])
def test_an_answer_for_the_dialog_leaves_the_box_over_it_whole(tmp_path, over):
    """The probe ends while a box lies over the sandbox line: the box stays as it was, and the line has the
    answer when the box has gone.  The answer was written across the box."""
    reply = {"models": [{"name": "model-%02d" % i} for i in range(30)]}
    status = 200
    if over == "reason":
        status, reply = 401, {"error": {"message": " ".join("w%03d" % n for n in range(140))}}
    srv, port = _fake_listing_server(status, reply)
    env = dict(_env(tmp_path), XWPE_AI_BACKEND="ollama", XWPE_AI_MODEL="model-00",
               XWPE_AI_ENDPOINT="http://127.0.0.1:%d" % port)
    try:
        with WpeSession(str(tmp_path), ORIG, rows=40 if over == "list" else 24, env_extra=env) as s:
            _open_options(s)
            assert screen_shows(s, lambda d: TITLE in d and CHECKING in d, 15), _screen(s)
            _over_the_dialog(s, over)
            before = _screen(s)
            _release(tmp_path)
            assert wait_trace(s, tmp_path / "ai.trace", WRITTEN, 30), _trace(tmp_path)[-400:]
            assert _screen(s) == before, "the answer was written across the box:\n" + _screen(s)
            s.key("\033", delay=0.5)
            assert screen_shows(s, lambda d: TITLE in d and "this system: " in d, 10), _screen(s)
            assert CHECKING not in _screen(s), _screen(s)
    finally:
        srv.shutdown()


# @scenario SC-ai-options-66
def test_esc_works_under_the_held_probe_and_the_editor_goes_on(tmp_path):
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        _open_options(s)
        assert screen_shows(s, lambda d: TITLE in d and CHECKING in d, 15), _screen(s)
        s.key("\033", delay=0.3)
        assert screen_shows(s, lambda d: TITLE not in d, 10), _screen(s)
        _release(tmp_path)
        s.key("x", delay=0.3)                       # the text takes keys again
        assert wait_until(s, lambda: "xint main" in _screen(s), what="the typed letter"), _screen(s)


# @scenario SC-ai-options-67
def test_two_opens_in_a_row_start_one_probe(tmp_path):
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        _open_options(s)
        assert screen_shows(s, lambda d: TITLE in d and CHECKING in d, 15), _screen(s)
        s.key("\033", delay=0.3)
        _open_options(s)
        assert screen_shows(s, lambda d: TITLE in d and CHECKING in d, 15), _screen(s)
        ui = gui_owner.trace_text(tmp_path / "ui.trace")
        assert ui.count(STARTED) == 1, ui
        _release(tmp_path)
        assert wait_trace(s, tmp_path / "ai.trace", WRITTEN, 30), _trace(tmp_path)[-400:]


# @scenario SC-ai-options-69
def test_the_containment_info_row_says_it_checks_and_prints_when_the_probe_ends(tmp_path):
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        s.key("\033a", delay=0.4)                   # Alt-A, then the row of the Containment info
        s.key("i", delay=0.2)
        assert screen_shows(s, lambda d: "[AI] " + CHECKING in d, 15), _screen(s)
        assert "[AI] containment:" not in _screen(s), _screen(s)
        _release(tmp_path)
        assert wait_trace(s, tmp_path / "ai.trace", "agent containment info lines=", 30), _trace(tmp_path)[-400:]
        assert screen_shows(s, lambda d: "[AI] test seam:" in d, 10), _screen(s)    # the report's last line


# @scenario SC-ai-options-68
def test_ok_before_the_answer_saves_what_he_chose(tmp_path):
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path)) as s:
        _open_options(s)
        assert screen_shows(s, lambda d: TITLE in d and CHECKING in d, 15), _screen(s)
        s.key("\033o", delay=0.5)                   # Alt-O: Ok
        assert screen_shows(s, lambda d: TITLE not in d, 10), _screen(s)
        _release(tmp_path)
        s.key("x", delay=0.3)
        assert wait_until(s, lambda: "xint main" in _screen(s), what="the typed letter"), _screen(s)
