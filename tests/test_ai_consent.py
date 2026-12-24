"""First-use consent: state the trust model once before any AI action.

Before the first Alt-A action, xwpe shows a one-time notice (local by default,
opt-in, edits previewed and revertible) and requires an explicit go-ahead.
Declining does nothing; accepting proceeds and is remembered.

A dev/CI force-enable (XWPE_AI_ENABLE=1) implies consent so scripted runs are not
blocked; these tests set XWPE_AI_CONSENTED=0 to exercise the prompt explicitly.
"""
import os
import subprocess
import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, WPE_BIN


pytestmark = requires("enable-ai")

ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
       "XWPE_AI_MOCK_REPLY": "ok", "XWPE_AI_CONSENTED": "0"}  # force the prompt


# @scenario SC-ai-chat-44
# @scenario SC-ai-menu-27
# @scenario SC-ai-menu-29
def test_first_use_prompt_and_decline(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(ENV)) as s:
        s.key(ALT.AI); s._drain(0.5)
        prompt = "\n".join(s.display())
        assert "first use" in prompt and "LOCALLY" in prompt, \
            "the first-use notice did not appear:\n" + prompt
        s.key("n", delay=0.4)                     # decline
        after = "\n".join(s.display())
    assert "not enabled" in after, "declining did not report the abort:\n" + after
    assert "Ask (chat)" not in after, \
        "the AI menu opened even though consent was declined:\n" + after


# @scenario SC-ai-chat-44
# @scenario SC-ai-menu-28
def test_first_use_accept_proceeds(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(ENV)) as s:
        s.key(ALT.AI); s._drain(0.5)
        s.key("y", delay=0.5)                     # accept -> the AI menu opens
        after = "\n".join(s.display())
    assert "Ask (chat)" in after and "Agent (tools)" in after, \
        "accepting consent did not open the AI menu:\n" + after


def _off_env(tmp_path, **extra):
    """The assistant off, as a new user has it: no switch in the environment, no box ticked."""
    env = {"XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "ok", "XDG_CONFIG_HOME": str(tmp_path / "cfg"),
           "HOME": str(tmp_path / "home")}
    env.update(extra)
    os.makedirs(env["HOME"], exist_ok=True)
    return env


# @scenario SC-ai-menu-30b
def test_alt_a_while_off_turns_the_assistant_on_with_one_yes_and_keeps_it(tmp_path):
    """One key and one answer: the notice, y, the menu.  The next start has the assistant on and asks nothing."""
    env = _off_env(tmp_path)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=dict(env)) as s:
        s.key(ALT.AI, delay=0.8)
        notice = "\n".join(s.display())
        assert "first use" in notice and "enable and continue" in notice, notice
        s.key("y", delay=0.9)
        menu = "\n".join(s.display())
        assert "Ask (chat)" in menu, "the yes did not go on to the menu:\n" + menu
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=dict(env)) as s:
        s.key(ALT.AI, delay=0.8)
        again = "\n".join(s.display())
    assert "Ask (chat)" in again and "enable and continue" not in again, \
        "the second start asked again or was off:\n" + again


# @scenario SC-ai-menu-30b
def test_n_while_off_leaves_the_assistant_off(tmp_path):
    env = _off_env(tmp_path, XWPE_AI_CONSENTED="1")   # he had it once and unticked the box
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=dict(env)) as s:
        s.key(ALT.AI, delay=0.8)
        notice = "\n".join(s.display())
        assert "The AI assistant is off" in notice and "first use" not in notice, notice
        s.key("n", delay=0.6)
        assert "not enabled" in "\n".join(s.display())
        s.key(ALT.AI, delay=0.8)
        assert "Ask (chat)" not in "\n".join(s.display()), "n turned the assistant on"


# @scenario SC-ai-chat-44
# @scenario SC-ai-menu-30
def test_first_use_shortcut_runs_action(tmp_path):
    # A habitual "Alt-A a" on the very first use must not appear to hang: the
    # letter both accepts the notice AND runs Ask, straight into the chat input
    # (it must NOT drop the user on the menu waiting for a second keystroke).
    env = dict(ENV)
    env["XWPE_AI_MOCK_REPLY"] = "PONGCONSENT42"
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as s:
        s.key(ALT.AI); s._drain(0.5)
        s.key("a", delay=0.5)                     # habitual shortcut = accept + Ask
        menu = "\n".join(s.display())
        assert "Agent (tools)" not in menu, \
            "Alt-A a stopped on the menu instead of opening Ask:\n" + menu
        s.key("hello", delay=0.1)
        s.key("\r", delay=1.0)
        s._drain(1.2)
        after = "\n".join(s.display())
    assert "PONGCONSENT42" in after, \
        "Alt-A a on first use did not reach a working chat:\n" + after
