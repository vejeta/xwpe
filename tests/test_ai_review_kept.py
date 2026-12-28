"""What the assistant changed is shown to him once, whatever ended the run, and leaving does not lose it.

A hosted engine that exits by itself after it wrote files, the window it began
in closed, Esc on a run of the editor's own agent, a new run started before he
saw what the last one changed, and the editor left or killed while the review
waits: each time the review comes, or is there at the next start in the same
workspace, where r puts his files back from the editor's own copies.

The engine is a stand-in.  At each of his turns it asks to write a file
(made1.txt, made2.txt) and changes old.txt, which is committed.  What it does
then is the row's.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_review_kept.py
"""
import os
import re
import signal
import textwrap

import pytest

import git_questions
import gui_owner
import host_git
from build_config import requires
from git_standin import GitStandin
from host_tools import needs
from test_ai_changeset import ORIG, _git_repo
from test_ai_host_dial_and_interrupt import _host_env
from test_ai_host_review_turn import CHANGES_READ_S, ESC, WAITS, in_his_file, shown
from wpe_driver import (ALT, OwnWaySession, wait_box_keys, wait_pane_words, wait_screen, wait_trace,
                        wait_until)

pytestmark = [requires("enable-ai"), needs("git"), pytest.mark.wpe_row_budget(300)]

ENGINE = textwrap.dedent('''\
    import sys, json
    MODE = "@MODE@"
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def write(name, text, call):
        put = {"file_path": name, "content": text}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": call, "name": "Write", "input": put}]}})
        emit({"type": "control_request", "request_id": call, "request": {
            "subtype": "can_use_tool", "tool_name": "Write", "input": put, "tool_use_id": call}})
        sys.stdin.readline()
        with open(name, "w") as fh:
            fh.write(text)
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": call, "is_error": False, "content": "done"}]}})
    def command(call):
        put = {"command": "make " + call}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": call, "name": "Bash", "input": put}]}})
        emit({"type": "control_request", "request_id": call, "request": {
            "subtype": "can_use_tool", "tool_name": "Bash", "input": put, "tool_use_id": call}})
        sys.stdin.readline()
    def done(call):
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": call, "is_error": False, "content": "done"}]}})
    emit({"type": "system", "subtype": "init", "session_id": "k"})
    turn = 0
    while sys.stdin.readline():
        turn += 1
        if MODE == "many":
            import glob
            command("many")
            for name in glob.glob("f*.txt"):
                with open(name, "w") as fh:
                    fh.write("new\\n")
            for name in glob.glob("gone.txt"):
                import os
                os.unlink(name)
            done("many")
            sys.exit(3)
        if MODE == "links":
            import os
            command("links")
            os.unlink("old.txt")
            for name in ("old.txt", "made1.txt"):
                os.symlink("t.c", name)
            done("links")
            sys.exit(3)
        write("made%d.txt" % turn, "made\\n", "m%d" % turn)
        write("old.txt", "turn %d\\n" % turn, "o%d" % turn)
        emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "WROTE%d" % turn}]}})
        if MODE == "exits":
            sys.exit(3)
        if MODE == "busy":
            continue                 # the turn goes on: nothing says it has ended
        if MODE == "at-his-word":    # the turn ends when the row says so
            open("@GO@").read()
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''')

ALT_X = "\033x"
CTRL_W = "\x17"
OLD = "as he wrote it\n"
UNARMED = "question opens unarmed"
UNASKED = gui_owner.QUESTION_UNASKED         # a review in the place of what he asked for
QUIET = "a second of silence is over"          # the UI trace: from here a plain key answers the question
OWED_S = 90                                  # a look at the changes is a dozen git commands
QUIT_ASKS = gui_owner.QUIT_ASKS
AT_THE_START = "wait for your review"
SINCE = "changed since"


class Ws:
    """A workspace with git or without, the state folder beside it, and the editor on t.c in it."""

    def __init__(self, tmp_path, mode="ends-turns", git=True, builtin=None, standin=None, **more):
        self.dir = tmp_path / "ws"
        self.dir.mkdir()
        (self.dir / "old.txt").write_text(OLD)
        self.go = (standin.dir if standin else tmp_path) / "go"      # a write to it ends the turn of "at-his-word"
        os.mkfifo(self.go)                    # the sandbox shows the stand-in's folder, not this one
        (self.dir / "engine.py").write_text(ENGINE.replace("@MODE@", mode).replace("@GO@", str(self.go)))
        if git:
            _git_repo(self.dir)
            self.git("add", "old.txt", "engine.py")
            self.git("commit", "-q", "-m", "more")
        self.top = tmp_path
        self.starts = 0
        self.env = {"HOME": str(tmp_path / "home"), "XDG_STATE_HOME": str(tmp_path / "state"),
                    "XWPE_AI_POLICY": "auto", "XWPE_AI_ENABLE": "1"}
        (tmp_path / "home").mkdir()
        if builtin is None:
            self.env.update(_host_env("engine.py", ""), XWPE_AI_POLICY="auto")
        else:
            self.env.update(XWPE_AI_BACKEND="mock", XWPE_AI_MOCK_REPLY=builtin)
        self.env.update(more)
        self.standin = standin                # it reads the family of each start in the assistant's trace
        if standin:
            self.env.update(standin.env())

    def git(self, *args):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false", *args],
                     cwd=self.dir, check=True)

    def commit(self, *names):
        self.git("add", *names)
        self.git("commit", "-q", "-m", "more")

    def start(self):
        self.starts += 1
        self.ai = self.standin.trace_path if self.standin else self.top / ("ai%d.trace" % self.starts)
        self.ui = self.top / ("ui%d.trace" % self.starts)
        env = dict(self.env, XWPE_AI_TRACE=str(self.ai), XWPE_UI_TRACE=str(self.ui))
        self.s = OwnWaySession(str(self.dir), ORIG, env_extra=env, filename="t.c", rows=50)
        return self.s

    def trace(self):
        return gui_owner.trace_text(self.ai)

    def ask(self, text="do it"):
        s = self.s
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.6)
        s.key(text, delay=0.2)
        s.key("\r", delay=0.5)

    def owed(self):
        """The review came by itself: it is open, or waits for Alt-A O."""
        def came():
            return WAITS in self.trace() or gui_owner.REVIEW_SETTLED in self.trace()
        assert wait_until(self.s, came, OWED_S, what="the review"), self.trace()[-1500:] + shown(self.s)

    def open_it(self):
        if gui_owner.REVIEW_SETTLED not in self.trace():
            self.s.open_question_by_key()
        self.opens()

    def opens(self, count=1):
        """The review of his own act opens with no key."""
        s = self.s
        wait_box_keys(s, self.ai, gui_owner.REVIEW_SETTLED, CHANGES_READ_S, count=count)

        def its_question_reads_keys():
            """The question of this review, not of the one before: it settles after its review."""
            text, _, after = self.trace().rsplit(gui_owner.REVIEW_SETTLED, 1)[1].partition(gui_owner.QUESTION_SETTLED)
            if UNASKED in text:
                return True                   # it takes no plain key, so it counts no second of silence
            return gui_owner.QUESTION_QUIET in after
        assert wait_until(s, its_question_reads_keys, 60, what="the review's question"), self.trace()[-800:]

    def quit_question(self):
        """He pressed Alt-X: wait until the quit's question reads keys, and return the screen."""
        def reads_keys():
            return QUIET in gui_owner.trace_text(self.ui).rpartition("endwork ask kinds=")[2]
        assert wait_until(self.s, reads_keys, OWED_S, what="the quit's question"), shown(self.s)
        return shown(self.s)

    def answer(self, key):
        self.s.key(key, delay=0.8)

    def is_put_back(self, *made):
        def back():
            return (self.dir / "old.txt").read_text() == OLD and not any((self.dir / m).exists() for m in made)
        assert wait_until(self.s, back, 40, what="his files back"), \
            repr((self.dir / "old.txt").read_text()) + str(os.listdir(self.dir)) + self.trace()[-1500:]

    def folders(self):
        at = self.top / "state" / "xwpe" / "checkpoints"
        return sorted(os.listdir(at)) if at.exists() else []


# @scenario SC-ai-review-kept-01
@requires("enable-ai-agent-host")
def test_an_engine_that_exits_by_itself_leaves_its_review(tmp_path):
    ws = Ws(tmp_path, "exits")
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host end notice=", 60), ws.trace()[-1500:]
        ws.owed()
        ws.open_it()
        assert "made1.txt" in shown(s) and "old.txt" in shown(s), shown(s)
        ws.answer("r")
        ws.is_put_back("made1.txt")


# @scenario SC-ai-review-kept-02
@requires("enable-ai-agent-host")
def test_the_window_of_the_session_closed_between_turns_leaves_its_review(tmp_path):
    ws = Ws(tmp_path)
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1500:]
        in_his_file(s)
        s.key(CTRL_W, delay=1.0)
        ws.owed()
        ws.open_it()
        ws.answer("r")
        ws.is_put_back("made1.txt")


# @scenario SC-ai-review-kept-03
def test_esc_on_a_run_that_wrote_leaves_its_review(tmp_path):
    ws = Ws(tmp_path, builtin="TOOL write_file old.txt\nthe run's\n@@END@@TURN@@DONE ok",
            **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 4000))
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: (ws.dir / "old.txt").read_text() != OLD, 60, what="the write"), ws.trace()[-1500:]
        s.key(ESC, delay=0.8)
        ws.owed()
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-review-kept-04
@requires("enable-ai-agent-host")
def test_a_run_between_two_turns_of_a_session_shows_the_sessions_changes_first(tmp_path):
    """Build & fix would take a checkpoint of its own: the session's changes are shown before it, once,
    and what the session writes in its next turn is in its next review alone."""
    ws = Ws(tmp_path)
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1500:]
        in_his_file(s)
        s.key(ALT.AI, delay=0.4)
        s.key("b", delay=1.0)
        ws.opens()
        assert "made1.txt" in shown(s), shown(s)
        assert "agent task=" not in ws.trace(), "the run started before the review was answered"
        s.open_question_by_key()              # he asked for the run and not for the review: it takes no letter before
        ws.answer("a")
        assert wait_trace(s, ws.ai, "changeset keep all", 20), ws.trace()[-800:]
        ws.ask("and again")
        assert wait_trace(s, ws.ai, "host result", 60, count=2), ws.trace()[-1500:]
        s.key(ALT.AI, delay=0.4)
        s.key("g", delay=0.6)
        s.key(ESC, delay=0.8)                 # the empty prompt ends the session
        ws.opens(count=2)
        second = shown(s).rsplit("=== AI changeset", 1)[1]
        assert "made2.txt:1:" in second and "made1.txt:1:" not in second, shown(s)
        if UNARMED in ws.trace().rsplit(gui_owner.REVIEW_SETTLED, 1)[1]:
            s.open_question_by_key()          # it came while his file was in front: the pane names this key
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
        assert not (ws.dir / "made2.txt").exists() and (ws.dir / "made1.txt").exists(), os.listdir(ws.dir)
        assert (ws.dir / "old.txt").read_text() == "turn 1\n", (ws.dir / "old.txt").read_text()


# @scenario SC-ai-review-kept-05
@requires("enable-ai-agent-host")
def test_no_run_of_the_editors_own_agent_starts_while_the_sessions_turn_runs(tmp_path):
    """Two writers and one checkpoint: nobody could tell him who changed what."""
    ws = Ws(tmp_path, "busy", XWPE_AI_BACKEND="mock", XWPE_AI_MOCK_REPLY="DONE ok")
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, "WROTE1", 60), shown(s)
        in_his_file(s)
        s.key(ALT.AI, delay=0.4)
        s.key("b", delay=0.5)
        assert wait_screen(s, "still working on its turn", 20), shown(s) + ws.trace()[-800:]
        assert "agent task=" not in ws.trace(), "a second writer started:\n" + ws.trace()[-800:]


def _leave_with_the_review_waiting(ws, how, before=None):
    """The engine wrote, and he has not seen it; he leaves the editor, or it is killed.

    "left" and "killed": the engine is gone and the review waits; "live": he
    leaves between two turns; "ended": the terminal's end comes while the
    review is open."""
    with ws.start() as s:
        ws.ask()
        if how == "live":
            assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1500:]
        else:
            assert wait_trace(s, ws.ai, "host end notice=", 60), ws.trace()[-1500:]
            ws.owed()
        if before:
            before()
        if how in ("killed", "ended"):
            assert wait_trace(s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
            if how == "ended":
                ws.open_it()
            s.kill_editor(signal.SIGKILL if how == "killed" else signal.SIGTERM)
            assert s.ended_within(20) is not None
            return
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(60) == 0, "the editor did not leave:\n" + shown(s)
        assert QUIT_ASKS not in gui_owner.trace_text(ws.ui), "he was asked about work that is safe"


# @scenario SC-ai-review-kept-12
@requires("enable-ai-agent-host")
def test_what_he_types_while_a_finished_turn_is_looked_at_reaches_his_file(tmp_path):
    """The look at what the turn changed holds the screen for its length and no key: every letter is in his
    text afterwards, once and in order, and answers nothing."""
    held = GitStandin(tmp_path)
    ws = Ws(tmp_path, "at-his-word", standin=held)
    typed = "every letter, once and in order"
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, "WROTE1", 60), shown(s)
        in_his_file(s)
        held.hold_family(gui_owner.ROUND_BOX)
        ws.go.write_text("")
        gui_owner.family_started(ws.ai, gui_owner.ROUND_BOX, 60)
        assert "changeset kept" not in ws.trace()
        for letter in typed:
            s.key(letter, delay=0.02)
        held.release()
        assert wait_trace(s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
        assert wait_screen(s, typed, 20), shown(s)
        assert gui_owner.REVIEW_SETTLED not in ws.trace(), "a letter opened the review"


# @scenario SC-ai-review-kept-13
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("stop", [ESC, ALT_X], ids=["Esc", "Alt-X"])
def test_he_can_leave_without_waiting_for_the_look(tmp_path, stop):
    """He leaves in the middle of a turn and git does not answer: a box says what the editor waits for and
    what the key loses, and Esc or a second Alt-X leaves."""
    held = GitStandin(tmp_path)
    ws = Ws(tmp_path, "at-his-word", standin=held)
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, "WROTE1", 60), shown(s)
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        ws.quit_question()
        held.hold_family(gui_owner.LEAVING_BOX)
        s.key("q", delay=0.5)                  # Quit: a turn runs, so Enter would be Cancel
        assert wait_screen(s, "Esc leaves without it", 30), shown(s)
        assert "keeping your review (" in shown(s), shown(s)
        s.key(stop, delay=0.2)
        assert s.ended_within(20) == 0, shown(s)
        held.release()
    assert "changeset kept" not in ws.trace(), "half a list was kept"
    assert gui_owner.trace_text(ws.ui).count(QUIT_ASKS) == 1, "he said it already, and was asked again"


# @scenario SC-ai-review-kept-17
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("why", ["no-copy", "no-list"])
def test_the_quit_asks_only_about_what_would_be_lost_and_names_it(tmp_path, why):
    """An old text that git does not hand over, or a folder that takes no more files: r can put the file back
    now and could not at the next start.  The quit names the file; Esc and Enter stay, Quit leaves."""
    more = git_questions.unanswered("kept-texts") if why == "no-copy" else {}
    ws = Ws(tmp_path, "ends-turns", **more)     # nothing is at work: the quit has only the review to speak of
    folder = tmp_path / "state" / "xwpe" / "checkpoints"
    folder.mkdir(parents=True, mode=0o700)
    if why == "no-list":
        folder.chmod(0o500)                   # from the start: the review is kept as soon as it waits
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-800:]
        in_his_file(s)
        try:
            s.key(ALT_X, delay=0.0)
            asked = " ".join(ws.quit_question().split())
            assert "cannot be kept for the next start" in asked, asked
            assert ("old.txt cannot" in asked) if why == "no-copy" else ("and 1 more cannot" in asked), asked
            s.key(ESC, delay=0.8)
            assert s.alive() and "cannot be kept" not in shown(s), shown(s)
            s.key(ALT_X, delay=0.0)
            assert wait_until(s, lambda: gui_owner.trace_text(ws.ui).count(QUIT_ASKS) >= 2, 30, what="the question again")
            ws.quit_question()
            s.key("\r", delay=0.8)            # Cancel: a hand that did not read loses nothing
            assert s.alive() and "cannot be kept" not in shown(s), shown(s)
            s.key(ALT_X, delay=0.0)
            assert wait_until(s, lambda: gui_owner.trace_text(ws.ui).count(QUIT_ASKS) >= 3, 30, what="the question again")
            ws.quit_question()
            s.key("q", delay=0.5)
            assert s.ended_within(30) == 0, shown(s)
        finally:
            folder.chmod(0o700)


# @scenario SC-ai-review-kept-06
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("how", ["left", "live", "killed", "ended"])
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_review_that_waits_is_there_at_the_next_start(tmp_path, git, how):
    """Leaving asks nothing, for nothing is lost; the next start in this workspace says that files wait for his
    review and from when, Alt-A O opens it, and r puts his files back."""
    ws = Ws(tmp_path, "ends-turns" if how == "live" else "exits", git=git)
    _leave_with_the_review_waiting(ws, how)
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)
        assert re.search(r"2 files wait for your review: \S+ \S+ \(left less than an hour ago\)", shown(s)), shown(s)
        ws.open_it()
        assert "old.txt" in shown(s) and "made1.txt" in shown(s), shown(s)
        ws.answer("r")
        ws.is_put_back("made1.txt")
        in_his_file(s)
        s.key(ALT_X, delay=0.0)               # until then the folder holds what brings the run's work back
        assert s.ended_within(60) == 0, shown(s)
    assert ws.folders() == [], "a review that is over left its folder"
    with ws.start() as s:
        s._drain(1.0)
        assert AT_THE_START not in shown(s), "an answered review came back:\n" + shown(s)


# @scenario SC-ai-review-kept-07
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("key", ["a", "r"])
def test_a_file_he_changed_since_is_named_and_left_alone(tmp_path, key):
    ws = Ws(tmp_path, "exits")
    _leave_with_the_review_waiting(ws, "left")
    (ws.dir / "old.txt").write_text("his later work\n")
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)
        ws.open_it()
        assert wait_pane_words(s, SINCE, 20), shown(s)
        ws.answer(key)
        assert wait_until(s, lambda: "changeset keep all" in ws.trace() or "changeset revert all" in ws.trace(), 30,
                          what="the answer"), ws.trace()[-800:]
        assert (ws.dir / "old.txt").read_text() == "his later work\n"
        assert (ws.dir / "made1.txt").exists() == (key == "a")


HIS = "his later work\n"


# @scenario SC-ai-review-kept-09
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("how", ["left", "live", "killed"])
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_what_he_did_to_a_file_after_the_run_is_his_however_he_leaves(tmp_path, git, how):
    """Another program of his writes a file while the review waits, or between
    two turns, and he leaves: the next start knows it is not as the run left it."""
    ws = Ws(tmp_path, "ends-turns" if how == "live" else "exits", git=git)

    def his_work():
        assert wait_trace(ws.s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
        (ws.dir / "old.txt").write_text(HIS)

    _leave_with_the_review_waiting(ws, how, his_work)
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)
        ws.open_it()
        assert wait_pane_words(s, SINCE, 20), shown(s)
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
        assert (ws.dir / "old.txt").read_text() == HIS
        assert not (ws.dir / "made1.txt").exists()


# @scenario SC-ai-review-kept-10
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("how", ["left", "killed"])
@pytest.mark.parametrize("many", [40, 150])
def test_many_files_are_all_there_at_the_next_start(tmp_path, how, many):
    """Each old text is kept, whether he leaves or the editor is killed: forty
    files as soon as the review waits, more in the next turns of the key loop."""
    ws = Ws(tmp_path, "many")

    def all_copied():
        assert wait_trace(ws.s, ws.ai, "changeset kept files=%d pending=0" % many, 60), ws.trace()[-800:]
    names = ["f%02d.txt" % i for i in range(many)]
    for name in names:
        (ws.dir / name).write_text("old %s\r\n" % name)
    ws.git("add", *names)
    ws.git("commit", "-q", "-m", "many")
    _leave_with_the_review_waiting(ws, how, all_copied if many > 40 else None)
    starts = len(gui_owner.family_starts(ws.ai, gui_owner.ROUND_BOX))
    assert starts < 20, "%d starts of git for %d files" % (starts, many)
    assert gui_owner.family_starts(ws.ai, gui_owner.LEAVING_BOX) == [], "the quit looked at the files again"
    assert all((ws.dir / n).read_text() == "new\n" for n in names)
    with ws.start() as s:
        assert wait_screen(s, "%d files" % many, 30), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 60), ws.trace()[-800:]
    wrong = [n for n in names if (ws.dir / n).read_bytes() != b"old %s\r\n" % n.encode()]
    assert wrong == [], wrong


# @scenario SC-ai-review-kept-14
@requires("enable-ai-agent-host")
def test_a_review_of_many_files_starts_git_a_few_times_and_puts_each_back(tmp_path):
    """The diffs and the old texts come many at a time, and each file as it would alone: with its line ends
    and its mode, past a filter that is named for it, and with no row when only its stamps changed."""
    ws = Ws(tmp_path, "many")
    held = {"f%02d.txt" % i: b"old %d\n" % i for i in range(70)}
    held.update({"f it's $HOME `x`.txt": b"quoted\n", "f-crlf.txt": b"one\r\ntwo\r\n", "f-filter.txt": b"kept by a filter\n",
                 "f-same.txt": b"new\n", "f-empty.txt": b""})
    (ws.dir / ".gitattributes").write_text("f-crlf.txt text eol=crlf\nf-filter.txt filter=his\n")
    for name, text in held.items():
        (ws.dir / name).write_bytes(text)
    (ws.dir / "f05.txt").chmod(0o755)
    ws.git("add", "-A")
    ws.git("commit", "-q", "-m", "many")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        pane = shown(s) + ws.trace()
        assert "f-same.txt" not in pane.rsplit("changeset jump list", 1)[1]
        (ws.dir / "f06.txt").unlink()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 60), ws.trace()[-800:]
        rounds = len(gui_owner.family_starts(ws.ai, gui_owner.ROUND_BOX))
        reverts = len(gui_owner.family_starts(ws.ai, gui_owner.REVERT_BOX))
    wrong = {n: (ws.dir / n).read_bytes() for n, text in held.items() if (ws.dir / n).read_bytes() != text}
    assert wrong == {}, wrong
    assert os.access(ws.dir / "f05.txt", os.X_OK) and not os.access(ws.dir / "f04.txt", os.X_OK)
    assert rounds + reverts < 60, "%d starts of git for the look and the review, %d for the revert" % (rounds, reverts)


# @scenario SC-ai-review-kept-15
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("when", ["waits", "open"])
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_in_the_same_session_leaves_what_was_written_after_the_run(tmp_path, git, when):
    """Another program of his writes to files after the run ended, while its review waits or is open: one the
    run changed, one the run made and one the run never touched.  They are named, and r leaves each."""
    ws = Ws(tmp_path, "exits", git=git)
    (ws.dir / "his.txt").write_text(OLD)
    if git:
        ws.git("add", "his.txt")
        ws.git("commit", "-q", "-m", "his")

    def another_program():
        for name in ("old.txt", "made1.txt", "his.txt", "new.txt"):
            (ws.dir / name).write_text(HIS)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_trace(s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
        if when == "waits":
            another_program()
        ws.open_it()
        if when == "waits":
            assert wait_pane_words(s, SINCE, 20), shown(s)
        else:
            another_program()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
        assert wait_pane_words(s, SINCE, 20), shown(s)
    left = {n: (ws.dir / n).read_text() if (ws.dir / n).exists() else None
            for n in ("old.txt", "made1.txt", "his.txt", "new.txt")}
    assert left == dict.fromkeys(left, HIS), left


# @scenario SC-ai-review-kept-15
@requires("enable-ai-agent-host")
def test_r_leaves_later_work_whose_old_text_is_not_copied_yet(tmp_path):
    """The old texts are copied a batch at a time.  Whether one is there already says nothing about who wrote
    last: the files of the second batch, which git does not answer for here, and one the run removed."""
    ws = Ws(tmp_path, "many", **git_questions.unanswered("kept-texts", 2))
    names = ["f%02d.txt" % i for i in range(40)]
    for name in names + ["gone.txt"]:
        (ws.dir / name).write_text("old\n")
    ws.git("add", *names, "gone.txt")
    ws.git("commit", "-q", "-m", "many")
    his = ["f00.txt", "f39.txt", "gone.txt"]
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert re.search(r"changeset kept files=41 pending=[1-9]", ws.trace()), ws.trace()[-800:]
        assert not (ws.dir / "gone.txt").exists()
        for name in his:
            (ws.dir / name).write_text(HIS)
        ws.open_it()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 60), ws.trace()[-800:]
    left = {n: (ws.dir / n).read_text() for n in his}
    assert left == dict.fromkeys(his, HIS), left
    assert all((ws.dir / n).read_text() == "old\n" for n in names if n not in his)


# @scenario SC-ai-review-kept-15
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_leaves_a_link_he_put_in_the_place_of_a_file(tmp_path, git):
    ws = Ws(tmp_path, "exits", git=git)
    outside = tmp_path / "outside.txt"
    outside.write_text(HIS)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_trace(s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
        for name in ("old.txt", "made1.txt"):
            (ws.dir / name).unlink()
            (ws.dir / name).symlink_to(outside)
        ws.open_it()
        assert wait_pane_words(s, SINCE, 20), shown(s)
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
    assert [(ws.dir / n).is_symlink() for n in ("old.txt", "made1.txt")] == [True, True]
    assert outside.read_text() == HIS


# @scenario SC-ai-review-kept-15
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_leaves_a_file_he_put_in_the_place_of_a_link_of_the_run(tmp_path, git):
    ws = Ws(tmp_path, "links", git=git)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_trace(s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
        for name in ("old.txt", "made1.txt"):
            assert (ws.dir / name).is_symlink()
            (ws.dir / name).unlink()
            (ws.dir / name).write_text(HIS)
        ws.open_it()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
    left = [(ws.dir / n).read_text() if (ws.dir / n).exists() else None for n in ("old.txt", "made1.txt")]
    assert left == [HIS, HIS], left


# @scenario SC-ai-review-kept-15
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_takes_back_the_links_of_the_run_when_nobody_wrote_since(tmp_path, git):
    ws = Ws(tmp_path, "links", git=git)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_trace(s, ws.ai, "changeset kept", 60), ws.trace()[-800:]
        ws.open_it()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
    assert not (ws.dir / "old.txt").is_symlink() and (ws.dir / "old.txt").read_text() == OLD
    assert not (ws.dir / "made1.txt").is_symlink()


# @scenario SC-ai-review-kept-16
@requires("enable-ai-agent-host")
def test_a_list_that_names_a_file_outside_the_workspace_writes_nothing_there(tmp_path):
    """The kept list is a file on his disk.  Whatever it says, r writes only below the workspace."""
    ws = Ws(tmp_path, "exits")
    _leave_with_the_review_waiting(ws, "left")
    outside = tmp_path / "outside.txt"
    outside.write_text("turn 1\n")               # the bytes the run left, so only its place can refuse it
    folder = tmp_path / "state" / "xwpe" / "checkpoints" / ws.folders()[0]
    lists = [p for p in folder.iterdir() if p.read_bytes().startswith(b"xwpe-review ")]
    assert len(lists) == 1, lists
    text = lists[0].read_text()
    assert str(ws.dir / "old.txt") in text, text
    lists[0].write_text(text.replace(str(ws.dir / "old.txt"), str(outside)))
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
        assert "outside.txt: it is outside the workspace" in ws.trace(), ws.trace()[-800:]
        assert wait_pane_words(s, "could not restore", 20), shown(s)
    assert outside.read_text() == "turn 1\n"
    assert not (ws.dir / "made1.txt").exists()


# @scenario SC-ai-review-kept-11
@requires("enable-ai-agent-host")
def test_a_copy_that_was_damaged_is_never_written(tmp_path):
    ws = Ws(tmp_path, "exits")
    _leave_with_the_review_waiting(ws, "left")
    folder = tmp_path / "state" / "xwpe" / "checkpoints" / ws.folders()[0]
    copies = [p for p in folder.iterdir() if p.name.isdigit()]
    assert [p.read_text() for p in copies] == [OLD], copies
    copies[0].write_text("")
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
        assert (ws.dir / "old.txt").read_text() == "turn 1\n"


# @scenario SC-ai-review-kept-08
@requires("enable-ai-agent-host")
def test_a_review_of_another_workspace_is_not_offered_here(tmp_path):
    ws = Ws(tmp_path, "exits")
    _leave_with_the_review_waiting(ws, "left")
    other = tmp_path / "elsewhere"
    other.mkdir()
    ws.dir = other
    with ws.start() as s:
        s._drain(1.5)
        assert AT_THE_START not in shown(s), shown(s)
    assert ws.folders() != [], "the review he has not answered is gone"
