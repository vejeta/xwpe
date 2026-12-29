"""Algol 68 (a68g --monitor) source-level debugger backend for wpe (DEB_A68G).

xwpe drives Algol 68 Genie's built-in monitor (`a68g --monitor`) as a debugger
backend, exactly like gdb/jdb/pdb: a .a68 file auto-selects a68g, Ctrl-G B sets
a breakpoint, Ctrl-G R runs to it, Ctrl-G S steps, Ctrl-G W inspects a variable,
Ctrl-G P shows the captured program output, and the program's end is detected so
the session quits cleanly.

These are full interactive sessions (compile + monitor startup), so timing is
generous.  Requires a68g installed; skips otherwise.

Notes learned empirically (kept here so the test is not fragile by accident):
  * wpe puts the terminal in application-cursor mode -- Down is ESC O B
    (``\\033OB``), not ESC [ B (which would insert a literal 'B').
  * Starting the debugger on a .a68 file pops a modal
    "Algol 68 file: switching to a68g monitor." notice (like pdb/jdb); it is
    dismissed with Return before the monitor runs.
"""
import os
import time

import pytest

import deep_folder
from host_tools import needs
from wpe_driver import ALT, WpeSession, wait_until

pytestmark = needs("a68g")

# factorial(5) = 120; line 3 ("ELSE n * factorial(n - 1)") is the recursive
# body, hit with n = 5 on the first stop.
FACTORIAL = (
    "PROC factorial = (INT n) INT:\n"
    "  IF n <= 1 THEN 1\n"
    "  ELSE n * factorial(n - 1)\n"
    "  FI;\n"
    "\n"
    "INT result := factorial(5);\n"
    'print(("factorial(5) = ", result, newline))\n'
)

CTRL_G = "\x07"     # debugger command prefix
DOWN = "\033OB"     # application-cursor-mode Down (see module docstring)
F7 = "\033[18~"     # Trace into
F8 = "\033[19~"     # Step (over)
F9 = "\033[20~"     # Make


def _text(w):
    return "\n".join(w.display())


def _box_balance(w):
    """(#top-borders, #bottom-borders) of the window frames on screen.

    ncurses ACS draws a box top as l...k and a bottom as m...j (pyte shows the
    VT100 ACS letters).  Every window contributes exactly one of each, so a
    coherent screen is balanced.  A stale border left behind by a botched
    resize repaint shows up as an extra bottom with no matching top.
    """
    tops = bottoms = 0
    for row in w.display():
        r = row.strip()
        if len(r) >= 3 and r[0] == "l" and r[-1] == "k":
            tops += 1
        elif len(r) >= 3 and r[0] == "m" and r[-1] == "j":
            bottoms += 1
    return tops, bottoms


def _status(w):
    return w.display()[20]


def _mark_line(w):
    """The source line carrying the current-line mark, or None."""
    return w.mark_line(drain=0.6)


# @scenario SC-debug-21
def test_a68g_breakpoint_run_watch(tmp_path):
    """Set a breakpoint inside factorial, run to it, and inspect n (= 5).

    Exercises: auto-select a68g, Ctrl-G B (breakpoint %d), Ctrl-G R (compile +
    `a68g --monitor` + continue), the cursor-sync that jumps to the stopped
    line, and Ctrl-G W (`evaluate n` -> "(INT) +5") in the Watches window.

    Ctrl-G R must start the monitor immediately -- the a68g backend is
    auto-selected SILENTLY (no modal "switching to a68g" popup that would block
    the run and look like nothing happened), so no key is sent to dismiss one.

    The file is opened through a *subdirectory* ("src/factorial.a68") on
    purpose: a68g does not name the source file in its stop output, so the
    cursor-sync must locate the open .a68 window by extension, not by a path
    that would otherwise mismatch the working directory (regression guard for
    the "Can't find file" popup on a subdir-qualified path).
    """
    import os
    os.makedirs(os.path.join(str(tmp_path), "src"), exist_ok=True)
    with WpeSession(str(tmp_path), FACTORIAL, filename="src/factorial.a68",
                    wait=2.0) as w:
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)            # cursor on line 3 (recursive body)
        w.key(CTRL_G, "b", delay=0.5)     # Ctrl-G B: toggle breakpoint
        # Park the cursor on line 6, away from the breakpoint: only the
        # debugger can bring the stop back to line 3, so the mark asserted
        # below is the monitor's stop and not where the cursor already was.
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)            # cursor on line 6
        assert _mark_line(w) is None, \
            "with no session there is no current-line mark to be had:\n%s" \
            % _text(w)
        w.key(CTRL_G, "r", delay=2.0)     # Ctrl-G R: run (no popup to dismiss)
        w._drain(5.0)                     # wait for compile + monitor + stop
        # The stop must be marked on the breakpoint line (line 3).
        assert w.alive(), "wpe died starting the a68g monitor"
        assert _mark_line(w) == 3, \
            "the current-line mark should sit on the breakpoint line 3, not " \
            "on line 6 where the cursor was parked:\n%s" % _text(w)
        assert "3:" in _status(w), \
            "debugger should stop on line 3 (status shows L:C):\n%s" % _status(w)
        # Watch n -- a68g reports "(INT) +5".
        w.key(CTRL_G, "w", delay=1.0)     # Ctrl-G W: make watch
        w.key("n", delay=0.5)
        w.key("\r", delay=2.0)
        text = _text(w)
        assert w.alive(), "wpe died making a watch"
        assert "Watches" in text, "a Watches window should open:\n%s" % text
        assert "+5" in text, \
            "watch on n should show a68g's value (INT) +5:\n%s" % text
        # Stepping into the next recursive call (n - 1) must re-evaluate the
        # watch: n becomes +4.  (Regression: the Watches window used to show the
        # stale +5 because the a68g step path never refreshed it.)
        w.key(F8, delay=2.5)              # Step
        text = _text(w)
        assert w.alive(), "wpe died stepping with a watch set"
        assert "+4" in text, \
            "watch on n should update to (INT) +4 after stepping into " \
            "factorial(n - 1):\n%s" % text


# @scenario SC-debug-21
@pytest.mark.parametrize("total", [200, 400, 4000])
def test_a68g_starts_on_a_source_under_a_very_long_path(tmp_path, total):
    """A .a68 file in a very deep directory (past 128 and past 256 bytes,
    and close to PATH_MAX) still starts the monitor and stops, marked, on its
    breakpoint (the path was cut short before, and a68g ended at once)."""
    # The row is about a path near `total`, not past it: under a folder that
    # is already that long the premise cannot be made, and the row says so.
    deep_folder.premise_not_past(tmp_path, total)
    deep = deep_folder.at_least(tmp_path, total, leaf="factorial.a68")
    rel = os.path.relpath(os.path.join(deep, "factorial.a68"), str(tmp_path))
    assert total <= len(os.path.join(str(tmp_path), rel)) <= total + deep_folder.COMPONENT
    with WpeSession(str(tmp_path), FACTORIAL, filename=rel, wait=2.0) as w:
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)            # cursor on line 3
        w.key(CTRL_G, "b", delay=0.5)     # Ctrl-G B: toggle breakpoint
        w.key(CTRL_G, "r", delay=2.0)     # Ctrl-G R: run
        w._drain(5.0)
        assert w.alive(), "wpe died starting the a68g monitor"
        assert _mark_line(w) == 3, \
            "a68g should stop on the breakpoint line 3 of a long-path " \
            "file:\n%s" % _text(w)


def test_a68g_run_to_completion_captures_output(tmp_path):
    """Run a .a68 program under the debugger to completion.

    With no breakpoint, a68g auto-breaks at line 1 and Ctrl-G R continues to the
    end: the program's output ("factorial(5) = +120") is captured into the
    Messages window (Ctrl-G P), the end is said there in one line ("Program
    exited."), and the session quits cleanly without hanging.
    """
    with WpeSession(str(tmp_path), FACTORIAL, filename="factorial.a68",
                    wait=2.0) as w:
        w.key(CTRL_G, "r", delay=2.0)     # Ctrl-G R: run (no popup to dismiss)
        w._drain(6.0)                     # run to completion
        # The end is a line in Messages, not a box: no key to dismiss it, and
        # an Enter here would edit the source.
        w.key(CTRL_G, "p", delay=1.5)     # Ctrl-G P: program output -> Messages
        text = _text(w)
        assert w.alive(), "wpe died running the a68g program to completion"
        assert "120" in text, \
            "program output (factorial(5) = +120) should reach Messages:\n%s" \
            % text


def test_a68g_restart_after_finish_no_crash(tmp_path):
    """Re-run the debugger after the program finished -- must not crash.

    Regression for a SIGSEGV: a68g auto-breaks at line 1 and must never call
    e_mk_brk_main (the temp-breakpoint-at-main helper).  When it did, the helper
    allocated a phantom breakpoint slot and corrupted e_d_nbrpts to -1 across
    restarts, so the second Ctrl-G R after the program ended dereferenced a NULL
    breakpoint array.  The breakpoint must also still be armed on the re-run
    (the run stops at line 8 again), not run straight through.
    """
    with WpeSession(str(tmp_path), FACTORIAL, filename="factorial.a68",
                    wait=2.0) as w:
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)            # cursor on line 3 (recursive body)
        w.key(CTRL_G, "b", delay=0.5)     # breakpoint
        w.key(CTRL_G, "r", delay=2.0)     # run (no popup to dismiss)
        w._drain(4.0)                     # stop at breakpoint
        # Continue until the program finishes (recursion depth 5 + tail).
        for _ in range(8):
            w.key(CTRL_G, "r", delay=2.0)
            if "Program exited." in _text(w) or "120" in _text(w):
                break
        # Re-run twice: the original crash struck on the second Ctrl-G R.
        w.key(CTRL_G, "r", delay=2.0)
        w._drain(3.0)
        assert w.alive(), "wpe crashed re-running a68g after the program finished"
        w.key(CTRL_G, "r", delay=2.0)
        w._drain(4.0)
        assert w.alive(), \
            "wpe crashed on the second a68g re-run after finish (e_mk_brk_main)"
        # The breakpoint should re-arm: the re-run stops at line 3 again (the
        # status line "L:C" shows 3 somewhere on screen).  Layout can vary, so
        # scan all rows rather than pinning the status row.
        assert any(" 3:" in row for row in w.display()), \
            "re-run should re-stop at the breakpoint (line 3):\n%s" % _text(w)


def _front_bottom_row(w):
    """The screen row of the front window's bottom border: the one that
    carries the horizontal scrollbar's left arrow."""
    rows = [y for y, r in enumerate(w.display()) if r.startswith("m") and "<" in r]
    assert len(rows) == 1, "no one front window bottom on screen:\n%s" % _text(w)
    return rows[0]


SIZE_MOVE_STEPS = 3     # Page Up presses of one shrink, a row each


def test_resizing_debug_windows_leaves_no_stale_borders(tmp_path):
    """Size/Move on overlapping debug windows must repaint the whole desktop.

    With Messages + Watches stacked at the bottom during a debug session,
    shrinking one used to redraw only that frame -- leaving a stale border and a
    half-erased neighbour (the Watches window cut to a single line).  e_size_move
    now repaints the desktop, so the window-box borders stay balanced (no
    orphan bottom border) and the source window stays intact.
    """
    with WpeSession(str(tmp_path), FACTORIAL, filename="factorial.a68",
                    wait=2.0) as w:
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)
        w.key(CTRL_G, "b", delay=0.4)         # breakpoint
        w.key(CTRL_G, "r", delay=2.0)         # run -> Messages + stop
        w._drain(4.0)
        w.key(CTRL_G, "w", delay=0.8)         # watch n -> Watches window
        w.key("n", delay=0.4)
        w.key("\r", delay=1.2)

        def size_move_shrink():
            before = _front_bottom_row(w)
            w.key("\033w", "s", delay=0.7)    # Window -> Size/Move
            for _ in range(SIZE_MOVE_STEPS):
                w.key("\033[5~", delay=0.3)   # Page Up : shrink height
            w.key("\r", delay=0.7)            # confirm
            w._drain(1.0)
            assert _front_bottom_row(w) == before - SIZE_MOVE_STEPS, \
                "Size/Move did not shorten the front window from row %d:\n%s" \
                % (before, _text(w))

        size_move_shrink()                    # shrink the active (Watches)
        w.key("\033n", delay=0.7)             # Window -> Next (to Messages)
        size_move_shrink()                    # shrink Messages

        assert w.alive(), "wpe died resizing overlapping debug windows"
        w._drain(1.0)                         # let the final repaint settle
        tops, bottoms = _box_balance(w)
        assert tops == bottoms, \
            "stale window border after resize (tops=%d, bottoms=%d):\n%s" \
            % (tops, bottoms, _text(w))
        # The source window must survive intact (the bug sometimes ate into it).
        assert "PROC factorial" in _text(w), \
            "source window corrupted by the resize repaint:\n%s" % _text(w)


def test_messages_window_not_collapsed_by_opening_watches(tmp_path):
    """Opening Watches must not collapse the already-open Messages window.

    e_position_messages_window positions BOTH the Messages and Watches windows at
    the bottom.  Its editor-clamp loop skipped only the window being positioned,
    so positioning Watches clamped the Messages window's e.y to split_y while its
    a.y stayed split_y+1 -- an inverted, one-row-tall Messages window.  Order
    matters: Ctrl-G R (Messages) THEN the watch (Watches) is what triggered it.

    After the fix, shrinking the (overlapping, on-top) Watches window reveals the
    full-height Messages window: its bottom border reaches the desktop bottom, so
    a box bottom border (m...j in ACS) appears in the last rows before the F-key
    bar.  With the bug it was collapsed and that area stayed blank.
    """
    with WpeSession(str(tmp_path), FACTORIAL, filename="factorial.a68",
                    wait=2.0) as w:
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=2.0)        # run -> Messages window (full bottom)
        w._drain(4.0)
        w.key(CTRL_G, "w", delay=0.8)        # watch -> Watches (used to clamp Messages)
        w.key("n", delay=0.4)
        w.key("\r", delay=1.2)
        # Shrink the on-top Watches window so the Messages window shows through.
        w.key("\033w", "s", delay=0.7)       # Window -> Size/Move
        for _ in range(3):
            w.key("\033[5~", delay=0.3)      # Page Up: shrink height
        w.key("\r", delay=0.8)

        assert w.alive(), "wpe died opening Watches over Messages"
        rows = w.display()
        # The function-key bar is the last non-blank row; the full-height Messages
        # window's bottom border must sit just above the desktop bottom.
        bottom_borders = [i for i, r in enumerate(rows)
                          if r.strip().startswith("m") and r.strip().endswith("j")]
        assert bottom_borders, "no window borders on screen:\n%s" % _text(w)
        assert max(bottom_borders) >= len(rows) - 3, (
            "Messages window collapsed (no full-height bottom border reaching the "
            "desktop bottom -- inverted geometry regression):\n%s" % _text(w))


def test_current_line_is_a_readable_green_bar(tmp_path):
    """The stopped-at (current execution) line is a green bar, not low-contrast.

    It used to be Blue(12)-on-Turquoise(6), nearly unreadable on the Dark Slate
    Blue editor background; it is now black on green -- a clear "executing here"
    bar, distinct from the red breakpoint bar.
    """
    with WpeSession(str(tmp_path), FACTORIAL, filename="factorial.a68",
                    wait=2.0) as w:
        w.key(DOWN, delay=0.4)
        w.key(DOWN, delay=0.4)             # cursor on line 3
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=2.0)      # run -> stop at line 3
        w._drain(4.0)
        assert w.alive(), "wpe died starting the debugger"
        # The executing line carries the current-line mark.  This used to scan
        # rows 2..11 for any background containing "green", which any greenish
        # row satisfied; the mark's exact colour is what makes the bar readable.
        assert _mark_line(w) is not None, \
            "current execution line is not highlighted with the mark:\n%s" \
            % _text(w)


# ---- a warning does not end the start -------------------------------------

WARNED = ("BEGIN\n"
          "  INT unused = 3;\n"
          "  INT x := 1;\n"
          "  x := x + 1;\n"
          "  print ((\"x is \", whole (x, 0), new line))\n"
          "END\n")
START_S = 30
STEP_S = 15


def _marks(w, line, timeout, why):
    there = lambda: w.mark_line(drain=0.1) == line
    assert wait_until(w, there, timeout) or there(), \
        "%s: the mark should be on line %d, it is on %s:\n%s" \
        % (why, line, w.mark_line(), _text(w))


def _settled_mark(w):
    """The marked line once nothing moves any more."""
    w._drain(1.5)
    return w.mark_line()


def _break_at(w, line):
    """The cursor goes to @line and the breakpoint there changes."""
    w.key(ALT.SEARCH, delay=0.5)
    w.key("g", delay=0.6)
    w.key(str(line))
    w.key("\r", delay=0.6)
    w.key(CTRL_G, "b", delay=0.5)


def _says(w, words, timeout):
    said = lambda: words in "\n".join(w.display(drain=0.1))
    assert wait_until(w, said, timeout) or said(), \
        "%r is not on the screen:\n%s" % (words, _text(w))


def test_a68g_debugs_a_program_it_only_warns_about(tmp_path):
    """A name that is not used is a warning: the session starts all the same
    and stops on the marked line, and Messages counts the warning."""
    with WpeSession(str(tmp_path), WARNED, filename="w.a68", wait=1.5) as w:
        _break_at(w, 4)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, 4, START_S, "the run")
        w.key(CTRL_G, "p", delay=1.0)
        _says(w, "0 errors, 1 warning", STEP_S)


def test_a68g_shows_a_warning_with_its_line(tmp_path):
    """Make shows the line and what a68g says of it, counts a warning and no
    error, and does not say that the build failed."""
    with WpeSession(str(tmp_path), WARNED, filename="w.a68", wait=1.5,
                    rows=40) as w:         # Messages shows the whole of it
        w.key(F9, delay=1.0)
        _says(w, "0 errors, 1 warning", START_S)
        _says(w, "2       INT unused = 3;", STEP_S)
        _says(w, "is not used", STEP_S)
        assert "failed" not in _text(w), _text(w)


def test_a68g_does_not_start_a_program_with_an_error(tmp_path):
    """A name that is not declared is an error: no session.  a68g says
    nothing of its warnings then."""
    wrong = WARNED.replace("x + 1", "x + nosuch")
    with WpeSession(str(tmp_path), wrong, filename="w.a68", wait=1.5) as w:
        _break_at(w, 5)
        w.key(CTRL_G, "r", delay=1.0)
        _says(w, "1 error, 0 warnings", START_S)
        assert _settled_mark(w) is None, "a session started:\n%s" % _text(w)


# ---- a step over a call, and Finish ---------------------------------------

CALLS = ("BEGIN\n"
         "  PROC fac = (INT n) INT: (\n"
         "    INT r := 1;\n"
         "    IF n > 1 THEN\n"
         "      r := n * fac (n - 1)\n"
         "    FI;\n"
         "    r\n"
         "  );\n"
         "  PROC fib = (INT n) INT: (\n"
         "    INT r := n;\n"
         "    IF n > 1 THEN\n"
         "      r := fib (n - 1) + fib (n - 2)\n"
         "    FI;\n"
         "    r\n"
         "  );\n"
         "  INT x := fac (4);\n"
         "  x := fib (3);\n"
         "  print ((\"x is \", whole (x, 0), new line))\n"
         "END\n")
FAC_FIRST, FAC_IF, FAC_CALL, FAC_LAST = 3, 4, 5, 7
FIB_FIRST, FIB_IF, FIB_CALL, FIB_LAST = 10, 11, 12, 14
MAIN_FAC, MAIN_FIB, MAIN_PRINT = 16, 17, 18


def _stopped_at(tmp_path, line):
    """CALLS under a68g, stopped on @line, the one breakpoint."""
    w = WpeSession(str(tmp_path), CALLS, filename="c.a68", wait=1.5)
    _break_at(w, line)
    w.key(CTRL_G, "r", delay=1.0)
    _marks(w, line, START_S, "the run")
    return w


def _f8_goes(w, *lines):
    """One F8 for each of @lines, the mark on it after the press."""
    for line in lines:
        w.key(F8, delay=0.3)
        _marks(w, line, STEP_S, "F8")
        assert _settled_mark(w) == line, \
            "F8 went on from line %d:\n%s" % (line, _text(w))


def test_a68g_f8_passes_a_recursive_call(tmp_path):
    """F8 on the line that calls the procedure it is in goes to the line
    after it in the same call, and the last line leads back to the main
    program."""
    with _stopped_at(tmp_path, FAC_FIRST) as w:
        _break_at(w, FAC_FIRST)            # gone again
        _f8_goes(w, FAC_IF, FAC_CALL, FAC_LAST, MAIN_FIB)


def test_a68g_f8_passes_two_recursive_calls_of_one_line(tmp_path):
    with _stopped_at(tmp_path, FIB_FIRST) as w:
        _break_at(w, FIB_FIRST)
        _f8_goes(w, FIB_IF, FIB_CALL, FIB_LAST, MAIN_PRINT)


def test_a68g_f8_stops_on_a_breakpoint_inside_the_call(tmp_path):
    """The user's own breakpoint inside the call is a stop, as under gdb."""
    with _stopped_at(tmp_path, FAC_FIRST) as w:
        _break_at(w, FAC_FIRST)
        _f8_goes(w, FAC_IF, FAC_CALL)
        _break_at(w, FAC_IF)
        _f8_goes(w, FAC_IF)


def test_a68g_finish_leaves_a_call_whose_line_calls_again(tmp_path):
    """Finish in fib (2), called as fib (n - 1) + fib (n - 2), passes the
    second call and stops in fib (3): F8 leads to the main program then."""
    with _stopped_at(tmp_path, FIB_FIRST) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _settled_mark(w) == FIB_FIRST, _text(w)
        _break_at(w, FIB_FIRST)
        w.key(CTRL_G, "f", delay=0.5)
        _marks(w, FIB_LAST, STEP_S, "Finish")
        assert _settled_mark(w) == FIB_LAST, _text(w)
        _f8_goes(w, MAIN_PRINT)


def test_a68g_f8_off_the_last_line_leaves_a_call_whose_line_calls_again(
        tmp_path):
    """F8 on the last line of fib (2) stops in fib (3), which called it, and
    not on the first line of the call that comes next."""
    with _stopped_at(tmp_path, FIB_LAST) as w:
        w.key(CTRL_G, "r", delay=1.0)      # from fib (1) of fib (2) to fib (0)
        w.key(CTRL_G, "r", delay=1.0)      # to fib (2)
        assert _settled_mark(w) == FIB_LAST, _text(w)
        _break_at(w, FIB_LAST)
        w.key(F8, delay=0.5)
        assert _settled_mark(w) == FIB_LAST, \
            "F8 should stop on the last line of fib (3):\n%s" % _text(w)
        _f8_goes(w, MAIN_PRINT)


def test_a68g_f7_goes_into_the_call(tmp_path):
    """F7 on the line of the call goes into the procedure."""
    with _stopped_at(tmp_path, MAIN_FAC) as w:
        for _ in range(4):                 # by the units a68g steps through
            w.key(F7, delay=0.6)
            if _settled_mark(w) != MAIN_FAC:
                break
        assert _settled_mark(w) in (FAC_FIRST - 1, FAC_FIRST), \
            "F7 should go into fac:\n%s" % _text(w)


LOOP = ("BEGIN\n"
        "  INT x := 0;\n"
        "  FOR i TO 1000 DO x +:= i OD;\n"
        "  print ((\"x is \", whole (x, 0), new line))\n"
        "END\n")


def test_a68g_pause_stops_f8_on_a_loop_that_never_ends(tmp_path):
    """F8 on a line that loops for ever runs until Pause, as under gdb: Pause
    marks the line and says Paused, soon or long after F8, and the session
    goes on to the next F8."""
    endless = LOOP.replace("FOR i TO 1000 DO x +:= i OD",
                           "WHILE x >= 0 DO x := 1 OD")
    with WpeSession(str(tmp_path), endless, filename="l.a68", wait=1.5) as w:
        _break_at(w, 3)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, 3, START_S, "the run")
        for before in (0.3, 4.0):
            w.key(F8, delay=before)
            assert w.mark_line() != 3, "F8 ended by itself:\n" + _text(w)
            w.key(CTRL_G, "i", delay=0.3)
            _marks(w, 3, STEP_S, "Pause")
            _says(w, "Paused", STEP_S)


def test_a68g_f8_passes_a_loop_of_one_line_and_ends_the_program(tmp_path):
    """One F8 passes a thousand turns of a loop that stands on one line; F8
    on the last line ends the program and says so."""
    with WpeSession(str(tmp_path), LOOP, filename="l.a68", wait=1.5) as w:
        _break_at(w, 3)
        w.key(CTRL_G, "r", delay=1.0)
        _marks(w, 3, START_S, "the run")
        _f8_goes(w, 4)
        w.key(F8, delay=0.5)
        _says(w, "Program exited", STEP_S)
