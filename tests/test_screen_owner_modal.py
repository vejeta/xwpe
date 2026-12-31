"""Nothing paints over a box that is drawn on the screen.

What a user sees when it holds: a message said by a command a menu runs is in
Messages at once, as it always was; what a debugger's end or a callback says
while a question box is up waits until the box closes, and a `y` is never taken
by a box that is no longer on the screen.

The rows drive the real editor (wpe, terminal mode) with the stand-in
debugger of test_legacy_debuggers.py and the assistant's deterministic
backend, and read the screen and the editor's trace (XWPE_UI_TRACE).  Rows
that need the repair of a damaged screen are strict xfails that name the pass
which turns them green.
"""
import math
import os
import signal

import pytest

import gui_owner
import procinfo
import test_debugger_integration as integration
import test_legacy_debuggers as legacy
from build_config import requires
from test_ai_tool_line_asked import (
    AGENT_KEY, TURN_POLL_S, _command, _screen)
from wpe_driver import ALT, WpeSession, expect_until, wait_until

TRACE = "ui.trace"
STUB_PID_FILE = "stub.pid"
END_LINE = "End of Debugging"
BOX_TITLE = "Allow this command?"
KEPT_MESSAGE = "paint show kept a message for Messages"
SHOWN_MESSAGE = "paint show now a message for Messages"
STRAY_LINE = "paint stray under"
KEPT_STOP = "paint deferred the program's stop"
STOP_SHOWN = "stop shown line"       # the trace line of a stop's drawing
APPROVAL_SETTLED = "box approve settled"
SDB = "sdb"


def _trace(tmp_path, name=TRACE):
    path = tmp_path / name
    return path.read_text(errors="replace") if path.exists() else ""


def _env(tmp_path, reply=None):
    env = {"XWPE_UI_TRACE": str(tmp_path / TRACE),
           "XWPE_STUB_PID_FILE": str(tmp_path / STUB_PID_FILE)}
    if reply is not None:
        env.update({
            "XWPE_AI_ENABLE": "1",
            "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply,
            "XWPE_AI_POLICY": "ask",
            "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
        })
    return env


def _stub_pid(tmp_path):
    path = tmp_path / STUB_PID_FILE
    if not path.exists():
        return None
    text = path.read_text().strip()
    return int(text) if text.isdigit() else None


# @scenario SC-debug-80
def test_a_message_a_menu_runs_is_drawn_at_once(tmp_path):
    """Debug > Quit chosen from the menu says its end line while the menu is
    still open but hidden: the owner draws it at once, not when the menu
    closes.  The trace says `paint show now`, never `paint show kept`, for
    the Messages line of that action."""
    with legacy._session(tmp_path, SDB, extra=_env(tmp_path)) as w:
        legacy._start_session(w, tmp_path, SDB)
        before = len(_trace(tmp_path))
        w.menu(ALT.DEBUG, "q", delay=0.0)
        assert legacy._wait_for(w, lambda: END_LINE in legacy._screen(w), 6)
        said = _trace(tmp_path)[before:]
    assert SHOWN_MESSAGE in said, \
        "the end line was not drawn through the owner's decision:\n" + said
    assert KEPT_MESSAGE not in said, \
        "a message from a menu-run command was kept for the menu:\n" + said


# @scenario SC-debug-80
def test_a_message_from_the_debug_prefix_is_drawn_at_once(tmp_path):
    """The same end line asked from the keyboard prefix (Ctrl-G Q): no box
    owns the screen, so it is drawn at once."""
    with legacy._session(tmp_path, SDB, extra=_env(tmp_path)) as w:
        legacy._start_session(w, tmp_path, SDB)
        before = len(_trace(tmp_path))
        w.key(legacy.CTRL_G, "q", delay=0.0)
        assert legacy._wait_for(w, lambda: END_LINE in legacy._screen(w), 6)
        said = _trace(tmp_path)[before:]
    assert KEPT_MESSAGE not in said, said


PREFIX_SEED = "int a = 1;\n"
RESIZED_COLS = 100
RESIZED_ROWS = 32


# @scenario SC-debug-80
def test_a_resize_while_the_debug_prefix_waits_is_not_its_letter(tmp_path):
    """Ctrl-G, then the window is resized, then the letter: the resize is the
    display's notice, so the next key is the prefix's letter.  Taken for the
    letter, the notice dropped the prefix and the `b` that followed was typed
    into the text."""
    with WpeSession(str(tmp_path), PREFIX_SEED, wait=1.5) as w:
        w.key(legacy.CTRL_G, delay=0.3)
        w.resize(RESIZED_COLS, RESIZED_ROWS)
        w.key("b", delay=0.5)
        w.save()
        assert w.text() == PREFIX_SEED, \
            "the letter after the resize went into the text:\n" + w.text()


LOOP_PROG = ("int main(void)\n"
             "{\n"
             "  volatile int i = 0;\n"
             "  for (;;)\n"
             "    i++;\n"
             "  return 0;\n"
             "}\n")
LOOP_BREAK_LINE = 3           # volatile int i = 0;
LOOP_RUNNING_S = 1.5


def _looping_program_under_the_approval_box(tmp_path):
    """gdb running a program that never ends, and the assistant's question box
    for a command open over it.  Returns (session, pid of gdb)."""
    cmd = _command(tmp_path, 784)
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    w = WpeSession(str(tmp_path), LOOP_PROG, filename="p.c", wait=1.5,
                   env_extra=_env(tmp_path, reply))
    w.__enter__()
    for _ in range(LOOP_BREAK_LINE - 1):
        w.key(integration.DOWN, delay=0.1)
    w.key(legacy.CTRL_G, "b", delay=0.4)
    w.key(legacy.CTRL_G, "r", delay=1.0)
    assert legacy._wait_for(w, lambda: legacy._mark_line(w) ==
                            LOOP_BREAK_LINE, legacy.START_TIMEOUT_S), \
        legacy._screen(w)
    w.key(legacy.CTRL_G, "r", delay=LOOP_RUNNING_S)
    pids = integration._children(w, "gdb")
    assert len(pids) == 1, "the editor's one gdb: %s" % pids
    w.key(ALT.AI)
    w.key(AGENT_KEY, delay=0.6)
    w.key("go")
    w.key("\r", delay=1.0)
    expect_until(w, lambda: "APPROVE?" in _screen(w)
                 or APPROVAL_SETTLED in _trace(tmp_path, "ai.trace"),
                 TURN_POLL_S, "the question")
    return w, pids[0]


# @scenario SC-debug-80
@requires("enable-ai")
def test_a_debugger_killed_while_the_approval_box_waits_leaves_the_box_whole(
        tmp_path):
    """The debugger ends while the question box is open: the box is still on
    the screen whole and no stray is traced.  The end of the session is drawn
    after the box closes; before, it redrew the screen without the box."""
    integration._need("gcc", "gdb")
    w, pid = _looping_program_under_the_approval_box(tmp_path)
    try:
        os.kill(pid, signal.SIGKILL)
        legacy._wait_for(w, lambda: procinfo.run_state(pid) in
                         (procinfo.GONE, procinfo.ZOMBIE), 6)
        w._drain(2)
        screen = _screen(w)
        assert BOX_TITLE in screen, \
            "the box is gone from the screen:\n" + screen
        assert STRAY_LINE not in _trace(tmp_path), _trace(tmp_path)
    finally:
        w.__exit__(None, None, None)


STUB_END_DELAY_S = 6        # the stand-in answers its continue this late
STUB_GONE_S = 20
DIED_STATUS = 3
DIED_LINE = "sdb ended unexpectedly"
STOPPED_LINE = "sdb stopped answering"    # the window cuts the rest
HOLDER_PID_FILE = "holder.pid"


def _stub_under_the_approval_box(w, tmp_path):
    """The stand-in debugger runs its continue, which it answers late, and
    the assistant's question box opens over the editor before it does."""
    w.key(legacy.CTRL_G, "r", delay=0.5)
    w.key(ALT.AI)
    w.key(AGENT_KEY, delay=0.6)
    w.key("go")
    w.key("\r", delay=1.0)
    expect_until(w, lambda: "APPROVE?" in _screen(w)
                 or APPROVAL_SETTLED in _trace(tmp_path, "ai.trace"),
                 TURN_POLL_S, "the question")
    assert BOX_TITLE in _screen(w), _screen(w)


def _stub_end_delay_s():
    """How late the stand-in answers its continue: STUB_END_DELAY_S stretched
    by the wait scale, as the keys that open the question box are, so on a
    slow runner its end still comes while the box is open and not before."""
    return int(math.ceil(STUB_END_DELAY_S * gui_owner.wait_scale()))


def _session_of_our_stub(w, pid):
    """The session of the stand-in, read while it is in the editor's tree.

    The process it leaves behind when it dies stays in that session, and is
    known by it where an orphan leaves the tree (macOS)."""
    assert pid in procinfo.descendants(w.proc.pid), \
        "pid %d is not below the editor (pid %d)" % (pid, w.proc.pid)
    session = os.getsid(pid)
    assert session != os.getsid(0), "the stand-in is in the session of the tests"
    return session


def _end_under_the_box_then_answer(tmp_path, stub_env, continue_dies=False):
    """Run the stand-in so that its end comes while the question box is
    open.  Returns (screen under the box, trace under the box, Messages once
    the box was answered, the screen row texts after it)."""
    cmd = _command(tmp_path, 784)
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    extra = _env(tmp_path, reply)
    extra.update(stub_env)
    holder = tmp_path / HOLDER_PID_FILE
    extra["XWPE_STUB_HOLDER_PID"] = str(holder)
    pid = session = None
    try:
        with legacy._session(tmp_path, SDB, continue_delay_s=_stub_end_delay_s(),
                             continue_dies=continue_dies, extra=extra) as w:
            legacy._start_session(w, tmp_path, SDB)
            pid = _stub_pid(tmp_path)
            assert pid, "the stand-in wrote no PID"
            session = _session_of_our_stub(w, pid)
            _stub_under_the_approval_box(w, tmp_path)
            assert legacy._wait_for(w, lambda: procinfo.run_state(pid) in
                                    (procinfo.GONE, procinfo.ZOMBIE),
                                    STUB_GONE_S), "the stand-in did not end"
            w._drain(2)
            under = _screen(w)
            traced = _trace(tmp_path)
            w.key("n", delay=1.0)
            w._drain(2)
            return under, traced, legacy._messages(w), _screen(w)
    finally:
        if holder.exists() and holder.read_text().strip().isdigit():
            left = int(holder.read_text().strip())
            procinfo.end_pid(left, why="the screen owner's holder",
                             vouched=procinfo.in_session(left, session))


def _said_once(messages, line):
    """How often Messages, without the status row that repeats it, says it."""
    return "\n".join(messages.split("\n")[:-1]).count(line)


# @scenario SC-debug-80
def test_a_debugger_whose_process_ends_first_is_said_after_the_box(tmp_path):
    """The stand-in dies holding its output open: no end of file ever comes,
    only the owner's report of its end.  The box stays whole, nothing is
    painted over it, and when it closes Messages says once how the debugger
    ended."""
    under, traced, messages, _after = _end_under_the_box_then_answer(
        tmp_path, {"XWPE_STUB_CONTINUE_DIES_HOLDING": str(DIED_STATUS)})
    assert BOX_TITLE in under, "the box is gone:\n" + under
    assert STRAY_LINE not in traced, traced
    assert DIED_LINE not in under, "said under the box:\n" + under
    assert _said_once(messages, DIED_LINE) == 1, messages


# @scenario SC-debug-80
def test_a_debugger_whose_output_ends_first_is_said_after_the_box(tmp_path):
    """The stand-in closes its output and runs on: the end of file comes
    first, the editor ends it, and its end is reported after.  The box stays
    whole and Messages says once, when it closes, that the debugger stopped
    answering."""
    under, traced, messages, _after = _end_under_the_box_then_answer(
        tmp_path, {"XWPE_STUB_CONTINUE_CLOSES_OUTPUT": "1"})
    assert BOX_TITLE in under, "the box is gone:\n" + under
    assert STRAY_LINE not in traced, traced
    assert STOPPED_LINE not in under, "said under the box:\n" + under
    assert _said_once(messages, STOPPED_LINE) == 1, messages


# @scenario SC-debug-80
def test_both_reports_of_one_end_under_a_box_are_one_end_line(tmp_path):
    """The stand-in dies half way through a line: its end of file and its end
    both come while the box is open.  They are one end, kept once: the box is
    whole, and when it closes Messages says once that the debugger ended."""
    under, traced, messages, _after = _end_under_the_box_then_answer(
        tmp_path, {}, continue_dies=True)
    assert BOX_TITLE in under, "the box is gone:\n" + under
    assert STRAY_LINE not in traced, traced
    assert _said_once(messages, DIED_LINE) == 1, messages
    assert END_LINE not in messages, messages


FILE_MANAGER = "\033OR"     # F3
F8 = "\033[19~"
STUB_DIES_S = 3             # the stand-in dies this long after the continue
START_LINE = "Start Debugger"


def _die_behind_the_file_manager_then_start(tmp_path):
    """Stop on line 8, continue (the stand-in dies 3 s later), open the File
    Manager before it dies, and after it died press F8 in the File Manager,
    which starts a new session.  Returns Messages once the File Manager is
    closed, and the screen."""
    with legacy._session(tmp_path, SDB, continue_delay_s=STUB_DIES_S,
                         continue_dies=True, extra=_env(tmp_path)) as w:
        legacy._start_session(w, tmp_path, SDB)
        w.key(legacy.CTRL_G, "r", delay=0.5)
        w.key(FILE_MANAGER, delay=0.5)
        w._drain(STUB_DIES_S + 4)
        w.key(F8, delay=1.0)
        w._drain(2)
        w.key("\033", delay=1.0)
        w._drain(2)
        return legacy._messages(w), _screen(w), _mark_after_start(w), \
            _screen(w)


def _mark_after_start(w):
    """The line the new session's mark is on, once its stop has come."""
    legacy._wait_for(w, lambda: legacy._mark_line(w) == legacy.C_BREAK_LINE,
                     legacy.START_TIMEOUT_S)
    return legacy._mark_line(w)


# @scenario SC-debug-80
def test_a_new_session_does_not_say_the_end_of_the_last_one_after_its_start(
        tmp_path):
    """The debugger dies while the File Manager is open and F8 there starts a
    new session: Messages says how the first one ended before it says the
    second one started, the order they happened in."""
    messages = _die_behind_the_file_manager_then_start(tmp_path)[0]
    assert DIED_LINE in messages, messages
    assert START_LINE in messages, messages
    assert messages.index(DIED_LINE) < messages.index(START_LINE), messages


# @scenario SC-debug-80
def test_the_end_of_the_last_session_does_not_touch_the_new_one(tmp_path):
    """The new session that the File Manager's F8 started stops on line 8:
    its mark is there and the bottom row has the debugger's keys, so what
    the last session's end drew did not remove them."""
    _messages, _screen_a, mark, screen = \
        _die_behind_the_file_manager_then_start(tmp_path)
    assert mark == legacy.C_BREAK_LINE, screen
    assert "F8 Step" in screen, screen


# ---- a stop whose answers come while a box is open ----

GDB_STOP_LINE = integration.GDB_GLOBAL_BREAK_LINE
GDB_DIED_LINE = "gdb ended unexpectedly"    # how a killed gdb is said


def _gdb_stop_held_then_box_opened(tmp_path, fault=None):
    """gdb stops the program at its breakpoint and the stand-in holds its
    answer to `where`; the assistant's question box opens meanwhile.  @fault
    is the test fault (XWPE_TEST_FAULT) the editor runs with.
    Returns the session."""
    cmd = _command(tmp_path, 784)
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    extra = _env(tmp_path, reply)
    extra.update(integration._gdb_stub_env("where"))
    if fault is not None:
        extra["XWPE_TEST_FAULT"] = fault
    w = WpeSession(str(tmp_path), integration.GDB_GLOBAL_PROG,
                   filename="p.c", wait=1.5, env_extra=extra)
    w.__enter__()
    integration._go_to_line(w, GDB_STOP_LINE)
    w.key(legacy.CTRL_G, "b", delay=0.4)
    w.key(legacy.CTRL_G, "r", delay=1.0)
    integration._gdb_stub_holds(w, tmp_path, "where")
    w.key(ALT.AI)
    w.key(AGENT_KEY, delay=0.6)
    w.key("go")
    w.key("\r", delay=1.0)
    expect_until(w, lambda: "APPROVE?" in _screen(w)
                 or APPROVAL_SETTLED in _trace(tmp_path, "ai.trace"),
                 TURN_POLL_S, "the question")
    return w


# @scenario SC-debug-80
@requires("enable-ai")
def test_a_stop_whose_answers_come_under_the_approval_box_is_shown_when_it_closes(
        tmp_path):
    """gdb answers a stop while the question box is open: the box stays on
    the screen, the stop is kept, and the stop is marked once the box is
    answered.  Before, the source window was drawn over the box.  The waiting
    line gdb's answer takes off the status row waits for the box too, so no
    stray is traced."""
    integration._need("gcc", "gdb")
    w = _gdb_stop_held_then_box_opened(tmp_path)
    try:
        integration._gdb_stub_release(tmp_path)
        w._drain(2)
        screen = _screen(w)
        assert BOX_TITLE in screen, \
            "the box is gone from the screen:\n" + screen
        assert KEPT_STOP in _trace(tmp_path), _trace(tmp_path)
        assert STRAY_LINE not in _trace(tmp_path), _trace(tmp_path)
        w.key("n", delay=1.0)
        assert legacy._wait_for(
            w, lambda: legacy._mark_line(w) == GDB_STOP_LINE,
            legacy.START_TIMEOUT_S), \
            "the stop is not marked after the box closed:\n" + _screen(w)
    finally:
        w.__exit__(None, None, None)


# @scenario SC-debug-80
@requires("enable-ai")
def test_a_stop_kept_under_a_box_is_not_shown_after_its_session_ended(
        tmp_path):
    """gdb answers a stop while the question box is open and is killed
    before the box closes: when the box is answered the end of the session is
    shown, not the mark of the stop of a session that is gone.  A new session
    then marks its own stop."""
    integration._need("gcc", "gdb")
    w = _gdb_stop_held_then_box_opened(tmp_path)
    try:
        pids = integration._children(w, "gdb")
        assert len(pids) == 1, "the editor's one gdb: %s" % pids
        integration._gdb_stub_release(tmp_path)
        assert legacy._wait_for(w, lambda: KEPT_STOP in _trace(tmp_path),
                                legacy.START_TIMEOUT_S), \
            "the stop was not kept under the box:\n" + _trace(tmp_path)
        os.kill(pids[0], signal.SIGKILL)
        legacy._wait_for(w, lambda: procinfo.run_state(pids[0]) in
                         (procinfo.GONE, procinfo.ZOMBIE), 6)
        w._drain(2)
        assert BOX_TITLE in _screen(w), \
            "the box is gone from the screen:\n" + _screen(w)
        assert STRAY_LINE not in _trace(tmp_path), _trace(tmp_path)
        w.key("n", delay=1.0)
        w._drain(2)
        assert GDB_DIED_LINE in legacy._messages(w), \
            "the end of the session is not shown:\n" + _screen(w)
        assert legacy._mark_line(w) is None, \
            "the stop of the dead session is marked:\n" + _screen(w)
        # The end of the session erases a mark drawn before it, so the
        # screen alone cannot say whether the stale stop was drawn; the
        # trace line of a stop's drawing can.
        assert STOP_SHOWN not in _trace(tmp_path), \
            "the stop of the dead session was drawn:\n" + _trace(tmp_path)
        w.key(legacy.CTRL_G, "r", delay=1.0)
        assert legacy._wait_for(
            w, lambda: integration._gdb_stub_log(tmp_path).count(
                "STALL where") == 2, legacy.START_TIMEOUT_S), \
            "the new session's gdb does not hold `where`:\n" + _screen(w)
        assert legacy._mark_line(w) is None, \
            "the new session shows a mark before its stop:\n" + _screen(w)
        integration._gdb_stub_release(tmp_path)
        assert legacy._wait_for(
            w, lambda: legacy._mark_line(w) == GDB_STOP_LINE,
            legacy.START_TIMEOUT_S), \
            "the new session does not mark its own stop:\n" + _screen(w)
    finally:
        w.__exit__(None, None, None)


STEP_KEYS = "F8 Step"        # the bottom row of a stopped debugger session
RUNNING_KEYS = "Pause"       # the bottom row of a program that runs


# @scenario SC-debug-80
@requires("enable-ai")
def test_the_bottom_row_while_a_stop_waits_behind_a_box_says_neither(tmp_path):
    """Measured: while the stop is kept behind the question box the bottom row
    holds the editing keys, neither the running ones (the program has
    stopped) nor the stopped ones (the stop is not shown yet); the stopped
    keys come with the mark when the box is answered."""
    integration._need("gcc", "gdb")
    w = _gdb_stop_held_then_box_opened(tmp_path)
    try:
        integration._gdb_stub_release(tmp_path)
        assert legacy._wait_for(w, lambda: KEPT_STOP in _trace(tmp_path),
                                legacy.START_TIMEOUT_S), \
            "the stop was not kept under the box:\n" + _trace(tmp_path)
        w._drain(1)
        kept = _screen(w).splitlines()[-1]
        assert STEP_KEYS not in kept and RUNNING_KEYS not in kept, kept
        w.key("n", delay=1.0)
        assert legacy._wait_for(w, lambda: "The assistant has finished" in _screen(w).splitlines()[-1],
                                legacy.START_TIMEOUT_S), \
            "the end of the task he answered is not on the row:\n" + _screen(w)
        w.key("\033[C", delay=0.5)               # the news of a task's end holds the row for one key
        assert legacy._wait_for(
            w, lambda: STEP_KEYS in _screen(w).splitlines()[-1],
            legacy.START_TIMEOUT_S), \
            "the stopped keys did not come after the box:\n" + _screen(w)
    finally:
        w.__exit__(None, None, None)
