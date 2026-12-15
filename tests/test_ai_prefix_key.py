"""The assistant's prefix is Alt-A; Alt-G is Go to Line in every mode; Execute Make is Alt-K.

Under `wpe` the programming layer reads its keys before the editing layer,
so a programming key on Alt-G would hide Go to Line.  The assistant therefore
lives on Alt-A and Execute Make moved to Alt-K.  These rows start `wpe` (the
programming layer on) with the assistant on and off, and pin the three keys
and the retired one.
"""
import os
import time

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT

pytestmark = requires("enable-ai")

ENV_ON = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok"}
ENV_OFF = {"XWPE_AI_BACKEND": "mock"}
ALT_A = "\033a"                 # the assistant's prefix
ALT_G = "\033g"                 # Go to Line
ALT_K = "\033k"                 # Run > Execute Make
GOTO_BOX = "Goto Line Number"
AI_MENU_ROW = "Ask (chat)"
MAKE_WAIT_S = 20.0
MAKE_POLL_S = 0.2
FIRST_USE_NOTICE = "Enable AI assistant"


def _screen(s):
    return "\n".join(s.display())


def _make_ran(s, workdir, wait_s=MAKE_WAIT_S):
    """True when the Makefile's target made its file within @wait_s."""
    made = os.path.join(workdir, "made")
    deadline = time.time() + wait_s
    while time.time() < deadline:
        s._drain(MAKE_POLL_S)
        if os.path.exists(made):
            return True
    return False


# @scenario SC-ai-menu-02
@pytest.mark.parametrize("env", [ENV_ON, ENV_OFF], ids=["assistant-on", "assistant-off"])
def test_alt_g_is_go_to_line_under_wpe(tmp_path, env):
    """Under `wpe`, with the assistant on or off, Alt-G opens the Goto Line
    box and never the assistant's dropdown."""
    with WpeSession(str(tmp_path), "L1\nL2\nL3\n", filename="p.txt", env_extra=dict(env)) as s:
        s.key(ALT_G, delay=0.7)
        shown = _screen(s)
        s.key("\033", delay=0.3)
    assert GOTO_BOX in shown, "Alt-G did not open the Goto Line box under wpe:\n" + shown
    assert AI_MENU_ROW not in shown, "Alt-G opened the assistant's dropdown:\n" + shown


# @scenario SC-ai-menu-01
def test_alt_a_opens_the_assistant_menu_under_wpe(tmp_path):
    """Alt-A opens the assistant's dropdown under `wpe`."""
    with WpeSession(str(tmp_path), "L1\nL2\n", filename="p.txt", env_extra=dict(ENV_ON)) as s:
        s.key(ALT_A, delay=0.7)
        shown = _screen(s)
        s.key("\033", delay=0.3)
    assert AI_MENU_ROW in shown, "Alt-A did not open the assistant's dropdown:\n" + shown


# @scenario SC-ai-menu-01
def test_alt_a_with_the_assistant_off_offers_to_enable_it(tmp_path):
    """Alt-A with the assistant off shows the first-use notice, which names Alt-A."""
    with WpeSession(str(tmp_path), "L1\nL2\n", filename="p.txt", env_extra=dict(ENV_OFF)) as s:
        s.key(ALT_A, delay=0.7)
        shown = _screen(s)
        s.key("\033", delay=0.3)
    assert FIRST_USE_NOTICE in shown, "Alt-A showed no first-use notice:\n" + shown
    assert "press Alt-A again" in shown, "the notice does not name Alt-A:\n" + shown


# @scenario SC-ai-menu-02
def test_alt_k_runs_execute_make(tmp_path):
    """Alt-K runs Execute Make: the folder's Makefile target is built."""
    (tmp_path / "Makefile").write_text("all:\n\ttouch made\n")
    with WpeSession(str(tmp_path), "x\n", filename="p.txt", env_extra=dict(ENV_ON)) as s:
        s.key(ALT_K, delay=0.8)
        ran = _make_ran(s, str(tmp_path))
    assert ran, "Alt-K did not run make"


# @scenario SC-ai-menu-02
def test_alt_a_no_longer_runs_execute_make(tmp_path):
    """Alt-A is the assistant's door now: pressing it never starts make."""
    (tmp_path / "Makefile").write_text("all:\n\ttouch made\n")
    with WpeSession(str(tmp_path), "x\n", filename="p.txt", env_extra=dict(ENV_ON)) as s:
        s.key(ALT_A, delay=0.8)
        ran = _make_ran(s, str(tmp_path), wait_s=3.0)
        s.key("\033", delay=0.3)
    assert not ran, "Alt-A still ran make"


# @scenario SC-ai-menu-02
def test_run_menu_row_advertises_alt_k(tmp_path):
    """The Run menu's Execute Make row reads Alt K."""
    with WpeSession(str(tmp_path), "x\n", filename="p.txt", env_extra=dict(ENV_ON)) as s:
        s.key(ALT.RUN, delay=0.7)
        rows = [r for r in s.display() if "Execute Make" in r or "Exec" in r and "ake" in r]
        s.key("\033", delay=0.3)
    assert rows and "Alt K" in rows[0], "Run menu row: %r" % rows
