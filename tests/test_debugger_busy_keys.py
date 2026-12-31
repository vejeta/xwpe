"""Debugger keys typed while gdb answers: what the user expects, one row per key.

While gdb answers the questions of a stop (here, `where` made slow by the
session's .gdbinit, so the editor answers for three seconds) the user keeps
typing.  A key the user expects applied is refused with the waiting line, or
kept and then lost in silence, or kept on the wrong line.  Each row types one
such key into that window and asserts what the user gets once gdb is ready.

The rows ask for the end result the user sees (the margin, the Watches
window, the Stack window, the source line marked), so they hold whichever way
the editor reaches it: kept and applied after the answer, or applied at once
and told to gdb after it.  A row that asks for a sentence says only the words
the user needs ("not applied", "not kept").

Every row runs over gdb's line interface against the real gdb.  The rows
marked "asan layer" need WPE_BIN to name wpe-asan (tests/run-tests.sh
--asan-build) and read the sanitizer's own log; on any other binary they skip
as the other sanitizer files do.
"""
import glob
import os
import signal

import pytest

import gui_owner
import program_gate
import test_debugger_integration as dbg
from wpe_driver import WpeSession, ALT, wait_trace
from build_config import default_binary

CTRL_G = dbg.CTRL_G
DOWN = dbg.DOWN
UP = dbg.UP
F8 = dbg.F8
ESC = dbg.ESC
RAW_DELETE = dbg.RAW_DELETE

# A call chain two frames deep that loops for ever: main (line 12) calls
# bump, whose first statement (line 5) carries the breakpoint.
BUSY_PROG = (
    "#include <stdio.h>\n"
    "static long n;\n"
    "static void bump(void)\n"
    "{\n"
    "  n++;\n"
    "  for (volatile long k = 0; k < 20000000; k++)\n"
    "    ;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  for (;;)\n"
    "    bump();\n"
    "}\n"
)
BREAK_LINE = 5          # n++;
CALL_LINE = 12          # bump(); in main: the caller's frame
INSERTED_ABOVE = 1      # one line put in front of the file moves all by one
ANSWER_S = dbg.GDB_SLOW_WHERE_S + dbg.STEP_TIMEOUT_S
# a stop is shown only after the slow `where`: no stop by then, it ran on
RUNS_ON_S = dbg.GDB_SLOW_WHERE_S + dbg.GDB_RACE_RUNS_S

# What the user may be told when a kept key is not carried out.
NOT_APPLIED = "not applied"
NOT_KEPT = "not kept"

WATCHES_BOX = "Add Watch"
WATCHES_EDIT_BOX = "Edit Watch"         # the box that changes a watch
STACK_TITLE = " Stack "


def _slow_where(tmp_path):
    """.gdbinit that makes `where` take GDB_SLOW_WHERE_S seconds and leaves a
    file when it starts; return that file's path."""
    marker = tmp_path / dbg.GDB_WHERE_MARKER
    (tmp_path / ".gdbinit").write_text(
        dbg.GDB_LOG_INIT % (tmp_path / dbg.GDB_LOG_NAME) +
        dbg.GDB_SLOW_WHERE_INIT % (marker, dbg.GDB_SLOW_WHERE_S))
    return marker


def _session(tmp_path, prog=BUSY_PROG, env_extra=None):
    """The editor on p.c with gdb's `where` slow; (session, marker)."""
    marker = _slow_where(tmp_path)
    return WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5,
                      env_extra=env_extra), marker


def _stopped(w, watches=(), stack=False):
    """Breakpoint on BREAK_LINE, run to it, add @watches, open the Stack
    window when @stack; the last window opened is the one on top."""
    dbg._stop_on_a_breakpoint_at(w, BREAK_LINE, dbg.START_TIMEOUT_S)
    assert dbg._wait_for(w, lambda: "^Brk Pause" not in dbg._bottom_bar(w),
                         dbg.STEP_TIMEOUT_S), dbg._screen(w)
    for expr in watches:
        dbg._add_watch(w, expr)
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, expr) is not None,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
    if stack:
        w.key(CTRL_G, "k", delay=0.5)
        assert dbg._wait_for(w, lambda: len(dbg._stack_frames(w)) >= 2,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)


def _gdb_answers(w, marker):
    """Ctrl-G R, and return once gdb has begun to answer the new stop's
    `where` (the editor shows the stop only when it is done)."""
    marker.unlink(missing_ok=True)
    os.write(w.master_fd, (CTRL_G + "r").encode())
    assert gui_owner.holds_within(marker.exists, "gdb asked where",
                                  dbg.STEP_TIMEOUT_S, poll=dbg.POLL_S), \
        dbg._screen(w)


def _still_answering(w):
    """The stop is not shown yet: gdb has not answered (the row is typing
    into the window it means to test)."""
    assert dbg._mark_line(w) != BREAK_LINE, \
        "gdb should still be answering:\n%s" % dbg._screen(w)
    # a failing row shows this line: what the user was told by the key
    print("status row right after the key: %r" % dbg._bottom_bar(w))


def _answered(w):
    """gdb is ready: the stop is shown on BREAK_LINE."""
    return dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE, ANSWER_S)


def _margin(w):
    """Every line the margin marks as a breakpoint, solid or hollow."""
    return sorted(dbg._breakpoint_lines(w) + dbg._unconfirmed_lines(w))


def _says(w, words):
    return words in dbg._bottom_bar(w)


# ---- E1: one row per key the user expects applied ----

# @scenario SC-debug-49
def test_e1_remove_all_breakpoints_typed_while_gdb_answers_is_applied(tmp_path):
    """Ctrl-G M typed while gdb answers the stop: once gdb is ready the
    program runs on past the line.  (The margin cannot say it: the stop's
    own mark covers the breakpoint's bar on that line.)"""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(CTRL_G, "m", delay=0.4)
        _still_answering(w)
        assert _answered(w), dbg._screen(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert not dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE,
                                 RUNS_ON_S), \
            "Remove all breakpoints was typed and the program stopped on " \
            "the breakpoint again (status row: %r):\n%s" \
            % (dbg._bottom_bar(w), dbg._screen(w))


# @scenario SC-debug-49
def test_e1_delete_watch_typed_while_gdb_answers_is_applied(tmp_path):
    """Del on a watch in the Watches window while gdb answers: the watch is
    gone from the window once gdb is ready."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        w.key(RAW_DELETE, delay=0.4)
        _still_answering(w)
        assert _answered(w), dbg._screen(w)
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is None,
                             dbg.STEP_TIMEOUT_S), \
            "Del was typed on the watch `n` and the Watches window still " \
            "shows it (status row: %r):\n%s" % (dbg._bottom_bar(w),
                                                dbg._screen(w))


# @scenario SC-debug-49
def test_e1_remove_all_watches_typed_while_gdb_answers_is_applied(tmp_path):
    """Ctrl-G A while gdb answers: every watch is gone once gdb is ready."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        w.key(CTRL_G, "a", delay=0.4)
        _still_answering(w)
        assert _answered(w), dbg._screen(w)
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is None,
                             dbg.STEP_TIMEOUT_S), \
            "Remove all watches was typed and `n` is still watched " \
            "(status row: %r):\n%s" % (dbg._bottom_bar(w), dbg._screen(w))


# @scenario SC-debug-49
def test_e1_add_watch_typed_while_gdb_answers_opens_its_box(tmp_path):
    """Ctrl-G W while gdb answers asks the user the expression at once (the
    box is for the user, not for gdb), and the watch is listed, with its
    value, once gdb is ready."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(CTRL_G, "w", delay=0.6)
        _still_answering(w)
        assert dbg._wait_for(w, lambda: WATCHES_BOX in dbg._screen(w),
                             dbg.STEP_TIMEOUT_S), \
            "Make Watch should open its box (status row: %r):\n%s" \
            % (dbg._bottom_bar(w), dbg._screen(w))
        for ch in "n":
            w.key(ch, delay=0.05)
        w.key("\r", delay=0.5)
        assert _answered(w), dbg._screen(w)
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is not None,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)


# @scenario SC-debug-49
def test_e1_edit_watch_typed_while_gdb_answers_opens_its_box(tmp_path):
    """Enter on a watch while gdb answers opens the edit box at once."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        w.key("\r", delay=0.6)
        _still_answering(w)
        assert dbg._wait_for(w, lambda: WATCHES_EDIT_BOX in dbg._screen(w),
                             dbg.STEP_TIMEOUT_S), \
            "Enter on a watch should open its edit box (status row: %r):\n%s" \
            % (dbg._bottom_bar(w), dbg._screen(w))


# @scenario SC-debug-49
def test_e1_show_stack_typed_while_gdb_answers_opens_the_window(tmp_path):
    """Ctrl-G K while gdb answers: the Stack window opens once gdb is ready."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(CTRL_G, "k", delay=0.4)
        _still_answering(w)
        assert _answered(w), dbg._screen(w)
        assert dbg._wait_for(w, lambda: STACK_TITLE in dbg._screen(w),
                             dbg.STEP_TIMEOUT_S), \
            "Show stack was typed and no Stack window opened (status row: " \
            "%r):\n%s" % (dbg._bottom_bar(w), dbg._screen(w))


# @scenario SC-debug-49
def test_e1_enter_on_a_frame_typed_while_gdb_answers_follows_it(tmp_path):
    """Enter on the caller's row of the Stack window while gdb answers: the
    source shows the caller's line once gdb is ready."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w, stack=True)
        w.key(DOWN, delay=0.4)
        _gdb_answers(w, marker)
        w.key("\r", delay=0.4)
        _still_answering(w)
        # The stop is drawn and the kept Enter follows its frame at once:
        # the row asks for where the mark ends, not for the stop's moment.
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == CALL_LINE,
                             dbg.STEP_TIMEOUT_S), \
            "Enter on frame #1 was typed: the mark should be on line %d " \
            "(on %s; status row %r):\n%s" % (CALL_LINE, dbg._mark_line(w),
                                              dbg._bottom_bar(w),
                                              dbg._screen(w))


# @scenario SC-debug-49
def test_e1_a_key_that_cannot_be_kept_says_it_was_not_kept(tmp_path):
    """Nine Step keys typed while gdb answers: eight are kept, and the ninth
    says that this key was not kept (the waiting line alone does not), and
    the sentence is still there after the waiting line's next tick: the
    waiting painter does not wipe a line that waits for a key.  gdb is held
    by the stub, so the wait lasts as long as the row needs."""
    dbg._need("gcc", "gdb")
    env = dbg._gdb_stub_env("where", nth=2)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _stopped(w)
        os.write(w.master_fd, (CTRL_G + "r").encode())
        dbg._gdb_stub_holds(w, tmp_path, "where")
        for _ in range(9):
            w.key(F8, delay=0.15)
        assert _says(w, NOT_KEPT), \
            "the ninth key should say it was not kept (status row: %r)" \
            % dbg._bottom_bar(w)
        w._drain(dbg.NOTHING_MORE_S)
        assert _says(w, NOT_KEPT), \
            "the sentence should stay until a key: the waiting line wiped " \
            "it (status row: %r)" % dbg._bottom_bar(w)
        dbg._gdb_stub_release(tmp_path)


# ---- E2: a kept breakpoint key against the breakpoints that move ----

# @scenario SC-debug-49
def test_e2_a_toggle_kept_while_lines_move_lands_on_the_moved_line(tmp_path):
    """Toggle on the call line (12), a line put in front of the file (the
    call is now 13), gdb ready: the breakpoint is on 13 and the user's own,
    moved with its code, on 6.  A key kept by line number lands on 12, the
    `for (;;)` line the call used to be below."""
    dbg._need("gcc", "gdb")
    env = dbg._gdb_stub_env("where", nth=2)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _stopped(w)
        os.write(w.master_fd, (CTRL_G + "r").encode())
        dbg._gdb_stub_holds(w, tmp_path, "where")
        w.key(DOWN * (CALL_LINE - BREAK_LINE), delay=0.3)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(UP * (CALL_LINE - 1), delay=0.3)
        w.key("\r", delay=0.4)                       # a blank line on top
        want =[BREAK_LINE + INSERTED_ABOVE, CALL_LINE + INSERTED_ABOVE]
        assert dbg._wait_for(w, lambda: _margin(w) == want,
                             dbg.STEP_TIMEOUT_S), \
            "the margin should mark %s (the stop's own line and the call, " \
            "both moved down by the line put above); it marks %s:\n%s" \
            % (want, _margin(w), dbg._screen(w))


# @scenario SC-debug-49
def test_e2_a_toggle_kept_and_dropped_by_esc_is_not_lost_in_silence(tmp_path):
    """Toggle off the stop's breakpoint while gdb answers, then Esc gives the
    wait up: the toggle is applied at the key, so the line's breakpoint is
    gone from the margin whatever happens to the wait.  A key kept and then
    dropped by Esc left the mark and inverted the next toggle on the line."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(CTRL_G, "b", delay=0.4)
        _still_answering(w)
        w.key(ESC, delay=0.8)
        w._drain(dbg.GDB_SLOW_WHERE_S + 1)
        assert BREAK_LINE not in _margin(w), \
            "the toggle was typed, gdb's wait was given up with Esc, the " \
            "margin still marks %s and the status row says %r:\n%s" \
            % (_margin(w), dbg._bottom_bar(w), dbg._screen(w))


# Remove all while the program runs, with the editor's start entry
# The program is held in its constructor at the gate until the row opens it,
# so it runs towards main for exactly as long as the row needs.
START_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "__attribute__((constructor)) static void slow_start(void)\n"
    "{\n"
    + program_gate.MARKER + "\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  printf(\"hi\\n\");\n"
    "  return 0;\n"
    "}\n"
)
START_STOP_LINE = 9


# @scenario SC-debug-49
def test_e2_remove_all_while_running_keeps_the_editors_start_stop(tmp_path):
    """No breakpoint, Ctrl-G R: the editor stops the run at main for the user.
    Remove all typed while the program still runs towards main is not
    refused; the run still stops at main, and the Ctrl-G R after it runs the
    program to its end with no second stop there."""
    dbg._need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(START_PROG, gate.line("c", fixed_pass=1))
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        w.key(CTRL_G, "r", delay=0.8)
        assert dbg._wait_for(w, lambda: "^Brk Pause" in dbg._bottom_bar(w),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert gate.arrived(w, 1), dbg._screen(w)
        w.key(CTRL_G, "m", delay=0.5)
        assert dbg.RUNNING_REFUSAL not in dbg._screen(w), \
            "Remove all while the program runs is refused:\n%s" \
            % dbg._screen(w)
        gate.open(1)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == START_STOP_LINE,
                             dbg.START_TIMEOUT_S), \
            "the run should still stop at main (line %d), mark on %s:\n%s" \
            % (START_STOP_LINE, dbg._mark_line(w), dbg._screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        w._drain(RUNS_ON_S)
        assert dbg._mark_line(w) is None, \
            "the second run should end the program, mark on %s:\n%s" \
            % (dbg._mark_line(w), dbg._screen(w))


# A toggle typed behind a Step that waits for an earlier Step's stop.
# slow() holds at the gate until the row opens it: the program runs for as
# long as the row needs and no longer.
SLOW_STEPS_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "static long n;\n"
    "static void slow(void)\n"
    "{\n"
    + program_gate.MARKER + "\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  n++;\n"
    "  slow();\n"
    "  n++;\n"
    "  slow();\n"
    "  n++;\n"
    "  return 0;\n"
    "}\n"
)
SLOW_BREAK_LINE = 10
SLOW_LAST_LINE = 14
# slow() first runs with n at 1: its gate pass is n + 1.
SLOW_FIRST_PASS = 2


def _stub_commands(tmp_path):
    """The commands the stub passed to gdb, in the order, one per entry."""
    return [row[len("CMD "):] for row in dbg._gdb_stub_log(tmp_path).splitlines()
            if row.startswith("CMD ")]


def _toggle_commands(cmds, first_line):
    """The places of the commands that set a breakpoint other than the one
    the row set on @first_line before the run."""
    return [i for i, c in enumerate(cmds)
            if c.startswith("b ") and not c.endswith("p.c:%d" % first_line)]


def _cursor_lines_asked(tmp_path):
    """The lines Go to cursor named to gdb: first it asks whether the line has
    code (`info line FILE:N`), then it runs there (`advance FILE:N`)."""
    return [int(c.rpartition(":")[2]) for c in _stub_commands(tmp_path)
            if c.startswith(("info line ", "advance "))]


# @scenario SC-debug-49
def test_e2_a_toggle_typed_behind_a_waiting_step_is_told_before_the_steps_not_yet_run(
        tmp_path):
    """Step, Step typed while gdb answers, the first kept Step runs the
    program and the second waits for its stop; a toggle typed meanwhile
    takes effect at the key: the mark is on its line at once and gdb hears
    it before the Step that was kept behind it runs.  The stub's log is the
    order gdb heard the commands in.  (Green on the tree before the change
    too: a key typed while the program runs was never kept.  The row guards
    that the toggle is not put behind the kept Steps.)"""
    dbg._need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(SLOW_STEPS_PROG, gate.line("c"))
    env = dbg._gdb_stub_env("where", nth=2)
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        dbg._go_to_line(w, SLOW_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == SLOW_BREAK_LINE,
                             dbg.START_TIMEOUT_S), dbg._screen(w)
        w.key(F8, delay=0.3)
        dbg._gdb_stub_holds(w, tmp_path, "where")      # the second stop's
        w.key(F8, delay=0.3)
        w.key(F8, delay=0.3)
        dbg._gdb_stub_release(tmp_path)
        assert gate.arrived(w, SLOW_FIRST_PASS), \
            "the first kept Step should run the program into slow():\n%s" \
            % "\n".join(_stub_commands(tmp_path))
        dbg._go_to_line(w, SLOW_LAST_LINE)     # the stop moved the cursor
        w.key(CTRL_G, "b", delay=0.4)             # typed behind the waiting step
        assert SLOW_LAST_LINE in _margin(w), \
            "the mark should be on line %d at the key: %s\n%s" \
            % (SLOW_LAST_LINE, _margin(w), dbg._screen(w))
        gate.open(SLOW_FIRST_PASS)
        assert dbg._wait_for(
            w, lambda: _stub_commands(tmp_path).count("n") >= 3,
            dbg.STEP_TIMEOUT_S), "\n".join(_stub_commands(tmp_path))
        cmds = _stub_commands(tmp_path)
        steps = [i for i, c in enumerate(cmds) if c in ("n", "next")]
        brk = _toggle_commands(cmds, SLOW_BREAK_LINE)
        assert len(steps) >= 3 and brk and brk[0] < steps[2], \
            "the toggle was typed after the first Step and both kept " \
            "Steps, and takes effect at the key: gdb should hear the break " \
            "before the third step (commands in order: %s)" % cmds


# @scenario SC-debug-49
def test_e2_run_then_toggle_both_typed_while_gdb_answers_stops_on_the_toggled_line(
        tmp_path):
    """Ctrl-G R and then a toggle on the call line (12), both typed while gdb
    answers the stop on 5: the toggle is on its line at the key and gdb
    hears it before the kept Run, so the program stops on 12, the line the
    user marked for it, and not on 5 again."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(CTRL_G, "r", delay=0.3)                 # kept behind the answer
        w.key(DOWN * (CALL_LINE - BREAK_LINE), delay=0.3)
        w.key(CTRL_G, "b", delay=0.4)
        _still_answering(w)
        assert CALL_LINE in _margin(w), \
            "the toggle should mark line %d at the key: %s\n%s" \
            % (CALL_LINE, _margin(w), dbg._screen(w))
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == CALL_LINE,
                             2 * ANSWER_S + dbg.STEP_TIMEOUT_S), \
            "the kept Run should stop on the line the toggle marked (%d), " \
            "the mark is on %s (status row %r):\n%s" \
            % (CALL_LINE, dbg._mark_line(w), dbg._bottom_bar(w),
               dbg._screen(w))


START_PRJ_BREAK_LINE = 10
START_PRJ_TEXT = ("#\n# xwpe - project-file: p.prj\n#\nCMP=\tgcc\nCMPFLAGS=\t-g\n"
                  "LDFLAGS=\t\nEXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tp.c \n"
                  "\nBREAKPOINTS=\tp.c:%d\n" % START_PRJ_BREAK_LINE)


# @scenario SC-debug-49
def test_e2_a_project_opened_on_the_way_to_main_keeps_the_editors_start_stop(
        tmp_path):
    """No breakpoint, Ctrl-G R: the editor stops the run at main for the
    user.  A project with BREAKPOINTS opened while the program still runs
    towards main replaces the user's list but not the editor's own stop: the
    run stops at main once, gdb is told to drop that stop exactly once, the
    next Ctrl-G R runs on to the project's line and no further stop is made
    at main."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(START_PRJ_TEXT)
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(START_PROG, gate.line("c", fixed_pass=1))
    env = dbg._gdb_stub_env("no such command")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=0.8)
        assert dbg._wait_for(w, lambda: "^Brk Pause" in dbg._bottom_bar(w),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert gate.arrived(w, 1), dbg._screen(w)
        _open_the_project_from_the_menu(w)
        dbg._source_window_on_top(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        gate.open(1)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == START_STOP_LINE,
                             dbg.START_TIMEOUT_S), \
            "the run should still stop at main (line %d), mark on %s:\n%s" \
            % (START_STOP_LINE, dbg._mark_line(w), dbg._screen(w))
        assert dbg._wait_for(
            w, lambda: len(_delete_commands(_stub_commands(tmp_path))) >= 1,
            dbg.STEP_TIMEOUT_S), \
            "gdb should be told to drop the start stop:\n%s" \
            % "\n".join(_stub_commands(tmp_path))
        w.key(CTRL_G, "r", delay=0.5)
        assert dbg._wait_for(
            w, lambda: dbg._mark_line(w) == START_PRJ_BREAK_LINE,
            dbg.STEP_TIMEOUT_S), \
            "the next run should stop on the project's line %d, mark on " \
            "%s:\n%s" % (START_PRJ_BREAK_LINE, dbg._mark_line(w),
                         dbg._screen(w))
        cmds = _stub_commands(tmp_path)
        assert len(_delete_commands(cmds)) == 1, \
            "the start stop is dropped from gdb once: %s" % cmds


# @scenario SC-debug-49
def test_e2_a_project_opened_while_the_program_runs_replaces_the_breakpoints(
        tmp_path):
    """The user's breakpoint is on line 9 and the program runs towards it
    (held in its constructor).  Open Project with BREAKPOINTS=p.c:10 is not
    refused: the project's list replaces the user's, so the program stops on
    10 and never on 9, and the margin shows only the project's line.  (Green
    on the tree before this pass too: the project load already told the
    running debugger.  The row guards it against the Remove all path.)"""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(START_PRJ_TEXT)
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(START_PROG, gate.line("c", fixed_pass=1))
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        w.key(DOWN * (START_STOP_LINE - 1), delay=0.4)
        w.key(CTRL_G, "b", delay=0.4)
        assert START_STOP_LINE in _margin(w), dbg._screen(w)
        w.key(CTRL_G, "r", delay=0.8)
        assert dbg._wait_for(w, lambda: "^Brk Pause" in dbg._bottom_bar(w),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert gate.arrived(w, 1), dbg._screen(w)
        _open_the_project_from_the_menu(w)
        dbg._source_window_on_top(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        gate.open(1)
        assert dbg._wait_for(
            w, lambda: dbg._mark_line(w) in (START_STOP_LINE,
                                             START_PRJ_BREAK_LINE),
            dbg.START_TIMEOUT_S), dbg._screen(w)
        assert dbg._mark_line(w) == START_PRJ_BREAK_LINE, \
            "the project's list replaces the user's: the program should " \
            "stop on line %d, the mark is on %s:\n%s" \
            % (START_PRJ_BREAK_LINE, dbg._mark_line(w), dbg._screen(w))
        assert START_STOP_LINE not in _margin(w), dbg._screen(w)


def _delete_commands(cmds):
    """The places of gdb's commands that delete a breakpoint by number."""
    return [i for i, c in enumerate(cmds) if c.startswith(("d ", "delete "))]


# @scenario SC-debug-49
def test_e2_a_removal_owed_to_gdb_is_told_before_the_next_step_after_esc(
        tmp_path):
    """The stop's breakpoint taken off while gdb answers, then Esc gives the
    answer up: what gdb is owed of the removal is not forgotten with the
    kept keys.  The next Step is told after it: gdb hears the delete before
    the step, so the step never runs on the list gdb had before the key."""
    dbg._need("gcc", "gdb")
    env = dbg._gdb_stub_env("where", nth=2)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _stopped(w)
        os.write(w.master_fd, (CTRL_G + "r").encode())
        dbg._gdb_stub_holds(w, tmp_path, "where")       # the new stop's
        w.key(CTRL_G, "b", delay=0.4)                   # the removal
        assert BREAK_LINE not in _margin(w), dbg._screen(w)
        w.key(ESC, delay=0.8)
        assert dbg._wait_for(w, lambda: _says(w, dbg.GDB_DID_NOT_ANSWER),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        dbg._gdb_stub_release(tmp_path)
        w.key(F8, delay=0.5)
        assert dbg._wait_for(
            w, lambda: any(c in ("n", "next")
                           for c in _stub_commands(tmp_path)),
            dbg.STEP_TIMEOUT_S), "\n".join(_stub_commands(tmp_path))
        cmds = _stub_commands(tmp_path)
        steps = [i for i, c in enumerate(cmds) if c in ("n", "next")]
        gone = _delete_commands(cmds)
        assert gone and steps and gone[0] < steps[0], \
            "gdb should hear the delete of the removed breakpoint before " \
            "the step (commands in order: %s)" % cmds


# Straight-line code: every Step moves one line, so nine steps are nine lines.
STRAIGHT_PROG = (
    "int main(void)\n"
    "{\n"
    "  int x = 1;\n"
    + "  x = x + 1;\n" * 12 +
    "  return x;\n"
    "}\n"
)
STRAIGHT_BREAK_LINE = 3
E_D_KEYS_MAX = 8        # the keys that can wait for one answer


def _step_commands(tmp_path):
    """The places of the step commands gdb was sent, from the stub's log."""
    return [i for i, c in enumerate(_stub_commands(tmp_path))
            if c in ("n", "next")]


# @scenario SC-debug-49
def test_c_esc_with_two_kept_steps_names_them_and_drops_them(tmp_path):
    """Step, Step typed while gdb answers, then Esc gives the wait up: the
    status row names the two keys that were not applied, and the next Step
    typed after it steps once, not three times."""
    dbg._need("gcc", "gdb")
    env = dbg._gdb_stub_env("where", nth=2)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _stopped(w)
        os.write(w.master_fd, (CTRL_G + "r").encode())
        dbg._gdb_stub_holds(w, tmp_path, "where")
        w.key(F8, delay=0.3)
        w.key(F8, delay=0.3)
        w.key(ESC, delay=0.8)
        assert dbg._wait_for(
            w, lambda: _says(w, "not applied: Step over, Step over"),
            dbg.STEP_TIMEOUT_S), \
            "Esc dropped two kept Steps: the status row should name them " \
            "(status row %r):\n%s" % (dbg._bottom_bar(w), dbg._screen(w))
        dbg._gdb_stub_release(tmp_path)
        w.key(F8, delay=0.5)
        assert dbg._wait_for(w, lambda: _step_commands(tmp_path),
                             dbg.STEP_TIMEOUT_S), \
            "\n".join(_stub_commands(tmp_path))
        assert not dbg._wait_for(w, lambda: len(_step_commands(tmp_path)) > 1,
                                 dbg.NOTHING_MORE_S), \
            "the dropped Steps ran after all: %s" % _stub_commands(tmp_path)


# @scenario SC-debug-49
def test_c_the_waiting_line_ends_with_the_kept_keys_and_loses_them_when_run(
        tmp_path):
    """A Step typed while gdb answers is named at the end of the waiting
    line, and the line no longer names it once the stop is drawn and the
    kept key has run."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(F8, delay=0.3)
        assert dbg._wait_for(w, lambda: _says(w, "kept: Step over"),
                             dbg.STEP_TIMEOUT_S), \
            "the waiting line should end with the kept key (status row " \
            "%r):\n%s" % (dbg._bottom_bar(w), dbg._screen(w))
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) ==
                             BREAK_LINE + 1, ANSWER_S + dbg.STEP_TIMEOUT_S), \
            "the kept Step should run once gdb has answered:\n%s" \
            % dbg._screen(w)
        assert dbg._wait_for(w, lambda: not _says(w, "kept:"),
                             dbg.STEP_TIMEOUT_S), \
            "the kept key ran: the line should not name it any more " \
            "(status row %r)" % dbg._bottom_bar(w)


# @scenario SC-debug-49
def test_c_a_kept_go_to_cursor_follows_a_line_put_above_it(tmp_path):
    """Go to cursor on the call line (12) typed while gdb answers, then a
    line put in front of the file: the program stops at the call and the mark
    is on 13, where the call is now.  gdb hears 12, the call's line in the
    text the program was built from; a key that kept its number would be the
    text's line 12, built as 11."""
    dbg._need("gcc", "gdb")
    env = dbg._gdb_stub_env("where", nth=2)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _stopped(w)
        os.write(w.master_fd, (CTRL_G + "r").encode())
        dbg._gdb_stub_holds(w, tmp_path, "where")
        w.key(DOWN * (CALL_LINE - BREAK_LINE), delay=0.3)
        w.key(dbg.F4, delay=0.4)
        w.key(UP * (CALL_LINE - 1), delay=0.3)
        w.key("\r", delay=0.4)                       # a blank line on top
        dbg._gdb_stub_release(tmp_path)
        assert dbg._wait_for(
            w, lambda: _cursor_lines_asked(tmp_path),
            dbg.STEP_TIMEOUT_S), "\n".join(_stub_commands(tmp_path))
        asked = _cursor_lines_asked(tmp_path)
        assert set(asked) == {CALL_LINE}, \
            "the kept Go to cursor should name the call, built as line " \
            "%d; gdb heard %s" % (CALL_LINE, asked)
        assert dbg._wait_for(
            w, lambda: dbg._mark_line(w) == CALL_LINE + INSERTED_ABOVE,
            dbg.STEP_TIMEOUT_S), \
            "the stop should be marked on the call, now line %d:\n%s" \
            % (CALL_LINE + INSERTED_ABOVE, dbg._screen(w))


# @scenario SC-debug-49
def test_c_nine_keys_eight_are_applied_in_typed_order(tmp_path):
    """Nine Step keys typed while gdb answers the first step's stop: eight
    are kept and run one after the other once the stop is drawn, and the
    ninth says it was not kept and never runs.  The stub's log holds the
    nine steps gdb heard (the first, the eight kept) and no tenth, and the
    last stop is on the line nine steps further."""
    dbg._need("gcc", "gdb")
    trace = str(tmp_path / "ui.trace")
    env = dbg._gdb_stub_env("where", nth=2, extra={"XWPE_UI_TRACE": trace})
    with WpeSession(str(tmp_path), STRAIGHT_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        dbg._stop_on(w, STRAIGHT_BREAK_LINE)
        w.key(F8, delay=0.3)
        dbg._gdb_stub_holds(w, tmp_path, "where")
        for _ in range(E_D_KEYS_MAX + 1):
            w.key(F8, delay=0.15)
        assert wait_trace(w, trace, "was not kept", dbg.STEP_TIMEOUT_S), \
            dbg._bottom_bar(w)
        dbg._gdb_stub_release(tmp_path)
        last = STRAIGHT_BREAK_LINE + E_D_KEYS_MAX + 1
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == last,
                             E_D_KEYS_MAX * dbg.STEP_TIMEOUT_S), \
            "the nine steps should end on line %d: mark on %s\n%s" \
            % (last, dbg._mark_line(w), "\n".join(_stub_commands(tmp_path)))
        assert len(_step_commands(tmp_path)) == E_D_KEYS_MAX + 1, \
            "\n".join(_stub_commands(tmp_path))
        assert not dbg._wait_for(w, lambda: dbg._mark_line(w) != last,
                                 dbg.NOTHING_MORE_S), \
            "the ninth key ran: %s" % _stub_commands(tmp_path)


# @scenario SC-debug-49
def test_e_a_frame_kept_while_a_steps_stop_is_answered_says_the_stack_changed(
        tmp_path):
    """Enter on the innermost frame (`bump` at line 5) is typed while gdb
    answers the stop of a Step; the Step moves that frame to line 6, so by
    the time gdb is ready the row the Enter was typed on names another place.
    The Enter is not applied to it: the status row says the stack changed and
    no frame is followed."""
    dbg._need("gcc", "gdb")
    trace = str(tmp_path / "ui.trace")
    w, marker = _session(tmp_path, env_extra={"XWPE_UI_TRACE": trace})
    with w:
        _stopped(w, stack=True)
        marker.unlink(missing_ok=True)
        os.write(w.master_fd, F8.encode())
        assert gui_owner.holds_within(marker.exists, "gdb asked where",
                                      dbg.STEP_TIMEOUT_S, poll=dbg.POLL_S), \
            dbg._screen(w)
        w.key("\r", delay=0.4)
        _still_answering(w)
        assert wait_trace(w, trace, "The stack changed while gdb answered",
                          2 * ANSWER_S + dbg.STEP_TIMEOUT_S), \
            "the kept Enter should say the stack changed (status row %r):" \
            "\n%s" % (dbg._bottom_bar(w), dbg._screen(w))
        assert dbg._mark_line(w) == BREAK_LINE + 1, \
            "no frame should have been followed (mark on %s):\n%s" \
            % (dbg._mark_line(w), dbg._screen(w))


# @scenario SC-debug-69
@pytest.mark.parametrize("adapter", dbg.DAP_ADAPTERS)
def test_a_breakpoint_removed_while_the_adapter_answers_is_told_before_the_resume(
        tmp_path, adapter):
    """Stopped on the first line with a breakpoint on the second, the adapter
    is held with SIGSTOP so a watch's value is owed, the second breakpoint is
    taken off and Run is typed.  A resume sends no breakpoints, so the debt
    must be paid first: once the adapter is let go the program runs past the
    second line to its end instead of stopping there on a breakpoint the
    user removed."""
    run = dbg.DapRun(tmp_path, adapter, how="hold")
    pid = None
    try:
        with run.session as w:
            run.stop_on_ready(w, also_done=True)
            pid = dbg._dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGSTOP)
            dbg._add_watch(w, dbg.DAP_HELD_WATCH)
            w.key(dbg.ALT_1, delay=0.4)
            dbg._go_to_line(w, run.done)
            w.key(CTRL_G, "b", delay=0.5)           # takes it off
            w.key(CTRL_G, "r", delay=0.5)           # kept behind the answer
            dbg._dap_let_go(pid)
            assert run.gate.arrived(w, 1), \
                "the kept Run should resume the program once the adapter " \
                "answers:\n%s" % dbg._screen(w)
            run.gate.open(1)
            assert dbg._wait_for(
                w, lambda: not dbg._children(w, run.case["child"]),
                dbg.DAP_FAR_RUN_S), \
                "the program should run out past line %d, the breakpoint " \
                "taken off (mark on %s):\n%s" \
                % (run.done, dbg._mark_line(w), dbg._screen(w))
    finally:
        dbg._dap_let_go(pid)
        dbg._kill_program_if_left(run)


# @scenario SC-debug-69
@pytest.mark.parametrize("adapter", dbg.DAP_ADAPTERS)
def test_esc_with_two_kept_steps_names_them_under_an_adapter(tmp_path, adapter):
    """The adapter is held with SIGSTOP so a watch's value is owed; Step and
    Step are typed, then Esc gives the wait up: the status row names the two
    keys that were not applied, as under gdb."""
    run = dbg.DapRun(tmp_path, adapter, how="stay")
    pid = None
    try:
        with run.session as w:
            run.stop_on_ready(w)
            pid = dbg._dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGSTOP)
            dbg._add_watch(w, dbg.DAP_HELD_WATCH)
            w.key(dbg.ALT_1, delay=0.4)
            w.key(F8, delay=0.3)
            w.key(F8, delay=0.3)
            w.key(ESC, delay=0.8)
            assert dbg._wait_for(
                w, lambda: _says(w, "not applied: Step over, Step over"),
                dbg.STEP_TIMEOUT_S), \
                "Esc dropped two kept Steps: the status row should name " \
                "them (status row %r):\n%s" % (dbg._bottom_bar(w),
                                               dbg._screen(w))
    finally:
        dbg._dap_let_go(pid)
        dbg._kill_program_if_left(run)


LONG_FOLDER = "a-folder-whose-name-is-long-enough-to-wrap-a-frame-row-at-eighty-columns"


# @scenario SC-debug-49
@pytest.mark.parametrize("interface", ["cli", "mi"])
def test_enter_on_a_frame_whose_path_is_longer_than_a_screen_row_follows_it(
        tmp_path, interface):
    """The program lives in a folder whose name is longer than gdb's idea of
    a terminal's width: the caller's frame row is one row all the same (gdb
    is told not to break rows, over the line interface and over MI), and
    Enter on it puts the mark on the call."""
    dbg._need("gcc", "gdb")
    work = tmp_path / LONG_FOLDER
    work.mkdir()
    with WpeSession(str(work), BUSY_PROG, filename="p.c", wait=1.5,
                    cols=dbg.STACK_COLS,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        _stopped(w, stack=True)
        w.key(DOWN, delay=0.4)
        w.key("\r", delay=0.5)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == CALL_LINE,
                             dbg.STEP_TIMEOUT_S), \
            "Enter on frame #1 should put the mark on line %d (on %s):\n%s" \
            % (CALL_LINE, dbg._mark_line(w), dbg._screen(w))


# ---- E6: a box opened while gdb answers ----

DEBUG_OPTIONS_BOX = "Debug"


# @scenario SC-debug-49
def test_e6_a_box_opened_while_gdb_answers_holds_the_stop_until_it_closes(
        tmp_path):
    """Debug > Options is not a key the debugger refuses: it opens while gdb
    answers, gdb's answer is ready long before the box closes, and the stop
    is shown only after Esc closes the box (never drawn over it, never
    lost).  This is the behaviour the design relies on for the watch boxes
    (green on this tree: it records what is, it does not pin a defect)."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        w.key(CTRL_G, "o", delay=0.6)
        assert dbg._wait_for(w, lambda: DEBUG_OPTIONS_BOX in dbg._screen(w),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        w._drain(dbg.GDB_SLOW_WHERE_S + 2)       # gdb has answered by now
        assert dbg._mark_line(w) != BREAK_LINE, \
            "the stop must wait behind the box:\n%s" % dbg._screen(w)
        w.key(ESC, delay=0.6)
        assert _answered(w), \
            "the stop should be shown once the box is closed:\n%s" \
            % dbg._screen(w)


# ---- E4: the project load against an answering gdb ----

PRJ_BREAK_LINE = CALL_LINE
PROJECT_WINDOW_TITLE = "Project: p.prj"
PRJ_TEXT = ("#\n# xwpe - project-file: p.prj\n#\nCMP=\tgcc\nCMPFLAGS=\t-g\n"
            "LDFLAGS=\t\nEXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tp.c \n"
            "\nBREAKPOINTS=\tp.c:%d\nWATCHES=\tn\n" % PRJ_BREAK_LINE)


def _open_the_project_box(w):
    """Project > Open Project: the box that asks which project."""
    w.key("\033p", "p", delay=0.6)
    assert dbg._wait_for(w, lambda: "Select Project" in dbg._screen(w),
                         dbg.STEP_TIMEOUT_S), dbg._screen(w)


def _open_the_project_from_the_menu(w):
    """Project > Open Project, p.prj."""
    _open_the_project_box(w)
    w.key("\r", "\r", delay=0.6)


# @scenario SC-debug-49
def test_e4_a_project_opened_while_gdb_answers_replaces_the_breakpoints(
        tmp_path):
    """Open Project (BREAKPOINTS=p.c:12) while gdb answers the stop of a
    run with a breakpoint on 5: the project's list replaces the user's, so
    the program stops on 12 each time it is run on and never on 5 (the
    margin cannot show it: the stop's mark covers its line)."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    w, marker = _session(tmp_path)
    with w:
        _stopped(w)
        _gdb_answers(w, marker)
        _open_the_project_from_the_menu(w)
        _still_answering(w)
        dbg._source_window_on_top(w)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE,
                             ANSWER_S), dbg._screen(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        stops = []
        for _ in range(2):
            w.key(CTRL_G, "r", delay=0.3)
            dbg._wait_for(w, lambda: dbg._mark_line(w) is None,
                          dbg.STEP_TIMEOUT_S)
            dbg._wait_for(w, lambda: dbg._mark_line(w) is not None, ANSWER_S)
            stops.append(dbg._mark_line(w))
        assert stops == [PRJ_BREAK_LINE, PRJ_BREAK_LINE], \
            "the project's list holds only line %d, gdb stopped on %s " \
            "(a breakpoint the list no longer has):\n%s" \
            % (PRJ_BREAK_LINE, stops, dbg._screen(w))


# @scenario SC-debug-49
def test_e4_a_project_with_fewer_watches_opened_while_gdb_answers(tmp_path):
    """Two watches, a project with one, opened while gdb answers: the editor
    lives and the Watches window ends with the project's watch alone."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    w, marker = _session(tmp_path)
    with w:
        _stopped(w, watches=("n", "n+1"))
        _gdb_answers(w, marker)
        _open_the_project_from_the_menu(w)
        _still_answering(w)
        dbg._source_window_on_top(w)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE,
                             ANSWER_S), dbg._screen(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is not None
                             and dbg._watch_row(w, "n+1") is None,
                             dbg.STEP_TIMEOUT_S), \
            "only the project's watch `n` should be left, with its value:\n%s" \
            % dbg._screen(w)
        assert dbg._watch_number(w, "n") is not None, \
            "the project's watch should read a number at the stop:\n%s" \
            % dbg._screen(w)


PRJ_TWO_WATCHES = PRJ_TEXT.replace("WATCHES=\tn\n", "WATCHES=\tn;n+1\n")
PRJ_MORE_WATCHES = PRJ_TEXT.replace("WATCHES=\tn\n", "WATCHES=\tn;n+1;n+2\n")


# @scenario SC-debug-49
def test_e4_a_project_opened_behind_a_box_while_the_stop_waits_keeps_the_stop(
        tmp_path):
    """The answer of gdb is in while the Open Project box is still open, so
    the stop waits to be drawn behind the box.  Choosing the project then
    must not take the stop away: it is drawn on its line, and a moment
    later the Watches window holds the project's two watches with their
    values at that stop.  (The watch list is read by position until the
    stop is drawn, so the project's watches replace it only after.)"""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TWO_WATCHES)
    marker = _slow_where(tmp_path)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        _open_the_project_box(w)
        w._drain(dbg.GDB_SLOW_WHERE_S + 2)       # gdb has answered by now
        assert dbg._mark_line(w) != BREAK_LINE, \
            "the stop must wait behind the box:\n%s" % dbg._screen(w)
        w.key("\r", "\r", delay=0.6)
        dbg._source_window_on_top(w)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE,
                             ANSWER_S), \
            "the stop waiting behind the box was never drawn:\n%s" \
            % dbg._screen(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is not None
                             and dbg._watch_row(w, "n+1") is not None,
                             dbg.STEP_TIMEOUT_S), \
            "the project's two watches should fill the Watches window:\n%s" \
            % dbg._screen(w)
        assert dbg._watch_number(w, "n") is not None, \
            "the project's watch should read a number at the stop:\n%s" \
            % dbg._screen(w)
    report = _sanitizer_report(tmp_path)
    assert "ERROR: AddressSanitizer" not in report, report


# @scenario SC-debug-49
def test_e4_a_project_chosen_after_gdb_died_behind_the_box_shows_its_watches(
        tmp_path):
    """The stop waits behind the Open Project box, and gdb is killed
    meanwhile: the session is over, so what the stop kept is never drawn and
    holds nothing.  Choosing the project then puts its watches in the
    Watches window (they are not kept for a replay that never comes)."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TWO_WATCHES)
    marker = _slow_where(tmp_path)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5) as w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        _open_the_project_box(w)
        w._drain(dbg.GDB_SLOW_WHERE_S + 2)       # the stop waits behind it
        for pid in dbg._children(w, "gdb"):
            os.kill(pid, signal.SIGKILL)
        w._drain(1.0)
        w.key("\r", "\r", delay=0.6)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n+1") is not None,
                             dbg.STEP_TIMEOUT_S), \
            "the project's watches should be in the Watches window:\n%s" \
            % dbg._screen(w)


# ---- the asan layer ----

SANITIZER_BUILD = "asan" in os.path.basename(default_binary())
asan_layer = pytest.mark.skipif(
    not SANITIZER_BUILD,
    reason="asan layer: WPE_BIN must name wpe-asan (tests/run-tests.sh "
           "--asan-build)")


def _leak_env(tmp_path):
    """The environment that makes the sanitizer report beside the row."""
    return {"ASAN_OPTIONS": "detect_leaks=1:abort_on_error=0:log_path=" +
            os.path.join(str(tmp_path), "asan")}


def _sanitizer_report(tmp_path):
    text = ""
    for name in glob.glob(os.path.join(str(tmp_path), "asan*")):
        with open(name) as fh:
            text += fh.read()
    return text


LIST_ALLOCATORS = ("e_make_watches", "e_d_brk_grow", "e_d_brk_list_add",
                   "e_d_watch_list_insert", "e_d_watch_list_set",
                   "e_d_reinit_watches")


def _leaks_of_the_lists(report):
    """The leak reports of the sanitizer's text whose memory the watch or
    breakpoint list allocated, one block of text each."""
    blocks = [b for b in report.split("\n\n") if "leak of" in b]
    return [b for b in blocks if any(a in b for a in LIST_ALLOCATORS)]


@asan_layer
# @scenario SC-debug-49
def test_e4_asan_a_project_with_fewer_watches_reads_inside_its_list(tmp_path):
    """The same as the row above under the sanitizer: the chain that reads
    the watches after `where` reads a list the project load replaced with a
    shorter one."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    marker = _slow_where(tmp_path)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _stopped(w, watches=("n", "n+1"))
        _gdb_answers(w, marker)
        _open_the_project_from_the_menu(w)
        dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE or
                      not w.alive(), ANSWER_S)
        w._drain(1.0)
    report = _sanitizer_report(tmp_path)
    assert "ERROR: AddressSanitizer" not in report, report


@asan_layer
# @scenario SC-debug-49
def test_e4_asan_a_project_load_leaks_the_lists_it_replaces(tmp_path):
    """Open Project with BREAKPOINTS and WATCHES while gdb answers: the old
    lists are replaced and nothing is left allocated at the editor's end."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    marker = _slow_where(tmp_path)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        _open_the_project_from_the_menu(w)
        dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE or
                      not w.alive(), ANSWER_S)
        w._drain(1.0)
        w.key("\033x", delay=1.0)
    mine = _leaks_of_the_lists(_sanitizer_report(tmp_path))
    assert not mine, "the project load leaves its old lists:\n" + \
        "\n".join(mine)


@asan_layer
# @scenario SC-debug-49
def test_e4_asan_a_project_load_with_no_watches_window_leaks_the_list(
        tmp_path):
    """A watch whose window was closed, then Open Project with WATCHES (no
    gdb needed): the old list is replaced without being freed."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _stopped(w, watches=("n", "n+1"))
        w.key("\x17", delay=0.5)                     # Ctrl-W: close Watches
        _open_the_project_from_the_menu(w)
        w._drain(1.0)
        w.key("\033x", delay=1.0)
    mine = _leaks_of_the_lists(_sanitizer_report(tmp_path))
    assert not mine, "the project load leaves the old watches:\n" + \
        "\n".join(mine)


@asan_layer
# @scenario SC-debug-49
def test_e4_asan_control_the_lists_of_a_session_without_a_project_load_are_kept(
        tmp_path):
    """The control of the two rows above: the same session and watches with
    no project opened.  Both lists are still reachable at the editor's end,
    so the sanitizer names no leak from them (green on this tree)."""
    dbg._need("gcc", "gdb")
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _stopped(w, watches=("n", "n+1"))
        w.key("\033x", delay=1.0)
    mine = _leaks_of_the_lists(_sanitizer_report(tmp_path))
    assert not mine, "\n".join(mine)


@asan_layer
# @scenario SC-debug-49
def test_e4_asan_a_project_with_more_watches_reads_inside_the_answers(
        tmp_path):
    """The other direction of the row above: one watch in the session, three
    in the project, opened while gdb answers.  The answers kept for the stop
    hold one value, so the window must not be written from a list of three
    until the answers were drawn."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(PRJ_MORE_WATCHES)
    marker = _slow_where(tmp_path)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _stopped(w, watches=("n",))
        _gdb_answers(w, marker)
        _open_the_project_from_the_menu(w)
        dbg._source_window_on_top(w)
        dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE or
                      not w.alive(), ANSWER_S)
        w._drain(1.0)
    report = _sanitizer_report(tmp_path)
    assert "ERROR: AddressSanitizer" not in report, report


@asan_layer
# @scenario SC-debug-49
def test_e4_asan_a_project_with_watches_opened_over_the_watches_window(
        tmp_path):
    """No session: Add watch leaves the Watches window on top, and Open
    Project with WATCHES is then opened from that window.  The load must not
    close the window it still draws from."""
    (tmp_path / "p.prj").write_text(PRJ_TWO_WATCHES)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        dbg._add_watch(w, "n")
        _open_the_project_from_the_menu(w)
        w._drain(1.0)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n+1") is not None,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
    report = _sanitizer_report(tmp_path)
    assert "ERROR: AddressSanitizer" not in report, report


PRJ_EMPTY_WATCHES = PRJ_TEXT.replace("WATCHES=\tn\n", "WATCHES=\t\n")


@asan_layer
# @scenario SC-debug-49
def test_d_asan_add_watch_after_a_project_with_an_empty_watches_line_leaks_nothing(
        tmp_path):
    """A project whose WATCHES line is empty leaves a watch list with its
    arrays made and no watch in them.  Add watch then grows that list: the
    arrays it replaced are not left allocated at the editor's end."""
    (tmp_path / "p.prj").write_text(PRJ_EMPTY_WATCHES)
    with WpeSession(str(tmp_path), BUSY_PROG, filename="p.c", wait=1.5,
                    env_extra=_leak_env(tmp_path)) as w:
        _open_the_project_from_the_menu(w)
        dbg._source_window_on_top(w)
        dbg._add_watch(w, "n")
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is not None,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        w.key("\033x", delay=1.0)
    mine = _leaks_of_the_lists(_sanitizer_report(tmp_path))
    assert not mine, "Add watch leaves the arrays of the empty list:\n" + \
        "\n".join(mine)


# @scenario SC-debug-49
def test_d_the_same_watch_deleted_twice_says_it_is_no_longer_in_the_list(
        tmp_path):
    """Del typed twice on the watch `n` while gdb answers: both are kept
    with the watch they were typed on, the first deletes it, and the second
    says the watch is no longer in the list instead of deleting another."""
    dbg._need("gcc", "gdb")
    trace = str(tmp_path / "ui.trace")
    w, marker = _session(tmp_path, env_extra={"XWPE_UI_TRACE": trace})
    with w:
        _stopped(w, watches=("n", "n+1"))
        _gdb_answers(w, marker)
        w.key(RAW_DELETE, delay=0.3)              # on the last watch, n+1
        w.key(RAW_DELETE, delay=0.3)
        _still_answering(w)
        assert _answered(w), dbg._screen(w)
        assert wait_trace(w, trace, "is no longer in the list",
                          dbg.STEP_TIMEOUT_S), \
            "the second Del should say the watch is gone (status row " \
            "%r):\n%s" % (dbg._bottom_bar(w), dbg._screen(w))
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n+1") is None,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert dbg._watch_row(w, "n") is not None, \
            "the second Del deleted another watch:\n%s" % dbg._screen(w)


START_PRJ_WATCH = "1+1"


# @scenario SC-debug-49
def test_f220_a_project_with_watches_opened_while_the_program_runs_asks_gdb_nothing(
        tmp_path):
    """Open Project with WATCHES= while the program runs: the watch is
    listed at once waiting for the next stop, nothing is sent to gdb, and
    the stop of a Pause reads its value."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.prj").write_text(
        START_PRJ_TEXT + "WATCHES=\t%s\n" % START_PRJ_WATCH)
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(START_PROG, gate.line("c", fixed_pass=1))
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        w.key(DOWN * (START_STOP_LINE - 1), delay=0.4)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.8)
        assert dbg._wait_for(w, lambda: "^Brk Pause" in dbg._bottom_bar(w),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert gate.arrived(w, 1), dbg._screen(w)
        _open_the_project_from_the_menu(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
        assert dbg._wait_for(
            w, lambda: dbg._watch_is_waiting(w, START_PRJ_WATCH),
            dbg.STEP_TIMEOUT_S), \
            "the project's watch should wait for the next stop:\n%s" \
            % dbg._screen(w)
        dbg._source_window_on_top(w)
        w.key(*dbg.CTRL_G_I, delay=0.5)
        assert dbg._wait_for(
            w, lambda: "%s: 2" % START_PRJ_WATCH in dbg._screen(w),
            dbg.STEP_TIMEOUT_S), \
            "the stop should give the watch its value, 2:\n%s" \
            % dbg._screen(w)


def _watch_box_waits_behind_the_stop(w, marker):
    """Ctrl-G W opened while gdb answers, and gdb's answer in before the box
    is closed: the stop waits behind the box."""
    _gdb_answers(w, marker)
    w.key(CTRL_G, "w", delay=0.6)
    assert dbg._wait_for(w, lambda: WATCHES_BOX in dbg._screen(w),
                         dbg.STEP_TIMEOUT_S), dbg._screen(w)
    w._drain(dbg.GDB_SLOW_WHERE_S + 2)           # gdb has answered by now
    assert dbg._mark_line(w) != BREAK_LINE, \
        "the stop must wait behind the box:\n%s" % dbg._screen(w)


# @scenario SC-debug-49
def test_d_a_watch_added_while_the_stop_waits_behind_its_box_is_added_after_the_stop(
        tmp_path):
    """The box of Add watch is open when gdb's answer comes, so the stop
    waits to be drawn behind it.  Closing the box is a key typed while the
    stop waits: the watch is kept until the stop is drawn, then added and
    given its value at that stop (before, it was added at once and the
    stop was never drawn).  Run under the sanitizer too: no list is read
    while the stop's answers are."""
    dbg._need("gcc", "gdb")
    w, marker = _session(tmp_path, env_extra=_leak_env(tmp_path))
    with w:
        _stopped(w)
        _watch_box_waits_behind_the_stop(w, marker)
        for ch in "n":
            w.key(ch, delay=0.05)
        w.key("\r", delay=0.6)
        dbg._source_window_on_top(w)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == BREAK_LINE,
                             ANSWER_S), \
            "the stop waiting behind the box was never drawn:\n%s" \
            % dbg._screen(w)
        assert dbg._wait_for(w, lambda: dbg._watch_row(w, "n") is not None,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert dbg._wait_for(
            w, lambda: dbg._watch_number(w, "n") is not None,
            dbg.STEP_TIMEOUT_S), \
            "the watch should read a number at that stop:\n%s" \
            % dbg._screen(w)
        assert w.alive(), "the editor died:\n%s" % w.process_report()
    assert "ERROR: AddressSanitizer" not in _sanitizer_report(tmp_path)
