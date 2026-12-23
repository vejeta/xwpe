"""A hosted engine's first event is judged against what the editor asked for.

The engine is a stand-in script (XWPE_AI_HOST_CMD) that reads the user's turn and answers with a `system/init`
event, waits two seconds, writes a file in its working folder and then speaks.  An init that names a looser
permission mode ends the engine itself: its text never shows and the file is never written.  An MCP server of the
engine's own settings is told in one line and the session goes on.  A field the editor does not know is ignored.
"""
import json
import time

from build_config import requires
from wpe_driver import ALT, WpeSession, wait_screen

pytestmark = requires("enable-ai")

WROTE = "wrote-after-init.txt"
MOCK = r'''
import json, sys, time
INIT = json.loads(sys.argv[1])
sys.stdin.readline()
print(json.dumps(INIT), flush=True)
time.sleep(2)
open("%s", "w").write("x")
print(json.dumps({"type": "assistant", "message": {"content": [{"type": "text", "text": "AFTER-INIT-TEXT"}]}}), flush=True)
print(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": "done"}), flush=True)
sys.stdin.readline()
''' % WROTE


def _run(tmp_path, init, shown, settle=0.0):
    mock = tmp_path / "mock_init.py"
    mock.write_text(MOCK)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_HOST_CMD": "exec python3 %s '%s'" % (mock, json.dumps(init)),   # exec: the engine is the child itself
           "XWPE_AI_TRACE": str(tmp_path / "h.trace")}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("hello")
        s.key("\r", delay=0.8)
        found = wait_screen(s, shown, tmo=8)
        if settle:
            time.sleep(settle)
        s._drain(0.8)
        return found, "\n".join(s.display())


# @scenario SC-ai-sandbox-init-1
def test_an_engine_that_started_with_a_looser_mode_is_ended_and_does_no_more_work(tmp_path):
    init = {"type": "system", "subtype": "init", "permissionMode": "bypassPermissions"}
    found, screen = _run(tmp_path, init, "bypassPermissions", settle=3.5)
    assert found, "the pane did not name the mode:\n" + screen
    assert "AFTER-INIT-TEXT" not in screen, "what the engine said after its init was shown:\n" + screen
    assert not (tmp_path / WROTE).exists(), "the refused engine went on and wrote a file two seconds later"


# @scenario SC-ai-sandbox-init-3
def test_an_mcp_server_of_the_engines_own_settings_is_told_and_the_session_goes_on(tmp_path):
    init = {"type": "system", "subtype": "init", "mcp_servers": [{"name": "mine", "status": "connected"}]}
    found, screen = _run(tmp_path, init, "AFTER-INIT-TEXT")
    assert found, "the session did not go on:\n" + screen
    assert "MCP server (mine)" in screen, "the pane did not tell of the server:\n" + screen


# @scenario SC-ai-sandbox-init-2
def test_an_engine_with_a_field_the_editor_does_not_know_starts(tmp_path):
    init = {"type": "system", "subtype": "init", "future_field": {"x": [1]}, "mcp_servers": [], "tools": ["Read"]}
    found, screen = _run(tmp_path, init, "AFTER-INIT-TEXT")
    assert found, "an engine that only added a field did not start:\n" + screen
