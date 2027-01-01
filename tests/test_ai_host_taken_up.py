"""A hosted engine that ended and was taken up again: its review holds all that its commands did, and nothing of his.

The engine is a stand-in named `claude`.  It ends by itself after an answer, and he goes on with /resume or with a
task of his own.  Between two answers he saves a file from another program.  What the commands changed before and
after the engine ended is in the review, r puts it back, and what he saved stays, is named, and is counted in the
last line.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_host_taken_up.py
"""
import os
import textwrap

import pytest

import gui_owner
import procinfo
from build_config import requires
from git_standin import GitStandin
from host_tools import needs
from test_ai_host_review_turn import shown
from test_ai_open_run_dated import NAMES, _a_tick_after, _his, _texts
from test_ai_review_kept import Ws
from wpe_driver import ALT, read_box, wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host")]

GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
HOW = pytest.mark.parametrize("how", ["/resume", "go on with it"], ids=["resume", "next-message"])
HELD = pytest.mark.parametrize("held", [pytest.param(True, marks=needs("fact:namespaces"), id="sandbox"),
                                        pytest.param(False, id="no-sandbox")])
WAIT_S = 40
ASKED = "approve question open"
REVERTED = "changeset revert all failed="    # the editor's note at the end of r
TASK_BOX = "Prompt ("                    # the title of the box a task is typed in
ONLY_READS = "only look"
NOT_SENT = "and the second thing"
HIS_LATER ="his, from another program\n"
WORD = "11111111-1111-4111-8111-111111111111"

# @ACTS@: for a first start and for a later one, what the command of each turn does (None ends the engine).
ENGINE = textwrap.dedent('''\
    #!/usr/bin/env python3
    import sys, json, os
    ACTS = @ACTS@
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def write(name, text="run\\n"):
        with open(name, "w") as fh:
            fh.write(text)
    later = os.path.exists("ended")
    acts = ACTS[1 if later else 0]
    emit({"type": "system", "subtype": "init", "session_id": "@WORD@"})
    for n, act in enumerate(acts):
        said = sys.stdin.readline()
        if not said:
            break
        if "@ONLY_READS@" in said:    # it writes nothing and ends
            emit({"type": "result", "subtype": "success", "is_error": False, "result": "ok"})
            sys.exit(0)
        call, put = "t%d-%d" % (later, n), {"command": "change the files"}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": call, "name": "Bash", "input": put}]}})
        emit({"type": "control_request", "request_id": call, "request": {
            "subtype": "can_use_tool", "tool_name": "Bash", "input": put, "tool_use_id": call}})
        sys.stdin.readline()          # the editor has read of the call before the command writes
        exec(act)
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": call, "is_error": False, "content": "done"}]}})
        emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "DID-" + call}]}})
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "ok"})
    if not later:
        sys.exit(0)
    while sys.stdin.readline():
        pass
''')


class Taken(Ws):
    """The project with the stand-in in its bin/, started by the editor as its own engine."""

    def __init__(self, tmp_path, git, first, later, standin=None):
        super().__init__(tmp_path, git=git, standin=standin)
        self.allowed = 0                         # the commands he was asked about and said y to
        del self.env["XWPE_AI_HOST_CMD"]
        folder = self.dir / "bin"
        folder.mkdir()
        claude = folder / "claude"
        text = ENGINE.replace("@ACTS@", repr([first, later])).replace("@WORD@", WORD)
        claude.write_text(text.replace("@ONLY_READS@", ONLY_READS))
        claude.chmod(0o755)
        for name in NAMES:
            (self.dir / name).write_text(_his(name))
        if git:
            self.commit(str(claude.relative_to(self.dir)), *NAMES)
        self.env.update(PATH=str(folder) + ":" + self.env.get("PATH", os.environ.get("PATH", "")),
                        XWPE_AI_AGENT_ENGINE="claude-code",
                        XWPE_AI_CONTAIN_PATH_ALLOW=str(folder), XWPE_AI_WEB="0")

    def said(self, words, count=1):
        assert wait_until(self.s, lambda: self.trace().count(words) >= count, WAIT_S, what=words), \
            self.trace()[-2500:] + shown(self.s)

    def turn_ends(self, count):
        """The @count-th turn ends.  Where no sandbox holds a command (macOS, the BSDs) one that follows a command's
        output is asked about first: he goes to the question with Alt-A O and says y."""
        def over():
            return self.trace().count("host result") >= count
        assert wait_until(self.s, lambda: over() or self.trace().count(ASKED) > self.allowed, WAIT_S,
                          what="the end of the turn or its question"), self.trace()[-2500:] + shown(self.s)
        if not over():
            self.allowed += 1
            self.arms()
            self.answer("y")
        self.said("host result", count)

    def arms(self):
        """He goes to the open question with Alt-A O, and it reads answers."""
        armed = self.trace().count(gui_owner.QUESTION_ARMED)
        self.s.open_question_by_key()
        self.said(gui_owner.QUESTION_ARMED, armed + 1)

    def engines(self):
        """The stand-ins that run under the editor; what started one in its sandbox is not counted."""
        return procinfo.descendants_running(self.s.proc.pid, procinfo.program("claude", path=str(self.dir / "bin")))

    def goes_on(self, how):
        """He types @how when the engine has ended: the review comes first, Esc leaves it for later, and his words,
        back in their box, start the engine again."""
        self.said("host end notice=")
        self.owed()
        self.ask(how)
        self.opens()
        self.s.key("\033", delay=0.5)
        assert wait_until(self.s, lambda: TASK_BOX in shown(self.s) and how in shown(self.s).split(TASK_BOX, 1)[1],
                          WAIT_S, what="his words back in their box"), shown(self.s)
        self.s.key("\r", delay=0.5)
        self.said("host start policy=", 2)

    def ends(self):
        """He ends the session at its prompt, and its review opens."""
        s = self.s
        opened = self.trace().count(gui_owner.REVIEW_SETTLED)
        self.ask_box()
        s.key("\033", delay=0.5)
        self.said("host end notice=", 2)
        self.opens(count=opened + 1)

    def ask_box(self):
        self.s._drain(0.5)
        self.s.key(ALT.AI, delay=0.5)
        self.s.key("g", delay=0.6)
        assert wait_until(self.s, lambda: TASK_BOX in shown(self.s), WAIT_S, what="the task box"), shown(self.s)

    def reverts(self):
        """He goes to the open review with Alt-A O and answers r; returns the review as listed, and what r said."""
        self.arms()
        return self.answers_r()

    def answers_r(self):
        s = self.s
        reverts = self.trace().count(REVERTED)
        listed = shown(s)
        self.answer("r")
        self.said(REVERTED, reverts + 1)
        s._drain(1.0)
        said = shown(s)
        return listed, said

    def reverts_the_older(self):
        """The way back of the first r holds until his next task; the end of that task offers the review he left for
        later, and he answers r to it too."""
        self.ask(ONLY_READS)
        self.said("review left files=")
        reviews = self.trace().count(gui_owner.REVIEW_SETTLED)
        self.s.open_question_by_key()
        self.opens(count=reviews + 1)
        return self.answers_r()


# @scenario SC-ai-host-taken-up-01
@GIT
@HOW
def test_what_the_commands_did_before_and_after_the_engine_ended_goes_back(tmp_path, git, how):
    """The engine changes a.txt and makes new1, ends, is taken up again, changes a.txt once more and b.txt and makes
    new2: the review lists all of it, and r leaves the project as it was before the first word."""
    ws = Taken(tmp_path, git, ['write("a.txt"); write("new1"); write("ended")'],
               ['write("a.txt", "again\\n"); write("b.txt"); write("new2")'])
    with ws.start() as s:
        ws.ask()
        ws.goes_on(how)
        ws.turn_ends(2)
        ws.ends()
        listed, said = ws.reverts()
        between = _texts(ws, "a.txt", "b.txt", "new1", "new2")
        older, said_older = ws.reverts_the_older()
    print(listed, said, older, said_older, sep="\n=====\n")
    assert between == {"a.txt": "run\n", "b.txt": _his("b.txt"), "new1": "run\n", "new2": None}
    assert _texts(ws, "a.txt", "b.txt", "new1", "new2") == {
        "a.txt": _his("a.txt"), "b.txt": _his("b.txt"), "new1": None, "new2": None}
    for name, review in (("a.txt", listed), ("b.txt", listed), ("new2", listed), ("a.txt", older), ("new1", older)):
        assert name in review, "the review does not list " + name + ":\n" + review
    assert "ALL changes reverted" in said_older, said_older


# @scenario SC-ai-host-taken-up-02
@GIT
@HOW
@pytest.mark.parametrize("when", ["while-it-was-gone", "after-it-came-back"])
def test_what_he_saved_from_another_program_between_two_answers_stays(tmp_path, git, how, when):
    """The commands wrote a.txt and he saves it from another program, before the engine is taken up again or between
    two answers after it: r leaves his text, names the file, and does not say that all came back."""
    back = when == "after-it-came-back"
    ws = Taken(tmp_path, git, ['write("a.txt"); write("new1"); write("ended")'],
               (['write("b.txt")'] if back else []) + ['write("c.txt"); write("new2")'])
    mine = ws.dir / "a.txt"
    with ws.start() as s:
        ws.ask()
        if not back:
            ws.said("host end notice=")
            mine.write_text(HIS_LATER)
            _a_tick_after(s, mine)
        ws.goes_on(how)
        ws.turn_ends(2)
        if back:
            _a_tick_after(s, ws.dir / "b.txt")
            mine.write_text(HIS_LATER)
            _a_tick_after(s, mine)
            ws.ask("and more")
            ws.turn_ends(3)
        ws.ends()
        listed, said = ws.reverts()
        older, said_older = ws.reverts_the_older()
    print(listed, said, older, said_older, sep="\n=====\n")
    assert _texts(ws, "a.txt", "b.txt", "c.txt", "new1", "new2") == {
        "a.txt": HIS_LATER, "b.txt": _his("b.txt"), "c.txt": _his("c.txt"), "new1": None, "new2": None}
    assert "a.txt" in older, "nothing names his file:\n" + older
    assert "ALL changes" not in said_older, said_older


# @scenario SC-ai-host-taken-up-03
@GIT
@HELD
def test_what_he_saved_between_two_answers_of_one_session_stays(tmp_path, git, held):
    """The same with an engine that did not end: his save falls between its first answer and its second."""
    ws = Taken(tmp_path, git, ['write("a.txt"); write("new1")', 'write("b.txt")', 'pass'], [])
    if not held:
        ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"
    mine = ws.dir / "a.txt"
    with ws.start() as s:
        ws.ask()
        ws.said("host result")
        mine.write_text(HIS_LATER)
        _a_tick_after(s, mine)
        ws.ask("and more")
        ws.turn_ends(2)
        ws.ask_box()
        s.key("\033", delay=0.5)
        ws.said("host end notice=")
        ws.opens()
        listed, said = ws.reverts()
    print(listed, said, sep="\n=====\n")
    assert _texts(ws, "a.txt", "b.txt", "new1") == {
        "a.txt": HIS_LATER, "b.txt": _his("b.txt"), "new1": None}
    assert "a.txt" in listed, "nothing names his file:\n" + listed
    assert "ALL changes" not in said, said


# @scenario SC-ai-host-taken-up-04
def test_a_task_the_engine_ended_before_getting_stands_in_the_next_box(tmp_path):
    """The engine ends while git is asked where HEAD stands, before his second task goes out: the pane says that the
    session ended, and the task box he opens next holds his words."""
    held = GitStandin(tmp_path)
    leaves = "import threading; threading.Thread(target=lambda: (open(%r).read(), os._exit(0))).start()"
    ws = Taken(tmp_path, True, [leaves % str(held.dir / "go"), "pass"], [], standin=held)
    with ws.start() as s:
        ws.ask()
        ws.said("host result")
        ws.said("between two turns begins")      # the first turn's own look at git is over: the next one is his task's
        held.hold_family(gui_owner.HISTORY_BOX)
        try:
            ws.ask(NOT_SENT)
            assert wait_until(s, held.held_pids, WAIT_S, what="git at the question"), ws.trace()[-1500:]
            assert ws.engines(), "no engine runs before its end"
            ws.go.write_text("leave\n")
            gone = wait_until(s, lambda: not ws.engines(), WAIT_S, what="the engine's end")
        finally:
            held.release()
        assert gone, ws.trace()[-1500:]
        ws.said("host end notice=")
        ws.ask_box()
        box = read_box(s, "Claude Code: task")
    assert NOT_SENT in box, "his words are gone:\n" + box
