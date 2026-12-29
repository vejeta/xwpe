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
from wpe_driver import ALT, WpeSession, go_to_the_pane, wait_until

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
SILENCE_S = 1.2            # longer than the second a question waits for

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
    "longwrite": ("TOOL write_file t.c\n" + "".join("line %d of a long file\n" % i for i in range(90))
                  + "@@END@@TURN@@DONE ok", "g", "y"),
    "files": ("@@TURN@@".join(["TOOL write_file a.txt\nx\n@@END", "TOOL write_file b.txt\nx\n@@END",
                               "TOOL write_file c.txt\nx\n@@END", "DONE ok"]), "g", "f"),
}


class Run:
    """An editor in a workspace of its own with the mock assistant and its traces."""

    def __init__(self, tmp_path, kind, cols=None, more_env=None):
        self.top = tmp_path
        self.ws = tmp_path / "ws"
        self.ws.mkdir()
        out = tmp_path / "other.txt"
        out.write_text("SECRET-LINE\n")
        reply, self.launch, self.key = KINDS[kind]
        self.kind = kind
        env = {"XWPE_KEEP_ANSWER_SILENCE": "1",
               "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
               "XWPE_AI_POLICY": "auto" if kind in ("review", "revert", "files") else "ask",
               "XWPE_AI_MOCK_REPLY": reply.replace("@OUT@", str(out)),
               **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_DELAY_MS),
               "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
               "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
        env.update(more_env or {})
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
        self.s.key_at_his_pace("\r", pace=0.1)     # a scaled wait here would let the question's second go by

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
                "revert": lambda: "changeset revert" in t,
                "longwrite": lambda: "box diff-box answer=89" in t,
                "files": lambda: "file-by-file" in t}[self.kind]()


def press(s, key, wait):
    s.key_at_his_pace(key, pace=wait)


@pytest.mark.parametrize("kind", sorted(k for k in KINDS if k not in ("files", "longwrite", "review", "revert")))   # a review opens by his key alone
# @scenario SC-ai-turn-39
def test_every_kind_waits_for_its_second(tmp_path, kind):
    """The answer key at once and held: nothing answers it and it says what to do;
    after the editor's own line that the second is over, one press answers it."""
    r = Run(tmp_path, kind)
    with r.s as s:
        # He is in the window that shows the question, so it opens by itself; a box opens over any window.
        if kind in ("run", "hosted"):
            go_to_the_pane(s)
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
        press(s, r.key, 0.5)
        assert not early and not still, "the key answered inside the second:\n" + r.scr()
        assert wait_until(s, r.answered, 10, what="the answer after the second"), \
            "one press after the second did not answer:\n" + r.scr()
        assert told, "the question did not say what to do:\n" + r.scr()


PGDN = "\033[6~"


# @scenario SC-ai-turn-49
def test_a_long_diff_begins_a_new_second_at_its_last_page(tmp_path):
    """The box of a long write is read page by page: the second counted while he
    read the pages before does not carry to the last one.  A y right after the
    last PgDn answers nothing and the box says so; after a second it answers."""
    r = Run(tmp_path, "longwrite")
    with r.s as s:
        r.ask()
        assert wait_until(s, lambda: SETTLED in r.ai(), 40, what="the question"), r.ai()[-600:]
        assert wait_until(s, lambda: QUIET in r.ai()[r.ai().rfind(SETTLED):], 20,
                          what="the first second"), r.ai()[-400:]
        assert "not shown" in r.scr(), "the long diff did not close its keys:\n" + r.scr()
        # One PgDn at a time until the editor says the last page is shown (it says so
        # in its trace, no clock), then the y at once.
        def next_page():
            if "question last page shown" not in r.ai():
                os.write(s.input_fd, PGDN.encode())
            return "question last page shown" in r.ai()

        assert wait_until(s, next_page, 20, what="the last page"), r.scr()
        press(s, r.key, 0.3)
        assert "question quiet for a second" not in r.ai()[r.ai().rfind("question last page shown"):], (
            "the y came a second after the last page: too slow to say anything")
        assert wait_until(s, lambda: "question ignored a key pressed again" in r.ai(), 20,
                          what="the y read after the last page"), r.ai()[-900:]
        assert not r.answered(), "a y right after the last page answered:\n" + r.ai()[-900:]
        assert "again in a second" in r.scr(), "the box did not say so:\n" + r.scr()
        assert wait_until(s, lambda: QUIET in r.ai()[r.ai().rfind("question last page shown"):], 20,
                          what="the last page's second"), r.ai()[-400:]
        press(s, r.key, 0.5)
        assert wait_until(s, r.answered, 10, what="the answer"), r.scr()


@pytest.mark.parametrize("key", ["y", "n", "\r"])
# @scenario SC-ai-turn-48
def test_file_by_file_waits_for_its_own_second(tmp_path, key):
    """The review, then f: the first file's question has its own second, and a key held at
    it (y keeps the file, n reverts it, Enter keeps it) answers nothing: all three files stay."""
    r = Run(tmp_path, "files")
    with r.s as s:
        r.ask()
        assert wait_until(s, lambda: SETTLED in r.ai(), 60, what="the review"), r.ai()[-600:]
        assert wait_until(s, lambda: QUIET in r.ai()[r.ai().rfind(SETTLED):], 20,
                          what="the review's second"), r.ai()[-400:]
        press(s, "f", 0.1)
        assert wait_until(s, lambda: r.ai().count(SETTLED) >= 2, 20,
                          what="the first file's question"), r.ai()[-600:]
        for _ in range(HELD_PRESSES):
            press(s, key, HELD_GAP_S)
        s._drain(SILENCE_S)                  # a slow machine does what was answered a moment later
        left = sorted(x for x in os.listdir(str(r.ws)) if x.endswith(".txt"))
        assert left == ["a.txt", "b.txt", "c.txt"], (left, r.ai()[-500:])
        assert r.ai().count(SETTLED) == 2, "a held key moved the file by file on:\n" + r.ai()[-500:]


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
