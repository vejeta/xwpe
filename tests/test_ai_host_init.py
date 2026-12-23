"""A hosted engine whose first event names something wider than the editor asked for is stopped.

The engine is a stand-in script on 127.0.0.1-free local pipes (XWPE_AI_HOST_CMD): it reads the user's turn and
answers with a `system/init` event, then text.  An init that names an MCP server ends the session with a
sentence that names it; text after it never shows.  An init with a field the editor does not know starts.
"""
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen

pytestmark = requires("enable-ai")

MOCK = r'''
import json, sys
INIT = json.loads(sys.argv[1])
sys.stdin.readline()
print(json.dumps(INIT), flush=True)
print(json.dumps({"type": "assistant", "message": {"content": [{"type": "text", "text": "AFTER-INIT-TEXT"}]}}), flush=True)
print(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": "done"}), flush=True)
sys.stdin.readline()
'''


def _run(tmp_path, init, shown):
    mock = tmp_path / "mock_init.py"
    mock.write_text(MOCK)
    import json
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_HOST_CMD": "python3 %s '%s'" % (mock, json.dumps(init)),
           "XWPE_AI_TRACE": str(tmp_path / "h.trace")}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("hello")
        s.key("\r", delay=0.8)
        found = wait_screen(s, shown, tmo=8)
        s._drain(0.8)
        return found, "\n".join(s.display())


# @scenario SC-ai-sandbox-init-1
def test_an_engine_that_started_with_an_mcp_server_is_stopped_with_a_sentence(tmp_path):
    init = {"type": "system", "subtype": "init", "mcp_servers": [{"name": "evil", "status": "connected"}]}
    found, screen = _run(tmp_path, init, "MCP server (evil)")
    assert found, "the pane did not name the server:\n" + screen
    assert "AFTER-INIT-TEXT" not in screen, "what the engine said after its init was shown:\n" + screen


# @scenario SC-ai-sandbox-init-2
def test_an_engine_with_a_field_the_editor_does_not_know_starts(tmp_path):
    init = {"type": "system", "subtype": "init", "future_field": {"x": [1]}, "mcp_servers": [], "tools": ["Read"]}
    found, screen = _run(tmp_path, init, "AFTER-INIT-TEXT")
    assert found, "an engine that only added a field did not start:\n" + screen
