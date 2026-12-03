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
import os
import signal

import pytest

import procinfo
import test_debugger_integration as integration
import test_legacy_debuggers as legacy
from test_ai_tool_line_asked import (
    AGENT_KEY, TURN_POLL_S, _ai_build, _command, _screen)
from wpe_driver import ALT, WAIT_SCALE, WpeSession, wait_until

TRACE = "ui.trace"
STUB_PID_FILE = "stub.pid"
END_LINE = "End of Debugging"
BOX_TITLE = "Allow this command?"
KEPT_MESSAGE = "paint show kept a message for Messages"
SHOWN_MESSAGE = "paint show now a message for Messages"
STRAY_LINE = "paint stray under"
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
    wait_until(w, lambda: "APPROVE?" in _screen(w)
               or APPROVAL_SETTLED in _trace(tmp_path, "ai.trace"),
               TURN_POLL_S, what="the question")
    return w, pids[0]


# @scenario SC-debug-80
@pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai")
@pytest.mark.xfail(strict=True, reason="turns green in M2: the end of the "
                   "session is drawn after the box, not under it")
def test_a_debugger_killed_while_the_approval_box_waits_leaves_the_box_whole(
        tmp_path):
    """The debugger ends while the question box is open: the box is still on
    the screen whole and no stray is traced.  Today the end of the session
    redraws the screen without the box, and the net only traces it."""
    integration._need("gcc", "gdb")
    w, pid = _looping_program_under_the_approval_box(tmp_path)
    try:
        os.kill(pid, signal.SIGKILL)
        legacy._wait_for(w, lambda: procinfo.run_state(pid) in
                         (procinfo.GONE, procinfo.ZOMBIE), 6)
        w._drain(2 * WAIT_SCALE)
        screen = _screen(w)
        assert BOX_TITLE in screen, \
            "the box is gone from the screen:\n" + screen
        assert STRAY_LINE not in _trace(tmp_path), _trace(tmp_path)
    finally:
        w.__exit__(None, None, None)
