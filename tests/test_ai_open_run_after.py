"""After an editor that ended while the assistant worked: what is his, who gets the review, and what cannot be read.

The five ends themselves are in test_ai_open_run.py.  Here he works in his files before the next start, starts two
editors, or the folder the dead editor left is not whole.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_open_run_after.py
"""
import os
import re
import shutil
import signal
import subprocess

import pytest

import gui_owner
import host_git
import procinfo
from build_config import requires
from git_standin import GitAtText, GitStandin
from test_ai_host_review_turn import in_his_file, shown
from test_ai_open_run import CUT_OFF, HIS, READS_ON, RUNS, TURN_ENDS, Cut, _reverts, wait_command_at_work
from test_ai_review_kept import ALT_X, ESC, Ws
from wpe_driver import ALT, OwnWaySession, wait_screen, wait_trace, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]

# An engine that answers a turn and touches no file.
TALKS = '''import sys, json
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
emit({"type": "system", "subtype": "init", "session_id": "k"})
while sys.stdin.readline():
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "only words"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
'''
# Where the stand-in tells of its command, and a request for another one that it puts before it.
TOLD = '    emit({"type": "assistant", "message": {"content": [ran]}})\n'
ASKS_FOR_ANOTHER = '''    emit({"type": "control_request", "request_id": "other", "request": {"subtype": "can_use_tool",
          "tool_name": "Bash", "input": {"command": "sleep 1"}, "tool_use_id": "other"}})
'''
FILES = ("open", "base", "steer")
LONG_AGO = (1000000000, 1000000000)


def _another(ws, name):
    """One more editor of his in the same folder, on a file of its own; returns it and where its trace is."""
    ai = ws.top / (name + ".trace")
    env = dict(ws.env, XWPE_AI_TRACE=str(ai), XWPE_UI_TRACE=str(ws.top / (name + ".ui")))
    return OwnWaySession(str(ws.dir), "his other file\n", env_extra=env, filename=name + ".txt", rows=50), ai


def _killed_at_work(ws):
    with ws.start():
        ws.works()
        ws.end("SIGKILL")
    return ws


def _next_start_names(ws, *names):
    ws.offered()
    ws.open_it()
    for name in names:
        assert name in shown(ws.s), name + " is not named:\n" + shown(ws.s)


MANY = 400


def _many(tmp_path, git, command):
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command " + command + "@@TURN@@DONE ok")
    names = ["m%03d.txt" % i for i in range(MANY)]
    for name in names:
        (ws.dir / name).write_text("his " + name + "\n")
    os.mkfifo(ws.dir / "go")
    if git:
        ws.commit(*names)
    return ws, names


# @scenario SC-ai-open-run-18
@pytest.mark.parametrize("copies, stops_at", [("none-made", "m001.txt"), ("some-made", "m200.txt")],
                         ids=["none-made", "some-made"])
def test_a_kill_right_after_a_big_run_loses_no_old_text(tmp_path, copies, stops_at):
    """The list of what the run changed is on disk, the old texts are still git's: r at the next start needs no copy.
    The copying is held at the text of one file, in the first of its steps or in a later one.  The run removes a file of
    the first step and one of the last: only the list says that git has the text of a file that is gone."""
    ws, names = _many(tmp_path, True, "for f in m*.txt; do echo run > $f; done; rm m000.txt m399.txt")
    held = GitAtText(tmp_path)
    ws.standin = held
    ws.env.update(held.env())
    held.hold_text(host_git.run(["rev-parse", "HEAD:" + stops_at], cwd=ws.dir, check=True,
                                stdout=subprocess.PIPE, text=True).stdout.strip())
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: "changeset kept files=%d pending=" % MANY in ws.trace(), 120, what="the list"), ws.trace()[-1500:]
        assert wait_until(s, held.held_pids, 60, what="the copying at " + stops_at), ws.trace()[-1500:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    held.release()
    left = int(re.findall(r"changeset kept files=%d pending=(\d+)" % MANY, ws.trace())[-1])
    if copies == "none-made":
        assert left == MANY, "%d copies were made before the kill" % (MANY - left)
    else:
        assert 0 < left < MANY, "%d of %d copies were left at the kill: not some of them" % (left, MANY)
    held.trace_path.write_text("")
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30) or wait_screen(s, "ended while the assistant worked", 10), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 120, what="the revert"), shown(s)
        wrong = [n for n in names if not (ws.dir / n).exists() or (ws.dir / n).read_text() != "his " + n + "\n"]
        assert not wrong, "%d files did not come back: %s\n%s" % (len(wrong), wrong[:5], shown(s))


def _said_at_work_since(ws, stamp_ns):
    """The file of the open run holds a line about the work that is younger than @stamp_ns."""
    for d in (ws.top / "state" / "xwpe" / "checkpoints").iterdir():
        for sec, nsec in re.findall(r"^d [ae] (\d+) (\d+) ", (d / "open").read_text() if (d / "open").exists() else "",
                                    re.M):
            if int(sec) * 10 ** 9 + int(nsec) >= stamp_ns:
                return True
    return False


def _killed_after_the_writes(ws, names, last):
    """The editor is killed while a command still runs, after @last was written and the run's file said so."""
    with ws.start() as s:
        ws.ask()
        wait_command_at_work(ws, s)
        stamp = (ws.dir / "began").stat().st_ctime_ns       # the command writes it after the last file
        assert wait_until(s, lambda: _said_at_work_since(ws, stamp), 30, what="a line about the work"), ws.trace()[-1500:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    touched = [n for n in names if (ws.dir / n).read_text() == "run\n"]
    assert len(touched) == int(last[1:4]) + 1
    return touched


def _listed(ws):
    """The names in the list the review was made from; its rows scroll away."""
    at = ws.top / "state" / "xwpe" / "checkpoints"
    text = "".join((d / "review").read_text() for d in at.iterdir() if (d / "review").exists())
    return set(re.findall(r"/(m\d+\.txt)$", text, re.M))


# @scenario SC-ai-open-run-19
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("when", ["after-the-command", "in-the-middle"])
def test_a_kill_before_anyone_looked_still_gives_back_what_a_command_changed(tmp_path, git, when):
    """Nobody saw how the command left its files, but it changed each one while it was at work: r gives back all of
    them, and takes away the file it made.  Only what the editor itself wrote into the folder is left."""
    write = "for f in m*.txt; do echo run > $f; [ $f = %s ] && break; done"
    hold = ": > began; read x < go"
    if when == "after-the-command":
        last, command = "m399.txt", write % "m399.txt" + "@@TURN@@TOOL run_command " + hold
    else:
        last, command = "m199.txt", write % "m199.txt" + "; " + hold
    ws, names = _many(tmp_path, git, command)
    touched = _killed_after_the_writes(ws, names, last)
    with ws.start() as s:
        assert wait_screen(s, "ended while the assistant worked", 30), shown(s)
        ws.open_it()
        assert _listed(ws) == set(touched), "%d are named, the run wrote %d" % (len(_listed(ws)), len(touched))
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=" in ws.trace(), 120, what="the revert"), \
            ws.trace()[-1500:] + shown(s)
        assert wait_until(s, lambda: "changeset way back files=" in ws.trace(), 40, what="the end"), shown(s)
        want = lambda n: ["his " + n + "\n"] if git else ["his " + n + "\n", "run\n"]   # without git the old text of a
        assert [n for n in names if (ws.dir / n).read_text() not in want(n)] == []     # file may not be held
        assert not (ws.dir / "began").exists(), "the run's new file is still there\n" + shown(s)
        left = int(re.findall(r"revert all failed=0 kept=(\d+)", ws.trace())[-1])
        assert not git or left <= 2, "more than the editor's own two files were left\n" + shown(s)


# @scenario SC-ai-open-run-20
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("doubt", ["open-other-boot:1", "open-clock-set:1"], ids=["open-other-boot", "open-clock-set"])
def test_no_date_counts_after_another_boot_or_a_clock_that_was_set(tmp_path, git, doubt):
    """The times cannot be compared: r leaves what only a command changed, and each file is named."""
    ws, names = _many(tmp_path, git, "for f in m*.txt; do echo run > $f; [ $f = m199.txt ] && break; done; "
                      ": > began; read x < go")
    if doubt.startswith("open-clock-set"):
        ws.env["XWPE_TEST_FAULT"] = doubt           # the first editor: its clock is set back under the run
    touched = _killed_after_the_writes(ws, names, "m199.txt")
    ws.env.pop("XWPE_TEST_FAULT", None)
    if doubt.startswith("open-other-boot"):
        ws.env["XWPE_TEST_FAULT"] = doubt
    with ws.start() as s:
        assert wait_screen(s, "ended while the assistant worked", 30), shown(s)
        ws.open_it()
        assert _listed(ws) == set(touched), "%d are named, the run wrote %d" % (len(_listed(ws)), len(touched))
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=0 kept=" in ws.trace(), 90, what="the revert"), shown(s)
        assert wait_screen(s, "reverted; ", 20) and "ALL changes" not in shown(s), shown(s)
        assert [n for n in names if (ws.dir / n).read_text() == "run\n"] == touched, "a text was taken that may be his"


# @scenario SC-ai-open-run-03
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_what_he_did_after_the_end_is_his(tmp_path, git):
    """He went on by hand before he opened the editor again: his text over the run's, a file of the run he removed,
    a folder he moved in with old files, a folder replaced by its backup.  r touches none of them."""
    ws = Cut(tmp_path, git=git)
    src, spare, moved = ws.dir / "src", tmp_path / "spare", tmp_path / "moved"
    for at, name, text in ((src, "s.txt", "his\n"), (spare, "s.txt", "his backup\n"), (moved, "m.txt", "his old file\n")):
        at.mkdir()
        (at / name).write_text(text)
        os.utime(at / name, LONG_AGO)
    if git:
        ws.commit("src")
    _killed_at_work(ws)
    (ws.dir / "old.txt").write_text("his work after the end\n")
    (ws.dir / "made.txt").unlink()
    shutil.rmtree(src)
    spare.rename(src)
    moved.rename(ws.dir / "moved")
    with ws.start() as s:
        _next_start_names(ws, "old.txt", "s.txt")
        ws.answer("r")
        assert wait_screen(s, "reverted;", 40), shown(s)
        assert (ws.dir / "old.txt").read_text() == "his work after the end\n"
        assert not (ws.dir / "made.txt").exists()
        assert (src / "s.txt").read_text() == "his backup\n"
        assert (ws.dir / "moved" / "m.txt").read_text() == "his old file\n"


# @scenario SC-ai-open-run-04
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_file_he_saved_while_the_run_worked_is_his(tmp_path, git):
    ws = Cut(tmp_path, git=git)
    mine = ws.dir / "t.c"
    with ws.start() as s:
        ws.works()
        in_his_file(s)
        s.key("// mine\r", delay=0.4)
        s.key("\033OQ", delay=0.8)            # F2
        assert wait_until(s, lambda: "// mine" in mine.read_text(), 20, what="his save"), shown(s)
        assert wait_until(s, lambda: "\ns " in ws.open_file().read_text(), 20, what="the line about his save")
        ws.end("SIGKILL")
    text = mine.read_text()
    ws.s, ws.ai = _another(ws, "next")        # a start on t.c writes the row's own text into it
    with ws.s as s:
        _next_start_names(ws, "old.txt")
        ws.answer("r")
        assert wait_until(s, lambda: (ws.dir / "old.txt").read_text() == HIS["old.txt"], 40, what="old.txt back")
        assert wait_screen(s, "reverted;", 40), shown(s)
        assert mine.read_text() == text, "his save is gone"


# @scenario SC-ai-open-run-05
def test_a_second_editor_is_offered_nothing_while_the_run_lives(tmp_path):
    ws = Cut(tmp_path)
    with ws.start():
        ws.works()
        other, ai = _another(ws, "second")
        with other:
            assert wait_screen(other, "his other file", 20), shown(other)
            other._drain(2.0)
            assert "review left" not in gui_owner.trace_text(ai) and CUT_OFF not in shown(other), shown(other)
        assert ws.open_file().exists()
        ws.end("SIGKILL")
    with ws.start():
        _next_start_names(ws, *HIS)


# @scenario SC-ai-open-run-06
def test_of_two_editors_that_start_at_once_one_has_it(tmp_path):
    ws = _killed_at_work(Cut(tmp_path))
    one, a = _another(ws, "one")
    two, b = _another(ws, "two")
    with one, two:
        def one_has_it():
            two._drain(0.2)
            return any("cut_off=1" in gui_owner.trace_text(t) for t in (a, b))
        assert wait_until(one, one_has_it, 30, what="an offer")
        for s in (one, two):
            s._drain(2.0)
        got = [CUT_OFF in shown(s) for s in (one, two)]
        assert sorted(got) == [False, True], got
        holder = one if got[0] else two
        holder.kill_editor(signal.SIGKILL)    # before he opened it: the next start still has it
        assert holder.ended_within(20) is not None
    with ws.start():
        _next_start_names(ws, *HIS)


# @scenario SC-ai-open-run-07
@pytest.mark.parametrize("spoilt", ["cut", "missing"])
def test_without_what_git_needs_the_run_is_told_by_the_files_it_wrote(tmp_path, spoilt):
    """r puts back the file whose copy lies in the folder (git does not track it).  Nobody can say what the others
    were, whether git had them or the run made them, so they are named and r leaves them; none is taken away."""
    ws = Cut(tmp_path)
    mine = ws.dir / "mine.txt"
    mine.write_text("his, unknown to git\n")
    ws.env["XWPE_AI_MOCK_REPLY"] = "TOOL write_file mine.txt\nthe run's\n@@END@@TURN@@" + ws.env["XWPE_AI_MOCK_REPLY"]
    _killed_at_work(ws)
    base = ws.open_file().parent / "base"
    if spoilt == "cut":
        whole = base.read_bytes()
        base.write_bytes(whole[:len(whole) // 2])
    else:
        base.unlink()
    with ws.start() as s:
        _next_start_names(ws, "old.txt", "made.txt", "mine.txt", "what git needs for this run")
        ws.answer("r")
        assert wait_until(s, lambda: mine.read_text() == "his, unknown to git\n", 40, what="his file back"), shown(s)
        assert wait_screen(s, "reverted;", 40), shown(s)
        assert ws.now() == RUNS
        ws.nothing_left()


# @scenario SC-ai-open-run-08
@requires("enable-ai-agent-host")
@pytest.mark.skipif(not procinfo.has_procfs(), reason="this system does not say when a program started")
def test_while_the_engine_of_a_dead_editor_works_nothing_is_offered(tmp_path):
    """The file names a program that lives in the engine's place; when it has ended his key offers the run at once."""
    ws = Cut(tmp_path, "hosted")
    with ws.start():
        ws.works()
        _, pid, word = [line for line in ws.open_file().read_text().splitlines() if line.startswith("p ")][-1].split()
        born = procinfo.start_ticks(int(pid))
        assert born in word, word
        ws.end("SIGKILL")
    engine = subprocess.Popen(["sleep", "600"])
    try:
        with open(ws.open_file(), "a") as fh:
            fh.write("p %d %s\n" % (engine.pid, word.replace(born, procinfo.start_ticks(engine.pid), 1)))
        with ws.start() as s:
            assert wait_trace(s, ws.ai, "engine %d still runs" % engine.pid, 20), ws.trace()
            assert CUT_OFF not in shown(s) and "still works" in shown(s), shown(s)
            s.open_question_by_key()
            assert wait_trace(s, ws.ai, "still runs", 20, count=2), shown(s)
            assert gui_owner.REVIEW_SETTLED not in ws.trace()
            engine.kill()
            engine.wait()
            s.open_question_by_key()
            ws.opens()
            assert "old.txt" in shown(s), shown(s)
    finally:
        engine.kill()
        engine.wait()


# @scenario SC-ai-open-run-09
def test_esc_keeps_it_and_an_end_while_he_looks_loses_nothing(tmp_path):
    ws = _killed_at_work(Cut(tmp_path))
    held = GitStandin(tmp_path)
    ws.standin = held
    ws.env.update(held.env())
    held.hold_family(gui_owner.ROUND_BOX)
    with ws.start() as s:                     # the look he opened is cut off in its turn
        ws.offered()
        s.open_question_by_key()
        assert wait_until(s, held.held_pids, 30, what="the look at git"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    held.release()
    held.trace_path.write_text("")
    with ws.start() as s:
        _next_start_names(ws, *HIS)
        s.key(ESC, delay=1.0)
        in_his_file(s)
        s.key(ALT_X, delay=1.0)
        if s.proc.poll() is None:
            s.key("q", delay=0.0)
        assert s.ended_within(60) == 0, shown(s)
    held.trace_path.write_text("")
    with ws.start() as s:                     # it is a kept review now
        assert wait_screen(s, "for your review", 20), shown(s)
        ws.open_it()
        assert "by it or by you" in shown(s), shown(s)
        _reverts(ws, "old.txt", "made.txt", "cmd.txt")     # cmd.txt: written while the command was at work
        ws.nothing_left()


# @scenario SC-ai-open-run-10
def test_an_end_between_the_list_and_the_end_of_the_file_offers_one_review(tmp_path):
    ws = Cut(tmp_path)
    saved = tmp_path / "saved"
    saved.mkdir()
    with ws.start() as s:
        ws.works()
        at = ws.open_file().parent
        for name in FILES:
            shutil.copy2(at / name, saved / name)
        (ws.dir / "go").write_text("x\n")
        ws.owed()
        assert wait_until(s, lambda: (at / "review").exists() and not (at / "open").exists(), 60, what="the list")
        ws.end("SIGKILL")
    for name in FILES:
        shutil.copy2(saved / name, at / name)
    with ws.start():
        _next_start_names(ws, *HIS)
        _reverts(ws, *HIS, "made.txt")        # the list knew how the run had left each of them
        ws.nothing_left()
    with ws.start() as s:
        s._drain(2.0)
        assert CUT_OFF not in shown(s) and "for your review" not in shown(s), shown(s)


# @scenario SC-ai-open-run-11
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("then", ["rests", "works-again"])
def test_after_a_turn_the_review_is_that_turns_and_in_the_next_one_the_runs(tmp_path, then):
    """The look at the turn's end saw how the run had left the four files, one of them removed: r takes them back, in
    the next turn too.  A file that came after the look is named, and r leaves it: nobody can say whose it is."""
    second = 'sys.stdin.readline()\nwrite("second.txt", "by the second turn\\n", "s")\nopen("again", "w").close()\n'
    ws = Cut(tmp_path, "hosted", then=TURN_ENDS + (second if then == "works-again" else "") + READS_ON, reports=True)
    with ws.start() as s:
        ws.works()
        assert wait_until(s, lambda: "\nq 1\n" in ws.open_file().read_text(), 60, what="the look at the turn's end"), \
            ws.trace()[-800:]
        if then == "works-again":
            ws.ask("go on")
            assert wait_until(s, (ws.dir / "again").exists, 60, what="the second turn"), ws.trace()[-800:] + shown(s)
        (ws.dir / "late.txt").write_text("after the look\n")
        ws.end("SIGKILL")
    with ws.start() as s:
        assert wait_screen(s, "for your review" if then == "rests" else CUT_OFF, 20), shown(s)
        ws.open_it()
        screen = shown(s)
        for name in (*HIS, "made.txt", "late.txt"):
            assert name in screen, name + " is not named:\n" + screen
        _reverts(ws, *HIS, "made.txt")
        assert not (ws.dir / "second.txt").exists()
        assert (ws.dir / "late.txt").read_text() == "after the look\n"
        ws.nothing_left()


# @scenario SC-ai-open-run-11
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("beside", ["alone", "another-just-allowed"])
def test_a_command_that_is_over_before_the_editor_reads_of_it_is_the_runs(tmp_path, beside):
    """The editor is at other work while the engine tells of a command and the command ends: its files are dated from
    the moment the word can have come, so r takes them back and asks nothing.  So too when the editor has just let
    another command start, which is at work from then on only."""
    ws = Cut(tmp_path, "hosted", then=TURN_ENDS + READS_ON, reports=True, XWPE_AI_BACKEND="mock")   # its hold
    if beside == "another-just-allowed":
        engine = ws.dir / "engine.py"
        engine.write_text(engine.read_text().replace(TOLD, ASKS_FOR_ANOTHER + TOLD))
        assert ASKS_FOR_ANOTHER in engine.read_text()
        ws.commit("engine.py")
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "engine-says=%s" % fifo
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: "mock hold engine-says" in ws.trace(), 60, what="the busy editor"), ws.trace()[-800:]
        assert wait_until(s, (ws.dir / "began").exists, 60, what="the command"), ws.now()
        written = (ws.dir / "cmd.txt").stat().st_mtime_ns
        assert wait_until(s, lambda: _stamp_now(tmp_path / "clock") > written, 10, what="a later stamp")
        fifo.write_text("\n")
        assert wait_until(s, lambda: "\nq 1\n" in ws.open_file().read_text(), 60, what="the look at the turn's end"), \
            ws.trace()[-800:]
        assert "ba" in "".join(re.findall(r"^d (\w) ", ws.open_file().read_text(), re.M)), \
            "a kill now would end the command's time where it began:\n" + ws.open_file().read_text()
        ws.end("SIGKILL")
    del ws.env["XWPE_AI_MOCK_HOLD"]
    with ws.start() as s:
        assert wait_screen(s, "for your review", 20), shown(s)
        ws.open_it()
        _reverts(ws, *HIS, "made.txt")
        ws.nothing_left()


def _stamp_now(path):
    """The stamp a file gets that is written now."""
    path.write_text("now\n")
    return path.stat().st_mtime_ns


# @scenario SC-ai-open-run-16
@requires("enable-ai-agent-host")
def test_the_second_checkpoint_of_a_session_names_its_engine_too(tmp_path):
    """He answered the review of the first turn, so the next turn has a checkpoint, and a file, of its own."""
    second = 'sys.stdin.readline()\nwrite("second.txt", "by the second turn\\n", "s")\nopen("again", "w").close()\n'
    ws = Cut(tmp_path, "hosted", then=TURN_ENDS + second + READS_ON)
    with ws.start() as s:
        ws.works()
        first = ws.open_file()
        engine = [line for line in first.read_text().splitlines() if line.startswith("p ")][-1]
        assert wait_until(s, lambda: "\nq 1\n" in first.read_text(), 60, what="the look at the turn's end")
        in_his_file(s)
        s.key(ALT.AI, delay=0.4)
        s.key("b", delay=1.0)                 # Build & fix: the session's review comes first
        ws.opens()
        s.open_question_by_key()
        ws.answer("a")
        assert wait_trace(s, ws.ai, "changeset keep all", 20), ws.trace()[-800:]
        ws.ask("go on")
        assert wait_until(s, (ws.dir / "again").exists, 60, what="the second turn"), ws.trace()[-800:] + shown(s)
        assert ws.open_file() != first
        assert [line for line in ws.open_file().read_text().splitlines() if line.startswith("p ")][-1:] == [engine]


# @scenario SC-ai-open-run-15
@requires("enable-ai-agent-host")
def test_a_session_at_rest_that_changed_nothing_leaves_nothing_to_answer(tmp_path):
    ws = Ws(tmp_path)
    (ws.dir / "engine.py").write_text(TALKS)
    (ws.dir / ".gitignore").write_text("*.log\n.xwpe/\n")
    ws.commit(".gitignore", "engine.py")
    with ws.start() as s:
        ws.ask()
        def rests():
            at = ws.top / "state" / "xwpe" / "checkpoints"
            return any((at / d / "open").exists() and "\nq 1\n" in (at / d / "open").read_text() for d in ws.folders())
        assert wait_until(s, rests, 60, what="the look at the turn's end"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    with ws.start() as s:
        assert wait_until(s, lambda: not ws.folders(), 20, what="the folder to go"), ws.folders()
        s._drain(1.0)
        assert "review left" not in ws.trace() and "nobody answered" not in shown(s), shown(s)


# @scenario SC-ai-open-run-17
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("run", ["changed-nothing", "changed-a-file"])
def test_a_run_that_ended_leaves_no_file_of_an_open_run(tmp_path, run, git):
    """The run is over and he leaves in the usual way: the next start speaks of a review that waits, if there is one."""
    write = "TOOL write_file old.txt\nthe run's\n@@END@@TURN@@" if run == "changed-a-file" else ""
    ws = Ws(tmp_path, git=git, builtin=write + "TOOL run_command true@@TURN@@DONE ok")
    if git:
        (ws.dir / ".gitignore").write_text("*.log\n.xwpe/\n")
        ws.commit(".gitignore")
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "agent done", 60), ws.trace()[-800:]
        assert wait_trace(s, ws.ai, "changeset looked n=", 60), ws.trace()[-800:]
        in_his_file(s)
        s.key(ALT_X, delay=1.0)
        assert s.ended_within(60) == 0, shown(s)
    at = ws.top / "state" / "xwpe" / "checkpoints"
    assert not [d for d in ws.folders() if (at / d / "open").exists()], ws.folders()
    with ws.start() as s:
        if run == "changed-a-file":
            assert wait_screen(s, "1 file waits for your review", 20), shown(s)
        else:
            s._drain(3.0)
            assert "review" not in shown(s) and "earlier run" not in shown(s), shown(s)


# @scenario SC-ai-open-run-12
def test_filters_and_line_ends_are_his(tmp_path):
    """His files have CRLF by his .gitattributes: a file the run did not touch is not named, and r writes CRLF."""
    ws = Cut(tmp_path)
    (ws.dir / ".gitattributes").write_text("*.dos text eol=crlf\n")
    for name in ("quiet.dos", "work.dos"):
        (ws.dir / name).write_bytes(b"one\r\ntwo\r\n")
    ws.commit(".gitattributes", "quiet.dos", "work.dos")
    ws.env["XWPE_AI_MOCK_REPLY"] = "TOOL write_file work.dos\nthe run's\n@@END@@TURN@@" + ws.env["XWPE_AI_MOCK_REPLY"]
    _killed_at_work(ws)
    with ws.start() as s:
        _next_start_names(ws, "work.dos", *HIS)
        assert "quiet.dos" not in shown(s) and "without your filters" not in shown(s), shown(s)
        _reverts(ws, "old.txt", "made.txt", "cmd.txt")     # cmd.txt: written while the command was at work
        assert (ws.dir / "work.dos").read_bytes() == b"one\r\ntwo\r\n"


# @scenario SC-ai-open-run-13
@pytest.mark.parametrize("what", ["version", "damaged", "no-file", "elsewhere"])
def test_what_cannot_be_read_is_said_with_where_the_copies_are(tmp_path, what):
    ws = _killed_at_work(Cut(tmp_path))
    file = ws.open_file()
    text = file.read_text()
    if what == "version":
        file.write_text(text.replace("xwpe open run 2", "xwpe open run 9", 1))
    elif what == "damaged":
        file.write_text(text.replace("\n=\n", "\n=\nw nonsense\n", 1))
    elif what == "no-file":                   # it ended in the middle of the checkpoint
        file.unlink()
    else:                                     # another folder took the workspace's name
        there = ws.dir.with_name("there")
        ws.dir.rename(there)
        shutil.copytree(there, ws.dir, ignore=shutil.ignore_patterns("go"))
    with ws.start() as s:
        s._drain(3.0)
        assert "review left" not in ws.trace(), ws.trace()
        said = " ".join(line[1:79].lstrip("|").strip() for line in shown(s).splitlines())
        assert ("The copies of your files are in" in said) == (what != "no-file"), shown(s)
        assert ws.now() == RUNS


# @scenario SC-ai-open-run-14
def test_a_run_that_changed_nothing_leaves_nothing(tmp_path):
    ws = Cut(tmp_path)
    ws.env["XWPE_AI_MOCK_REPLY"] = "TOOL run_command read x < go@@TURN@@DONE ok"
    (ws.dir / ".gitignore").write_text("*.log\n.xwpe/\n")
    ws.commit(".gitignore")
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: any((d / "open").exists() for d in ws.folder()), 60, what="the open run")
        held = []

        def command_reads():
            """A pipe opens for writing at once only when somebody reads it."""
            try:
                held.append(os.open(ws.dir / "go", os.O_WRONLY | os.O_NONBLOCK))
            except OSError:
                return False
            return True
        assert wait_until(s, command_reads, 60, what="the command at work"), ws.trace()[-800:]
        ws.end("SIGKILL")
        os.close(held[0])
    with ws.start() as s:
        ws.offered()
        s.open_question_by_key()
        assert wait_screen(s, "no files changed", 60), shown(s)
        assert wait_until(s, lambda: not ws.folders(), 20, what="the folder to go"), ws.folders()
        in_his_file(s)
        s.key("y", delay=0.3)
        assert "yint main" in shown(s), "a question still reads his keys:\n" + shown(s)
