"""The rule of one full second with no key, for every kind of question of the assistant.

A question takes a plain key as its answer only after it has been on the screen
for a full second with no key at all.  For each kind of question (a command, a
write, an edit, a plan, a read outside the folder, the chat's read and its first
web search, a hosted engine's permission, the review and its revert) the row
presses the answer key at once, and held for most of a second: nothing answers it
and it says what to do; then, after the editor's own line that the second is
over, one press answers it.  An answer that refuses (n, q, Esc) is never held back.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_second_kinds.py
"""
import os
import textwrap

import pytest
import gui_owner
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_until

pytestmark = requires("enable-ai")

SEED = "int main(void) { return 0; }\n"
ORIG = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 5;\n"
NEW = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 55;\n"
PLAN = "int main(void)\n{\n return 42;\n}\n"
QUIET = gui_owner.QUESTION_QUIET
SETTLED = gui_owner.QUESTION_SETTLED
CMD = "TOOL run_command touch %s"
REPLY_DELAY_MS = 300
HELD_PRESSES = 12
HELD_GAP_S = 0.05

ENGINE = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    log = open("answers.txt", "w")
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    for i in range(3):
        emit({"type": "control_request", "request_id": "r%d" % i, "request": {
            "subtype": "can_use_tool", "tool_name": "Bash",
            "input": {"command": "echo hi%d" % i}}})
        resp = sys.stdin.readline()
        log.write("allow\\n" if '"allow"' in resp else "deny\\n"); log.flush()
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    sys.stdin.readline()
''')

# kind: (reply, the key that starts it, the key that answers)
KINDS = {
    "run": (CMD % "ONE" + "@@TURN@@DONE ok", "g", "y"),
    "write": ("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "g", "y"),
    "edit": (NEW, "e", "y"),
    "plan": ("PROPOSE t.c\n%s@@END\n@@PLAN-DONE fixed" % PLAN, "f", "a"),
    "read": ("TOOL read_file @OUT@@@TURN@@DONE ok", "g", "y"),
    "chat-read": ("TOOL read_file @OUT@@@TURN@@ANSWER ok", "a", "y"),
    "web": ("TOOL web_search what is new@@TURN@@ANSWER ok", "a", "y"),
    "hosted": ("", "g", "y"),
    "review": ("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "g", "a"),
    "revert": ("TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok", "g", "r"),
}


class Run:
    """An editor in a workspace of its own with the mock assistant and its traces."""

    def __init__(self, tmp_path, kind, cols=None):
        self.top = tmp_path
        self.ws = tmp_path / "ws"
        self.ws.mkdir()
        out = tmp_path / "other.txt"
        out.write_text("SECRET-LINE\n")
        reply, self.launch, self.key = KINDS[kind]
        self.kind = kind
        env = {"XWPE_KEEP_ANSWER_SILENCE": "1",
               "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
               "XWPE_AI_POLICY": "auto" if kind in ("review", "revert") else "ask",
               "XWPE_AI_MOCK_REPLY": reply.replace("@OUT@", str(out)),
               **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS),
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
               "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
        if kind == "hosted":
            env.update({"XWPE_AI_AGENT_ENGINE": "claude-code",
                        "XWPE_AI_HOST_CMD": "python3 engine.py"})
            (self.ws / "engine.py").write_text(ENGINE)
        more = {"cols": cols} if cols else {}
        self.s = WpeSession(str(self.ws), ORIG if kind == "edit" else SEED,
                            env_extra=env, filename="t.c", **more)

    def ai(self):
        p = self.top / "ai.trace"
        return p.read_text() if p.exists() else ""

    def scr(self):
        return "\n".join(r.rstrip() for r in self.s.display())

    def ask(self):
        self.s.key(ALT.AI)
        self.s.key(self.launch)
        self.s._drain(0.4)
        self.s.key("do it")
        self.s.key("\r", delay=0.3)

    def answers(self):
        p = self.ws / "answers.txt"
        return p.read_text().split() if p.exists() else []

    def answered(self):
        t = self.ai()
        return {"run": lambda: (self.ws / "ONE").exists(),
                "write": lambda: (self.ws / "ONE").exists(),
                "edit": lambda: "edit applied" in t,
                "plan": lambda: "diff-box answer=65" in t or "diff-box answer=13" in t,
                "read": lambda: "tool-results=1" in t,
                "chat-read": lambda: "tool-results=1" in t,
                "web": lambda: "chat web access enabled" in t,
                "hosted": lambda: "allow" in self.answers(),
                "review": lambda: "changeset keep all" in t,
                "revert": lambda: "changeset revert" in t}[self.kind]()


def press(s, key, wait):
    os.write(s.input_fd, key.encode())
    s._read_for(wait, wait)


@pytest.mark.parametrize("kind", sorted(KINDS))
# @scenario SC-ai-turn-39
def test_every_kind_waits_for_its_second(tmp_path, kind):
    """The answer key at once and held: nothing answers it and it says what to do;
    after the editor's own line that the second is over, one press answers it."""
    r = Run(tmp_path, kind)
    with r.s as s:
        r.ask()
        assert wait_until(s, lambda: SETTLED in r.ai(), 40, what="the question"), r.ai()[-600:]
        for _ in range(HELD_PRESSES + 1):
            press(s, r.key, HELD_GAP_S)
        early = r.answered()
        told = "again in a second" in r.scr() or "again" in r.scr()
        def quiet_since_the_last_key():
            text = r.ai()
            last = max(text.rfind(SETTLED), text.rfind("question ignored"))
            return QUIET in text[last:]
        assert wait_until(s, lambda: quiet_since_the_last_key() or r.answered(), 20,
                          what="the second"), r.ai()[-500:]
        still = r.answered()
        press(s, r.key, 1.2)
        assert not early and not still, "the key answered inside the second:\n" + r.scr()
        assert wait_until(s, r.answered, 10, what="the answer after the second"), \
            "one press after the second did not answer:\n" + r.scr()
        assert told, "the question did not say what to do:\n" + r.scr()


@pytest.mark.parametrize("cols", [80, 40])
# @scenario SC-ai-turn-46
def test_the_note_of_the_plan_box_is_whole_at_80_and_40_columns(tmp_path, cols):
    """The plan's box says to press the key again in its key row at any width: the
    note stands in place of the hint when both do not fit, and is never cut."""
    r = Run(tmp_path, "plan", cols=cols)
    with r.s as s:
        r.ask()
        assert wait_until(s, lambda: SETTLED in r.ai(), 40, what="the question"), r.ai()[-600:]
        for _ in range(3):
            press(s, r.key, HELD_GAP_S)
        assert wait_until(s, lambda: "Press a again in a second" in r.scr(), 10,
                          what="the note, whole"), r.scr()
        assert "Press a ag" not in r.scr().replace("Press a again in a second", "")
