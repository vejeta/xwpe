"""Thinking is asked of a model that can think, and only of that model.

Some local models think before they answer, which suits a chat or a plan and
only slows a tool turn.  The key AIThink (auto, on, off) decides: auto thinks
for a chat and a multi-file plan and not for a tool turn; on and off force it.
The server says whether a model can think (capabilities in /api/show); a model
that cannot is never sent the field, whatever the key says, because a server
refuses a field its model does not support.  A loopback server records the
bodies and answers /api/show.
"""
import pytest
from wpe_driver import WpeSession, ALT

from test_ai_agent_local_options import (_Server, _text, _final, _ollama_env, _chat,
                                         _agent, _wait_bodies, _ai_build)
import test_ai_options_persist as persist

SEED = "int main(void){return 0;}\n"
SHOW_THINKS = {"model_info": {"general.architecture": "qwen3", "qwen3.context_length": 32768},
               "parameters": "", "capabilities": ["completion", "tools", "thinking"]}
SHOW_PLAIN = {"model_info": {"general.architecture": "llama", "llama.context_length": 32768},
              "parameters": "", "capabilities": ["completion", "tools"]}

pytestmark = pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")


def _plan(s, task):
    s.key(ALT.AI); s.key("f", delay=0.5)
    s.key(task); s.key("\r", delay=0.8)


def _bodies_of(tmp_path, show, asks, **env_more):
    """Run the asks ("chat", "agent", "plan") against a server; the bodies it saw."""
    srv = _Server([_text("ok"), _final()], show=show)
    srv.start()
    try:
        env = _ollama_env(tmp_path, srv, **env_more)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            for n, ask in enumerate(asks, 1):
                {"chat": lambda: _chat(s, "hello"),
                 "agent": lambda: _agent(s, "look around"),
                 "plan": lambda: _plan(s, "rename it")}[ask]()
                _wait_bodies(s, srv, n)
                s._drain(1.0)
        return srv.chat_bodies()
    finally:
        srv.stop()


# @scenario SC-ai-runtime-60
def test_auto_thinks_for_a_chat_and_not_for_a_tool_turn(tmp_path):
    bodies = _bodies_of(tmp_path, SHOW_THINKS, ["chat", "agent"])
    assert len(bodies) >= 2, bodies
    assert bodies[0]["think"] is True, bodies[0]
    assert bodies[1]["think"] is False, bodies[1]


# @scenario SC-ai-runtime-60
def test_auto_thinks_for_a_multi_file_plan(tmp_path):
    bodies = _bodies_of(tmp_path, SHOW_THINKS, ["plan"])
    assert bodies, "no plan request reached the server"
    assert bodies[0]["think"] is True, bodies[0]


# @scenario SC-ai-runtime-61
@pytest.mark.parametrize("show", [SHOW_PLAIN, None], ids=["no-capability", "no-answer"])
def test_a_model_that_cannot_think_is_never_sent_the_field(tmp_path, show):
    bodies = _bodies_of(tmp_path, show, ["chat", "agent"], XWPE_AI_THINK="on")
    assert len(bodies) >= 2, bodies
    assert all("think" not in b for b in bodies), bodies


# @scenario SC-ai-runtime-62
def test_off_stops_a_model_that_thinks(tmp_path):
    bodies = _bodies_of(tmp_path, SHOW_THINKS, ["chat"], XWPE_AI_THINK="off")
    assert bodies and bodies[0]["think"] is False, bodies


# @scenario SC-ai-runtime-62
def test_on_makes_a_tool_turn_think_too(tmp_path):
    bodies = _bodies_of(tmp_path, SHOW_THINKS, ["agent"], XWPE_AI_THINK="on")
    assert bodies and bodies[0]["think"] is True, bodies


# @scenario SC-ai-runtime-63
def test_the_key_is_read_from_xwperc_and_saved_back_only_when_set(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIBackend : 4", "AIPolicy : ask", "AIThink : off"])
    with persist.session(tmp_path, home) as s:
        persist.open_dialog(s)
        persist.press_ok(s)
    assert "AIThink : off\n" in persist.read_xwperc(home), persist.read_xwperc(home)
    persist.write_xwperc(home, ["AIBackend : 4", "AIPolicy : ask", "AIThink : sometimes"])
    with persist.session(tmp_path, home) as s:
        persist.open_dialog(s)
        persist.press_ok(s)
    assert "AIThink" not in persist.read_xwperc(home), persist.read_xwperc(home)
