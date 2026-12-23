"""A tool result that came from outside the user's own words says where it came from.

A file, a command's output and a web page are text somebody else wrote.  The result
the model reads next opens with `TOOL RESULT (data, from: <place>):`, so the model
keeps it as data.  A result that holds only the editor's own words (a refusal, an
unknown tool, a write) keeps the plain head.  The label is written in one place for
the agent and the plan; these rows read the head the next request carries from the
mock backend's log.
"""
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

from build_config import requires
from test_ai_chat_web import _seed_xwperc
from wpe_driver import ALT, WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
TURN_POLL_S = 20
LABEL = "last=TOOL RESULT (data, from: "
PLAIN = "last=TOOL RESULT:"
PAGE_WORD = "PROV_PAGE_WORD"

pytestmark = requires("enable-ai")


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _env(tmp_path, reply, **more):
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
    }
    env.update(more)
    return env


def _run(tmp_path, reply, **more):
    """One agent task to its end; the behaviour log."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, **more)) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("go")
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: "agent end reason=" in _trace(tmp_path), TURN_POLL_S, what="agent end"), _trace(tmp_path)
        s._drain(0.8)
    return _trace(tmp_path)


def _result_heads(log):
    return [line.split("last=", 1)[1][:80] for line in log.splitlines() if "mock request" in line and "last=TOOL RESULT" in line]


# @scenario SC-ai-sandbox-prov-1
def test_a_file_the_agent_read_is_labelled_with_its_name(tmp_path):
    (tmp_path / "notes.txt").write_text("ordinary notes\n")
    log = _run(tmp_path, "TOOL read_file notes.txt@@TURN@@done")
    heads = _result_heads(log)
    assert any(h.startswith("TOOL RESULT (data, from: file notes.txt)") for h in heads), heads


# @scenario SC-ai-sandbox-prov-2
def test_a_command_the_agent_ran_is_labelled_with_its_first_word(tmp_path):
    log = _run(tmp_path, "TOOL run_command echo hi there@@TURN@@done")
    heads = _result_heads(log)
    assert any(h.startswith("TOOL RESULT (data, from: command echo)") for h in heads), heads


# @scenario SC-ai-sandbox-prov-3
def test_what_the_editor_says_itself_keeps_the_plain_head(tmp_path):
    log = _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    heads = _result_heads(log)
    assert heads and all(h.startswith("TOOL RESULT:") for h in heads), heads
    assert LABEL not in log, log[-600:]


# @scenario SC-ai-sandbox-prov-4
def test_a_web_page_is_labelled_with_its_host(tmp_path):
    seen = []

    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"

        def log_message(self, *a):
            pass

        def do_GET(self):
            seen.append(self.path)
            body = ("<html><body><p>%s</p></body></html>" % PAGE_WORD).encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        url = "http://127.0.0.1:%d/p" % srv.server_address[1]
        _seed_xwperc(tmp_path, ["AIWeb : on"])
        log = _run(tmp_path, "TOOL web_fetch %s@@TURN@@done" % url)
    finally:
        srv.shutdown()
        srv.server_close()
    heads = _result_heads(log)
    assert seen, log[-600:]
    assert any(h.startswith("TOOL RESULT (data, from: web 127.0.0.1:") for h in heads), heads


CHANGED = "project instructions changed since the last session here: "


# @scenario SC-ai-sandbox-instr-1
def test_a_changed_instruction_file_is_named_once_before_the_first_run(tmp_path):
    (tmp_path / "AGENTS.md").write_text("build with make\n")
    (tmp_path / "CLAUDE.md").write_text("be brief\n")
    first = _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    assert CHANGED not in first, "the first session in a folder only records:\n" + first[-600:]
    (tmp_path / "ai.trace").unlink()
    (tmp_path / "AGENTS.md").write_text("build with ninja\n")
    second = _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    assert CHANGED + "AGENTS.md" in second, second[-600:]
    assert "CLAUDE.md" not in second.split(CHANGED, 1)[1].splitlines()[0], "an unchanged file was named"
    (tmp_path / "ai.trace").unlink()
    third = _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    assert CHANGED not in third, "a change is told once:\n" + third[-600:]


# @scenario SC-ai-sandbox-instr-3
def test_a_changed_claude_file_alone_is_told(tmp_path):
    (tmp_path / "CLAUDE.md").write_text("be brief\n")
    _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    (tmp_path / "ai.trace").unlink()
    (tmp_path / "CLAUDE.md").write_text("be verbose\n")
    second = _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    assert CHANGED + "CLAUDE.md" in second, second[-600:]


# @scenario SC-ai-sandbox-prov-5
def test_names_of_a_folder_and_a_command_with_an_assignment_are_labelled_by_place(tmp_path):
    (tmp_path / "a.txt").write_text("x\n")
    listed = _result_heads(_run(tmp_path, "TOOL list_dir .@@TURN@@done"))
    assert any(h.startswith("TOOL RESULT (data, from: names in .)") for h in listed), listed
    (tmp_path / "ai.trace").unlink()
    globbed = _result_heads(_run(tmp_path, "TOOL glob *.txt@@TURN@@done"))
    assert any(h.startswith("TOOL RESULT (data, from: names in ") for h in globbed), globbed
    (tmp_path / "ai.trace").unlink()
    ran = _result_heads(_run(tmp_path, "TOOL run_command FOO=1 cat a.txt@@TURN@@done"))
    assert any(h.startswith("TOOL RESULT (data, from: command cat)") for h in ran), ran


# @scenario SC-ai-sandbox-instr-2
def test_an_instruction_file_that_went_is_told_as_removed(tmp_path):
    (tmp_path / "AGENTS.md").write_text("build with make\n")
    _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    (tmp_path / "ai.trace").unlink()
    (tmp_path / "AGENTS.md").unlink()
    second = _run(tmp_path, "TOOL no_such_tool x@@TURN@@done")
    assert CHANGED + "removed: AGENTS.md" in second, second[-600:]
