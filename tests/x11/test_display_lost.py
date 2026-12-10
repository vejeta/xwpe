"""The graphical editor keeps unsaved work when its X server goes away.

The X server crashes, the session ends or the connection is cut.  Xlib's own
handler used to end the editor at once with its "X connection broken" line,
and the text typed since the last save was lost.  Now the editor writes every
window with unsaved changes to its .ESV file (`xwpe -r` reopens it), prints
one line saying the X server is gone, and exits with code 1, the code Xlib's
handler gave.

The child-ending step of e_display_lost_exit (the build without Xlib's exit
handler) is checked by hand: see WAYLAND-TESTING.txt.

Each row starts an X server of its own (and its window manager) and ends it
itself, never the suite's.  The rows declare the loss and the exit with
expect_display_loss() and expect_exit(code=1), so a crash or an exit nobody
asked for still fails them.

test_x_server_end_saves_and_exits
    Type, end the X server through the owner, and the editor exits with 1
    within a scaled deadline, tells the user, and the text is in t.c.ESV.
    Red before the lost-display owner: the editor exited 1 with Xlib's own
    line and no .ESV file.

test_x_server_end_gives_no_count_of_keys_not_applied
    The editor is held while a burst is typed and the X server ends: the line
    has no count of keys not applied.  The Wayland line has one (the
    difference is the library's: Xlib's queue cannot be counted once the
    connection is lost).

test_x_server_end_ends_the_debugger_and_saves
    The same while dbx (the stand-in of tests/stubs/legacy) holds the program
    at a breakpoint: the editor's end still tells the debugger to quit, the
    debugger goes, and the .ESV file is written.  The Wayland twin is in
    tests/wayland/test_display_lost.py.

test_x_server_end_inside_a_scrollbar_drag_refuses_the_repaint
    The server ends while a scrollbar drag holds the screen, and the drag then
    ends: from the editor's own trace, the pointer grab is refused inside the
    drag, no repaint is tried inside it, and the key reader's repaint and the
    display teardown are refused after it, in that order.  Red before the
    owner of the X11 connection: the drag's end let go of the pointer on a
    server that was gone.
"""
import contextlib
import os
import signal
import time

import pytest
from host_tools import needs

import gui_owner as owner_api
from conftest import (SCREEN, _start_window_manager,
                      display_name, serve_display)
from display_state import door_on
from hold_rows import last_repeat_hold
from test_debug_answer_wait import (
    DBX_BREAK_LINE, DBX_STUB_ENV, DBX_STUB_LOG, MIN_BAR_PIXELS, STOP_GREEN,
    STOP_TIMEOUT_S, _count, _go_to_line, _wait, dbx_stub)

EXIT_DEADLINE_S = 10
SLOW_EXIT_DEADLINE_S = 60
EXIT_POLL_S = 0.1
GONE_S = 6
TYPED = "hello lost display"
LOST_LINE = "xwpe: connection to the X server lost"
# Enough numbered lines for a vertical scrollbar, and where its thumb starts
# (the geometry of tests/x11/test_mouse_scroll.py).
DRAG_LINES = 50
THUMB_X, THUMB_Y = 1019, 70
# An editor that starts with an empty window and reports its own state, which
# is what gui_owner.seed_text and keys_taken wait on.
STATE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}
TRACED_STATE_ROW = dict(STATE_ROW, XWPE_UI_TRACE="ui.trace")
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
TRACE_NAME = "ui.trace"           # relative: the editor's folder is the row's own
TRACED = {"XWPE_UI_TRACE": TRACE_NAME}
# What the editor's own trace says when a scrollbar drag takes the screen
# (e_scroll_drag_begin) and when it gives it back (e_scroll_drag_end, after the
# repaint its end asks for).
DRAG_HELD_LINE = "a scrollbar drag"
DRAG_LEFT_LINE = "modal leave"
MODAL_ENTER = "modal enter"
# What the owner of the X11 connection says about a call it refused because
# the server is gone: one line per call, naming what it refused.
REFUSED_AFTER_LOSS = "after the loss"
REFUSED_REFRESH = "refused the refresh after the loss"
REFUSED_GRAB = "refused the pointer grab after the loss"
REFUSED_TEARDOWN = "refused the display teardown after the loss"

@pytest.fixture
def xserver(gui_owner, tmp_path, request):
    """An X server of this row, with its window manager, in place of the
    suite's: the row ends it, so no other row may depend on it.  The owner
    ends what is left with the row, and the rows after this one ask the
    suite's display again, not this one."""
    display = owner_api.start_x_server(gui_owner, request, str(tmp_path), SCREEN)
    with serve_display(display):
        _start_window_manager(gui_owner, request, display, str(tmp_path))
        yield display


def _wait_exit(editor, deadline=EXIT_DEADLINE_S):
    """The editor's exit code, or None when it still runs after the deadline
    (stretched by the owner's wait scale, which the constants are not)."""
    ended = owner_api.holds_within(lambda: editor.proc.poll() is not None,
                                   "the editor to end after its display was lost",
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


def _trace_lines(editor):
    """The editor's own trace lines so far, from the row's folder."""
    try:
        with open(os.path.join(os.path.dirname(editor.srcfile),
                               TRACE_NAME)) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _numbered_lines():
    """DRAG_LINES short numbered lines, enough for a vertical scrollbar."""
    return "".join("L%02dxxxx\n" % i for i in range(DRAG_LINES))


@contextlib.contextmanager
def _dragging_the_thumb(xwpe):
    """Type DRAG_LINES numbered lines, put the scrollbar's thumb at the top,
    take it and drag it down, and hold it for the body.

    The editor is then inside the drag loop, which it leaves only for the
    button's release or for a display that is gone.  The body ends the
    display; the button is let go when the body is over, unless the display
    went with it.  The row must start an editor with STATE_ROW."""
    taken = owner_api.seed_text(xwpe, _numbered_lines(), "the numbered lines")
    for _ in range(DRAG_LINES + 20):        # the thumb is at the top
        xwpe.key_now("Up")
    owner_api.keys_taken(xwpe, taken + DRAG_LINES + 20, "the Up keys")
    door = door_on(display_name())
    door.pointer(THUMB_X, THUMB_Y, window=xwpe.win)
    time.sleep(0.2)
    with door.held_button(1):
        time.sleep(0.1)
        for y in range(THUMB_Y + 10, THUMB_Y + 230, 20):
            door.pointer(THUMB_X, y, window=xwpe.win)
            time.sleep(0.03)
        yield


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_x_server_end_saves_and_exits(xserver, xwpe):
    """End the X server under an editor with typed, unsaved text: it exits 1
    within the deadline, says the X server is gone, and t.c.ESV holds the text."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, TYPED)
    xserver.server.end()
    code = _wait_exit(xwpe)
    assert code is not None, "xwpe still running %ds after its X server ended" % EXIT_DEADLINE_S
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    saved = xwpe.srcfile + ".ESV"
    assert os.path.exists(saved), sorted(os.listdir(os.path.dirname(saved)))
    with open(saved) as fh:
        assert TYPED in fh.read()


BURST_LINES = 24
KEYS_PER_BURST_LINE = 5          # "kNNx" and a Return
BURST_KEYS = BURST_LINES * KEYS_PER_BURST_LINE
SEED_LINE = "seeded\n"
NOT_APPLIED = "typed keys were not applied"


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_x_server_end_gives_no_count_of_keys_not_applied(xserver, xwpe):
    """The editor is held while a burst is typed, the X server ends, and the
    editor is let go: the line the user reads names the server and the reason
    and carries no count.  This is the one difference from the Wayland line
    (tests/wayland/test_display_lost.py), forced by the library: the keys
    wait in Xlib's own queue, which cannot be counted safely once the
    connection is lost."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, SEED_LINE)
    with owner_api.skipping_when_refused():
        with owner_api.held(xwpe) as hold:
            for i in range(BURST_LINES):
                xwpe.type_now("k%02dx" % i)
                xwpe.key_now("Return")
            hold.wait_queued(BURST_KEYS)
            xserver.server.end()
    code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    assert NOT_APPLIED not in line, line
    assert os.path.exists(xwpe.srcfile + ".ESV")


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
@pytest.mark.parametrize("where", sorted(HELD_AT), ids=sorted(HELD_AT))
def test_x_server_end_with_a_button_held_saves_and_exits(xserver, xwpe, where):
    """The X server ends while button 1 is held down on the menu bar, in the
    text or on the scrollbar's track: the editor must reach the wait that ends
    it.  It used to spin at full speed, because a pointer that cannot be
    queried was still reported as holding the button, so every poll was a
    click and the editor never waited.

    Reference mutation (the [menu] row goes red, the editor hangs): in
    e_x_getch remove the key_b initialisation, the WpeXInfo.lost check and
    the XQueryPointer return check together.  Removing only one of them does
    not reproduce the hang."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    if where == "track":
        owner_api.seed_text(xwpe, TYPED + "\n" + _numbered_lines(), "the text")
    else:
        owner_api.seed_text(xwpe, TYPED)
    px, py = HELD_AT[where]
    door = door_on(display_name())
    door.pointer(px, py, window=xwpe.win)
    time.sleep(0.2)
    with door.held_button(1):
        time.sleep(1.0)
        xserver.server.end()
        code = _wait_exit(xwpe)
    assert code is not None, "xwpe still running %ds after its X server ended" % EXIT_DEADLINE_S
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    assert os.path.exists(xwpe.srcfile + ".ESV")


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_x_server_end_during_a_scrollbar_drag_saves_and_exits(xserver, xwpe):
    """The X server ends while the scrollbar thumb is held down, the editor
    waiting inside the drag for the next pointer event: it exits 1, says so,
    and t.c.ESV holds the text.  Before the drag waited for events itself,
    Xlib's read crashed the editor once its handlers had returned: no .ESV
    and no line."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    with _dragging_the_thumb(xwpe):
        time.sleep(0.3)
        xserver.server.end()
        code = _wait_exit(xwpe)
    assert code is not None, "xwpe still running %ds after its X server ended" % EXIT_DEADLINE_S
    assert code == 1, "exit code %r, wanted 1 (a crash is %r)" % (code, code)
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    with open(xwpe.srcfile + ".ESV") as fh:
        assert "L%02dxxxx" % (DRAG_LINES - 1) in fh.read()


@needs("gcc")
@pytest.mark.parametrize("xwpe,slow", [(LOST_STUB_ENV, False),
                                        (SLOW_QUIT_ENV, True)],
                         indirect=["xwpe"], ids=["quits", "slow-quit"])
def test_x_server_end_ends_the_debugger_and_saves(xserver, dbx_stub, xwpe, slow):
    """The X server ends at a stop under dbx: the editor saves, exits 1, the
    debugger is told to quit and goes, and it is sent no signal that dumps core.

    In the slow-quit row the debugger keeps writing output after "quit" for
    longer than the editor's end waits, so the end runs while output arrives
    on a display that is gone: the end itself must have ended the debugger
    (the stand-in never logs QUIT FINISHED), and the save and the line are
    there."""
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
        xserver.server.end()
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


def _at(lines, text, start=0):
    """The index of the first line at or after `start` that holds `text`, or
    None.  The refusals are asserted in the order the trace holds them, so a
    site that only refuses part of the work cannot pass the row."""
    for i in range(start, len(lines)):
        if text in lines[i]:
            return i
    return None


@pytest.mark.parametrize("xwpe", [TRACED_STATE_ROW], indirect=["xwpe"])
def test_x_server_end_inside_a_scrollbar_drag_refuses_the_repaint(xserver, xwpe):
    """The X server ends while the editor is inside the scrollbar drag, and the
    drag then ends: no call of the four paths that follow may reach the server
    that is gone.

    The row proves the order from the editor's own trace.  When the server
    ends, the drag's line is there and its leave is not, so the editor is
    inside the drag loop, which it leaves only for the button's release or the
    loss; no release is sent, so what ends the drag is the loss, and the leave
    that then appears in the trace comes after it.  Three paths in three files
    then run against a display that is gone, and only an owner of the X11
    connection refuses all three (the key reader no longer asks the server
    for the pointer: a press is reported once, from its own event):

    1. the drag's end (we_mouse.c): it lets go of the pointer, so "the
       pointer grab" is refused before "modal leave".  A drag that the loss
       ended draws nothing at its end (the screen is not the user's any
       more), so no "the refresh" is refused between the drag's "modal
       enter" and its "modal leave";
    2. the key reader's entry (we_xterm.c e_x_getch): "the refresh" is
       refused after "modal leave";
    3. the end itself (we_xterm.c e_x_display_end, reached from the exit
       teardown): "the display teardown", the last refusal of the run.

    Without the owner these reach libXrender, and on an X stack that does not
    drop requests after the I/O error handler returned (the CI runner's) the
    editor dies of SIGSEGV in XRenderCompositeText8 with no .ESV file and no
    line.
    """
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    with _dragging_the_thumb(xwpe):
        _wait_screen_quiet(xwpe)            # the drag painted the last motion
        held = _trace_lines(xwpe)
        assert any(DRAG_HELD_LINE in line for line in held), held[-3:]
        assert not any(DRAG_LEFT_LINE in line for line in held), held[-3:]
        xserver.server.end()
        code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1 (a crash is %r)" % (code, code)
    left = _trace_lines(xwpe)
    leave = _at(left, DRAG_LEFT_LINE)
    assert leave is not None, \
        "the drag never ended after the loss: %r" % left[-3:]
    grab = _at(left, REFUSED_GRAB)
    assert grab is not None and grab < leave, \
        "the drag's end still let go of the pointer on a server that is gone: %r" % left[-3:]
    enter = _at(left, DRAG_HELD_LINE)
    assert enter is not None and enter < leave, left[-3:]
    # The drag's own end (its cursor repaint) runs right after its "modal
    # leave", before the click's release is waited for ("modal enter" of the
    # hold that follows): nothing is repainted from the drag's enter to there.
    after = _at(left, MODAL_ENTER, leave + 1)
    assert after is not None, "no hold followed the drag: %r" % left[leave:]
    inside = _at(left, REFUSED_REFRESH, enter + 1)
    assert inside is None or inside > after, \
        "the drag's end tried a repaint on a server that is gone: %r" % left[enter:after + 1]
    second_paint = _at(left, REFUSED_REFRESH, leave + 1)
    assert second_paint is not None, \
        "the key reader never tried its repaint after the drag gave the screen back: %r" % left[-3:]
    teardown = _at(left, REFUSED_TEARDOWN, second_paint + 1)
    assert teardown is not None, \
        "the end still tore the display down on a server that is gone: %r" % left[-3:]
    refusals = [i for i, line in enumerate(left) if REFUSED_AFTER_LOSS in line]
    assert teardown == refusals[-1], \
        "something still reached the server after the teardown: %r" % left[teardown + 1:]
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    with open(xwpe.srcfile + ".ESV") as fh:
        assert "L%02dxxxx" % (DRAG_LINES - 1) in fh.read()


REFUSED_POINTER_STATE = "refused the pointer state after the loss"
ARROW_HELD_LINE = "a click on a scrollbar arrow"      # the hold's "modal enter"
DOWN_ARROW_PX = (THUMB_X, 503)    # the vertical scrollbar's lower arrow


@pytest.mark.parametrize("xwpe", [TRACED_STATE_ROW], indirect=["xwpe"])
def test_x_server_end_under_a_held_arrow_refuses_the_pointer_state(xserver, xwpe):
    """The X server (the row's own, never the suite's) ends while the lower
    scrollbar arrow is held: the hold's level read is refused as "the pointer
    state" (fk_x_mouse asks the owner of the connection first), and the hold
    ends because the display is lost, NOT because the button came up: the
    editor's own trace of the hold says it read no release, and the refusal
    comes inside the hold or inside the click's release wait right after it
    (each between its own "modal enter" and "modal leave").  A hold that ended
    as a release would let the caller act on a click that is not the user's.
    The editor saves and exits 1 instead of spinning on a pointer it can no
    longer ask."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    owner_api.seed_text(xwpe, _numbered_lines(), "the numbered lines")
    door = door_on(display_name())
    door.pointer(DOWN_ARROW_PX[0], DOWN_ARROW_PX[1], window=xwpe.win)
    with door.held_button(1):
        _wait_screen_quiet(xwpe)            # the repeat reached the last line
        xserver.server.end()
        code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1 (None: it still spins)" % code
    left = _trace_lines(xwpe)
    enter = _at(left, ARROW_HELD_LINE)
    assert enter is not None, "the arrow hold never began: %r" % left[-4:]
    leave = _at(left, DRAG_LEFT_LINE, enter + 1)
    assert leave is not None, "the arrow hold never ended: %r" % left[-4:]
    # The loss is found by the hold's wait or by its level read, whichever
    # the timing gives first, so the refusal of the pointer state is in the
    # arrow hold or in the click's own release wait that follows it (the
    # next "modal enter" and "modal leave"); never later.
    second = _at(left, MODAL_ENTER, leave + 1)
    end = _at(left, DRAG_LEFT_LINE, second + 1) if second is not None else None
    state = _at(left, REFUSED_POINTER_STATE, enter + 1)
    assert state is not None and state < (end if end is not None else leave), \
        "the hold never asked the pointer state of a server that is gone: %r" % left[-4:]
    hold = last_repeat_hold("\n".join(left[enter:leave + 1]))
    assert hold is not None, "the arrow hold traced no end: %r" % left[enter:leave + 1]
    assert hold[1] == -1, \
        "the hold took the lost display for the button coming up: %r" % (hold,)
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()

