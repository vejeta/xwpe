"""AI assistant -- the runtime toggle and prefix discoverability.

Proves the anti-AI contract at runtime: with the assistant disabled, Alt-A says
only how to enable it; when enabled, Alt-A opens the action menu.  Alt-A is a
free Alt-letter (the menu-bar Block accelerator stays Alt-B), so the assistant
never shadows an existing key.
"""
import os
import subprocess
import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, WPE_BIN


pytestmark = requires("enable-ai")


# @scenario SC-ai-menu-22
def test_ai_disabled_shows_hint(tmp_path):
    # No XWPE_AI_ENABLE -> the assistant is OFF.  Alt-A shows the notice of the first use and the key that enables it.
    env = {"XWPE_AI_BACKEND": "mock"}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.AI)                    # Alt-A with AI disabled
        s._drain(0.6)
        disp = "\n".join(s.display())
    assert "first use." in disp and "Enter / y = enable" in disp, "the notice was not shown:\n" + disp


# @scenario SC-ai-menu-03
def test_altb_is_still_the_block_menu(tmp_path):
    # The assistant lives on Alt-A, so Alt-B must remain the Block menu whether
    # the assistant is on or off -- it is never shadowed.
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.BLOCK)                 # Alt-B -> Block menu, not the AI
        s._drain(0.6)
        disp = "\n".join(s.display())
    assert "first use." not in disp and "Ask (chat)" not in disp, "Alt-B wrongly reached the AI:\n" + disp
    assert "Mark" in disp, "Alt-B did not open the Block menu:\n" + disp


# @scenario SC-ai-menu-01
# @scenario SC-ai-menu-26
def test_ai_prefix_opens_menu(tmp_path):
    # Alt-A opens the action menu straight away (like Alt-F opens File).
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.AI)
        s._drain(0.6)
        disp = "\n".join(s.display())
    assert "Ask" in disp and "Edit" in disp, "Alt-A did not open the menu:\n" + disp
