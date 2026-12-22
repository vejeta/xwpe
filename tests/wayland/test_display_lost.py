"""The native-Wayland editor keeps unsaved work when its compositor goes away.

The compositor crashes, the session ends or a protocol error closes the
connection.  The editor used to linger with no window and no way to be ended
but a signal, and the text typed since the last save was lost.  Now it writes
every window with unsaved changes to its .ESV file (`xwpe -r` reopens it),
prints one line saying the Wayland compositor is gone, and exits with code 1,
as it does when its terminal is closed.

The child-ending step of e_display_lost_exit (the X11 build without Xlib's
exit handler) is checked by hand: see WAYLAND-TESTING.txt.

Each row starts an X server and a weston of its own and ends the weston
itself, never the suite's.  The rows declare the loss and the exit with
expect_display_loss() and expect_exit(code=1), so a crash or an exit nobody
asked for still fails them.

test_compositor_end_saves_and_exits
    Type, end the compositor through the owner, and the editor exits with 1
    within a scaled deadline, tells the user, and the text is in t.c.ESV.
    Red before the lost-display owner: the editor was alive after the
    deadline, with no .ESV file.

test_compositor_end_counts_the_keys_it_did_not_apply
    The editor is held while a burst is typed and the compositor ends: the
    keys received and not applied are only counted, and the line says how
    many ("; N typed keys were not applied").  Red before the count: the line
    ended at the reason.  The read a failed flush makes before declaring the
    loss has no headless row that goes red without it (the flush fails only
    after the editor has read the burst); it is on the manual checklist in
    WAYLAND-TESTING.txt.

test_compositor_end_ends_the_debugger_and_saves
    The same while dbx (the stand-in of tests/stubs/legacy) holds the program
    at a breakpoint: the editor's end still tells the debugger to quit, the
    debugger goes, and the .ESV file is written.  The X11 twin is in
    tests/x11/test_display_lost.py.
"""
import os
import re
import signal
import time

import pytest
from host_tools import needs

import gui_owner as owner_api
from hold_rows import last_repeat_hold
from conftest import SCREEN, WL_HEIGHT, WL_WIDTH, serve_display
from test_debug_answer_wait import (
    DBX_BREAK_LINE, DBX_STUB_ENV, DBX_STUB_LOG, MIN_BAR_PIXELS, STOP_GREEN,
    STOP_TIMEOUT_S, _count, _go_to_line, _wait, dbx_stub)

EXIT_DEADLINE_S = 10
SLOW_EXIT_DEADLINE_S = 60
EXIT_POLL_S = 0.1
GONE_S = 6
TYPED = "hello lost display"
LOST_LINE = "xwpe: connection to the Wayland compositor lost"
# Enough numbered lines for a vertical scrollbar, and where its thumb starts
# (the geometry of tests/wayland/test_mouse_scroll.py).
DRAG_LINES = 50
THUMB_X, THUMB_Y = 1019, 70
# An editor that starts with an empty window and reports its own state, which
# is what gui_owner.seed_text and keys_taken wait on.
STATE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}
# Where button 1 is held when the display ends (window pixels): the menu bar,
# the text, and the scrollbar's track below the thumb.
HELD_AT = {"menu": (30, 5), "text": (300, 250), "track": (THUMB_X, 400)}
STUB_PID_FILE = "stub.pid"     # relative: the debugger runs in the source's directory
CORE_SIGNALS = ("SIGBUS", "SIGSEGV", "SIGQUIT", "SIGABRT", "SIGILL",
                "SIGFPE")
LOST_STUB_ENV = dict(DBX_STUB_ENV, XWPE_STUB_NOTE_SIGNALS="1",
                     XWPE_STUB_PID_FILE=STUB_PID_FILE)
# The stand-in answers "quit" with output for longer than the end waits.
SLOW_QUIT_NAP_S = "120"
SLOW_QUIT_ENV = dict(LOST_STUB_ENV, XWPE_STUB_QUIT_NAP_S=SLOW_QUIT_NAP_S)


@pytest.fixture
def xserver(gui_owner, tmp_path, request):
    """An X server and a weston of this row, in place of the suite's: the row
    ends the weston, so no other row may depend on it.  The owner ends what is
    left with the row.  Yields the owner's record of the compositor, and the
    rows after this one ask the suite's compositor again, not this one."""
    log_dir = str(tmp_path)
    x_display = owner_api.start_x_server(gui_owner, request, log_dir, SCREEN)
    compositor = owner_api.start_compositor(gui_owner, request, x_display,
                                            log_dir, WL_WIDTH, WL_HEIGHT)
    with serve_display(compositor):
        yield compositor


def _wait_exit(editor, deadline=EXIT_DEADLINE_S):
    """The editor's exit code, or None when it still runs after the deadline
    (stretched by the owner's wait scale, which the constants are not)."""
    ended = owner_api.holds_within(lambda: editor.proc.poll() is not None,
                                   "the editor to end after its compositor was lost",
                                   deadline, poll=EXIT_POLL_S)
    return editor.proc.returncode if ended else None


def _read_pid(path):
    try:
        with open(path) as fh:
            text = fh.read().strip()
    except OSError:
        return None
    return int(text) if text.isdigit() else None


def _gone(pid):
    """True once pid has ended (a zombie has), asked of the process table
    through the one owner (gui_owner.process_running), never kill(pid, 0)."""
    return not owner_api.process_running(pid)


SCREEN_QUIET_READS = 3
SCREEN_QUIET_POLL_S = 0.3
SCREEN_QUIET_DEADLINE_S = 30.0


def _wait_screen_quiet(xwpe):
    """Wait, bounded, until the editor has handled what was typed: its screen
    is the same on SCREEN_QUIET_READS reads in a row.  A key still queued
    would otherwise be lost when the display ends."""
    seen = {"screen": None, "same": 0}

    def screen_has_settled():
        """One read of the screen; true after SCREEN_QUIET_READS equal reads."""
        now = xwpe.screenshot().tobytes()
        seen["same"] = seen["same"] + 1 if now == seen["screen"] else 0
        seen["screen"] = now
        return seen["same"] >= SCREEN_QUIET_READS

    owner_api.wait_for(screen_has_settled,
                       "the editor's screen to settle after typing",
                       SCREEN_QUIET_DEADLINE_S, poll=SCREEN_QUIET_POLL_S)


def _lost_line(editor):
    """The editor's own line about the lost display, from its log, or None."""
    for line in editor.owned.log_text().splitlines():
        if line.startswith("xwpe: connection to"):
            return line
    return None


def _numbered_lines():
    """DRAG_LINES short numbered lines, enough for a vertical scrollbar."""
    return "".join("L%02dxxxx\n" % i for i in range(DRAG_LINES))


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_compositor_end_saves_and_exits(xserver, xwpe):
    """End the compositor under an editor with typed, unsaved text: it exits 1
    within the deadline, says the compositor is gone, and t.c.ESV holds the
    text."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, TYPED)
    xserver.compositor.end()
    code = _wait_exit(xwpe)
    assert code is not None, "xwpe still running %ds after its compositor ended" % EXIT_DEADLINE_S
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    saved = xwpe.srcfile + ".ESV"
    assert os.path.exists(saved), sorted(os.listdir(os.path.dirname(saved)))
    with open(saved) as fh:
        assert TYPED in fh.read()


BURST_LINES = 24        # 120 keys: more than one read of the socket, fewer than it holds
KEYS_PER_BURST_LINE = 5          # "kNNx" and a Return
BURST_KEYS = BURST_LINES * KEYS_PER_BURST_LINE
SEED_LINE = "seeded\n"
NOT_APPLIED = re.compile(r"; (\d+) typed keys were not applied$")


def _burst_text():
    """The text the held editor is typed: one line per BURST_LINES."""
    return "".join("k%02dx\n" % i for i in range(BURST_LINES))


def _type_burst(editor, hold):
    """Type the burst into the held editor and wait until its socket holds
    the keys (an event, not a time)."""
    for i in range(BURST_LINES):
        editor.type_now("k%02dx" % i)
        editor.key_now("Return")
    hold.wait_queued(BURST_KEYS)


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_compositor_end_counts_the_keys_it_did_not_apply(xserver, xwpe):
    """The editor is held while a burst is typed, the compositor ends, and the
    editor is let go: the keys it had received and not applied are only
    counted, never applied.  The line the user reads names the count, and the
    count plus the keys the saved file holds is every key the compositor
    sent.  Red before
    the count: the line ended at the reason."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, SEED_LINE)
    with owner_api.skipping_when_refused():
        with owner_api.held(xwpe) as hold:
            _type_burst(xwpe, hold)
            xserver.compositor.end()
    code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    found = NOT_APPLIED.search(line)
    assert found, "the line has no count of the keys not applied: %r" % line
    not_applied = int(found.group(1))
    with open(xwpe.srcfile + ".ESV") as fh:
        saved = fh.read()
    assert saved.startswith(SEED_LINE), saved
    applied_text = saved[len(SEED_LINE):-len(owner_api.LAST_LINE_BREAK)]
    assert _burst_text().startswith(applied_text), saved
    assert len(applied_text) + not_applied == BURST_KEYS, (
        "%d keys applied and %d counted, %d typed"
        % (len(applied_text), not_applied, BURST_KEYS))


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
@pytest.mark.parametrize("where", sorted(HELD_AT), ids=sorted(HELD_AT))
def test_compositor_end_with_a_button_held_saves_and_exits(xserver, xwpe, where):
    """The compositor ends while button 1 is held down on the menu bar, in
    the text or on the scrollbar's track: the editor must reach the wait that
    ends it.  It spun at full speed in the loops that wait for the button to
    be let go, because no release can come from a compositor that is gone."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, _numbered_lines(), "the numbered lines")
    px, py = HELD_AT[where]
    xwpe.door.pointer(px, py, window=xwpe.wid)
    time.sleep(0.2)
    with xwpe.door.held_button(1):
        time.sleep(0.4)
        xserver.compositor.end()
        code = _wait_exit(xwpe)
    assert code is not None, "xwpe still running %ds after its compositor ended" % EXIT_DEADLINE_S
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    assert os.path.exists(xwpe.srcfile + ".ESV")


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_compositor_end_during_a_scrollbar_drag_saves_and_exits(xserver, xwpe):
    """The compositor ends while the scrollbar thumb is held down, the editor
    waiting inside the drag for the next pointer event: it exits 1, says so,
    and t.c.ESV holds the text."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    taken = owner_api.seed_text(xwpe, _numbered_lines(), "the numbered lines")
    owner_api.send_keys_paced(xwpe, "Up", DRAG_LINES + 20, taken,
                              "the Up keys")      # the thumb is at the top
    xwpe.door.pointer(THUMB_X, THUMB_Y, window=xwpe.wid)
    time.sleep(0.2)
    with xwpe.door.held_button(1):
        time.sleep(0.1)
        for y in range(THUMB_Y + 10, THUMB_Y + 230, 20):
            xwpe.door.pointer(THUMB_X, y, window=xwpe.wid)
            time.sleep(0.03)
        time.sleep(0.3)
        xserver.compositor.end()
        code = _wait_exit(xwpe)
    assert code is not None, "xwpe still running %ds after its compositor ended" % EXIT_DEADLINE_S
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    with open(xwpe.srcfile + ".ESV") as fh:
        assert "L%02dxxxx" % (DRAG_LINES - 1) in fh.read()


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_compositor_end_during_a_drag_keeps_the_typed_keys_in_order(xserver, xwpe):
    """A burst is typed while the scrollbar thumb is held down (the editor is
    in its drag loop), and the compositor ends in the same drag: the text the .ESV file holds from the burst is a
    prefix of what was typed, in order and whole, and the keys it holds plus
    the keys the line counts as not applied are every key sent."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    taken = owner_api.seed_text(xwpe, _numbered_lines(), "the numbered lines")
    owner_api.send_keys_paced(xwpe, "Up", DRAG_LINES + 20, taken,
                              "the Up keys")
    xwpe.door.pointer(THUMB_X, THUMB_Y, window=xwpe.wid)
    with xwpe.door.held_button(1):
        # No pointer motion: a motion the editor reads between two keys moves
        # the cursor, as a drag should, and the burst would be split by it.
        for i in range(BURST_LINES):
            xwpe.type_now("k%02dx" % i)
            xwpe.key_now("Return")
        xserver.compositor.end()
        code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    found = NOT_APPLIED.search(line)
    not_applied = int(found.group(1)) if found else 0
    with open(xwpe.srcfile + ".ESV") as fh:
        saved = fh.read()
    # The cursor sat at the start of the first numbered line, so what was
    # typed is everything before that line, a last key line cut or whole.
    first_numbered = saved.index("L00xxxx")
    kept = saved[:first_numbered]
    assert _burst_text().startswith(kept), "burst out of order:\n" + saved
    assert len(kept) + not_applied == BURST_KEYS, (
        "%d keys in the file and %d counted, %d typed:\n%s"
        % (len(kept), not_applied, BURST_KEYS, saved))


TRACE_NAME = "ui.trace"           # relative: the editor's folder is the row's own
TRACED_STATE_ROW = dict(STATE_ROW, XWPE_UI_TRACE=TRACE_NAME)
ARROW_HELD_LINE = "a click on a scrollbar arrow"      # the hold's "modal enter"
DRAG_LEFT_LINE = "modal leave"
DOWN_ARROW_PX = (THUMB_X, 503)    # the vertical scrollbar's lower arrow


def _trace_lines(editor):
    """The editor's own trace lines so far, from the row's folder."""
    try:
        with open(os.path.join(os.path.dirname(editor.srcfile),
                               TRACE_NAME)) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _at(lines, text, start=0):
    """The index of the first line at or after `start` that holds `text`, or
    None."""
    for i in range(start, len(lines)):
        if text in lines[i]:
            return i
    return None


@pytest.mark.parametrize("xwpe", [TRACED_STATE_ROW], indirect=True)
def test_compositor_end_under_a_held_arrow_refuses_the_pointer_state(xserver, xwpe):
    """The compositor ends while the lower scrollbar arrow is held: the pointer
    read answers "display lost" (fk_w_mouse), and the hold ends because the
    display is lost, NOT because the button came up: the editor's own trace of
    the hold says it read no release (release-read=-1).  A hold that ended as
    a release would let the caller act on a click that is not the user's.  The
    editor saves and exits 1.  Wayland twin of the X11 row of the same name
    in tests/x11/test_display_lost.py."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, _numbered_lines(), "the numbered lines")
    xwpe.door.pointer(DOWN_ARROW_PX[0], DOWN_ARROW_PX[1], window=xwpe.wid)
    with xwpe.door.held_button(1):
        _wait_screen_quiet(xwpe)            # the repeat reached the last line
        with owner_api.skipping_when_refused():
            with owner_api.held(xwpe):
                # A pointer event and the end of the compositor both wait in
                # the socket, so the editor finds the loss inside the hold's
                # level read after the event, not in the hold's wait.
                xwpe.door.pointer(DOWN_ARROW_PX[0], DOWN_ARROW_PX[1] + 1,
                                  window=xwpe.wid)
                xserver.compositor.end()
        code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1 (None: it still spins)" % code
    left = _trace_lines(xwpe)
    enter = _at(left, ARROW_HELD_LINE)
    assert enter is not None, "the arrow hold never began: %r" % left[-4:]
    leave = _at(left, DRAG_LEFT_LINE, enter + 1)
    assert leave is not None, "the arrow hold never ended: %r" % left[-4:]
    hold = last_repeat_hold("\n".join(left[enter:leave + 1]))
    assert hold is not None, "the arrow hold traced no end: %r" % left[enter:leave + 1]
    assert hold[1] == -1, \
        "the hold took the lost display for the button coming up: %r" % (hold,)
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()


@needs("gcc")
@pytest.mark.parametrize("xwpe,slow", [(LOST_STUB_ENV, False),
                                        (SLOW_QUIT_ENV, True)],
                         indirect=["xwpe"], ids=["quits", "slow-quit"])
def test_compositor_end_ends_the_debugger_and_saves(xserver, dbx_stub, xwpe, slow):
    """The compositor ends at a stop under dbx: the editor saves, exits 1, the
    debugger is told to quit and goes, and it is sent no signal that dumps
    core.

    In the slow-quit row the debugger keeps writing output after "quit" for
    longer than the editor's end waits, so the end runs while output arrives
    and the editor paints on a connection that is gone: the end itself must
    have ended the debugger (the stand-in never logs QUIT FINISHED), and the
    save and the line are there."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, DBX_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "Ctrl-G R to stop on the breakpoint", STOP_TIMEOUT_S)
    pid = _read_pid(os.path.join(home, STUB_PID_FILE))
    assert pid, "the stand-in wrote no PID"
    xwpe.type(TYPED, delay=0.8)
    try:
        xserver.compositor.end()
        code = _wait_exit(xwpe, SLOW_EXIT_DEADLINE_S if slow else EXIT_DEADLINE_S)
        assert code == 1, "exit code %r, wanted 1" % code
        owner_api.holds_within(lambda: _gone(pid), "dbx to be gone", GONE_S,
                               poll=0.1)
        assert _gone(pid), "dbx (pid %d) was left running" % pid
        with open(os.path.join(home, DBX_STUB_LOG)) as fh:
            log = fh.read()
        cores = [s for s in CORE_SIGNALS if ("SIGNAL " + s) in log]
        assert not cores, "dbx was sent %s, which dumps core" % cores
        if slow:
            assert "QUIT FINISHED" not in log, "dbx ended by itself, not by the end"
            assert _lost_line(xwpe) is not None, xwpe.owned.log_text()
        with open(xwpe.srcfile + ".ESV") as fh:
            assert TYPED in fh.read()
    finally:
        if not _gone(pid):
            os.kill(pid, signal.SIGKILL)
