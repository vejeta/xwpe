"""After a kill, the process that stays beside a command says when the editor went and when the command was over.

The editor says once a second that a command of the run is at work, so what was written in the last second before a
kill has no line of its own.  The keeper of the command (xwpe-keep.c) sees the editor go and writes that moment into
the file `gone` of the open run (we_ai_gone.h).  What was written up to there is the run's; what is written after it
is his.  A file that is not whole, or is of another run, counts for nothing.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_open_run_gone.py
"""
import os
import re
import signal

import pytest

import host_git
import procinfo
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_open_run import wait_command_at_work
from test_ai_open_run_dated import (A_HOOK, GIT, HOLD, PLANT, TICKS_NS, _a_tick_after, _his, _hosted, _kill,
                                    _let_it_act, _lines, _offered, _r_at_the_next_start, _stopped_at_work, _texts, _wait_said, _ws,
                                    _written)
from host_tools import needs
from wpe_driver import ALT, no_sandbox_here, pane_text_with_history, wait_trace, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

MANY = tuple("src/f%d.txt" % i for i in range(400))
WRITES_MANY = "for i in $(seq 0 399); do echo run > src/f$i.txt; done"
A_SECOND_NS = 10 ** 9
LATE_NS = 400 * 10 ** 6         # later than a keeper may be and still be believed (KEEP_LATE_MS in xwpe-keep.c)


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


def _keeper(s, ws):
    """The one process beside the editor that holds the keepers' file."""
    keepers = [pid for pid in procinfo.holders_of(str(_gone_file(ws))) if pid != s.proc.pid]
    assert len(keepers) == 1, _keeper_account(s, ws)
    return keepers[0]


def _keeper_spoke(s, ws):
    """The command is over and its keeper has said so."""
    assert wait_until(s, lambda: _said(ws, "e"), 10, what="the keeper's lines"), \
        "no keeper spoke\n" + _keeper_account(s, ws)


def _killed_right_after(ws, s, wrote):
    """The editor says that the command is at work and says no more; then the command writes; then the editor is killed."""
    ws.ask()
    wait_command_at_work(ws, s)
    said = len(_lines(ws, "a"))
    assert wait_until(s, lambda: len(_lines(ws, "a")) > said, 30, what="a line about the work"), ws.trace()[-1500:]
    s.kill_editor(signal.SIGSTOP)
    (ws.dir / "go").write_text("go on\n")
    assert wait_until(s, (ws.dir / "wrote").exists, 30, what="the command's writes"), shown(s)
    last = max(_lines(ws, "a"))
    assert all((ws.dir / name).stat().st_ctime_ns > last for name in wrote), "the row wrote before the last line"
    _kill(s)


def _then(writes):
    """A command that writes when it is told to and then works on."""
    return ": > began; read x < go; %s; : > wrote; read y < go" % writes


# @scenario SC-ai-open-run-50
def test_what_was_written_up_to_the_kill_comes_back(tmp_path):
    """A command wrote 400 files after the editor's last line about it, and the editor was killed then.  With git: a
    checkpoint of copies does not hold the old texts of these files."""
    ws = _ws(tmp_path, True, _then(WRITES_MANY), names=MANY)
    with ws.start() as s:
        _killed_right_after(ws, s, MANY)
        _keeper_spoke(s, ws)
    screen = _r_at_the_next_start(ws)
    left = [n for n, text in _texts(ws, *MANY).items() if text != _his(n)]
    assert not left, "%d files of 400 were left\n%s" % (len(left), screen)


# @scenario SC-ai-open-run-51
@GIT
def test_what_he_writes_right_after_the_kill_is_his(tmp_path, git):
    """50 ms after the end he changes one file the command had changed and one it had not: both stay."""
    ws = _ws(tmp_path, git, _then(_written("a.txt", "b.txt")))
    with ws.start() as s:
        _killed_right_after(ws, s, ("a.txt", "b.txt"))
        _keeper_spoke(s, ws)
        _a_tick_after(s, ws.dir / "wrote", TICKS_NS)
        for name in ("b.txt", "c.txt"):
            (ws.dir / name).write_text("mine\n")
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt", "c.txt") == {"a.txt": _his("a.txt"), "b.txt": "mine\n", "c.txt": "mine\n"}, screen


def _no_file(at, _text):
    at.unlink()


def _cut_in_the_middle(at, text):
    lines = text.split("\n")
    at.write_text("\n".join(lines[:3]) + "\n" + lines[3][:-1])


def _of_another_run(at, text):
    lines = text.split("\n")
    other = lines[1][:-1] + ("1" if lines[1][-1] != "1" else "2")      # as long as this run's name
    at.write_text("\n".join([lines[0], other] + lines[2:]))


def _not_a_line(at, text):
    at.write_text(text + "g today\n")


# @scenario SC-ai-open-run-52
@pytest.mark.parametrize("spoil", [_no_file, _cut_in_the_middle, _of_another_run, _not_a_line],
                         ids=["no file", "cut", "another run's", "a foreign line"])
def test_a_word_that_is_not_whole_or_not_of_this_run_counts_for_nothing(tmp_path, spoil):
    """What was written after the last line is a doubt then, as without a keeper: r leaves it."""
    ws = _ws(tmp_path, True, _then(_written("a.txt")))
    with ws.start() as s:
        _killed_right_after(ws, s, ("a.txt",))
        _keeper_spoke(s, ws)
        at = _gone_file(ws)
        spoil(at, at.read_text())
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt") == {"a.txt": "run\n"}, screen


# @scenario SC-ai-open-run-53
def test_a_keeper_that_was_killed_too_leaves_the_last_second_a_doubt(tmp_path):
    ws = _ws(tmp_path, True, _then(_written("a.txt")))
    with ws.start() as s:
        ws.ask()
        wait_command_at_work(ws, s)
        _wait_said(ws, ws.dir / "began")
        s.kill_editor(signal.SIGSTOP)
        os.kill(_keeper(s, ws), signal.SIGKILL)
        (ws.dir / "go").write_text("go on\n")
        assert wait_until(s, (ws.dir / "wrote").exists, 30, what="the command's write"), shown(s)
        _kill(s)
    assert _said(ws, "g") == []
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt") == {"a.txt": "run\n"}, screen


# @scenario SC-ai-open-run-54
@GIT
def test_what_changed_while_the_editor_hung_stays_a_doubt(tmp_path, git):
    """The editor hangs, he works on elsewhere, and then he kills it: nothing tells his change from the command's."""
    ws = _ws(tmp_path, git, _written("a.txt") + "; " + HOLD)
    with ws.start() as s:
        _stopped_at_work(ws, s)
        (ws.dir / "b.txt").write_text("mine\n")
        _kill(s)
        _keeper_spoke(s, ws)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": _his("a.txt"), "b.txt": "mine\n"}, screen


# @scenario SC-ai-open-run-55
@requires("enable-ai-agent-host")
def test_the_keeper_of_a_hosted_engine_speaks_for_the_run_that_is_open(tmp_path):
    """The engine's own shell writes after the last line about it; its keeper was made before the run's files were."""
    ws = _hosted(tmp_path, True, False,
                 act='open("a.txt", "w").write("run\\n"); open("wrote", "w").close(); open("act").read()')
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: _lines(ws, "a"), 90, what="a line about the work"), ws.trace()[-1500:] + shown(s)
        s.kill_editor(signal.SIGSTOP)
        _let_it_act(s, ws)
        assert wait_until(s, (ws.dir / "wrote").exists, 30, what="the engine's write"), shown(s)
        _kill(s)
        _keeper_spoke(s, ws)
    last = max(_lines(ws, "a"))
    screen = _r_at_the_next_start(ws)
    assert _said(ws, "g") == [] or min(_said(ws, "g")) > last, "the keeper wrote a moment before the last line"
    assert _texts(ws, "a.txt") == {"a.txt": _his("a.txt")}, screen


# @scenario SC-ai-open-run-58
@GIT
def test_a_keeper_that_woke_late_does_not_take_his_change(tmp_path, git):
    """The keeper stands still when the editor is killed (a machine that is too busy), he saves a file elsewhere, and
    only then the keeper goes on, still within the time an editor may be silent: his file stays."""
    ws = _ws(tmp_path, git, _written("a.txt") + "; " + HOLD)
    with ws.start() as s:
        ws.ask()
        wait_command_at_work(ws, s)
        _wait_said(ws, ws.dir / "began")
        keeper = _keeper(s, ws)
        said = len(_lines(ws, "a"))
        assert wait_until(s, lambda: len(_lines(ws, "a")) > said, 30, what="a line about the work"), ws.trace()[-1500:]
        os.kill(keeper, signal.SIGSTOP)
        try:
            _kill(s)
            (ws.dir / "b.txt").write_text("mine\n")
            _a_tick_after(s, ws.dir / "b.txt", LATE_NS)
        finally:
            os.kill(keeper, signal.SIGCONT)
        _keeper_spoke(s, ws)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "b.txt") == {"a.txt": _his("a.txt"), "b.txt": "mine\n"}, screen


TWO_TURNS = '''\
import sys, json
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
emit({"type": "system", "subtype": "init", "session_id": "k"})
for name in ("c.txt", "a.txt"):
    sys.stdin.readline()
    call = "t-" + name
    emit({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": call, "name": "Bash",
                                                        "input": {"command": "change " + name}}]}})
    open("act").read()
    open(name, "w").write("run\\n")
    open("wrote-" + name, "w").close()
    if name == "a.txt":
        open("act").read()
    emit({"type": "user", "message": {"role": "user", "content": [
        {"type": "tool_result", "tool_use_id": call, "is_error": False, "content": "done"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
sys.stdin.read()
'''


# @scenario SC-ai-open-run-59
@requires("enable-ai-agent-host")
def test_the_keeper_of_an_engine_speaks_for_its_second_run(tmp_path):
    """The engine lives through two runs, the first one kept by him: its keeper writes into the file of the second."""
    ws = _hosted(tmp_path, True, False)
    (ws.dir / "engine.py").write_text(TWO_TURNS)
    ws.commit("engine.py")
    with ws.start() as s:
        ws.ask()
        _let_it_act(s, ws)
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1500:]
        first = _gone_file(ws)
        in_his_file(s)
        s.key(ALT.AI, delay=0.4)
        s.key("b", delay=1.0)                 # shows what the session changed, and the session goes on
        ws.opens()
        s.open_question_by_key()
        ws.answer("a")
        assert wait_trace(s, ws.ai, "changeset keep all", 20), ws.trace()[-800:]
        ws.ask("and again")
        assert wait_until(s, lambda: _gone_file(ws) not in (None, first) and _lines(ws, "a"), 90,
                          what="a line about the second run's work"), ws.trace()[-1500:] + shown(s)
        s.kill_editor(signal.SIGSTOP)
        (ws.dir / "act").write_text("go on\n")
        assert wait_until(s, (ws.dir / "wrote-a.txt").exists, 30, what="the engine's write"), shown(s)
        _kill(s)
        _keeper_spoke(s, ws)
    screen = _r_at_the_next_start(ws)
    assert _texts(ws, "a.txt", "c.txt") == {"a.txt": _his("a.txt"), "c.txt": "run\n"}, screen


# A program a command runs: one line for each descriptor it was given, "number device inode is-a-socket".  Every
# system answers fstat; a listing of /dev/fd names what a descriptor leads to on some only.
HELD_OPEN = """\
import os, stat
for number in range(1024):
    try:
        held = os.fstat(number)
    except OSError:
        continue
    print(number, held.st_dev, held.st_ino, int(stat.S_ISSOCK(held.st_mode)))
"""


# @scenario SC-ai-open-run-60
def test_a_command_has_no_way_to_the_keepers_file(tmp_path):
    """Neither the file nor the keeper's socket is open in a command, and where a sandbox holds the command the folder
    of the file is not there for it."""
    ws = _ws(tmp_path, True, "python3 held.py > open-here; ls -a %s > folder; %s"
             % (tmp_path / "state" / "xwpe" / "checkpoints", HOLD))
    (ws.dir / "held.py").write_text(HELD_OPEN)
    with ws.start() as s:
        ws.ask()
        wait_command_at_work(ws, s)
        assert _gone_file(ws), "the run has no file for its keepers"
        name, gone = _gone_file(ws).parent.name, _gone_file(ws).stat()
        unheld = no_sandbox_here() and "agent containment=UNCONTAINED" in ws.trace()
        _kill(s)
    held = [[int(word) for word in line.split()] for line in (ws.dir / "open-here").read_text().splitlines()]
    assert 1 in [row[0] for row in held], held
    assert [gone.st_dev, gone.st_ino] not in [row[1:3] for row in held], held
    assert not [row for row in held if row[3]], held
    if not unheld:                                  # with no sandbox a command reads every folder of the user's
        listed = (ws.dir / "folder").read_text()
        assert name not in listed, listed


# @scenario SC-ai-open-run-56
@pytest.mark.parametrize("hook", [pytest.param(False, id="harmless", marks=needs("fact:namespaces")),
                                  pytest.param(True, id="a hook")])
def test_a_git_folder_he_made_a_second_after_the_kill(tmp_path, hook):
    """The command was over when he made it, and the keeper said so: it stays.  One with a hook in it is set aside also
    then: the keeper saw the sandbox end, and not each program in it, so the date alone is no proof."""
    ws = _ws(tmp_path, False, _written("a.txt") + "; " + HOLD)
    with ws.start() as s:
        ws.ask()
        wait_command_at_work(ws, s)
        _wait_said(ws, ws.dir / "began")
        _kill(s)
        _keeper_spoke(s, ws)
        (ws.top / "over").mkdir()
        (ws.top / "over" / "now").write_text("")
        _a_tick_after(s, ws.top / "over" / "now", A_SECOND_NS)
    if hook:
        host_git.run(["init", "-q", "."], cwd=ws.dir, check=True)
        (ws.dir / ".git" / "hooks").mkdir(exist_ok=True)
        (ws.dir / ".git" / "hooks" / "pre-commit").write_text(":\n")
        (ws.dir / ".git" / "hooks" / "pre-commit").chmod(0o755)
    else:
        host_git.run(["init", "-q", "."], cwd=ws.dir, check=True)
    his = (ws.dir / ".git").stat().st_ino
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        ws.opens()
        if hook:
            assert not (ws.dir / ".git").exists(), shown(s)
            said = " ".join(pane_text_with_history(s, ["and a in it ends it"]))
            assert "and a in it ends it" in said, said
        else:
            assert (ws.dir / ".git").exists() and (ws.dir / ".git").stat().st_ino == his, shown(s)


# @scenario SC-ai-open-run-57
def test_a_git_folder_of_the_commands_last_moment_is_set_aside(tmp_path):
    """The command makes one with a hook just before the kill: the keeper's later moment does not make it his."""
    plant = PLANT + A_HOOK.rstrip("; ")
    ws = _ws(tmp_path, False, _then(plant))
    with ws.start() as s:
        _killed_right_after(ws, s, ())
        _keeper_spoke(s, ws)
    with ws.start() as s:
        _offered(ws, s)
        s.open_question_by_key()
        ws.opens()
        assert not (ws.dir / ".git").exists(), shown(s)
        assert len(list(ws.top.glob("state/xwpe/ai-held/*/*-.git"))) == 1, shown(s)
