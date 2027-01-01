"""After a kill, what a command changed is dated against the time it was at work; what he did is not.

The editor writes into the file of the open run when a command or a tool begins, once a second while it works and when
it ends.  A file whose change time lies in such a time is the run's.  These rows are the ways in which a file of his
could be taken for one: each of them must stay.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_open_run_dated.py
"""
import os
import pathlib
import re
import shlex
import shutil
import signal
import textwrap

import pytest

import git_questions
import gui_owner
import host_git
import procinfo
from build_config import requires
from host_tools import mount_program, needs
from seen_premise import BIRTHS, reports_birth_time
from test_ai_host_review_turn import in_his_file, shown
from test_ai_open_run import says_to_each, wait_command_at_work
from test_ai_open_run_after import _another
from test_ai_revert_full_disk import start_editors_inside
from test_ai_review_kept import ALT_X, WAITS, Ws
from wpe_driver import pane_text_with_history, wait_answering_asks, wait_pane_words, wait_screen, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
CUT_OFF = "ended while the assistant worked"
COMES_BACK = "With a .git of yours back in its place the review opens, and a in it ends it."
STAYS = "changeset review stays: git did not answer"
HOLD = ": > began; read x < go"
NAMES = ("a.txt", "b.txt", "c.txt")
TICKS_NS = 50 * 10 ** 6         # more than one tick of the clock that stamps files
A_LATER_LINE_NS = 3 * 10 ** 9   # the run writes a line once a second: by now it would have written two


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


def _a_tick_after(s, path, after_ns=TICKS_NS):
    """The clock that stamps files stands still between two ticks: nobody answers within one of his own save."""
    stamp = path.stat().st_ctime_ns
    probe = path.parent.parent / "tick"

    def a_later_stamp():
        probe.write_text("")
        return probe.stat().st_ctime_ns > stamp + after_ns

    assert wait_until(s, a_later_stamp, 10, what="a later stamp"), path


def _kill(s):
    s.kill_editor(signal.SIGKILL)
    assert s.ended_within(30) is not None


def _gone_file(ws):
    """The file the keepers write in; None when the open run has none."""
    return next((ws.top / "state" / "xwpe" / "checkpoints").glob("*/gone"), None)


def _said(ws, letter):
    """The moments the keepers wrote for @letter: g, the editor went; e, the command was over."""
    at = _gone_file(ws)
    return [int(s) * 10 ** 9 + int(n) for s, n in re.findall(r"^%s (\d+) (\d+) " % letter, at.read_text(), re.M)] if at else []


def _keeper_account(s, ws):
    """What a row says when a keeper did not do its part: the keepers' file, who holds it, and what the editor wrote
    down about keepers (no helper, no socket, the file not made or not given)."""
    at = _gone_file(ws)
    lines = [line for line in ws.trace().splitlines() if "keeper" in line or "containment" in line]
    return "file: %r\nholders: %r, the editor is %d\n%s" % (
        at and at.read_text(), at and procinfo.holders_of(str(at)), s.proc.pid, "\n".join(lines))


def _keeper_spoke(s, ws):
    """The command is over and its keeper has said so."""
    assert wait_until(s, lambda: _said(ws, "e"), 10, what="the keeper's lines"), \
        "no keeper spoke\n" + _keeper_account(s, ws)


def _killed_while_the_last_holds(ws):
    with ws.start() as s:
        ws.ask()
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the run at work")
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
        wait_answering_asks(s, ws.ai, lambda: _lines(ws, "e"), 60, what="the end of the first command")
        (ws.dir / "a.txt").write_text("his between\n")
        _a_tick_after(s, ws.dir / "a.txt")
        assert len(_lines(ws, "b")) == 1, "the second command had begun: the row shows nothing"
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 60, what="the second command")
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
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the command")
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
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the command")
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        if by == "a-command":                 # the window holds the text of before: he says to write his
            s.key("\033OQ", delay=0.8)        # F2
            assert wait_screen(s, "Write", 20), shown(s)
            text = s.saved_text("y", path=str(mine))
        else:
            text = s.saved_text("\033OQ", path=str(mine))
        assert "// mine" in text, shown(s)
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
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the command")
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
@pytest.mark.parametrize("births", ["as-here", "none"])
@pytest.mark.parametrize("then", ["writes-again", "sets-its-bits"])
def test_what_the_run_does_to_a_file_after_he_saved_it_is_told_apart(tmp_path, git, then, births):
    """He saves a file while a command works.  When that command then writes into it, the file is the run's again
    and has its rows; when it only sets the file's bits, the text is still his and r leaves it.  On a system that
    keeps no time of making, a file of his window that was written since may be another one: r says so and leaves it."""
    ws = _ws(tmp_path, git, HOLD + "; " + ("echo run >> t.c" if then == "writes-again" else "chmod 600 t.c"),
             **BIRTHS[births])
    mine = ws.dir / "t.c"
    left = then == "writes-again" and not reports_birth_time(tmp_path, BIRTHS[births])
    with ws.start() as s:
        ws.ask()
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the command")
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        text = s.saved_text("\033OQ", path=str(mine))
        assert "// mine" in text, shown(s)
        (ws.dir / "go").write_text("on\n")
        ws.owed()
        ws.open_it()
        assert "saved by you" not in shown(s), shown(s)
        if then == "writes-again":
            assert wait_screen(s, "t.c", 20) and "[AI]" in shown(s), shown(s)
        ws.answer("r")
        reverted = "changeset revert all failed=%d kept=0 " % left
        assert wait_until(s, lambda: reverted in ws.trace(), 90, what="the revert"), ws.trace()[-1500:] + shown(s)
        assert not left or wait_pane_words(s, "changed or replaced since the window showed it"), shown(s)
        screen = shown(s)
    if left:
        assert mine.read_text() == text + "run\n", screen
    elif then == "writes-again":
        assert "run\n" not in mine.read_text(), "the run's line stayed\n" + screen
    else:
        assert mine.read_text() == text, "his save is gone\n" + screen


class Mounts:
    """A mount namespace of the row's own, kept up until the row ends: the editors start in it, and do() mounts."""

    def __init__(self, tmp_path):
        script = 'echo ready; while read -r line; do eval "$line" || exit 1; echo ready; done'
        self.owned = gui_owner.current().launch(
            [shutil.which("unshare"), "-Urm", "--propagation", "private", "sh", "-c", script],
            gui_owner.tool_env(extra_env={"XWPE_TEST_TOOLS": "unshare mount"}), str(tmp_path), str(tmp_path), "tool",
            "the mounts of the row", stdio=gui_owner.PIPES)
        self.holder = self.owned.proc
        self._ready("the namespace")

    def _ready(self, what):
        assert self.holder.stdout.readline() == b"ready\n", "%s failed" % what

    def do(self, command):
        self.holder.stdin.write(command.encode() + b"\n")
        self.holder.stdin.flush()
        self._ready(command)

    def enter(self, ws, tmp_path, monkeypatch):
        """Editors start in the namespace from here on, and the row sees @ws as they do."""
        start_editors_inside(self.holder.pid, ws.dir, tmp_path, monkeypatch)
        ws.dir = pathlib.Path(procinfo.path_as_seen_by(self.holder.pid, ws.dir))

    def end(self):
        self.holder.stdin.close()
        self.holder.wait(timeout=30)
        self.owned.end()


@pytest.fixture
def mounts(tmp_path):
    made = Mounts(tmp_path)
    yield made
    made.end()


MOUNTING = needs("nsenter", "fact:bind-mount")


# @scenario SC-ai-open-run-33
@MOUNTING
@GIT
def test_a_folder_on_another_disk_leaves_its_files_a_doubt(tmp_path, git, mounts, monkeypatch):
    """A folder of the project lies on a disk of its own: its clock and its files cannot be judged by the run's times,
    so r leaves them, and gives back those beside it."""
    ws = _ws(tmp_path, git, _written("a.txt", "far/c.txt") + "@@TURN@@TOOL run_command " + HOLD,
             names=("a.txt", "far/c.txt"))
    far, was = shlex.quote(str(ws.dir / "far")), shlex.quote(str(tmp_path / "far-was"))
    mounts.do("cp -a %s %s && %s -t tmpfs tmpfs %s && cp -a %s/. %s/" %
              (far, was, shlex.quote(mount_program()), far, was, far))
    mounts.enter(ws, tmp_path, monkeypatch)
    _killed_while_the_last_holds(ws)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "far/c.txt") == {"a.txt": _his("a.txt"), "far/c.txt": "run\n"}, screen


# @scenario SC-ai-open-run-34
@MOUNTING
@GIT
def test_a_folder_mounted_over_one_of_the_project_is_left(tmp_path, git, mounts, monkeypatch):
    """After the kill an older folder lies over one of the project: its files changed before the run began."""
    old = tmp_path / "old"
    old.mkdir()
    (old / "b.txt").write_text("an old one\n")
    ws = _ws(tmp_path, git, _written("a.txt") + "@@TURN@@TOOL run_command " + HOLD, names=("a.txt", "dir/b.txt"))
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox starts nothing in a folder that holds such a mount
    monkeypatch.setenv("XWPE_TEST_CONTAIN_FORCE", "none")    # and the run may ask before its command
    over = str(ws.dir / "dir")
    mounts.enter(ws, tmp_path, monkeypatch)
    _killed_while_the_last_holds(ws)
    mounts.do("%s --bind %s %s" % (shlex.quote(mount_program()), shlex.quote(str(old)), shlex.quote(over)))
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "dir/b.txt") == {"a.txt": _his("a.txt"), "dir/b.txt": "an old one\n"}, screen


class GitOff:
    """The real git behind a name of the row's own: while off(how) stands it ends as @how says and asks nothing.  One
    that runs, but ends at every question about the project, still says its version."""

    AT_A_QUESTION = 'case " $* " in *" --version "*) ;; *) %s ;; esac'
    ENDS = {"missing": "exit 127", "cannot run": "exit 126", "broken config": AT_A_QUESTION % "exit 128",
            "killed": AT_A_QUESTION % "kill -9 $$",
            "broken at its version too": "exit 128", "killed at its version too": "kill -9 $$"}

    def __init__(self, tmp_path, ws):
        self.dir = tmp_path.parent / (tmp_path.name + ".goff")
        self.dir.mkdir()
        self.how = self.dir / "how"
        self.how.write_text("")
        program = self.dir / "git"
        program.write_text("#!/bin/sh\nhow=$(cat %s)\neval \"$how\"\nexec %s \"$@\"\n" %
                           (shlex.quote(str(self.how)), shlex.quote(host_git.real_path())))
        program.chmod(0o755)
        ws.env.update(PATH=str(self.dir) + ":" + os.environ.get("PATH", ""), XWPE_AI_CONTAIN_READ=str(self.dir))

    def off(self, how):
        self.how.write_text(self.ENDS[how])

    def on(self):
        self.how.write_text("")


NOT_NOW = "this review cannot be shown now"
STAYS = "changeset review stays"


def _cannot_be_shown(ws, s, why, count=1, then="when git works again"):
    """He opened it: it stays, one line says why and what to do, and nothing was called empty."""
    assert wait_until(s, lambda: ws.trace().count(STAYS) == count, 60, what="the review to stay"), \
        ws.trace()[-1500:] + shown(s)
    for words in (NOT_NOW, why, then):
        assert wait_pane_words(s, words, 20), words + "\n" + shown(s)
    assert "changeset empty" not in ws.trace()


def _offered(ws, s):
    assert wait_screen(s, CUT_OFF, 30), shown(s)


# @scenario SC-ai-open-run-36
@pytest.mark.parametrize("how, why, answer", [
    ("missing", "git did not start", "r"), ("missing", "git did not start", "a"),
    ("missing", "git did not start", "f"), ("cannot run", "git did not start", "r"),
    ("broken config", "git did not answer", "r"), ("killed", "git did not answer", "r"),
    ("broken at its version too", "git did not answer", "r"), ("killed at its version too", "git did not answer", "r")])
def test_a_git_that_is_not_there_at_the_next_start_costs_no_review(tmp_path, how, why, answer):
    """Only a command wrote, so nobody but git knows what: the review waits in the session, over another start, and is
    answered as after any kill once git is back."""
    ws = _ws(tmp_path, True, _written("a.txt", "b.txt") + "; " + HOLD)
    git = GitOff(tmp_path, ws)
    _killed_while_the_last_holds(ws)
    git.off(how)
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        _cannot_be_shown(ws, s, why)
        s.open_question_by_key()
        _cannot_be_shown(ws, s, why, count=2)
        _kill(s)
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        _cannot_be_shown(ws, s, why)
        git.on()
        s.open_question_by_key()
        ws.opens()
        assert "a.txt" in shown(s) and "b.txt" in shown(s), shown(s)
        ws.answer(answer)
        if answer == "f":
            says_to_each(ws, lambda question: "n")
        back = {n: _his(n) for n in ("a.txt", "b.txt")}
        want = {n: "run\n" for n in back} if answer == "a" else back
        assert wait_until(s, lambda: _texts(ws, *back) == want, 60, what="his answer"), shown(s)
        assert wait_until(s, lambda: not list(ws.top.glob("state/xwpe/checkpoints/*/open")), 30, what="the run's end"), \
            ws.trace()[-1500:]


# @scenario SC-ai-open-run-37
def test_without_git_in_the_project_a_missing_git_hides_no_review(tmp_path):
    """The walk answers for a project without git: the review is shown at once."""
    ws = _ws(tmp_path, False, _written("a.txt") + "; " + HOLD)
    git = GitOff(tmp_path, ws)
    _killed_while_the_last_holds(ws)
    git.off("missing")
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt") == {"a.txt": _his("a.txt")} and NOT_NOW not in screen, screen


# @scenario SC-ai-open-run-38
def test_a_sandbox_that_refuses_git_costs_no_review(tmp_path):
    """The refusal is said with its own words, and the next start has the review."""
    ws = _ws(tmp_path, True, _written("a.txt") + "; " + HOLD)
    _killed_while_the_last_holds(ws)
    normal = dict(ws.env)
    ws.env.update(git_questions.sandbox_refused("take-up"))
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        _cannot_be_shown(ws, s, "the sandbox that holds git could not be started")
        _kill(s)
    ws.env = normal
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt") == {"a.txt": _his("a.txt")}, screen


# @scenario SC-ai-open-run-61
def test_after_a_quit_with_a_review_git_could_not_read_no_editor_is_said_to_have_ended(tmp_path):
    """He quit: the next start says that a review was left, there and when he opens it."""
    ws = _ws(tmp_path, True, _written("a.txt") + "; " + HOLD)
    git = GitOff(tmp_path, ws)
    with ws.start() as s:
        ws.ask()
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the run at work")
        git.off("broken config")
        (ws.dir / "go").write_text("on\n")
        ws.owed()
        if gui_owner.REVIEW_SETTLED not in ws.trace():
            s.open_question_by_key()
        assert wait_until(s, lambda: STAYS in ws.trace(), 60, what="the review to stay"), ws.trace()[-1500:] + shown(s)
        s.key(ALT_X, delay=0.8)
        assert s.ended_within(60) == 0, shown(s)
    git.on()
    with ws.start() as s:
        assert wait_screen(s, "A review was left for later", 30), shown(s)
        assert CUT_OFF not in shown(s), shown(s)
        ws.open_it()
        assert CUT_OFF not in shown(s) and "you left for later" in shown(s), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: _texts(ws, "a.txt") == {"a.txt": _his("a.txt")}, 60, what="the revert"), shown(s)


# @scenario SC-ai-open-run-39
@needs("nsenter", "fact:namespaces", "fact:bind-mount")
def test_a_mount_the_sandbox_refuses_costs_no_review(tmp_path, mounts, monkeypatch):
    """A folder lies over one of the project at the next start; when he has taken it away the review opens."""
    old, away = tmp_path / "old", tmp_path / "away"
    old.mkdir()
    away.mkdir()
    ws = _ws(tmp_path, True, _written("a.txt") + "; " + HOLD, names=("a.txt", "dir/b.txt"))
    over = shlex.quote(str(ws.dir / "dir"))
    mounts.enter(ws, tmp_path, monkeypatch)
    _killed_while_the_last_holds(ws)
    mounts.do("%s --bind %s %s" % (shlex.quote(mount_program()), shlex.quote(str(old)), over))
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        _cannot_be_shown(ws, s, "git did not start")
        mounts.do("%s --move %s %s" % (shlex.quote(mount_program()), over, shlex.quote(str(away))))
        s.open_question_by_key()
        ws.opens()
        ws.answer("r")
        assert wait_until(s, lambda: _texts(ws, "a.txt") == {"a.txt": _his("a.txt")}, 60, what="his text"), shown(s)


class SmallRooms:
    """A small disk over the folder where a running editor lets its git work, in the mounts of the row."""

    SIZE = 4 * 2 ** 20
    BLOCK = 4096

    def __init__(self, ws, tmp_path, mounts):
        self.mounts, self.away = mounts, tmp_path / "small-away"
        self.away.mkdir()
        self.rooms = pathlib.Path(gui_owner.editor_run_folder(ws.ui, 30)) / "rooms"
        mounts.do("mkdir -p -m 700 %s && %s -t tmpfs -o size=%d,mode=700 tmpfs %s" %
                  (shlex.quote(str(self.rooms)), shlex.quote(mount_program()), self.SIZE, shlex.quote(str(self.rooms))))

    def leave(self, blocks):
        """Write until only @blocks are free."""
        seen = pathlib.Path(procinfo.path_as_seen_by(self.mounts.holder.pid, self.rooms))
        with open(seen / "filler", "wb", buffering=0) as fh:
            while os.statvfs(seen).f_bavail > blocks:
                fh.write(b"x" * self.BLOCK)

    def gone(self):
        """The folder is on the large disk again."""
        self.mounts.do("%s --move %s %s" % (shlex.quote(mount_program()), shlex.quote(str(self.rooms)),
                                            shlex.quote(str(self.away))))


# @scenario SC-ai-open-run-41
@needs("nsenter", "fact:namespaces", "fact:bind-mount")
@pytest.mark.parametrize("blocks", [0, 150], ids=["the-pack-does-not-fit", "its-texts-do-not-fit"])
def test_a_full_disk_while_git_unpacks_costs_no_review(tmp_path, mounts, monkeypatch, blocks):
    """The pack is whole and there is no room for the many texts in it: that is no loss.  The review waits, the pane
    says that room is missing, and with room it opens in the same session."""
    many = ["many/%03d.txt" % i for i in range(300)]
    ws = _ws(tmp_path, True, _written("a.txt") + "; " + HOLD, names=("a.txt", *many))
    for name in many:
        (ws.dir / name).write_text("not committed " + name + "\n")
    mounts.enter(ws, tmp_path, monkeypatch)
    _killed_while_the_last_holds(ws)
    with ws.start() as s:
        _offered(ws, s)
        disk = SmallRooms(ws, tmp_path, mounts)
        disk.leave(blocks)
        s.open_question_by_key()
        _cannot_be_shown(ws, s, "there was no room to unpack what git needs", then="make room there")
        disk.gone()
        s.open_question_by_key()
        ws.opens()
        assert "a.txt" in shown(s) and "many/" not in shown(s), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: _texts(ws, "a.txt") == {"a.txt": _his("a.txt")}, 60, what="his text"), shown(s)
    assert all((ws.dir / name).read_text() == "not committed " + name + "\n" for name in many)


# @scenario SC-ai-open-run-40
@pytest.mark.parametrize("how", ["damaged", "missing"])
def test_what_git_needs_is_gone_and_no_file_is_known_is_ended_by_his_a(tmp_path, how):
    """Only git could have told what the command changed, and what it needs is gone: that is said, his Esc and a kill
    leave the review, his a ends it with the files as they are, and the next start offers nothing."""
    ws = _ws(tmp_path, True, _written("a.txt") + "; " + HOLD)
    _killed_while_the_last_holds(ws)
    base = next(ws.top.glob("state/xwpe/checkpoints/*/base"))
    if how == "damaged":
        base.write_bytes(base.read_bytes()[:-30])
    else:
        base.unlink()
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        ws.opens()
        for words in ("this review is lost", "touched no file of your project", "a = keep the files as they are"):
            assert wait_pane_words(s, words, 20), shown(s)
        assert "changeset empty" not in ws.trace()
        ws.answer("\033")
        assert wait_until(s, lambda: "changeset review left" in ws.trace(), 30, what="his Esc"), shown(s)
        _kill(s)
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        ws.opens()
        ws.answer("a")
        assert wait_until(s, lambda: not list(base.parent.parent.glob("*/open")), 30, what="the review's end"), \
            ws.trace()[-1500:] + shown(s)
        assert _texts(ws, "a.txt", "b.txt") == {"a.txt": "run\n", "b.txt": _his("b.txt")}, shown(s)
        _kill(s)
    with ws.start() as s:
        in_his_file(s)
        s.key("x", delay=1.0)
        assert CUT_OFF not in shown(s) and WAITS not in ws.trace(), shown(s)


SURELY_OVER_NS = 5 * 10 ** 9    # the last line about the work, and the margin the next editor adds to it
PLANT = "mkdir -p .git/objects .git/refs/heads .git/hooks; echo ref: refs/heads/main > .git/HEAD; "
A_HOOK = "echo : > .git/hooks/pre-commit; chmod 755 .git/hooks/pre-commit; "


def _stopped_at_work(ws, s):
    """The editor stands still from now on, so it writes no more lines, while its command goes on; returns when the last
    line is older than the margin."""
    ws.ask()
    wait_command_at_work(ws, s)
    _wait_said(ws, ws.dir / "began")
    s.kill_editor(signal.SIGSTOP)
    _a_tick_after(s, ws.dir / "began", SURELY_OVER_NS)


def _set_aside(ws):
    """The .git folders that the start after a kill took out of the project."""
    return list(ws.top.glob("state/xwpe/ai-held/*/*-.git"))


# @scenario SC-ai-open-run-62
@GIT
def test_a_git_folder_he_made_where_no_date_proves_it_comes_back_by_his_hand(tmp_path, git):
    """Without namespaces the command can outlive the editor, and macOS lets any program set the date a folder was
    made on: his new .git is set aside there, and the pane says how it comes back.  Back in its place it stays, the
    review opens, and his answer ends it."""
    ws = _ws(tmp_path, git, _written("a.txt") + "; " + HOLD, XWPE_AI_CONTAIN_FORCE="no-bwrap")
    with ws.start() as s:
        _stopped_at_work(ws, s)
        _kill(s)
    if git:
        (ws.dir / ".git").rename(tmp_path / "old-history")
    host_git.run(["init", "-q", "."], cwd=ws.dir, check=True)
    his = (ws.dir / ".git").stat().st_ino
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        if git:
            assert wait_until(s, lambda: STAYS in ws.trace(), 60, what="the review that waits for a git"), ws.trace()[-1500:]
        else:
            ws.opens()
        assert not (ws.dir / ".git").exists() and len(_set_aside(ws)) == 1, shown(s)
        said = " ".join(pane_text_with_history(s, ["move it back from the folder named above", COMES_BACK]))
        assert "move it back from the folder named above" in said and COMES_BACK in said, said
        _set_aside(ws)[0].rename(ws.dir / ".git")
        if git:
            s.open_question_by_key()
            ws.opens()
        ws.answer("a" if git else "r")
        assert wait_until(s, lambda: not list(ws.top.glob("state/xwpe/checkpoints/*/open")), 90, what="the run's end"), \
            ws.trace()[-1500:] + shown(s)
        assert _texts(ws, "a.txt") == {"a.txt": "run\n" if git else _his("a.txt")}, shown(s)
        assert (ws.dir / ".git").stat().st_ino == his


# @scenario SC-ai-open-run-42
@needs("fact:namespaces")
@GIT
def test_a_git_folder_he_made_after_the_kill_is_his(tmp_path, git):
    """The editor is killed while a command works, and he begins a repository of his own there: it stays where it is and
    the start after his answer offers nothing.  Without git before, the review names the file and gives his text back;
    where he took the old history away, the review says that what it needs is gone, and his a ends it."""
    ws = _ws(tmp_path, git, _written("a.txt") + "; " + HOLD)
    with ws.start() as s:
        _stopped_at_work(ws, s)
        _kill(s)
        _keeper_spoke(s, ws)            # a .git made while the command still ends may be the command's
    if git:
        (ws.dir / ".git").rename(tmp_path / "old-history")
    host_git.run(["init", "-q", "."], cwd=ws.dir, check=True)
    his = (ws.dir / ".git").stat().st_ino
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        ws.opens()
        assert (ws.dir / ".git").exists() and (ws.dir / ".git").stat().st_ino == his, shown(s)
        assert "did not answer" not in shown(s), shown(s)
        assert wait_pane_words(s, "this review is lost", 20) if git else "a.txt" in shown(s), shown(s)
        ws.answer("a" if git else "r")
        assert wait_until(s, lambda: not list(ws.top.glob("state/xwpe/checkpoints/*/open")), 90, what="the run's end"), \
            ws.trace()[-1500:] + shown(s)
        assert _texts(ws, "a.txt") == {"a.txt": "run\n" if git else _his("a.txt")}, shown(s)
        assert (ws.dir / ".git").stat().st_ino == his
        _kill(s)
    with ws.start() as s:
        in_his_file(s)
        s.key("x", delay=1.0)
        assert CUT_OFF not in shown(s) and WAITS not in ws.trace(), shown(s)


# @scenario SC-ai-open-run-43
@pytest.mark.parametrize("hangs", [False, True], ids=["editor answers", "editor hangs"])
def test_a_git_folder_the_command_made_before_the_kill_is_set_aside(tmp_path, hangs):
    """The command made the .git: it does not stay, also when the editor hung for so long before the kill that the .git
    is much younger than its last line.  What tells that one is the hook in it.  The pane says how the .git comes back."""
    plant = "read y < now; " + PLANT + A_HOOK + ": > made; read x < go"
    ws = _ws(tmp_path, False, _written("a.txt") + "; " +
             (": > began; " + plant if hangs else PLANT + ": > made; " + HOLD))
    os.mkfifo(ws.dir / "now")
    with ws.start() as s:
        if hangs:
            _stopped_at_work(ws, s)
            (ws.dir / "now").write_text("now\n")
        else:
            ws.ask()
            wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the run at work")
        assert wait_until(s, (ws.dir / "made").exists, 60, what="the command's .git"), shown(s)
        _kill(s)
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        ws.opens()
        assert not (ws.dir / ".git").exists(), shown(s)
        assert len(_set_aside(ws)) == 1, shown(s)
        said = " ".join(pane_text_with_history(s, [COMES_BACK]))    # the review's lines below can move it out of view
        assert COMES_BACK in said, said


# @scenario SC-ai-open-run-35
@GIT
def test_no_later_line_counts_once_one_could_not_be_written(tmp_path, git):
    """His save's line cannot be written and the disk takes lines again a moment later: none is added, so no later
    time of work can make his save the run's."""
    ws = _ws(tmp_path, git, _written("a.txt") + "; " + HOLD)
    mine = ws.dir / "t.c"
    with ws.start() as s:
        ws.ask()
        wait_answering_asks(s, ws.ai, (ws.dir / "began").exists, 90, what="the command")
        _wait_said(ws, ws.dir / "began")
        record = next((ws.top / "state" / "xwpe" / "checkpoints").glob("*/open"))
        in_his_file(s)
        record.chmod(0o400)
        s.key("// mine\r", delay=0.4)
        text = s.saved_text("\033OQ", path=str(mine))
        assert wait_until(s, lambda: "open run: a line could not be added" in ws.trace(), 30, what="the line"), ws.trace()[-1500:]
        record.chmod(0o600)
        _a_tick_after(s, mine, A_LATER_LINE_NS)
        assert "// mine" in text, shown(s)
        _kill(s)
    ws.s, ws.ai = _another(ws, "next")        # a start on t.c writes the row's own text into it
    with ws.s as s:
        assert wait_screen(s, CUT_OFF, 30), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=" in ws.trace(), 90, what="the revert"), \
            ws.trace()[-1500:] + shown(s)
        assert wait_screen(s, "reverted", 20), shown(s)
        assert _texts(ws, "a.txt", "t.c") == {"a.txt": _his("a.txt"), "t.c": text}, shown(s)
