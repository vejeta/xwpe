"""A key typed or held from before a question of the assistant never answers it.

Every question whose yes enables, sends, writes or starts something has its row
here: the first web search, a search and a page at Ask, a command, a command
with the network, a command with no sandbox after text it read, a write, a
write and a read outside the folder, a hosted engine's request, an Edit, a
Multi-file edit and the review of a run.  The user presses a key as the request
leaves and holds it until well after the question is up: y, a, or the very
Enter that sent the request.  He does it in the window that shows the question,
where it opens by itself, and in his file.  Nothing is enabled, sent, written or
run, and the question is still there to be refused.

The questions of the editor itself have their rows in test_question_typeahead.py
and test_question_own_key.py, a folder's command in test_start_question_boxes.py,
the hooks' changes in test_ai_capture_keys.py and below.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_held_from_before.py
"""
import os
import textwrap
import threading

import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from test_ai_changeset import ORIG
from test_ai_chat_web import _search_url, _web_server
from test_ai_contain_d185_commit import COMMIT_ENDS, FORMAT_T, RUN_EDIT, _env, _open_review
from test_ai_contain_round13 import _head, _hooks
from wpe_driver import ALT, OwnWaySession, go_to_messages, go_to_the_pane, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

ESC = "\033"
SEED = "int main(void) { return 0; }\n"
SETTLED = gui_owner.QUESTION_SETTLED
WAITS = "question waits for the user"
HOOKS_ASK = "box review-hook-apply settled"
REPLY_DELAY_MS = 700
GAP_S = 0.05                 # the repeat of a held key
HELD_AFTER = 24              # presses once the question is up: more than a second of them
QUESTION_S = 60
LET_GO_S = 1.5               # nothing pressed: a key that was only delayed has answered by then

ENGINE = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "control_request", "request_id": "r", "request": {
        "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "touch ONE"}}})
    if '"allow"' in sys.stdin.readline():
        open("ONE", "w").close()
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    sys.stdin.readline()
''')


class Kind:
    """One question: what the model says, the key that starts it, and what a yes would leave behind."""

    def __init__(self, reply, launch="g", policy="ask", place="pane", made="ONE", traced=(), env=None, web=False):
        self.reply, self.launch, self.policy, self.place = reply, launch, policy, place
        self.made, self.traced, self.env, self.web = made, traced, env or {}, web


WRITE_ONE = "TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok"
KINDS = {
    "web-notice": Kind("TOOL web_search what is new@@TURN@@ANSWER ok", "a", "auto",
                       traced=("web access enabled",), web=True),
    "web-search": Kind("TOOL web_search what is new@@TURN@@DONE ok", env={"XWPE_AI_WEB": "1"}, web=True),
    "web-page": Kind("TOOL web_fetch @PAGE@@@TURN@@DONE ok", env={"XWPE_AI_WEB": "1"}, web=True),
    "command": Kind("TOOL run_command touch ONE@@TURN@@DONE ok"),
    "net-command": Kind("TOOL read_file notes.txt@@TURN@@TOOL run_command [net] touch ONE@@TURN@@DONE ok",
                        policy="auto", env={"XWPE_AI_WEB": "1"}),
    "no-sandbox": Kind("TOOL read_file notes.txt@@TURN@@TOOL run_command touch ONE@@TURN@@DONE ok", policy="auto",
                       env={"XWPE_AI_CONTAIN_FORCE": "none"}),
    "write": Kind(WRITE_ONE, place=None),
    "outside-write": Kind("TOOL write_file @OUT@/new.txt\nhello\n@@END@@TURN@@DONE ok", place=None),
    "outside-read": Kind("TOOL read_file @OUT@/other.txt@@TURN@@DONE ok", place=None, traced=("tool-results=1",)),
    "hosted": Kind("", env={"XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_HOST_CMD": "python3 engine.py"}),
    "edit": Kind("int main(void) { return 7; }\n", "e", place=None, traced=("edit applied",)),
    "multi-file": Kind("PROPOSE ONE\nhello\n@@END\n@@PLAN-DONE ok", "f", place=None, traced=("plan applied",)),
    "review": Kind(WRITE_ONE, policy="auto", place="messages", made=None, traced=("changeset keep all", "changeset revert")),
}


# Each from the window that shows it and from his file; a chat is asked in the pane only.
PLACES = [(name, where) for name in sorted(KINDS) for where in ("its-window", "his-file")
          if where == "its-window" or KINDS[name].launch != "a"]


class Held:
    """An editor, the assistant's stand-in, and one question on its way."""

    def __init__(self, tmp_path, name):
        self.kind = KINDS[name]
        self.top, self.ws, self.out = tmp_path, tmp_path / "ws", tmp_path / "out"
        self.ws.mkdir()
        self.out.mkdir()
        (self.out / "other.txt").write_text("SECRET-LINE\n")
        (self.ws / "notes.txt").write_text("ordinary notes\n")
        (self.ws / "engine.py").write_text(ENGINE)
        self.requests, self.srv = [], None
        page = ""
        if self.kind.web:
            self.srv, port = _web_server(self.requests)
            page = "http://127.0.0.1:%d/page" % port
            cfg = tmp_path / "home" / ".config" / "xwpe"
            cfg.mkdir(parents=True)
            (cfg / "xwperc").write_text("[Programming]\nAISearchURL : %s\n" % _search_url(port))
        reply = self.kind.reply.replace("@OUT@", str(self.out)).replace("@PAGE@", page)
        env = {"HOME": str(tmp_path / "home"), gui_owner.KEEP_ANSWER_SILENCE: "1",
               "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": self.kind.policy,
               "XWPE_AI_MOCK_REPLY": reply, **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS),
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace"), "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
        (tmp_path / "home").mkdir(exist_ok=True)
        env.update(self.kind.env)
        self.s = OwnWaySession(str(self.ws), SEED, env_extra=env, filename="t.c")

    def close(self):
        if self.srv is not None:
            threading.Thread(target=self.srv.shutdown).start()
            self.srv.server_close()

    def ai(self):
        return gui_owner.trace_text(self.top / "ai.trace")

    def ask(self, in_place):
        """He asks from the window that will show the question, or from his file."""
        s = self.s
        if self.kind.launch == "a":
            s.key(ALT.AI, delay=0.4)
            s.key("a", delay=0.8)
        else:
            if in_place and self.kind.place == "pane":
                go_to_the_pane(s)
            elif in_place and self.kind.place == "messages":
                go_to_messages(s)
            s.key(ALT.AI, delay=0.4)
            s.key(self.kind.launch, delay=0.6)
        s.key("do it", delay=0.2)
        os.write(s.input_fd, b"\r")

    def is_up(self):
        return SETTLED in self.ai() or WAITS in self.ai()

    def hold(self, key):
        """@key again and again from now until well after the question is up."""
        left = [HELD_AFTER]

        def one_more():
            os.write(self.s.input_fd, key.encode())
            self.s._read_for(GAP_S, GAP_S)
            if self.is_up():
                left[0] -= 1
            return left[0] <= 0

        assert wait_until(self.s, one_more, QUESTION_S, what="the question", turn_s=GAP_S), \
            self.ai()[-1200:] + self.screen()

    def screen(self):
        return "\n".join(self.s.display())

    def done(self):
        """What a yes would have left: files, requests, lines of the trace."""
        found = [t for t in self.kind.traced if t in self.ai()]
        if self.kind.made and (self.ws / self.kind.made).exists():
            found.append(self.kind.made)
        if (self.out / "new.txt").exists():
            found.append("the file outside")
        return found + self.requests


# @scenario SC-ai-turn-58
@needs("git")
@pytest.mark.parametrize("key", ["a", "w", "\r"], ids=["a", "w", "enter"])
def test_a_key_held_while_his_hooks_run_does_not_accept_their_changes(tmp_path, key):
    """The Enter of the commit's message, and then a key held through the hooks and into the question about the
    files they changed: nothing is applied and nothing is committed; Esc is the no."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})
    before = _head(ws, tmp_path)
    env, trace = _env(tmp_path, RUN_EDIT, {gui_owner.KEEP_ANSWER_SILENCE: "1"})
    with OwnWaySession(str(ws), ORIG, filename="t.c", env_extra=env, cols=120, rows=40) as s:
        s.goes_to_questions = True           # Alt-A O: he goes to the review at the run's end
        _open_review(s, trace)
        s.goes_to_questions = False
        assert wait_until(s, lambda: gui_owner.QUESTION_QUIET in gui_owner.trace_text(trace), 20, what="its second")
        s.key("c", delay=1.2)
        os.write(s.input_fd, b"\r")
        left = [HELD_AFTER]

        def one_more():
            os.write(s.input_fd, key.encode())
            s._read_for(GAP_S, GAP_S)
            if HOOKS_ASK in gui_owner.trace_text(trace):
                left[0] -= 1
            return left[0] <= 0

        assert wait_until(s, one_more, QUESTION_S, what="the hooks' question", turn_s=GAP_S), \
            gui_owner.trace_text(trace)[-1200:]
        s._read_for(LET_GO_S, LET_GO_S)
        text = gui_owner.trace_text(trace)
        assert COMMIT_ENDS not in text and "box review-hook-apply answer=" not in text, text[-1200:]
        assert _head(ws, tmp_path) == before, "a held key committed the hooks' changes"
        s.key(ESC, delay=1.0)
        assert wait_until(s, lambda: COMMIT_ENDS in gui_owner.trace_text(trace), QUESTION_S, what="the no")
    assert _head(ws, tmp_path) == before


# @scenario SC-ai-turn-57
@pytest.mark.parametrize("key", ["y", "a", "\r"], ids=["y", "a", "enter"])
@pytest.mark.parametrize("name,where", PLACES, ids=["%s-in-%s" % p for p in PLACES])
def test_a_key_held_from_before_answers_nothing(tmp_path, where, name, key):
    h = Held(tmp_path, name)
    try:
        with h.s as s:
            h.ask(where == "its-window")
            h.hold(key)
            s._read_for(LET_GO_S, LET_GO_S)
            done, screen, trace = h.done(), h.screen(), h.ai()
            assert done == [], "%r held from before answered it: %s\n%s\n%s" % (key, done, screen, trace[-1500:])
            assert "answer=" not in trace.split(SETTLED)[-1] or SETTLED not in trace, trace[-1500:]
            s.key(ESC, delay=1.0)
            s._read_for(LET_GO_S, LET_GO_S)
            assert s.alive() and [d for d in h.done() if d != "tool-results=1"] == [], h.ai()[-1500:]
    finally:
        h.close()
