"""What he types while the assistant works stays in the window he types in, whatever ends meanwhile.

The assistant never changes the window in front: only his key, his click or his command does.  A table
of what ends or opens while he types (a run with nothing to review, one with changes, a plan, a chat's
answer, a hosted turn, a queued task whose checkpoint waits on git, his own commit hooks) and of where he
types (his file, Messages he went to, Messages that a close uncovered).  Each row asserts the same four
things: nothing he typed went to the model, nothing is lost, the window in front is the one he was in, and
the status row says what is ready.

He types until the thing has happened and a few lines more, so the row waits on the editor's own trace and
not on a clock.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_typed_through.py
"""
import os
import textwrap

import pytest

import gui_owner
from build_config import requires
from git_standin import GitStandin
from host_tools import needs
from test_ai_capture_keys import _commit_with
from test_ai_changeset import _git_repo
from test_ai_contain_d185_commit import RUN_EDIT, _end_of_commit, _out, _session
from test_ai_contain_round13 import _head
from test_ai_contain_git_escapes import _git
from test_ai_contain_signing_program import Signing
from test_ai_contain_d185_hooks import SLOW as SLOW_HOOK
from test_ai_contain_round13 import _hooks
from test_ai_queue import SLOW, _start_agent
from wpe_driver import (ALT, OwnWaySession, arm_the_open_question, go_to_the_pane, wait_box_keys, wait_screen,
                        wait_trace, wait_until)

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
F6 = "\033[17~"              # next window
RUN_KEY = "\033[20~"         # F9: a build, so Messages is on the desk
SAVE = "\033OQ"              # F2
CLOSE_WINDOW = "\x17"        # Ctrl-W
MOCK_DELAY_MS = 6000         # each reply comes this late: he is typing by then
LINES_AFTER = 3              # lines he types once the thing has happened
TYPING_S = 60                # and how long he types on, waiting for it
NEWS_HOLDS_S = 4.5           # inside the editor's five seconds: no key takes news off the row before this
FINISHED = "The assistant has finished: Alt-A A to go to it"
ANSWERED = "The assistant has answered: Alt-A A to go to it"
QUESTION = "The assistant asks: Alt-A O to answer"
WAITS = "question waits for the user"
AUTO = {"XWPE_AI_POLICY": "auto"}
WRITE_THEN_DONE = "TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok"
RUN_THEN_DONE = "TOOL run_command touch ONE@@TURN@@DONE ok"

# What ends while he types: the menu letter that starts it, the replies, the dial, the editor's trace line that
# says it has happened, and what the status row then says.
RUNS = {
    "nothing-to-review": ("g", "DONE ok", AUTO, "agent end reason=", FINISHED),
    "changes-to-review": ("g", WRITE_THEN_DONE, AUTO, WAITS, QUESTION),
    "command-to-approve": ("g", RUN_THEN_DONE, {}, WAITS, QUESTION),
    "files-to-apply": ("f", "PROPOSE u.c\nint u = 42;\n@@END\n@@PLAN-DONE one\n", {}, WAITS, QUESTION),
    "no-checkpoint": ("g", "DONE ok", {}, "agent end reason=", FINISHED),
    "plan": ("f", "@@PLAN-DONE nothing to change\n", {}, "plan proposals=0", FINISHED),
    "chat": ("a", "an answer", {}, "chat finish end", ANSWERED),
}

HOSTED_TURN = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user's turn
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    open("engine.go").read()                      # the row lets it end while he types
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "HOSTED ANSWER"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    sys.stdin.readline()
''')


HOSTED_REQUEST = HOSTED_TURN.replace('''open("engine.go").read()                      # the row lets it end while he types
''', '''open("engine.go").read()
emit({"type": "control_request", "request_id": "r1", "request": {
    "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "echo hi"}}})
told = sys.stdin.readline().replace(" ", "")
open("answer.txt", "w").write("allow" if '"behavior":"allow"' in told else "deny" if '"behavior":"deny"' in told else told)
''')


class Typist:
    """A user who types numbered lines, one byte at a time, in the window he is in, and watches the status row
    for @sentence as he types."""

    def __init__(self, session, sentence=None):
        self.s = session
        self.lines = []
        self.sentence = sentence
        self.not_up = gui_owner.Stopwatch()   # since the newest key after which the sentence had not come
        self.read_it = False
        self.gone_early = None                # the screen that lost it while it still had to be there

    def line(self):
        text = "call_%02d();" % len(self.lines)
        for ch in text + "\r":
            pressed = gui_owner.Stopwatch()
            os.write(self.s.input_fd, ch.encode())
            self.s._read_for(0.05, 0.4)
            self._look(pressed)
        self.lines.append(text)

    def _look(self, pressed):
        if self.sentence is None:
            return
        if self.sentence in status_row(self.s):
            self.read_it = True
        elif not self.read_it:
            self.not_up = pressed
        elif self.gone_early is None and self.not_up.took() < NEWS_HOLDS_S:
            self.gone_early = shown(self.s)

    def assert_told(self):
        """The row said the sentence, and his keys did not take it while it was news.  News stays through his
        keys for five seconds and goes with a later one, so how much of his typing it outlives depends on the
        machine; the time does not."""
        assert self.read_it, "the status row never said %r:\n%s" % (self.sentence, shown(self.s))
        assert self.gone_early is None, "%r went before he could read it:\n%s" % (self.sentence, self.gone_early)

    def until(self, happened, what):
        """Type on until @happened and LINES_AFTER lines more."""
        def another_line():
            self.line()
            return happened()

        assert wait_until(self.s, another_line, TYPING_S, what=what), shown(self.s)
        for _ in range(LINES_AFTER):
            self.line()


def shown(s):
    return "\n".join(s.display())


def status_row(s):
    return s.display()[-1]


def front(s):
    """The title row of the window in front (the only one with the close button)."""
    return next((r for r in s.display() if "✕" in r), "")


def goto(s, name):
    for _ in range(6):
        if name in front(s):
            return
        s.key(F6, delay=0.4)
    assert name in front(s), shown(s)


def reader(path):
    def read():
        return open(path).read() if os.path.exists(path) else ""
    return read


def environment(tmp_path, reply, more):
    ai = str(tmp_path.parent / (tmp_path.name + ".ai"))
    env = dict(SLOW, XWPE_AI_MOCK_REPLY=reply, XWPE_AI_TRACE=ai,
               **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", MOCK_DELAY_MS))
    env.update(more)
    return env, reader(ai)


def sent_of_his(trace):
    return [l for l in trace.splitlines() if l.startswith(("mock question", "chat prompt=")) and "call_" in l]


def start(s, letter):
    """The task from his file; the chat is asked in the pane and he goes back to his file."""
    if letter == "g":
        _start_agent(s, "TASKONE")
        return
    s.key(ALT.AI, delay=0.5)
    s.key(letter, delay=0.6)
    s.key("TASKONE", delay=0.3)
    s.key("\r", delay=0.8)


def in_his_file(tmp_path, typist):
    text = (tmp_path / "t.c").read_text()
    want = "".join(l + "\n" for l in typist.lines)
    assert want in text, "not every letter he typed is in his file, in order:\n" + text


@pytest.mark.parametrize("queued", [0, 1], ids=["alone", "queued"])
@pytest.mark.parametrize("kind", sorted(RUNS))
def test_what_he_types_in_his_file_through_the_end_of_a_run_is_in_his_file(tmp_path, kind, queued):
    letter, reply, more, over, says = RUNS[kind]
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, reply, more)
    if queued:                                  # he types a second request before he types on
        env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 2 * MOCK_DELAY_MS))
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        start(s, letter)
        assert wait_until(s, lambda: "mock question" in trace(), 60, what="the request"), shown(s)
        goto(s, "t.c")
        if queued:
            _start_agent(s, "TASKTWO")
        he = Typist(s, None if queued else says)
        he.until(lambda: over in trace(), over)
        assert "t.c" in front(s), "he was taken out of his file:\n" + shown(s)
        if not queued:
            he.assert_told()
            if says == QUESTION:                # a question stands for as long as it waits
                assert says in status_row(s), "the status row does not say %r:\n%s" % (says, shown(s))
        s.saved_text(SAVE)
    assert not sent_of_his(trace()), "what he typed went to the model:\n" + "\n".join(sent_of_his(trace()))
    in_his_file(tmp_path, he)


@requires("enable-ai-agent-host")
def test_what_he_types_through_the_end_of_a_hosted_turn_is_in_his_file(tmp_path):
    os.mkfifo(tmp_path / "engine.go")
    (tmp_path / "engine.py").write_text(HOSTED_TURN)
    env, trace = environment(tmp_path, "unused", {"XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "ask",
                                                  "XWPE_AI_HOST_CMD": "python3 %s" % (tmp_path / "engine.py")})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        start(s, "g")
        assert wait_until(s, lambda: "host send" in trace(), 60, what="the turn to be sent"), shown(s)
        assert "t.c" in front(s), "the start of the session took him out of his file:\n" + shown(s)
        he = Typist(s, FINISHED)
        he.line()
        with open(tmp_path / "engine.go", "w"):
            pass
        he.until(lambda: "host result is_error=0" in trace(), "the turn's end")
        assert "t.c" in front(s), "he was taken out of his file:\n" + shown(s)
        he.assert_told()
        s.saved_text(SAVE)
    in_his_file(tmp_path, he)


@requires("enable-ai-agent-host")
@pytest.mark.parametrize("answer,told", [("y", "allow"), ("esc", "deny")])
def test_a_request_of_the_hosted_engine_waits_while_he_types(tmp_path, answer, told):
    """No box takes his letters: the row names the key, Alt-A O and y allow it and bring him back to his file;
    Esc from his file stops the turn and the engine reads a no."""
    os.mkfifo(tmp_path / "engine.go")
    (tmp_path / "engine.py").write_text(HOSTED_REQUEST)
    env, trace = environment(tmp_path, "unused", {"XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "ask",
                                                  "XWPE_AI_HOST_CMD": "python3 %s" % (tmp_path / "engine.py")})
    told_file = tmp_path / "answer.txt"
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        start(s, "g")
        assert wait_until(s, lambda: "host send" in trace(), 60, what="the turn to be sent"), shown(s)
        he = Typist(s)
        he.line()
        with open(tmp_path / "engine.go", "w"):
            pass
        he.until(lambda: WAITS in trace(), "the request")
        assert "t.c" in front(s) and QUESTION in status_row(s), shown(s)
        assert not told_file.exists(), "the request was answered while he typed"
        if answer == "esc":
            s.key("\033", delay=0.8)
        else:
            s.open_question_by_key()
            s.key("y", delay=0.8)
        assert wait_until(s, told_file.exists, 20, what="the answer"), shown(s)
        assert wait_until(s, lambda: told_file.read_text() == told, 10, what=told), told_file.read_text()
        assert "t.c" in front(s), "the answer did not leave him in his file:\n" + shown(s)
        s.saved_text(SAVE)
    in_his_file(tmp_path, he)


@pytest.mark.parametrize("first", ["y", "yield x;", "a", "\r"])
def test_a_line_of_code_typed_after_a_pause_answers_nothing(tmp_path, first):
    """He reads his file and presses nothing for two quiet seconds after the question; then he types."""
    env, trace = environment(tmp_path, RUN_THEN_DONE, {})
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 1000))
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: WAITS in trace(), 60, what="the question"), shown(s)
        s._read_for(2.5, 2.5)
        assert QUESTION in status_row(s), shown(s)
        s.key(*first, delay=0.2)
        s.saved_text(SAVE)
        assert not (tmp_path / "ONE").exists(), "his first letter ran the command:\n" + shown(s)
        s.open_question_by_key()
        assert "t.c" not in front(s), "Alt-A O did not take him to the question:\n" + shown(s)
        s.key("y", delay=1.0)
        assert wait_until(s, (tmp_path / "ONE").exists, 20, what="the command he allowed"), shown(s)
        assert "t.c" in front(s), "the answer did not take him back to his file:\n" + shown(s)
    assert (tmp_path / "t.c").read_text().startswith(first.replace("\r", "\n")), (tmp_path / "t.c").read_text()


def test_in_the_pane_a_question_opens_by_itself(tmp_path):
    """The run was started from the pane, so the question's window is the one he is in: y answers."""
    env, trace = environment(tmp_path, RUN_THEN_DONE, {})
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 1000))
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        go_to_the_pane(s)
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question quiet for a second" in trace(), 60, what="the question"), shown(s)
        s.key("y", delay=1.0)
        assert wait_until(s, (tmp_path / "ONE").exists, 20, what="the command"), shown(s)
        assert "t.c" not in front(s), shown(s)


@needs("git")
def test_what_he_types_while_a_queued_task_takes_its_checkpoint_is_in_his_file(tmp_path):
    """The first run ends; the second one's checkpoint, before its first command, waits on a git the row holds,
    with its box over his file."""
    _git_repo(tmp_path)
    standin = GitStandin(tmp_path)
    env, _ = environment(tmp_path, "DONE ok@@TURN@@TOOL run_command true@@TURN@@DONE ok", AUTO)
    env.update(standin.env())
    trace = reader(str(standin.trace_path))
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "mock question" in trace(), 60, what="the first request"), shown(s)
        standin.hold_family(gui_owner.CHECKPOINT_BOX)
        _start_agent(s, "TASKTWO")
        he = Typist(s)
        he.until(lambda: "checkpoint wait open" in trace(), "the second task's box")
        standin.release()
        assert wait_until(s, lambda: trace().count("mock question") == 3, 60, what="the request after the command"), shown(s)
        he.line()
        assert "t.c" in front(s), "he was taken out of his file:\n" + shown(s)
        s.saved_text(SAVE)
    assert not sent_of_his(trace()), "\n".join(sent_of_his(trace()))
    in_his_file(tmp_path, he)


SANDBOXES = [pytest.param("", id="private-copy", marks=needs("fact:namespaces")),
             pytest.param("none", id="on-his-files")]      # the suite's word for a system with no sandbox
HOOKS_QUESTION = "commit-hooks-on-your-files"
SIGNING_QUESTION = "commit-signing-program"


def says_what_waits(s, typed):
    """The box's key row counts the letters that wait for his file, and nothing on the screen calls them ignored."""
    screen = " ".join(shown(s).split())
    assert "Letters kept for your file: %d " % len(typed) in screen + " ", shown(s)
    assert "keys typed before this" not in screen, shown(s)


def type_on_at_the_question(s, trace, question, ran):
    """c and the Enter of the message with abc on its heels; xyz at the question that opened over his typing,
    none of which answers it, its y among them; then the arming key and his y."""
    s.key("c", delay=1.2)
    s.burst("\r", *"abc", delay=0.2)
    wait_box_keys(s, trace, gui_owner.box_settled(question), 60)
    s._drain(0.5)
    says_what_waits(s, "abc")
    for letter in "xyz":
        s.key(letter, delay=0.4)
    assert not ran.exists(), "a letter he typed for his file said yes:\n" + shown(s)
    says_what_waits(s, "abcxyz")
    arm_the_open_question(s)
    s.key("y", delay=0.8)
    _end_of_commit(s, trace)


def commit_typing(tmp_path, ws, how, steps_of_the_commit):
    """Run @steps_of_the_commit on a review of @ws and assert that abcxyz came to his file, which stayed in front.
    Return the editor's trace."""
    seen = {}
    ui = tmp_path / "ui.trace"

    def steps(s, trace):
        steps_of_the_commit(s, trace)
        seen["came"] = wait_screen(s, "abcxyz", 20)      # the kept keys are read one by one, after the box
        seen["front"], seen["screen"] = front(s), shown(s)

    _, trace = _session(tmp_path, ws, RUN_EDIT, steps, more=dict(how, XWPE_UI_TRACE=str(ui)))
    where = [l for l in ui.read_text(errors="replace").splitlines() if l.startswith(("keys ", "ask ", "work end "))]
    assert "t.c" in seen["front"], "he was taken out of his file:\n" + seen["screen"]
    assert seen["came"], "not every letter is in his file, in order:\n%s\nWhere the keys went:\n%s" % (
        seen["screen"], "\n".join(where[-30:]))
    assert "chat prompt=" not in trace, trace[-600:]
    return trace


@needs("git")
@pytest.mark.parametrize("how", SANDBOXES)
def test_what_he_types_while_his_hooks_run_is_in_his_file(tmp_path, monkeypatch, how):
    """His commit's hooks hold a box over his file: what he types before and under it is in the file after it.
    Where they run on his own files a question comes first, and no letter of his file answers it."""
    monkeypatch.setenv("XWPE_TEST_CONTAIN_FORCE", how)
    ws = tmp_path / "ws"
    ran = tmp_path / "hook-ran"
    says_it_ran = SLOW_HOOK.replace("\n", "\ntouch '%s'\n" % ran, 1)
    _hooks(ws, {"pre-commit": says_it_ran if how else SLOW_HOOK})

    def commit(s, trace):
        if how:
            type_on_at_the_question(s, trace, HOOKS_QUESTION, ran)
        else:
            _commit_with(s, trace, "abc", "xyz")

    commit_typing(tmp_path, ws, {}, commit)
    assert not how or ran.exists(), "his y after the arming key ran no hook"


@needs("git", "fact:namespaces")
@pytest.mark.parametrize("how", SANDBOXES)
def test_what_he_types_at_the_signing_question_is_in_his_file(tmp_path, monkeypatch, how):
    """The repository names the program that signs: the question opens over his typing and no letter of his file
    lets the program run."""
    monkeypatch.setenv("XWPE_TEST_CONTAIN_FORCE", how)
    row = Signing(tmp_path, "ssh")
    _git(row.ws, "config", "gpg.ssh.program", str(row.signer))
    before = _head(row.ws, tmp_path)

    class Signed:
        """A signed commit is there: the signer ran (it may run in a private copy, so the commit says so)."""

        def exists(self):
            return _head(row.ws, tmp_path) != before and \
                "SSH SIGNATURE" in _out(row.ws, tmp_path, "cat-file", "commit", "HEAD")

    ran = Signed()
    his = {"HOME": str(row.home), "SSH_AUTH_SOCK": row.agent_path}

    commit_typing(tmp_path, row.ws, his,lambda s, trace: type_on_at_the_question(s, trace, SIGNING_QUESTION, ran))
    assert ran.exists(), "his y after the arming key signed nothing"


def test_the_question_about_a_reply_that_would_empty_his_file_takes_none_of_his_letters(tmp_path):
    """The model's answer brings the question whether to review that reply, and he types on as it stands there:
    the y among his letters says nothing, Esc leaves the reply unapplied and every letter is in his file."""
    env, trace = environment(tmp_path, "I cannot do that\n", {gui_owner.KEEP_ANSWER_SILENCE: "1"})
    said = str(tmp_path.parent / (tmp_path.name + ".ai"))
    seed = SEED + "int b;\nint c;\n"             # three lines: a reply of one would empty it
    with OwnWaySession(str(tmp_path), seed, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI, delay=0.5)
        s.key("e", delay=0.6)
        s.key("do it", delay=0.3)
        s.key("\r", delay=0.8)
        wait_box_keys(s, said, gui_owner.box_settled("edit-reply-short"), 60)
        for letter in "xyz":
            s.key(letter, delay=0.4)
        assert "answer=" not in trace(), "a letter he typed for his file answered:\n" + shown(s)
        says_what_waits(s, "xyz")
        s.key("\033", delay=0.8)
        assert wait_screen(s, "xyz" + SEED.strip(), 20), shown(s)
        assert "edit reply declined" in trace(), trace()[-600:]
        assert s.saved_text(SAVE) == "xyz" + seed, shown(s)


def open_the_emptying_reply_question(s, said):
    """Ask for an edit whose reply would empty his file, and press nothing until its question has settled.
    It does not wait for the quiet second: a row that answers at once, or after it, says so itself."""
    s.key(ALT.AI, delay=0.5)
    s.key("e", delay=0.6)
    s.key("do it", delay=0.3)
    s.key("\r", delay=0.1)
    assert wait_trace(s, said, gui_owner.box_settled("edit-reply-short"), 60)


def test_a_y_as_the_emptying_reply_question_opens_answers_nothing_and_the_next_one_opens_the_review(tmp_path):
    """The question comes by itself; a y that falls as it opens is not his answer to it.  The box says to press it
    again, and the same y after a quiet second opens the review."""
    env, trace = environment(tmp_path, "I cannot do that\n", {gui_owner.KEEP_ANSWER_SILENCE: "1"})
    said = str(tmp_path.parent / (tmp_path.name + ".ai"))
    with OwnWaySession(str(tmp_path), SEED + "int b;\nint c;\n", env_extra=env, filename="t.c") as s:
        open_the_emptying_reply_question(s, said)
        os.write(s.master_fd, b"y")
        s._drain(0.3)
        assert "answer=" not in trace(), "the y as the box opened answered it:\n" + shown(s)
        assert "Press y again in a second" in " ".join(shown(s).split()), shown(s)
        assert "Proposed change" not in shown(s), shown(s)
        gui_owner.hold_for(1.4, "a second in which no key is typed")
        s.key("y", delay=0.8)
        assert wait_screen(s, "Proposed change", 20), shown(s)
        s.key("q", delay=0.8)


def test_a_user_who_waits_opens_the_review_of_an_emptying_reply_with_his_first_y(tmp_path):
    env, trace = environment(tmp_path, "I cannot do that\n", {gui_owner.KEEP_ANSWER_SILENCE: "1"})
    said = str(tmp_path.parent / (tmp_path.name + ".ai"))
    with OwnWaySession(str(tmp_path), SEED + "int b;\nint c;\n", env_extra=env, filename="t.c") as s:
        open_the_emptying_reply_question(s, said)
        assert wait_trace(s, said, gui_owner.QUESTION_QUIET, 20), trace()[-600:]
        s.key("y", delay=0.8)
        assert wait_screen(s, "Proposed change", 20), shown(s)
        assert "Press y again" not in shown(s), shown(s)
        s.key("q", delay=0.8)


def uncover_messages(s):
    """He goes to main.c, over Messages, and closes it: Messages is the window in front by that close."""
    for number in "1234":                        # the window list's numbers: main.c is one of them
        s.key("\033" + number, delay=0.3)
        if "main.c" in front(s):
            break
    assert "main.c" in front(s), shown(s)
    s.key(CLOSE_WINDOW, delay=0.6)
    if "File-Manager" in front(s):
        s.key("\033", delay=0.6)


@pytest.mark.parametrize("how", ["f6", "uncovered"])
def test_he_stays_in_messages_when_a_run_ends(tmp_path, how):
    (tmp_path / "main.c").write_text("int x;\n")
    env, trace = environment(tmp_path, "DONE ok", {})
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 2 * MOCK_DELAY_MS))
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        s.key(RUN_KEY, delay=1.0)
        assert wait_screen(s, "Messages", 30), shown(s)
        s._read_for(1.0, 2.0)
        if how == "uncovered":
            s.key("\033OR")                      # F3: main.c, over the others
            assert wait_screen(s, "File-Manager", 15), shown(s)
            s.key("main.c", "\r", delay=0.8)
        goto(s, " t.c ")
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "mock question" in trace(), 60, what="the request"), shown(s)
        goto(s, "Messages")
        if how == "uncovered":
            uncover_messages(s)
        assert "Messages" in front(s), shown(s)
        he = Typist(s)
        he.until(lambda: "agent end reason=" in trace(), "the run's end")
        assert "Messages" in front(s), "he was taken out of Messages:\n" + shown(s)
        assert FINISHED in status_row(s), shown(s)
    assert not sent_of_his(trace()), "what he typed went to the model:\n" + "\n".join(sent_of_his(trace()))
