"""Hosted engine: what it gets when its session ends.

An engine keeps its conversation in files of its own and writes the last of it when its input ends.  At rest it
gets that moment, whoever ends the session: Esc at the prompt, or the editor's own end.  One that does not go is
killed, so the editor never waits long for it, and one in the middle of a turn is ended at once, so it changes no
file after he ended it.
"""
import fcntl
import os
import signal
import subprocess
import sys
import textwrap

import pytest

import gui_owner
import host_git
from build_config import requires
from test_ai_review_kept import QUIET
from wpe_driver import (ALT, WpeSession, wait_answering_asks, wait_box_keys, wait_file_question, wait_screen, wait_trace,
                        wait_until)

pytestmark = requires("enable-ai-agent-host")

ESC = "\033"
QUIT = "\033x"
GRACE_S = 2                 # WPE_CHILD_END_GRACE_MS
LEAVE_S = 3                 # what the editor's own end takes beside it

# A turn that ends (or, with "busy", one that goes on), then the end of the input: a last line on the output, a
# little work (three programs), and the note.  "deaf" stays after its input ended.  It holds a lock while it lives.
ENGINE = textwrap.dedent('''\
    import fcntl, json, os, signal, subprocess, sys
    KIND, SIDE = %(kind)r, %(side)r
    alive = open(os.path.join(SIDE, "alive"), "w")
    fcntl.flock(alive, fcntl.LOCK_EX)
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "FIRSTBLOCK"}]}})
    if KIND != "busy":
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    while sys.stdin.readline():
        pass
    emit({"type": "system", "subtype": "bye"})
    for i in range(3):
        subprocess.run(["python3", "-c", "pass"])
    with open(os.path.join(SIDE, "saved"), "w") as fh:
        fh.write("conversation")
    while KIND == "deaf":
        signal.pause()
''')


def _session(tmp_path, kind, **extra):
    ws, side = tmp_path / "ws", tmp_path / "side"
    ws.mkdir()
    side.mkdir()
    (ws / "engine.py").write_text(ENGINE % {"kind": kind, "side": str(side)})
    (tmp_path / "home").mkdir()
    return WpeSession(str(ws), "x\n", env_extra=dict(_env(tmp_path), **extra), filename="t.c"), side


def _env(tmp_path):
    ws, side = tmp_path / "ws", tmp_path / "side"
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(tmp_path / "home"),
            "XWPE_AI_HOST_CMD": "python3 %s" % (ws / "engine.py"), "XWPE_AI_HOST_WRITE": str(side),
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace"), "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}


def _start(s, trace, side, at_rest):
    s.key(ALT.AI, delay=0.5)
    s.key("g", delay=0.5)
    s.key("go", "\r", delay=0.5)
    assert wait_screen(s, "FIRSTBLOCK", tmo=20), "\n".join(s.display())
    if at_rest:
        assert wait_until(s, lambda: "host result is_error=0" in trace.read_text(), 20), trace.read_text()
    assert not _is_gone(side), "the engine does not hold its lock: the row could not tell its end"


def _is_gone(side):
    """The engine holds its lock no more."""
    with open(side / "alive") as fh:
        try:
            fcntl.flock(fh, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return False
    return True


def _wait_gone(side):
    gui_owner.wait_for(lambda: _is_gone(side), "the engine's end", 5)


# @scenario SC-ai-agent-53d
@pytest.mark.parametrize("how", ["esc", "quit", "signal"])
def test_an_engine_at_rest_writes_down_its_conversation(tmp_path, how):
    session, side = _session(tmp_path, "polite")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, True)
        if how == "esc":
            s.key(ALT.AI, delay=0.5)
            s.key("g", delay=0.8)
            s.key(ESC, delay=0.8)
            assert wait_screen(s, "session ended", tmo=10), "\n".join(s.display())
        elif how == "quit":
            s.key(QUIT, delay=1.0)
        else:
            os.kill(s.proc.pid, signal.SIGTERM)
        gui_owner.wait_for(lambda: _is_gone(side), "the engine's end", 10)
        assert (side / "saved").exists(), "the engine was ended before it had saved anything"


def _the_review_stands_before_him(s, trace):
    """It came by itself, in the place of what he asked for: it takes no plain letter, and the bottom row names the
    key that lets it."""
    assert wait_trace(s, trace, gui_owner.QUESTION_UNASKED, 30), trace.read_text()[-1500:]
    assert wait_screen(s, "The review: Alt-A O answers it", tmo=10), "\n".join(s.display())


def _end_and_open_the_review(s, trace, side):
    """Esc at the prompt ends the session; the engine goes, and the review comes by itself."""
    s.key(ALT.AI, delay=0.5)
    s.key("g", delay=0.8)
    s.key(ESC, delay=0.8)
    # the trace, not the pane: a long review scrolls the pane's "session ended" out of its window
    assert wait_trace(s, trace, "host end notice=", 10), "\n".join(s.display())
    _wait_gone(side)

    _the_review_stands_before_him(s, trace)       # his Esc is the act: it comes with no other key
    return "\n".join(s.display())


# @scenario SC-ai-agent-53g
@pytest.mark.parametrize("before", ["", "early.txt"])
def test_a_file_an_engine_writes_in_its_last_moment_is_in_the_review(tmp_path, monkeypatch, before):
    """The review is made when the engine can write no more: also when its turn had changed nothing."""
    source = ENGINE.replace("while KIND ==", "open('late.txt', 'w').write('late')\nwhile KIND ==")
    if before:
        source = source.replace('if KIND != "busy":', 'open(%r, "w").write("early")\nif KIND != "busy":' % before)
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", source)
    session, side = _session(tmp_path, "polite")
    trace = tmp_path / "ai.trace"
    with session as s:
        _start(s, trace, side, True)
        screen = _end_and_open_the_review(s, trace, side)
        assert (tmp_path / "ws" / "late.txt").exists()
        assert "late.txt" in screen and before in screen, screen


def _release(fifo):
    """Let the engine that reads the fifo go on; False while it does not read it yet."""
    try:
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return False
    os.close(fd)
    return True


# @scenario SC-ai-agent-53h
@pytest.mark.parametrize("before,late", [("", True), ("early.txt", True), ("", False)])
def test_a_new_task_waits_for_the_engine_that_still_ends(tmp_path, monkeypatch, before, late):
    """He ends the session and asks for the next one at once, while the engine writes its last file: that file is in
    the review he gets first.  When there is nothing to review, what he typed meanwhile is the new task."""
    source = ENGINE.replace("while KIND ==", "open(os.path.join(SIDE, 'go')).read()\n%swhile KIND =="
                            % ("open('late.txt', 'w').write('late')\n" if late else ""))
    if before:
        source = source.replace('if KIND != "busy":', 'open(%r, "w").write("early")\nif KIND != "busy":' % before)
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", source)
    session, side = _session(tmp_path, "polite")
    os.mkfifo(side / "go")
    trace = tmp_path / "ai.trace"
    with session as s:
        _start(s, trace, side, True)
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.8)
        s.key_at_his_pace(ESC, ALT.AI, "g", "second task", "\r", pace=0.1)      # inside the two seconds an engine gets
        assert wait_until(s, lambda: _release(side / "go"), 5, what="the engine at its last file"), trace.read_text()[-900:]
        if not late:
            assert wait_until(s, lambda: trace.read_text().count("host send") == 2, 30), trace.read_text()[-1500:]
            assert gui_owner.REVIEW_SETTLED not in trace.read_text()
            return
        _the_review_stands_before_him(s, trace)
        screen = "\n".join(s.display())
        assert (tmp_path / "ws" / "late.txt").exists(), "the engine was gone before it wrote"
        assert "late.txt" in screen and before in screen, screen


# @scenario SC-ai-agent-53g
def test_what_he_wrote_between_the_turn_and_the_end_stays_his(tmp_path, monkeypatch):
    """The turn wrote a file, he changed it in another program, and the session ended: r leaves his text."""
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", ENGINE.replace(
        'if KIND != "busy":', 'open("early.txt", "w").write("early")\nif KIND != "busy":'))
    session, side = _session(tmp_path, "polite")
    trace, early = tmp_path / "ai.trace", tmp_path / "ws" / "early.txt"
    with session as s:
        _start(s, trace, side, True)
        assert wait_until(s, lambda: "changeset looked n=" in trace.read_text(), 60), trace.read_text()[-1500:]
        early.write_text("his own words\n")
        screen = _end_and_open_the_review(s, trace, side)
        assert "changed since" in screen, screen
        s.open_question_by_key()
        s.key("r", delay=0.8)
        assert wait_trace(s, trace, gui_owner.REVERT_ALL_DONE, 30), trace.read_text()[-1500:]
    assert early.read_text() == "his own words\n"


def _writes_late(monkeypatch, turn_writes):
    """An engine that writes late.txt after the end of its input and its little work, and early.txt in its turn
    when @turn_writes."""
    source = ENGINE.replace("while KIND ==", "open('late.txt', 'w').write('late')\nwhile KIND ==")
    if turn_writes:
        source = source.replace('if KIND != "busy":', 'open("early.txt", "w").write("early")\nif KIND != "busy":')
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", source)


def _next_start_names_the_late_file(tmp_path, env):
    """A new editor in the same folder: the review that waits there, opened by his key, names late.txt."""
    trace = tmp_path / "ai2.trace"
    with WpeSession(str(tmp_path / "ws"), "x\n", env_extra=dict(env, XWPE_AI_TRACE=str(trace)), filename="t.c") as s:
        assert wait_screen(s, "for your review", tmo=30), "\n".join(s.display())
        s.open_question_by_key()
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        assert wait_screen(s, "late.txt", tmo=20), "\n".join(s.display())
        s.key("r", delay=0.8)
        assert wait_trace(s, trace, "changeset revert all failed=", 30), trace.read_text()[-1500:]
    assert (tmp_path / "ws" / "late.txt").read_text() == "late", "r took away a file nobody saw the run leave"


# @scenario SC-ai-agent-53i
@pytest.mark.parametrize("turn_writes", [True, False], ids=["after-a-change", "after-a-turn-that-changed-nothing"])
def test_what_an_engine_writes_as_the_editor_quits_is_named_at_the_next_start(tmp_path, monkeypatch, turn_writes):
    """Alt-X ends the engine at rest; it writes a file of the project before it goes."""
    _writes_late(monkeypatch, turn_writes)
    session, side = _session(tmp_path, "polite")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, True)
        s.key(QUIT, delay=1.0)
        assert s.ended_within(30) is not None, "\n".join(s.display())
    assert (tmp_path / "ws" / "late.txt").exists()
    _next_start_names_the_late_file(tmp_path, _env(tmp_path))


def _stamped_later(probe, than):
    """True once the file system stamps a new write with a later second than @than has."""
    probe.write_text("")
    return int(probe.stat().st_ctime) > int(than.stat().st_ctime)


# @scenario SC-ai-agent-53i
def test_what_he_wrote_before_the_engine_was_told_to_end_is_not_among_its_last_writes(tmp_path, monkeypatch):
    """He writes a file of his after the turn and only then leaves: the next start names the engine's late file,
    not his."""
    _writes_late(monkeypatch, True)
    session, side = _session(tmp_path, "polite")
    trace, mine = tmp_path / "ai.trace", tmp_path / "ws" / "mine.txt"
    with session as s:
        _start(s, trace, side, True)
        assert wait_until(s, lambda: "changeset kept files=" in trace.read_text(), 60), trace.read_text()[-1500:]
        mine.write_text("mine\n")
        # file times are compared by their second: the quit comes in a later one
        assert wait_until(s, lambda: _stamped_later(tmp_path / "probe", mine), 5, what="the next second")
        s.key(QUIT, delay=1.0)
        assert s.ended_within(30) is not None, "\n".join(s.display())
    trace2 = tmp_path / "ai2.trace"
    with WpeSession(str(tmp_path / "ws"), "x\n", env_extra=dict(_env(tmp_path), XWPE_AI_TRACE=str(trace2)),
                    filename="t.c") as s:
        assert wait_screen(s, "for your review", tmo=30), "\n".join(s.display())
        s.open_question_by_key()
        wait_box_keys(s, trace2, gui_owner.REVIEW_SETTLED)
        assert wait_screen(s, "late.txt", tmo=20), "\n".join(s.display())
        assert "mine.txt" not in "\n".join(s.display()), "\n".join(s.display())


# @scenario SC-ai-agent-53i
def test_a_key_typed_while_the_editor_waits_for_the_engine_ends_nothing(tmp_path, monkeypatch):
    """Alt-X, and another key while the engine still ends: the file it writes then is named all the same."""
    source = ENGINE.replace("while KIND ==", "open(os.path.join(SIDE, 'go')).read()\n"
                            "open('late.txt', 'w').write('late')\nwhile KIND ==")
    source = source.replace('if KIND != "busy":', 'open("early.txt", "w").write("early")\nif KIND != "busy":')
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", source)
    session, side = _session(tmp_path, "polite")
    os.mkfifo(side / "go")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, True)
        s.key_at_his_pace(QUIT, pace=0.4)       # the editor waits for the engine by the real clock
        s.key_at_his_pace("z", pace=0.2)
        assert wait_until(s, lambda: _release(side / "go"), 5, what="the engine at its last file")
        assert s.ended_within(30) is not None, "\n".join(s.display())
    assert (tmp_path / "ws" / "late.txt").exists(), "the engine was gone before it wrote"
    _next_start_names_the_late_file(tmp_path, _env(tmp_path))


# @scenario SC-ai-agent-53i
def test_an_editor_killed_after_the_engines_last_write_still_names_it(tmp_path, monkeypatch):
    """Esc ended the session and the review shows the late file; the editor is killed before he answers."""
    _writes_late(monkeypatch, True)
    session, side = _session(tmp_path, "polite")
    trace = tmp_path / "ai.trace"
    with session as s:
        _start(s, trace, side, True)
        assert "late.txt" in _end_and_open_the_review(s, trace, side)
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    _next_start_names_the_late_file(tmp_path, _env(tmp_path))


def _emit_write(name, text):
    """The stand-in engine's own lines for one Write it asks for, does, and reports."""
    return textwrap.dedent('''\
        put = {"file_path": %r, "content": %r}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": "toolu_1", "name": "Write", "input": put}]}})
        emit({"type": "control_request", "request_id": "r1", "request": {
            "subtype": "can_use_tool", "tool_name": "Write", "input": put, "tool_use_id": "toolu_1"}})
        sys.stdin.readline()
        open(put["file_path"], "w").write(put["content"])
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": "toolu_1", "is_error": False, "content": "done"}]}})
        ''') % (name, text)


# @scenario SC-ai-agent-53j
@pytest.mark.parametrize("how", ["quit", "signal"])
def test_his_edit_before_the_look_after_the_turn_is_not_taken_back(tmp_path, monkeypatch, how):
    """A turn in a git project ends, and he changes his.txt in another program before the look after the turn is
    made.  That text is not the engine's: r at the next start takes back the engine's own file and leaves his."""
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", ENGINE.replace(
        'if KIND != "busy":', _emit_write("made.txt", "made\n") + 'if KIND != "busy":'))
    hold = tmp_path / "hold"
    os.mkfifo(hold)
    session, side = _session(tmp_path, "polite", XWPE_AI_POLICY="auto", XWPE_UI_HOLD="turn-look=%s" % hold)
    ws, trace, ui = tmp_path / "ws", tmp_path / "ai.trace", tmp_path / "ui.trace"
    his = ws / "his.txt"
    his.write_text("old words\n")
    for words in (["init", "-q"], ["add", "his.txt"], ["commit", "-q", "-m", "seed"]):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", *words], cwd=ws, check=True,
                     stdout=subprocess.DEVNULL)
    env = dict(_env(tmp_path), XWPE_AI_POLICY="auto")
    with session as s:
        _start(s, trace, side, False)
        assert wait_trace(s, ui, "hold turn-look", 30), trace.read_text()[-1500:]
        his.write_text("his own words\n")
        hold.write_bytes(b"\n")                  # the held look goes on
        assert wait_until(s, lambda: "changeset kept files=" in trace.read_text(), 60), trace.read_text()[-1500:]
        if how == "quit":
            s.key(QUIT, delay=1.0)
        else:
            os.kill(s.proc.pid, signal.SIGTERM)
        assert s.ended_within(30) is not None, "\n".join(s.display())
    trace2 = tmp_path / "ai2.trace"
    with WpeSession(str(ws), "x\n", env_extra=dict(env, XWPE_AI_TRACE=str(trace2)), filename="t.c") as s:
        assert wait_screen(s, "Alt-A O", tmo=30), "\n".join(s.display())     # a review waits, or a run was cut off
        s.open_question_by_key()
        wait_box_keys(s, trace2, gui_owner.REVIEW_SETTLED)
        assert wait_screen(s, "by it or by you", tmo=20), "\n".join(s.display())
        s.key("r", delay=0.8)
        assert wait_trace(s, trace2, "changeset revert all failed=", 30), trace2.read_text()[-1500:]
    assert his.read_text() == "his own words\n", "r took back a text nobody can show the engine left"
    assert not (ws / "made.txt").exists(), "r left the file the engine's own Write made"


def _emit_command(call, name, text):
    """The stand-in engine's own lines for one command that writes a file: asked for, done and reported."""
    return textwrap.dedent('''\
        put = {"command": "make " + %r}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": %r, "name": "Bash", "input": put}]}})
        emit({"type": "control_request", "request_id": "r_" + %r, "request": {
            "subtype": "can_use_tool", "tool_name": "Bash", "input": put, "tool_use_id": %r}})
        sys.stdin.readline()
        open(%r, "w").write(%r)
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": %r, "is_error": False, "content": "done"}]}})
        ''') % (name, call, call, call, name, text, call)


def _answer_in_this_session(s, trace, side, key):
    """Esc ends the session, the review comes by itself, and @key is his answer to it."""
    screen = _end_and_open_the_review(s, trace, side)
    assert "by it or by you" in screen, screen
    s.open_question_by_key()
    s.key(key, delay=0.8)


# @scenario SC-ai-agent-53k
@pytest.mark.parametrize("how", ["r-here", "f-here", "quit", "signal"])
def test_his_edit_while_a_turn_goes_on_is_not_taken_back(tmp_path, monkeypatch, how):
    """A turn in a git project: a Write, a command, then he changes a file of his in another program while the
    engine thinks, then a second command.  r takes back what the engine wrote and what its commands wrote, and
    leaves his file and names it; f asks about it.  In this session and at the next start alike."""
    turn = (_emit_write("made.txt", "made\n") + _emit_command("toolu_2", "one.txt", "one\n") +
            "open(os.path.join(SIDE, 'go')).read()\n" + _emit_command("toolu_3", "two.txt", "two\n"))
    monkeypatch.setattr(sys.modules[__name__], "ENGINE", ENGINE.replace(
        'if KIND != "busy":', turn + 'if KIND != "busy":'))
    session, side = _session(tmp_path, "polite", XWPE_AI_POLICY="auto")
    os.mkfifo(side / "go")
    ws, trace = tmp_path / "ws", tmp_path / "ai.trace"
    his = ws / "a_his.txt"
    his.write_text("old words\n")
    for words in (["init", "-q"], ["add", "a_his.txt"], ["commit", "-q", "-m", "seed"]):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", *words], cwd=ws, check=True,
                     stdout=subprocess.DEVNULL)
    with session as s:
        _start(s, trace, side, False)
        wait_answering_asks(s, trace, lambda: (ws / "one.txt").exists() and
                            trace.read_text().count("open run work e") == 2, 30, what="the first command", engine=True)
        his.write_text("his own words\n")
        assert wait_until(s, lambda: _release(side / "go"), 20, what="the engine before its second command")
        wait_answering_asks(s, trace, lambda: "changeset kept files=" in trace.read_text(), 60, what="the turn's end",
                            engine=True)
        if how == "r-here":
            _answer_in_this_session(s, trace, side, "r")
            assert wait_trace(s, trace, "changeset revert all failed=", 30), trace.read_text()[-1500:]
        elif how == "f-here":
            _answer_in_this_session(s, trace, side, "f")
            # each answer has a row of its own in a window this narrow; "keep <name> ?" would be a plain row's
            assert wait_file_question(s, "xa_his.txt"), "\n".join(s.display())
            assert wait_screen(s, "(changed by the run or by you)"), "\n".join(s.display())
            return
        else:
            if how == "quit":
                s.key(QUIT, delay=1.0)
            else:
                os.kill(s.proc.pid, signal.SIGTERM)
            assert s.ended_within(30) is not None, "\n".join(s.display())
    if how != "r-here":
        trace2 = tmp_path / "ai2.trace"
        env = dict(_env(tmp_path), XWPE_AI_POLICY="auto", XWPE_AI_TRACE=str(trace2))
        with WpeSession(str(ws), "x\n", env_extra=env, filename="t.c") as s:
            assert wait_screen(s, "Alt-A O", tmo=30), "\n".join(s.display())
            s.open_question_by_key()
            wait_box_keys(s, trace2, gui_owner.REVIEW_SETTLED)
            assert wait_screen(s, "by it or by you", tmo=20), "\n".join(s.display())
            s.key("r", delay=0.8)
            assert wait_trace(s, trace2, "changeset revert all failed=", 30), trace2.read_text()[-1500:]
    assert his.read_text() == "his own words\n", "r wrote over his text"
    left = [n for n in ("made.txt", "one.txt", "two.txt") if (ws / n).exists()]
    assert not left, "r left what the engine wrote: %r" % left


# @scenario SC-ai-agent-53e
def test_an_engine_that_stays_is_killed_and_the_editor_does_not_wait_long(tmp_path):
    session, side = _session(tmp_path, "deaf")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, True)
        s.key(QUIT, delay=0.2)
        s.ended_within(GRACE_S + LEAVE_S)
    assert (side / "saved").exists()
    _wait_gone(side)


# @scenario SC-ai-agent-53f
def test_an_engine_in_a_turn_is_ended_at_once(tmp_path):
    """He quits while it works and says yes to the question: nothing of it goes on for a moment more."""
    session, side = _session(tmp_path, "busy")
    with session as s:
        _start(s, tmp_path / "ai.trace", side, False)
        s.key(QUIT, delay=0.2)
        assert wait_screen(s, "quitting ends it", tmo=20), "\n".join(s.display())
        assert wait_trace(s, tmp_path / "ui.trace", QUIET, 20)       # the question takes keys from here on
        s.key("q", delay=0.2)
        s.ended_within(GRACE_S + LEAVE_S)
    _wait_gone(side)
    assert not (side / "saved").exists(), "an engine at work went on after the end"
