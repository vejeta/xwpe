"""After a kill, what a command changed is dated against the time it was at work; what he did is not.

The editor writes into the file of the open run when a command or a tool begins, once a second while it works and when
it ends.  A file whose change time lies in such a time is the run's.  These rows are the ways in which a file of his
could be taken for one: each of them must stay.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_open_run_dated.py
"""
import os
import re
import signal
import textwrap

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_open_run_after import _another
from test_ai_review_kept import Ws
from wpe_driver import wait_screen, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
CUT_OFF = "ended while the assistant worked"
HOLD = ": > began; read x < go"
NAMES = ("a.txt", "b.txt", "c.txt")
TICKS_NS = 50 * 10 ** 6         # more than one tick of the clock that stamps files


def _his(name):
    return "his " + name + "\n"


def _ws(tmp_path, git, *commands, names=NAMES, **more):
    """A workspace with @names, and a model that runs @commands one after the other."""
    script = "".join("TOOL run_command %s@@TURN@@" % c for c in commands) + "DONE ok"
    ws = Ws(tmp_path, git=git, builtin=script, **more)
    for name in names:
        (ws.dir / name).parent.mkdir(exist_ok=True)
        (ws.dir / name).write_text(_his(name))
    os.mkfifo(ws.dir / "go")
    if git:
        ws.commit(*names)
    return ws


def _lines(ws, kind):
    at = ws.top / "state" / "xwpe" / "checkpoints"
    text = "".join((d / "open").read_text() for d in at.iterdir() if (d / "open").exists()) if at.exists() else ""
    return [int(s) * 10 ** 9 + int(n) for s, n in re.findall(r"^d %s (\d+) (\d+) " % kind, text, re.M)]


def _wait_said(ws, path):
    """A line about the work was written after @path was."""
    stamp = path.stat().st_ctime_ns
    assert wait_until(ws.s, lambda: any(t >= stamp for t in _lines(ws, "[ae]")), 30, what="a line about the work"), \
        ws.trace()[-1500:]


def _a_tick_after(s, path):
    """The clock that stamps files stands still between two ticks: nobody answers within one of his own save."""
    stamp = path.stat().st_ctime_ns
    probe = path.parent.parent / "tick"

    def a_later_stamp():
        probe.write_text("")
        return probe.stat().st_ctime_ns > stamp + TICKS_NS

    assert wait_until(s, a_later_stamp, 10, what="a later stamp"), path


def _kill(s):
    s.kill_editor(signal.SIGKILL)
    assert s.ended_within(30) is not None


def _killed_while_the_last_holds(ws):
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 90, what="the run at work"), ws.trace()[-1500:]
        _wait_said(ws, ws.dir / "began")
        _kill(s)


def _r_at_the_next_start(ws):
    """The next editor's r; returns the screen then."""
    with ws.start() as s:
        assert wait_screen(s, CUT_OFF, 30), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=" in ws.trace(), 90, what="the revert"), \
            ws.trace()[-1500:] + shown(s)
        assert wait_screen(s, "reverted", 20), shown(s)
        return shown(s)


def _texts(ws, *names):
    return {n: (ws.dir / n).read_text() if (ws.dir / n).exists() else None for n in names}


def _written(*names, text="run"):
    return "; ".join("echo %s > %s" % (text, n) for n in names)


# @scenario SC-ai-open-run-21
@GIT
@pytest.mark.parametrize("after", ["as-it-is", "touched-by-a-command"])
def test_what_he_wrote_between_two_commands_is_his(tmp_path, git, after):
    """The model thinks, he saves a file in another program, the next command starts: r leaves his file.  Also when
    that command sets its bits, which moves its change time into the command's own time."""
    second = HOLD if after == "as-it-is" else "chmod 600 a.txt; " + HOLD
    ws = _ws(tmp_path, git, _written("a.txt", "b.txt"), second, **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 4000))
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: _lines(ws, "e"), 60, what="the end of the first command"), ws.trace()[-1500:]
        (ws.dir / "a.txt").write_text("his between\n")
        _a_tick_after(s, ws.dir / "a.txt")
        assert len(_lines(ws, "b")) == 1, "the second command had begun: the row shows nothing"
        assert wait_until(s, (ws.dir / "began").exists, 60, what="the second command"), ws.trace()[-1500:]
        _wait_said(ws, ws.dir / "began")
        _kill(s)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": "his between\n", "b.txt": _his("b.txt")}, screen


# @scenario SC-ai-open-run-22
def test_an_old_ignored_file_that_shows_after_the_end_stays(tmp_path):
    """He edits .gitignore after the kill and an old ignored file appears as a new one: it is older than the run, so
    r leaves it where it is."""
    ws = _ws(tmp_path, True, _written("a.txt") + "@@TURN@@TOOL run_command " + HOLD)
    (ws.dir / ".gitignore").write_text(".env\n")
    (ws.dir / ".env").write_text("his secret\n")
    ws.commit(".gitignore")
    _killed_while_the_last_holds(ws)
    (ws.dir / ".gitignore").write_text("nothing\n")
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", ".env", ".gitignore") == \
        {"a.txt": _his("a.txt"), ".env": "his secret\n", ".gitignore": "nothing\n"}, screen


# @scenario SC-ai-open-run-23
@GIT
@pytest.mark.parametrize("new", ["his-file", "nothing-of-his"])
def test_a_new_name_at_the_top_takes_nothing_from_the_others(tmp_path, git, new):
    """One new file of his at the project's top, or only what the editor itself writes there: r still gives back all,
    the files the run made in a folder or removed from one, and does not touch his."""
    ws = _ws(tmp_path, git, _written("a.txt", "src/new.txt") + "; rm src/gone.txt" + "@@TURN@@TOOL run_command " + HOLD,
             names=("a.txt", "src/b.txt", "src/gone.txt"))
    _killed_while_the_last_holds(ws)
    if new == "his-file":
        (ws.dir / "mine.swp").write_text("his\n")
    screen = _r_at_the_next_start(ws)
    back = _his("src/gone.txt") if git else None        # without git nothing holds the text of a file a command removes
    assert _texts(ws, "a.txt", "src/gone.txt", "src/new.txt") == \
        {"a.txt": _his("a.txt"), "src/gone.txt": back, "src/new.txt": None}, screen
    assert new != "his-file" or (ws.dir / "mine.swp").read_text() == "his\n"


# @scenario SC-ai-open-run-24
@GIT
def test_a_file_he_removes_after_the_end_is_not_brought_back(tmp_path, git):
    ws = _ws(tmp_path, git, _written("a.txt", "b.txt") + "@@TURN@@TOOL run_command " + HOLD)
    _killed_while_the_last_holds(ws)
    (ws.dir / "b.txt").unlink()
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": _his("a.txt"), "b.txt": None}, screen


# @scenario SC-ai-open-run-25
@GIT
def test_a_kill_between_his_save_and_its_line_leaves_the_file_a_doubt(tmp_path, git):
    """He saves in the editor while a command runs, and the editor ends before the line about it is written: no later
    line may make his save the run's."""
    held = tmp_path / "saved.hold"
    os.mkfifo(held)
    ws = _ws(tmp_path, git, HOLD, XWPE_UI_HOLD="open-saved=" + str(held))
    mine = ws.dir / "t.c"
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 90, what="the command"), ws.trace()[-1500:]
        _wait_said(ws, ws.dir / "began")
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        s.key("\033OQ", delay=0.8)            # F2
        assert wait_until(s, lambda: "// mine" in mine.read_text(), 20, what="his save"), shown(s)
        assert wait_until(s, lambda: "hold open-saved" in ws.ui.read_text(errors="replace") + ws.trace(), 20,
                          what="the editor between the save and its line"), ws.trace()[-800:]
        _kill(s)
    del ws.env["XWPE_UI_HOLD"]
    text = mine.read_text()
    ws.s, ws.ai = _another(ws, "next")        # a start on t.c writes the row's own text into it
    with ws.s as s:
        assert wait_screen(s, CUT_OFF, 30), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=" in ws.trace(), 90, what="the revert"), \
            ws.trace()[-1500:] + shown(s)
        assert wait_screen(s, "reverted", 20), shown(s)
        assert mine.read_text() == text, "his save is gone\n" + shown(s)


# A hosted engine whose own shell changes a file; with @ASK@ it asks first.
ENGINE = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    emit({"type": "system", "subtype": "init", "session_id": "k"})
    sys.stdin.readline()
    @BEFORE@
    put = {"command": "change the files"}
    emit({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "t1", "name": "Bash", "input": put}]}})
    if not @ASK@:
        open("act").read()
    if @ASK@:
        emit({"type": "control_request", "request_id": "r1", "request": {
            "subtype": "can_use_tool", "tool_name": "Bash", "input": put, "tool_use_id": "t1"}})
        sys.stdin.readline()
    @ACT@
    emit({"type": "user", "message": {"role": "user", "content": [
        {"type": "tool_result", "tool_use_id": "t1", "is_error": False, "content": "done"}]}})
    open("began", "w").close()
    while sys.stdin.readline():
        pass
''')


def _hosted(tmp_path, git, ask, before="pass", act='open("a.txt", "w").write("run\\n")'):
    ws = Ws(tmp_path, git=git)
    for name in NAMES:
        (ws.dir / name).write_text(_his(name))
    engine = ENGINE.replace("@ASK@", str(ask)).replace("@BEFORE@", before).replace("@ACT@", act)
    (ws.dir / "engine.py").write_text(engine)
    os.mkfifo(ws.dir / "act")
    if git:
        ws.commit("engine.py", *NAMES)
    return ws


def _let_it_act(s, ws, calls=1):
    """The engine's command changes its files only once the editor has dated its beginning, @calls of them so far: on a
    busy machine the editor reads of the call later, and what was written before that is rightly in doubt."""
    probe = ws.top / "tick"

    def begun():
        said = _lines(ws, "b")
        probe.write_text("")
        return len(said) >= calls and probe.stat().st_ctime_ns > max(said)

    assert wait_until(s, begun, 90, what="the beginning of the command"), ws.trace()[-1500:] + shown(s)
    (ws.dir / "act").write_text("go on\n")


# @scenario SC-ai-open-run-26
@requires("enable-ai-agent-host")
@GIT
def test_what_the_shell_of_a_hosted_engine_changed_is_dated_too(tmp_path, git):
    """The same for the engine's own shell: what it changed between the call and its result goes back, what he wrote
    after the result stays."""
    ws = _hosted(tmp_path, git, False)
    with ws.start() as s:
        ws.ask()
        _let_it_act(s, ws)
        assert wait_until(s, lambda: (ws.dir / "began").exists() and _lines(ws, "e"), 90, what="the result"), \
            ws.trace()[-1500:] + shown(s)
        (ws.dir / "b.txt").write_text("his after the result\n")
        _kill(s)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": _his("a.txt"), "b.txt": "his after the result\n"}, screen


# @scenario SC-ai-open-run-27
@requires("enable-ai-agent-host")
@GIT
def test_what_he_writes_while_the_engine_waits_for_his_answer_is_his(tmp_path, git):
    ws = _hosted(tmp_path, git, True)
    ws.env["XWPE_AI_POLICY"] = "ask"
    with ws.start() as s:
        ws.ask()
        assert wait_screen(s, "asks: Alt-A O", 60), shown(s)
        s.open_question_by_key()
        assert wait_screen(s, "y = allow", 60), shown(s)
        (ws.dir / "b.txt").write_text("his while asked\n")
        _a_tick_after(s, ws.dir / "b.txt")
        s.key("y", delay=0.8)
        assert wait_until(s, lambda: (ws.dir / "began").exists() and _lines(ws, "e"), 90, what="the result"), \
            ws.trace()[-1500:] + shown(s)
        _kill(s)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": _his("a.txt"), "b.txt": "his while asked\n"}, screen


# @scenario SC-ai-open-run-28
@requires("enable-ai-agent-host")
@GIT
@pytest.mark.parametrize("how", ["saved", "with-an-old-time"])
def test_what_he_saved_before_the_first_command_touched_it_is_his(tmp_path, git, how):
    """The engine thinks, he saves a file in another program, or copies an older one there with its time; the first
    command only sets its bits: r leaves his text."""
    ws = _hosted(tmp_path, git, False, before='open("thinking", "w").close(); open("think").read()',
                 act='import os; os.chmod("a.txt", 0o600); open("b.txt", "w").write("run\\n")')
    think, touched = ws.dir / "think", ws.dir / "thinking"       # in the project: the engine's sandbox shows no other
    os.mkfifo(think)
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, touched.exists, 90, what="the engine thinking"), ws.trace()[-1500:] + shown(s)
        (ws.dir / "a.txt").write_text("his before\n")
        if how == "with-an-old-time":
            os.utime(ws.dir / "a.txt", (10 ** 9, 10 ** 9))
        _a_tick_after(s, ws.dir / "a.txt")
        think.write_text("go on\n")
        _let_it_act(s, ws)
        assert wait_until(s, lambda: (ws.dir / "began").exists() and _lines(ws, "e"), 90, what="the result"), \
            ws.trace()[-1500:] + shown(s)
        _kill(s)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": "his before\n", "b.txt": _his("b.txt")}, screen


# A first command of the hosted engine that writes c.txt, then the engine waits for the row.
FIRST_WRITE = "; ".join((
    'first = {"command": "write c.txt"}',
    'emit({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "t0", "name": "Bash", '
    '"input": first}]}})',
    'open("act").read()',
    'open("c.txt", "w").write("run\\n")',
    'emit({"type": "user", "message": {"role": "user", "content": [{"type": "tool_result", "tool_use_id": "t0", '
    '"is_error": False, "content": "done"}]}})',
    'open("thinking", "w").close()',
    'open("think").read()'))


# @scenario SC-ai-open-run-29
@requires("enable-ai-agent-host")
@GIT
def test_what_he_gave_the_time_of_an_earlier_command_is_his(tmp_path, git):
    """Between two commands he writes a file and gives it the time of one the first command wrote (touch -r), and the
    second only sets its bits: r leaves his text.  The price is a doubt, the file kept and named, also for one that a
    command wrote and a later one set the bits of."""
    ws = _hosted(tmp_path, git, False, before=FIRST_WRITE,
                 act='import os; os.chmod("a.txt", 0o600); open("b.txt", "w").write("run\\n")')
    think, touched = ws.dir / "think", ws.dir / "thinking"
    os.mkfifo(think)
    with ws.start() as s:
        ws.ask()
        _let_it_act(s, ws)
        assert wait_until(s, lambda: touched.exists() and _lines(ws, "e"), 90, what="the first command"), \
            ws.trace()[-1500:] + shown(s)
        (ws.dir / "a.txt").write_text("his between\n")
        first = (ws.dir / "c.txt").stat()
        os.utime(ws.dir / "a.txt", ns=(first.st_atime_ns, first.st_mtime_ns))
        _a_tick_after(s, ws.dir / "a.txt")
        think.write_text("go on\n")
        _let_it_act(s, ws, calls=2)
        assert wait_until(s, lambda: (ws.dir / "began").exists() and len(_lines(ws, "e")) > 1, 90,
                          what="the second result"), ws.trace()[-1500:] + shown(s)
        _kill(s)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt", "c.txt") == {
        "a.txt": "his between\n", "b.txt": _his("b.txt"), "c.txt": _his("c.txt")}, screen


# @scenario SC-ai-open-run-30
@GIT
@pytest.mark.parametrize("by", ["a-command", "the-write-tool"])
def test_a_file_the_run_changed_and_he_saved_is_listed_as_saved_by_him(tmp_path, git, by):
    """The run changes his file, then he saves it in the editor: the review says so, r leaves it, and the last
    line counts it instead of saying that everything was reverted."""
    ws = _ws(tmp_path, git, "echo run >> t.c; " + _written("a.txt") + "; " + HOLD)
    if by == "the-write-tool":
        ws.env["XWPE_AI_MOCK_REPLY"] = ("TOOL write_file t.c\nint main(void){return 7;}\n@@END@@TURN@@"
                                        + ws.env["XWPE_AI_MOCK_REPLY"].replace("echo run >> t.c; ", ""))
    mine = ws.dir / "t.c"
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 90, what="the command"), ws.trace()[-1500:]
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        s.key("\033OQ", delay=0.8)            # F2
        if by == "a-command":                 # the window holds the text of before: he says to write his
            assert wait_screen(s, "Write", 20), shown(s)
            s.key("y", delay=0.8)
        assert wait_until(s, lambda: "// mine" in mine.read_text(), 20, what="his save"), shown(s)
        text = mine.read_text()
        (ws.dir / "go").write_text("on\n")
        ws.owed()
        ws.open_it()
        assert wait_screen(s, "saved by you", 20), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=1 " in ws.trace(), 90, what="the revert"), \
            ws.trace()[-1500:] + shown(s)
        assert wait_screen(s, "reverted; 1 saved by you", 20), shown(s)
        assert "ALL changes" not in shown(s), shown(s)
    assert mine.read_text() == text, "his save is gone"
    assert _texts(ws, "a.txt") == {"a.txt": _his("a.txt")}


# @scenario SC-ai-open-run-31
@GIT
def test_his_save_of_a_file_the_run_left_alone_is_not_listed(tmp_path, git):
    """He saves a file nobody else wrote while the run works: it is no row, and r reverts all the run did."""
    ws = _ws(tmp_path, git, _written("a.txt") + "; " + HOLD)
    mine = ws.dir / "t.c"
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 90, what="the command"), ws.trace()[-1500:]
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        s.key("\033OQ", delay=0.8)            # F2
        assert wait_until(s, lambda: "// mine" in mine.read_text(), 20, what="his save"), shown(s)
        (ws.dir / "go").write_text("on\n")
        ws.owed()
        ws.open_it()
        assert "saved by you" not in shown(s), shown(s)
        ws.answer("r")
        assert wait_screen(s, "ALL changes reverted", 30), shown(s)
    assert "// mine" in mine.read_text(), "his save is gone"


# @scenario SC-ai-open-run-32
@GIT
@pytest.mark.parametrize("then", ["writes-again", "sets-its-bits"])
def test_what_the_run_does_to_a_file_after_he_saved_it_is_told_apart(tmp_path, git, then):
    """He saves a file while a command works.  When that command then writes into it, the file is the run's again
    and has its rows; when it only sets the file's bits, the text is still his and r leaves it."""
    ws = _ws(tmp_path, git, HOLD + "; " + ("echo run >> t.c" if then == "writes-again" else "chmod 600 t.c"))
    mine = ws.dir / "t.c"
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 90, what="the command"), ws.trace()[-1500:]
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        s.key("\033OQ", delay=0.8)            # F2
        assert wait_until(s, lambda: "// mine" in mine.read_text(), 20, what="his save"), shown(s)
        text = mine.read_text()
        (ws.dir / "go").write_text("on\n")
        ws.owed()
        ws.open_it()
        assert "saved by you" not in shown(s), shown(s)
        if then == "writes-again":
            assert wait_screen(s, "t.c", 20) and "[AI]" in shown(s), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=0 " in ws.trace(), 90, what="the revert"), \
            ws.trace()[-1500:] + shown(s)
        screen = shown(s)
    if then == "writes-again":
        assert "run\n" not in mine.read_text(), "the run's line stayed\n" + screen
    else:
        assert mine.read_text() == text, "his save is gone\n" + screen
