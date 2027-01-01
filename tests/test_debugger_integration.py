"""The Borland debugger keys, driven end to end in wpe (terminal mode).

A Turbo C user expects Ctrl-G R (Debug > Run) to build the program, start the
debugger and stop on the breakpoint with the line marked; F8 to step over,
F7 to step into, Ctrl-G U to run to the cursor; a watch to refresh at every
stop; the program's output to land in Messages and on the User Screen
(Alt-F5); and the editor to stay usable however the session ends.

Every scenario drives the real debugger and asserts on what the user sees:
the current-line mark (a bright green bar), the breakpoint mark (a red bar),
the Watches window's text, Messages, the process table and the file on disk.
A test whose debugger or compiler is missing skips and names the binary.
"""
import fcntl
import inspect
import os
import pdb
import platform
import re
import shutil
import signal
import socket
import subprocess
import sys
import time

import pytest

import deep_folder
import gui_owner
import program_gate
import procinfo
import test_gui_owner as owner_rows
import test_typed_before_the_program as typed_rows
import wpe_driver
from host_tools import gdb_program, gdb_running, gdb_stub_path, require, require_absent, stand_in_head
from mode_premise import file_mode_is_obeyed
from wpe_driver import (WpeSession, ALT, WAIT_SCALE, wait_until, wait_trace,
                        stop_waits_behind_notice, ui_trace_tail,
                        CURRENT_LINE_BG, BREAKPOINT_BG,
                        UNCONFIRMED_BREAKPOINT_FG, incoherence,
                        late_reader_c_program, paste_text, end_paste_until,
                        PASTE_LINES, window_buttons_on,
                        PASTE_BYTES_PER_LINE)

CTRL_G = "\x07"         # debugger command prefix
DOWN = "\033OB"
UP = "\033OA"
F7 = "\033[18~"         # Trace (step into)
F8 = "\033[19~"         # Step (step over)
ALT_F5 = "\033[15;3~"   # User Screen
ESC = "\033"
F3 = "\033OR"             # the File Manager
F6 = "\033[17~"           # next window

# ---- the interface gdb speaks ----
# Every row that drives the real gdb runs twice: over gdb's line interface
# and over its machine interface (XWPE_GDB_INTERFACE=cli and =mi), and its
# id says which ([gdb-cli] or [gdb-mi]).  The user must see the same editor
# either way.  A row run under several debuggers runs its gdb case twice
# and every other case once, under the id it always had.  Rows that put
# tests/stubs/gdb or a stand-in in front of gdb speak the line interface
# only: those stand-ins hold back and rewrite gdb's line answers, so they
# run once, as [gdb-cli].
GDB_INTERFACE_ENV = "XWPE_GDB_INTERFACE"
GDB_INTERFACES = ("cli", "mi")
GDB_LINE_ONLY = "cli"
GDB_STAND_IN_ROWS = frozenset((
    "test_a_breakpoint_moved_while_gdb_answers_is_told_after_the_answer",
    "test_an_interrupt_answered_at_gdbs_prompt_is_taken_back",
    "test_an_interrupt_gdb_reports_at_the_next_resume_is_not_shown",
    "test_gdb_answer_after_a_cancel_is_not_taken_for_the_next",
    "test_gdb_breakpoint_given_up_at_the_start_is_not_set_twice",
    "test_gdb_breakpoint_set_again_while_gdb_removes_it_stays",
    "test_gdb_breakpoint_taken_off_while_gdb_sets_it_does_not_stop",
    "test_gdb_continue_after_an_owed_interrupt_does_not_stop_falsely",
    "test_gdb_ctrl_c_during_the_start_cancels_and_quit_works",
    "test_gdb_f8_during_a_sync_interrupt_is_refused_as_running",
    "test_gdb_f8_f8_typed_during_the_watches_steps_twice",
    "test_gdb_finish_after_pause_with_an_owed_interrupt_steps_once",
    "test_gdb_keys_reach_the_editor_while_it_answers",
    "test_the_waiting_line_leaves_the_row_when_he_ends_the_session",
    "test_gdb_keys_typed_during_the_start_are_kept_or_refused",
    "test_gdb_refusal_read_with_its_prompt_says_why_while_running",
    "test_gdb_stalled_answer_ends_with_a_message_and_quit_works",
    "test_gdb_watch_after_an_unknown_name_shows_its_own_value",
    "test_a_refused_step_stays_said_while_the_program_prints",
    "test_a_step_while_the_program_runs_is_refused_and_the_session_keeps_its_place",
    "test_typing_goes_on_when_gdb_stops_reading",
    "test_a_command_typed_while_the_pipe_is_full_is_sent_whole_when_the_child_reads_again",
))
# Rows that choose the interface themselves (the fall-back to the line
# interface for an old gdb asks for MI and gets the line interface; a row
# about the rows gdb prints as text asks for the line interface).
GDB_OWN_INTERFACE_ROWS = frozenset((
    "test_mi_selector_falls_back_to_the_line_interface_for_an_old_gdb",
    "test_gdb_stack_enter_over_the_console_opens_no_error_box",
    "test_a_stop_is_marked_when_gdb_answers_the_frames_in_a_long_record",
    "test_a_stop_is_marked_when_gdb_answers_the_frames_past_the_bound",
    "test_a_stop_record_past_the_bound_ends_the_session_with_its_size",
    "test_a_watch_value_past_the_bound_keeps_the_session_and_says_so",
    "test_a_breakpoint_answer_past_the_bound_keeps_the_session",
    "test_the_stack_window_says_so_when_its_frames_are_past_the_bound",
    "test_a_stop_whose_file_is_not_here_and_frames_past_the_bound_is_said",
    "test_gdb_says_a_source_is_gone_in_a_folder_reached_through_a_link",
))
# Rows named for gdb that drive gdb's debug adapter, not gdb itself: by their
# name, or by what they need (a Rust program is debugged through an adapter,
# and a row that names the adapter chose one).
GDB_ADAPTER_WORDS = ("gdb_dap", "rust", "adapter")
GDB_ADAPTER_NEED_RE = re.compile(r'_need\([^)]*"rustc"|XWPE_DAP_ADAPTER')
GDB_PARAM = "gdb"
GDB_INTERFACE_FIXTURE = "gdb_interface"
# A row that needs the gdb binary says so: _need("gcc", "gdb").
GDB_NEED_RE = re.compile(r'_need\([^)]*"gdb"')


def _gdb_interface_id(interface):
    """The id of a run over @interface: "gdb-cli" or "gdb-mi", so -k gdb
    selects every run that drives gdb and the id says which interface."""
    return "%s-%s" % (GDB_PARAM, interface)


def _drives_gdb_itself(function):
    """Does a row drive gdb itself (not gdb's adapter): its name says gdb,
    or it needs the gdb binary, and it needs nothing of an adapter's?"""
    name = function.__name__
    if any(w in name for w in GDB_ADAPTER_WORDS):
        return False
    try:
        source = inspect.getsource(function)
    except (OSError, TypeError):
        return GDB_PARAM in name
    if GDB_ADAPTER_NEED_RE.search(source):
        return False
    return GDB_PARAM in name or GDB_NEED_RE.search(source) is not None


def _gdb_value_mark(definition):
    """The parametrize mark of a row run under several debuggers, gdb among
    them: one argument whose values are the debuggers' names."""
    for mark in definition.iter_markers("parametrize"):
        names = mark.args[0]
        values = mark.args[1] if len(mark.args) > 1 else ()
        if isinstance(names, str) and "," not in names and GDB_PARAM in values:
            return mark
    return None


def _interfaces_of(name):
    """The interfaces a gdb row runs over: the stand-ins speak the line
    interface only."""
    if name in GDB_STAND_IN_ROWS:
        return (GDB_LINE_ONLY,)
    return GDB_INTERFACES


def _parametrize_the_gdb_value(metafunc, mark, interfaces):
    """Run the "gdb" value of @mark once per interface and every other
    debugger once, with the id it always had.  The mark is taken over here,
    so pytest does not parametrize the same argument a second time."""
    argname = mark.args[0]
    values, ids = [], []
    for v in mark.args[1]:
        if v == GDB_PARAM:
            for interface in interfaces:
                values.append((v, interface))
                ids.append(_gdb_interface_id(interface))
        else:
            values.append((v, None))
            ids.append(str(v))
    metafunc.definition.own_markers.remove(mark)
    metafunc.parametrize((argname, GDB_INTERFACE_FIXTURE), values, ids=ids,
                         indirect=[GDB_INTERFACE_FIXTURE])


def pytest_generate_tests(metafunc):
    """Give every run that drives the real gdb the interface it speaks."""
    name = metafunc.function.__name__
    if name in GDB_OWN_INTERFACE_ROWS:
        return
    mark = _gdb_value_mark(metafunc.definition)
    if mark is None and not _drives_gdb_itself(metafunc.function):
        return
    interfaces = _interfaces_of(name)
    if mark is not None:
        _parametrize_the_gdb_value(metafunc, mark, interfaces)
        return
    metafunc.parametrize(GDB_INTERFACE_FIXTURE, interfaces,
                         ids=[_gdb_interface_id(i) for i in interfaces],
                         indirect=True)


SCALA_ROWS_LOCK = "/var/tmp/xwpe-scala-rows-%d.lock" % os.getuid()     # each user has a build server


@pytest.fixture(autouse=True)
def one_scala_row_at_a_time(request):
    """One Scala row of this file runs at a time for a user of the machine.

    The build server is the user's shared one: launchers started cold at the
    same moment race for it, and the losers' scala-cli gives up after thirty
    seconds and ends (measured: 21 of 40 row runs with four starts at once
    beside a compile, none alone).  The lock is taken in setup, before the
    row's clock starts, so the wait is not the row's time."""
    if "scala" not in request.node.nodeid.lower():
        yield
        return
    fd = os.open(SCALA_ROWS_LOCK, os.O_CREAT | os.O_RDWR, 0o666)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        os.close(fd)


@pytest.fixture(autouse=True)
def gdb_interface(request):
    """The interface this run drives gdb over, set in the environment of
    every editor the row starts (the owner's per-row channel: an editor is
    given nothing of the test process's own environment); None for a run
    under another debugger.

    Autouse, because pytest sets up only the fixtures in a row's own closure:
    a row that does not name this one would get the "gdb-mi" id and drive
    the line interface."""
    interface = getattr(request, "param", None)
    if interface is not None:
        gui_owner.current().row_env(request)[GDB_INTERFACE_ENV] = interface
    return interface


def test_a_gdb_row_that_names_no_fixture_still_tells_its_editor(
        request, tmp_path, monkeypatch):
    """A row that drives gdb gets its interface into its editor without
    asking for it, or a "gdb-mi" run would be the line interface again."""
    records = tmp_path / "records"
    monkeypatch.setattr(wpe_driver, "WPE_BIN",
                        owner_rows._write_launcher(tmp_path, records))
    with WpeSession(str(tmp_path), "int main(void){}\n", wait=0.2):
        rec = owner_rows._wait_record(records)
    interface = request.node.name.rstrip("]").rsplit("-", 1)[1]
    assert interface in GDB_INTERFACES, request.node.name
    assert rec["values"].get(GDB_INTERFACE_ENV) == interface, \
        "the editor was told %r" % rec["values"].get(GDB_INTERFACE_ENV)


POLL_S = 0.2
START_TIMEOUT_S = 20   # build + debugger start, before scaling
STEP_TIMEOUT_S = 8
IDLE_CPU_TICKS = 20     # below this per wall second the editor is idle

# Line numbers below are 1-based source lines of C_PROG.
C_PROG = (
    "#include <stdio.h>\n"
    "int sq(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  int y = sq(x);\n"
    "  printf(\"OUTMARK %d\\n\", y);\n"
    "  x = y + 1;\n"
    "  return 0;\n"
    "}\n"
)
C_BREAK_LINE = 8          # int x = 3;
C_NEXT_LINE = 9           # int y = sq(x);
C_CALLEE_LINE = 4         # return v * v;
C_AFTER_PRINT_LINE = 11   # x = y + 1;

PY_PROG = (
    "def sq(v):\n"
    "    return v * v\n"
    "\n"
    "x = 3\n"
    "y = sq(x)\n"
    "print('OUTMARK', y)\n"
    "x = y + 1\n"
)
PY_BREAK_LINE = 4
PY_NEXT_LINE = 5
PY_CALLEE_LINE = 1        # pdb stops on the "def" line of a called function


def _need(*tools):
    """Skip the test, naming the first tool that is missing, broken or
    switched off by the job (tests/host_tools.py, require())."""
    require(*tools)


def _source_rows(w):
    """Screen rows of the topmost source window's text area."""
    return w.source_rows()


def _rows_with_bg(w, bg):
    return w.rows_with_bg(bg)


# The save typed while a window of the debugger is on top opens this notice
# ("Messages is read-only", "Watches is read-only"); a stop whose answer
# comes meanwhile waits behind it.
READ_ONLY_NOTICE_WORDS = "is read-only"


def _mark_line(w):
    """The source line carrying the current-line mark, or None."""
    return w.mark_line()


def _breakpoint_lines(w):
    return w.breakpoint_lines()


# What the status row says while dlv builds and launches the package, and
# how long that may take before the toolchain counts as stuck.  A row's
# HOME is new, so its Go build cache is cold: that build took 3.3 s at
# load 30 (0.4 s warm) and 26 s with 20 of them on four cores, so this
# bounds a broken toolchain, not a slow one.
DLV_BUILDING = "dlv building"
GO_BUILD_CEILING_S = 120


def _wait_for(w, predicate, timeout):
    """Drain the editor until predicate() holds or the scaled timeout ends.
    The wait is the driver's (wait_until): its look is one unscaled turn, so
    a line the editor shows for a second is seen at any wait scale.

    @timeout is the budget for the editor.  When it ends while the status row
    says dlv is building, that time was the Go toolchain's: the editor shows
    it with its seconds and lets it run until Esc.  The wait then goes on to
    the build's end, and @timeout counts anew from there."""
    if wait_until(w, predicate, timeout) or predicate():
        return True
    if DLV_BUILDING not in _screen(w):
        return False
    if not wait_until(w, lambda: predicate() or DLV_BUILDING not in _screen(w),
                      GO_BUILD_CEILING_S):
        return False
    return bool(wait_until(w, predicate, timeout) or predicate())


def _screen(w):
    return "\n".join(w.display(drain=0))


def _wait_failed(w, what):
    """The text of a debugger wait that ran out: @what, the screen, the status
    row and the tail of the editor's own trace.  A debugger command key typed
    while the debugger answers is refused, kept or taken by one owner, and
    only its lines say which of the three a red met: without them the row
    says "the stop never came" for a key the editor refused, for one it kept
    and for an answer that never arrived, and the three need three fixes."""
    return "%s:\n%s\nstatus row: %s\n%s" % (
        what, _screen(w), _bottom_bar(w), ui_trace_tail(w.ui_trace))


def _children(w, name):
    """PIDs of the editor's direct children that run the program the
    editor's execvp finds for the command `name` (the session says which
    file it looked for when a row finds none).  "gdb" is asked by every name
    the editor starts it by."""
    if name == "gdb":
        return gdb_running(w)
    return w.running(name)


def _vm_children(w):
    """PIDs of the editor's direct children that run jdb's VM: the java
    beside the jdb the editor starts, which on a machine with two JDKs is
    not the first java on the PATH."""
    return w.running_beside("java", "jdb")


def _cpu_ticks(pid):
    """utime + stime in clock ticks; None once the process is gone."""
    return procinfo.cpu_ticks(pid)


def _move_down(w, lines):
    for _ in range(lines):
        w.key(DOWN, delay=0.1)


def _start_c_session(w):
    """Breakpoint on C_BREAK_LINE, then Ctrl-G R; wait for the stop."""
    _move_down(w, C_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE,
                     START_TIMEOUT_S), \
        "Ctrl-G R should stop on the breakpoint (line %d):\n%s" \
        % (C_BREAK_LINE, _screen(w))


def _step(w, key, line):
    w.key(key, delay=0.3)
    return _wait_for(w, lambda: _mark_line(w) == line, STEP_TIMEOUT_S)


def _c_session(tmp_path, **kw):
    return WpeSession(str(tmp_path), C_PROG, filename="p.c", wait=1.5, **kw)


# @scenario SC-debug-01
def test_ctrl_g_r_builds_and_stops_on_the_breakpoint(tmp_path):
    """Ctrl-G R on a C source with a breakpoint builds the program, starts
    gdb and stops on the breakpoint line, marked as the current line."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        assert os.path.exists(str(tmp_path / "p.e")), \
            "Ctrl-G R should have built the program first"
        assert _children(w, "gdb"), "gdb should be running while stopped"


# @scenario SC-debug-03
def test_f8_steps_over_and_f7_steps_into(tmp_path):
    """F8 moves the mark to the next line; F7 on a call enters the callee."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        assert _step(w, F8, C_NEXT_LINE), \
            "F8 should move the mark to line %d:\n%s" % (C_NEXT_LINE, _screen(w))
        assert _step(w, F7, C_CALLEE_LINE), \
            "F7 on the call should stop inside sq() on line %d:\n%s" \
            % (C_CALLEE_LINE, _screen(w))


BLANK_LINE_PROG = "int main(void)\n{\n  int a = 1;\n\n  return a;\n}\n"
BLANK_LINE = 4           # the empty line


# Options2 with syntax colours off (ED_SYNTAX_HIGHLIGHT, 0x08, taken from the
# Borland defaults): the window is drawn by the plain row painter.
PLAIN_PAINTER_XWPERC = "[General]\nOptions2 : 144\n"


# @scenario SC-debug-07
@pytest.mark.parametrize("filename,xwperc", [("p.c", None), ("p.a68", None),
                                             ("p.c", PLAIN_PAINTER_XWPERC)],
                         ids=["syntax-c", "syntax-a68", "plain"])
def test_a_breakpoint_on_an_empty_line_is_drawn(tmp_path, filename, xwperc):
    """The bar of a breakpoint is painted over the characters of a row, and
    an empty row has none: the breakpoint was there and nothing showed it.
    The row's first cell carries the mark now, in the syntax painter and in
    the plain one, and a second Ctrl-G B takes it off."""
    if xwperc:
        config = tmp_path / ".config" / "xwpe"
        config.mkdir(parents=True)
        (config / "xwperc").write_text(xwperc)
    with WpeSession(str(tmp_path), BLANK_LINE_PROG, filename=filename,
                    wait=1.5) as w:
        _move_down(w, BLANK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        assert _wait_for(w, lambda: BLANK_LINE + 1 in w.rows_with_bg(BREAKPOINT_BG),
                         STEP_TIMEOUT_S), \
            "the breakpoint on the empty line should be drawn:\n%s" % _screen(w)
        w.key(CTRL_G, "b", delay=0.4)
        assert _wait_for(w, lambda: BLANK_LINE + 1 not in w.rows_with_bg(BREAKPOINT_BG),
                         STEP_TIMEOUT_S), \
            "the second Ctrl-G B should take the mark off:\n%s" % _screen(w)


CHANGED_SINCE_BUILT = "changed since it was built"
RUN_BUILDS_AGAIN = "Run to build it again"


# @scenario SC-debug-03
def test_a_step_after_an_edit_says_the_source_changed_once_per_change(tmp_path):
    """A line put in above the stop leaves the program older than the text:
    F8 marks a line off.  The first step after the change says on the status
    row that the source changed since it was built and that Run builds it
    again; a second step with no new change says nothing."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key("\r", delay=0.3)               # a line put in above the stop
        w.key(F8, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "the first step after an edit should say the source changed:\n%s" \
            % _screen(w)
        assert RUN_BUILDS_AGAIN in _bottom_bar(w), \
            "the line should say that Run builds it again:\n%s" % _screen(w)
        w.key(F8, delay=0.3)
        w._drain(1.0)
        assert CHANGED_SINCE_BUILT not in _bottom_bar(w), \
            "no new change, so no new word:\n%s" % _screen(w)


# @scenario SC-debug-03
def test_the_source_opened_after_thirty_two_others_says_its_change_too(tmp_path):
    """The word is given for every open source, not for the first 32."""
    _need("gcc", "gdb")
    others = []
    for i in range(32):
        name = "s%02d.h" % i
        (tmp_path / name).write_text("int s%02d;\n" % i)
        others.append(str(tmp_path / name))
    with _c_session(tmp_path, args=tuple(others)) as w:
        w.key(ZOOM_KEY, delay=0.5)           # the last window stands low, under 32 others
        _start_c_session(w)
        w.key("\r", delay=0.3)               # a line put in above the stop
        w.key(F8, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-03
def test_a_letter_typed_and_taken_back_is_no_change(tmp_path):
    """Ctrl-U gives the text back as it was built: the first step says
    nothing."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key("z", delay=0.3)
        w.key("\x15", delay=0.5)               # Ctrl-U: take it back
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == C_NEXT_LINE, STEP_TIMEOUT_S), \
            _screen(w)
        w._drain(1.0)
        assert CHANGED_SINCE_BUILT not in _bottom_bar(w), \
            "a change taken back is no change:\n%s" % _screen(w)


# @scenario SC-debug-03
def test_a_change_taken_back_after_the_word_is_no_new_change(tmp_path):
    """The word was said for a line put in; Ctrl-U then gives the text back as
    it was built, so the next step says nothing."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key("\r", delay=0.3)
        w.key(F8, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == C_NEXT_LINE + 1,
                         STEP_TIMEOUT_S), _screen(w)    # its text, one lower
        w.key("\x15", delay=0.5)               # Ctrl-U: the text as it was built
        shown = w.display()
        first = [y for y, row in enumerate(shown) if "int x = 3;" in row][0]
        assert "{" in shown[first - 1], \
            "Ctrl-U should take the empty line out:\n%s" % _screen(w)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) not in (None, C_NEXT_LINE),
                         STEP_TIMEOUT_S), _screen(w)
        w._drain(1.0)
        assert CHANGED_SINCE_BUILT not in _bottom_bar(w), \
            "the text is the built one again:\n%s" % _screen(w)


SAYS_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  setvbuf(stdout, NULL, _IONBF, 0);\n"
    "  puts(\"one\");\n"
    "  puts(\"two\");\n"
    "  puts(\"three\");\n"
    "  puts(\"four\");\n"
    "  puts(\"five\");\n"
    "  return 0;\n"
    "}\n"
)
SAYS_FIRST_LINE = 5                                  # puts("one");
SAYS_SECOND_LINE = 8                                 # puts("four");


# @scenario SC-debug-03
@pytest.mark.parametrize("resume", ["continue", "go-to-cursor"])
def test_a_resume_after_an_edit_says_the_source_changed(tmp_path, resume):
    """Run on from a stop, and Go to cursor, send the program on in the text
    it was built from: after lines put in above, the status row says so, as
    it does at a step."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), SAYS_PROG, filename="p.c", wait=1.5) as w:
        _move_down(w, SAYS_SECOND_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        for _ in range(SAYS_SECOND_LINE - SAYS_FIRST_LINE):
            w.key(UP, delay=0.1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == SAYS_FIRST_LINE,
                         START_TIMEOUT_S), _screen(w)
        _source_window_on_top(w)
        w.key("\r", delay=0.3)
        w.key("\r", delay=0.3)               # two lines put in above the stop
        if resume == "continue":
            w.key(CTRL_G, "r", delay=0.3)
        else:
            w.key(DOWN, delay=0.2)
            w.key(F4, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "%s after an edit should say the source changed:\n%s" \
            % (resume, _screen(w))


# @scenario SC-debug-03
def test_a_go_to_cursor_not_run_leaves_the_word_for_the_next_resume(tmp_path):
    """Go to cursor on a line gdb has no code for does not run the program
    and says why.  The word that the source changed is not spent on it: the
    Run that follows says it."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), C_PROG + "/* no code */\n", filename="p.c",
                    wait=1.5) as w:
        _start_c_session(w)
        _source_window_on_top(w)
        w.key("\r", delay=0.3)               # the text has one line more now
        past_the_code = C_PROG.count("\n") + 2      # the comment, now
        _go_to_line(w, past_the_code)
        w.key(F4, delay=0.3)
        assert _status_row_says(w, "no code at line %d" % past_the_code,
                                STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "the Run after it should say the source changed:\n%s" % _screen(w)


SAYS_A68_PROG = "INT y := 0;\ny := 1;\ny := 2;\nprint ((y, new line))\n"
SAYS_A68_LINE = 2                                    # y := 1;


def _says_case(debugger):
    """The tools, file name, program, stop line and start time of the row
    below for one debugger."""
    if debugger in ADAPTER_BUILDS:
        case = DAP_CASES[debugger]
        _compiler, program, line = ADAPTER_BUILDS[debugger]
        if debugger == "dlv":                # a statement on each line it is sent
            program = program.replace("_ = n", "println(n)")
        return case["need"], case["file"], program, line, case["start_s"], case["env"]
    return {
        "pdb": (("python3",), "p.py", PY_PROG, PY_BREAK_LINE, START_TIMEOUT_S, {}),
        "jdb": (("javac", "jdb"), "P.java", JAVA_PROG, JAVA_BREAK_LINE, 40, {}),
        "a68g": (("a68g",), "p.a68", SAYS_A68_PROG, SAYS_A68_LINE,
                 START_TIMEOUT_S, {}),
    }[debugger]


# @scenario SC-debug-03
@pytest.mark.parametrize("resume", ["continue", "go-to-cursor"])
@pytest.mark.parametrize("debugger", ["lldb-dap", "gdb-dap", "dlv", "pdb",
                                      "jdb", "a68g"])
def test_each_debugger_resumed_after_an_edit_says_the_source_changed(
        tmp_path, debugger, resume):
    """What the row above asks of gdb, asked of the adapters and of the other
    debuggers: Run and Go to cursor say that the source changed."""
    need, name, program, line, start_s, env = _says_case(debugger)
    _need(*need)
    if name.endswith(".go"):
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), program, filename=name, wait=2.0,
                    env_extra=dict(env)) as w:
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == line, start_s), _screen(w)
        assert CHANGED_SINCE_BUILT not in _bottom_bar(w), \
            "nothing changed yet:\n%s" % _screen(w)
        _source_window_on_top(w)
        w.key("\r", delay=0.3)               # a line put in above the stop
        if resume == "continue":
            w.key(CTRL_G, "r", delay=0.3)
        else:
            w.key(DOWN, delay=0.2)
            w.key(F4, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "%s after an edit should say the source changed:\n%s" \
            % (resume, _screen(w))


# @scenario SC-debug-03
@pytest.mark.parametrize("held_calls", [
    pytest.param("*-batch*) ;; *) read _go", id="as-it-starts"),
    pytest.param("*-batch*) read _go", id="as-it-is-asked"),
])
def test_an_edit_made_while_the_debugger_starts_is_told_at_the_first_step(tmp_path, held_calls):
    """The text is taken when the session starts, not when the first stop
    shows it: a letter typed while gdb starts, or while it is asked before
    that which folders the user trusts, is a change of the source the
    program was built from.  gdb is held by a gate the row opens after the
    edit."""
    _need("gcc", "gdb")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gate = tmp_path / "go"
    os.mkfifo(str(gate))                       # a read on it blocks until the row writes
    # The debugger starts, and the folders are asked, under gdb's name here.
    held = bindir / gdb_program()
    held.write_text('#!/bin/sh\ncase "$*" in %s < "%s";; esac\n'
                    'exec "%s" "$@"\n' % (held_calls, gate, shutil.which(gdb_program())))
    held.chmod(0o755)
    env = {"PATH": str(bindir) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), C_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _children(w, "gdb"), START_TIMEOUT_S), \
            "gdb should start (held at its gate):\n%s" % _screen(w)
        _source_window_on_top(w)
        w.key("z", delay=0.3)                 # an edit before the first stop
        with open(str(gate), "w") as opened:   # the stand-in is reading: this lets it go
            opened.write("open\n")
        assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE, START_TIMEOUT_S), \
            _screen(w)
        w.key(F8, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "an edit made before the first stop should be told:\n%s" % _screen(w)


# @scenario SC-debug-03
def test_an_edit_made_while_the_build_runs_is_told_at_the_first_step(tmp_path):
    """The build reads the source when it starts, so a letter typed while the
    compiler runs is a change of the source the program is built from.  The
    compiler is held by a pipe the row opens after the edit."""
    _need("gcc", "gdb")
    gcc = shutil.which("gcc")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gate = tmp_path / "go"
    os.mkfifo(str(gate))
    held = bindir / "gcc"
    held.write_text('#!/bin/sh\nread _go < "%s"\n'
                    'exec "%s" "$@"\n' % (gate, gcc))
    held.chmod(0o755)
    env = {"PATH": str(bindir) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), C_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _children(w, "gcc") or _children(w, "sh"),
                         START_TIMEOUT_S), \
            "the compiler should start (held at its gate):\n%s" % _screen(w)
        _source_window_on_top(w)
        w.key("z", delay=0.3)                 # an edit while the build runs
        with open(str(gate), "w") as opened:  # the stand-in is reading: this lets it go
            opened.write("go\ngo\ngo\n")
            opened.flush()                    # the compiler reads a line per step
            assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE,
                             START_TIMEOUT_S), _screen(w)
        w.key(F8, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "an edit made during the build should be told:\n%s" % _screen(w)


RUST_BUILD_PROG = ("fn main() {\n"
                   "    let n = 3;\n"
                   "    println!(\"ready {}\", n);\n"
                   "}\n")
RUST_BUILD_LINE = 2                                  # let n = 3;
GO_BUILD_PROG = ("package main\n\n"
                 "func main() {\n"
                 "\tn := 3\n"
                 "\t_ = n\n"
                 "}\n")
GO_BUILD_LINE = 4                                    # n := 3
# The compiler each adapter's build runs, the program it builds and the line
# the row stops on.
ADAPTER_BUILDS = {
    "lldb-dap": ("rustc", RUST_BUILD_PROG, RUST_BUILD_LINE),
    "gdb-dap": ("rustc", RUST_BUILD_PROG, RUST_BUILD_LINE),
    "dlv": ("go", GO_BUILD_PROG, GO_BUILD_LINE),
}


# @scenario SC-debug-03
@pytest.mark.parametrize("adapter", ["lldb-dap", "gdb-dap", "dlv"])
def test_an_edit_made_while_an_adapter_builds_is_told_at_the_first_step(tmp_path,
                                                                        adapter):
    """The adapter's build reads the source as saved when the session starts,
    so a letter typed while the compiler runs is a change of the built text.
    The compiler is held by a pipe the row opens after the edit."""
    case = DAP_CASES[adapter]
    _need(*case["need"])
    compiler, program, stop_line = ADAPTER_BUILDS[adapter]
    real = shutil.which(compiler)
    if case["lang"] == "go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gate = tmp_path / "go.gate"
    os.mkfifo(str(gate))
    held = bindir / compiler
    held.write_text('#!/bin/sh\nread _go < "%s"\n'
                    'exec "%s" "$@"\n' % (gate, real))
    held.chmod(0o755)
    env = dict(case["env"])
    env["PATH"] = str(bindir) + ":" + os.environ.get("PATH", "")
    with WpeSession(str(tmp_path), program, filename=case["file"], wait=2.0,
                    env_extra=env) as w:
        _go_to_line(w, stop_line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: (_children(w, case["child"])
                                     or _children(w, compiler)
                                     or _children(w, "sh")),
                         case["start_s"]), \
            "the build should start (its compiler held at the gate):\n%s" \
            % _screen(w)
        _source_window_on_top(w)
        w.key("z", delay=0.3)                 # an edit while the adapter builds
        with open(str(gate), "w") as opened:  # the stand-in is reading: this lets it go
            opened.write("go\ngo\ngo\n")
            opened.flush()
            assert _wait_for(w, lambda: _mark_line(w) == stop_line,
                             case["start_s"]), _screen(w)
        w.key(F8, delay=0.3)
        assert _status_row_says(w, CHANGED_SINCE_BUILT, STEP_TIMEOUT_S), \
            "an edit made during the build should be told:\n%s" % _screen(w)


# @scenario SC-debug-05
def test_ctrl_g_u_runs_to_the_cursor_line(tmp_path):
    """Ctrl-G U (Goto cursor) runs to the line under the cursor; the printf
    on the way has run, so its output is in Messages."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _move_down(w, C_AFTER_PRINT_LINE - C_BREAK_LINE)
        w.key(CTRL_G, "u", delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == C_AFTER_PRINT_LINE,
                         STEP_TIMEOUT_S), \
            "Ctrl-G U should stop on the cursor line %d:\n%s" \
            % (C_AFTER_PRINT_LINE, _screen(w))
        assert _wait_for(w, lambda: "OUTMARK 9" in _screen(w), STEP_TIMEOUT_S), \
            "the printf that ran should show in Messages:\n%s" % _screen(w)


# @scenario SC-debug-08
def test_breakpoint_survives_a_debugger_restart(tmp_path):
    """After the program ran to its end and the debugger stopped, the red
    breakpoint mark is still there and the next Ctrl-G R stops on it again."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "running to the end should stop gdb:\n%s" % _screen(w)
        assert C_BREAK_LINE in _breakpoint_lines(w), \
            "the breakpoint mark should survive the session:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE,
                         START_TIMEOUT_S), \
            "the restarted session should stop on the same breakpoint:\n%s" \
            % _screen(w)


def _watch_value(w, name):
    pat = re.compile(r"(?:^|\s)%s: (-?\d+)" % re.escape(name))
    for row in w.display(drain=0):
        m = pat.search(row[1:])         # past the window's left border
        if m:
            return int(m.group(1))
    return None


# @scenario SC-debug-10
def test_watch_shows_its_value_and_refreshes_at_the_next_stop(tmp_path):
    """Ctrl-G W x opens the Watches window with x's value; after the
    assignment runs (F8) the window shows the new value."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("x", delay=0.1)
        w.key("\r", delay=0.5)
        assert _wait_for(w, lambda: _watch_value(w, "x") is not None,
                         STEP_TIMEOUT_S), \
            "the Watches window should show x:\n%s" % _screen(w)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _watch_value(w, "x") == 3, STEP_TIMEOUT_S), \
            "after int x = 3 ran, the watch should read 3:\n%s" % _screen(w)


# @scenario SC-debug-14
def test_the_end_of_the_program_is_said_on_the_status_row_with_the_watches_open(tmp_path):
    """With the Watches window on top of Messages the end of the program is
    written in Messages, out of sight: the status row says it too, so the user
    knows the session is over."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("x", delay=0.1)
        w.key("\r", delay=0.5)
        assert _wait_for(w, lambda: _watch_value(w, "x") is not None,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "Program exited" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the end should be said on the bottom row:\n%s" % _screen(w)


LOOP_C = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int add(int a, int b) {\n"
    "  int s = a + b;\n"
    "  return s;\n"
    "}\n"
    "int main(void) {\n"
    "  int x = 3;\n"
    "  int i;\n"
    "  for (i = 0; i < 100; i++) {\n"
    "    x = add(x, i);\n"
    "    usleep(100000);\n"
    "  }\n"
    "  printf(\"x=%d\\n\", x);\n"
    "  return 0;\n"
    "}\n"
)
LOOP_C_LINE = 11


# @scenario SC-debug-02
def test_one_window_is_drawn_active_when_a_letter_is_typed_for_the_running_program(tmp_path):
    """The program runs, resumed from a stop, and the user types a letter for
    it in Messages: the program's echo comes up there, and only Messages,
    where the keys go, is drawn as the active window."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), LOOP_C, filename="p.c", wait=1.5) as w:
        _go_to_line(w, LOOP_C_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == LOOP_C_LINE, START_TIMEOUT_S), \
            _screen(w)
        w.key(CTRL_G, "m", delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "Pause" in _bottom_bar(w), STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "p", delay=0.4)
        w.key("K", delay=0.6)
        assert _wait_for(w, lambda: "K" in "\n".join(w.display()[-9:]), STEP_TIMEOUT_S), \
            _screen(w)
        drawn = sum(1 for row in w.display() if window_buttons_on(row))
        assert drawn == 1, "%d windows drawn as active:\n%s" % (drawn, _screen(w))


# @scenario SC-debug-11
def test_program_output_goes_to_messages_and_the_user_screen(tmp_path):
    """The program's printf lands in Messages, not in the source window, and
    Alt-F5 shows it on the User Screen; a key returns to the editor."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        for line in (C_NEXT_LINE, C_NEXT_LINE + 1, C_AFTER_PRINT_LINE):
            assert _step(w, F8, line), \
                "F8 should reach line %d:\n%s" % (line, _screen(w))
        assert _wait_for(w, lambda: "OUTMARK 9" in _screen(w), STEP_TIMEOUT_S), \
            "printf output should be in Messages:\n%s" % _screen(w)
        source = [w.display(drain=0)[y] for y in _source_rows(w)]
        assert not any("OUTMARK 9" in row for row in source), \
            "program output must not be written into the source window"
        w.key(ALT_F5, delay=1.0)
        assert _wait_for(w, lambda: "OUTMARK 9" in _screen(w), STEP_TIMEOUT_S), \
            "Alt-F5 should show the program's output:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert "Debug" in w.display(drain=0)[0], "a key should return to the editor"


# A program that prints a line every tenth of a second until the row ends:
# one ticker line (tests/program_gate.py) instead of a loop on a usleep of its
# own, so the printing stops with the row and not at a rate the row races.
C_PRINTER_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int i = 0;\n"
    "  setvbuf(stdout, NULL, _IONBF, 0);\n"
    + program_gate.MARKER + "\n"
    "  return 0;\n"
    "}\n"
)
C_PRINTER_BREAK_LINE = 5
C_PRINTER_BODY = 'printf("PRINTER%06d\\n", i)'
C_PRINTER_OUTPUT = re.compile(r"PRINTER\d{6}")   # never in the source
USER_SCREEN_PROMPT = "press any key to return"
USER_SCREEN_OPEN_S = 3


# @scenario SC-debug-11
def test_user_screen_opens_while_the_program_prints_all_the_time(tmp_path):
    """Alt-F5 while the program prints without a pause shows what it has
    printed so far, and a key returns to the editor.  The User Screen does
    not wait for the program to go quiet, which this one never does: the row
    leaves the ticker's gate closed, so the program prints until it ends."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(C_PRINTER_PROG,
                          gate.ticker_line("c", C_PRINTER_BODY,
                                           C_PRINTER_BODY))
    with WpeSession(str(tmp_path), prog, filename="p.c",
                    wait=1.5) as w:
        _move_down(w, C_PRINTER_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == C_PRINTER_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        w.key(ALT_F5, delay=0.2)
        assert _wait_for(w, lambda: USER_SCREEN_PROMPT in _screen(w),
                         USER_SCREEN_OPEN_S), \
            "Alt-F5 should open the User Screen while the program " \
            "prints:\n%s" % _screen(w)
        assert C_PRINTER_OUTPUT.search(_screen(w)), \
            "the User Screen should show what the program printed:\n%s" \
            % _screen(w)
        w.key("\r", delay=0.2)
        assert _wait_for(w, lambda: USER_SCREEN_PROMPT not in _screen(w),
                         USER_SCREEN_OPEN_S), \
            "a key should return to the editor:\n%s" % _screen(w)


# @scenario SC-debug-13
def test_continue_to_the_end_stops_the_debugger_and_frees_the_editor(tmp_path):
    """Ctrl-G R from a stop runs to the end: Messages says the program exited,
    the mark goes, gdb is gone, and typing edits the source again."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: "Program exited" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Messages should say the program exited:\n%s" % _screen(w)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "gdb should be gone after the program ended"
        assert _mark_line(w) is None, \
            "the current-line mark should go:\n%s" % _screen(w)
        w.key("Q", delay=0.3)
        w.save()
        assert "Q  int x = 3;" in w.text(), \
            "typing after the session should edit the source"


def _gdb_dies_under_f8(w):
    """gdb is killed and F8 typed while the editor is stopped, so it meets
    both at once.  An editor that runs notices the death by itself, ends the
    session, and an F8 that comes later starts a new one."""
    pids = _children(w, "gdb")
    assert len(pids) == 1, "expected one gdb child, saw %s" % pids
    os.kill(w.proc.pid, signal.SIGSTOP)
    try:
        os.kill(pids[0], signal.SIGKILL)
        os.write(w.master_fd, F8.encode())
    finally:
        os.kill(w.proc.pid, signal.SIGCONT)
    w._drain(0.5)


# @scenario SC-debug-15
def test_a_debugger_killed_at_a_stop_ends_the_session_without_a_key(tmp_path):
    """gdb killed while he reads his source: the mark goes, the status row
    and Messages say how gdb ended, and no other gdb is started."""
    _need("gcc", "gdb")
    said = "gdb ended unexpectedly (exit status %d)" % (128 + signal.SIGKILL)
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        os.kill(_children(w, "gdb")[0], signal.SIGKILL)
        assert _wait_for(w, lambda: _mark_line(w) is None, STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: said in w.display(drain=0)[-1], STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: any(said in row for row in _messages_lines(w)), STEP_TIMEOUT_S), _screen(w)
        assert not _children(w, "gdb"), "a new gdb was started"


# @scenario SC-debug-15
def test_a_killed_debugger_leaves_the_editor_idle_and_usable(tmp_path):
    """gdb killed while stopped, just as he presses F8: the session ends, the
    editor does not spin, and typing edits the source."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _gdb_dies_under_f8(w)
        assert _wait_for(w, lambda: _mark_line(w) is None, STEP_TIMEOUT_S), \
            "the session should end once gdb is gone:\n%s" % _screen(w)
        before = _cpu_ticks(w.proc.pid)
        w._drain(1.0)
        after = _cpu_ticks(w.proc.pid)
        if before is not None and after is not None:
            assert after - before < IDLE_CPU_TICKS * WAIT_SCALE, \
                "the editor should be idle, used %d ticks in 1s" % (after - before)
        w.key("Q", delay=0.3)
        w.save()
        assert "Q  int x = 3;" in w.text(), "the editor should take keys again"


# @scenario SC-debug-18
def test_debug_quit_while_stopped_ends_the_session_cleanly(tmp_path):
    """Esc while stopped leaves the session alone (as in Turbo C, where Esc is
    not Program reset); Debug > Quit ends it, gdb is gone, the mark goes."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(ESC, delay=0.6)
        assert _mark_line(w) == C_BREAK_LINE and _children(w, "gdb"), \
            "Esc alone should not end the session:\n%s" % _screen(w)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Debug > Quit should end gdb"
        assert "End of Debugging" in _screen(w)
        assert _mark_line(w) is None, \
            "the current-line mark should go:\n%s" % _screen(w)


# @scenario SC-debug-25
def test_a_debugger_not_installed_is_named_and_nothing_hangs(tmp_path):
    """Debug > Options set to Sdb, which is not installed: Ctrl-G R says
    which debugger is missing, and the editor takes keys again."""
    _need("gcc")
    require_absent("sdb")
    with _c_session(tmp_path) as w:
        w.key(CTRL_G, "o", delay=0.6)
        w.key(DOWN, delay=0.3)          # focus moves to Sdb
        w.key(" ", delay=0.3)           # select it
        w.key("\033o", delay=0.5)       # Ok
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "'sdb' not in Path" in _screen(w),
                         START_TIMEOUT_S), \
            "the missing debugger should be named:\n%s" % _screen(w)
        w.key("\r", delay=0.5)
        w.key("Q", delay=0.3)
        w.save()
        assert "Q  int x = 3;" in w.text(), "the editor should take keys again"
        assert not _children(w, "sdb")


ALT_1 = "\0331"            # window 1, the source
SILENT_DEBUGGER_LOG = "debugger-stdin.log"
LONG_START_TIMEOUT_S = 600   # far past any test: only Esc may end the start
# Long enough to see the waiting line first, also on a slow machine.
SHORT_START_BASE_S = 4    # unscaled: _drain scales the wait that rides on it
# The seconds the editor is told (what its messages say), stretched by the owner.
SHORT_START_TIMEOUT_S = int(gui_owner.product_duration(
    "XWPE_DEBUG_START_TIMEOUT", SHORT_START_BASE_S))


def _silent_gdb_env(tmp_path, timeout_s):
    """A `gdb` first on PATH that reads its input into a log and never
    writes, so the start never gets an answer; plus the start deadline."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    fake = bindir / gdb_program()
    fake.write_text("#!/bin/sh\nexec cat > %s\n"
                    % (tmp_path / SILENT_DEBUGGER_LOG))
    fake.chmod(0o755)
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
            **gui_owner.product_env("XWPE_DEBUG_START_TIMEOUT", timeout_s)}


def _start_silent_session(w):
    """Breakpoint, Ctrl-G R, and wait for the waiting line; return the PID
    of the silent debugger (its program is `cat`)."""
    _move_down(w, C_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: "starting %s" % gdb_program() in _screen(w), START_TIMEOUT_S), \
        "a waiting line should say the debugger is starting:\n%s" % _screen(w)
    # The script becomes `cat` only once its shell has run the exec.
    assert _wait_for(w, lambda: _children(w, "cat"), STEP_TIMEOUT_S), \
        "the silent debugger never became a cat:\n%s" % _screen(w)
    pids = _children(w, "cat")
    assert len(pids) == 1, "expected one silent debugger, saw %s" % pids
    return pids[0]


def _process_gone(pid):
    """True once `pid` is no longer in the process table (a zombie that was
    not reaped is still listed)."""
    return procinfo.run_state(pid) == procinfo.GONE


# @scenario SC-debug-17
def test_esc_ends_a_debugger_that_never_answers(tmp_path):
    """A debugger that never answers does not hold the editor: the waiting
    line counts, the editor is idle and takes keys, a debugger key is
    refused on the status line, Esc ends the debugger and Messages says the
    start was cancelled; no key reached the debugger."""
    _need("gcc")
    env = _silent_gdb_env(tmp_path, LONG_START_TIMEOUT_S)
    with _c_session(tmp_path, env_extra=env) as w:
        pid = _start_silent_session(w)
        assert _wait_for(w, lambda: re.search(r"starting %s \.\.\. [1-9]\d*s" % gdb_program(),
                                              _screen(w)), STEP_TIMEOUT_S), \
            "the waiting line should count the seconds:\n%s" % _screen(w)
        before = _cpu_ticks(w.proc.pid)
        w._drain(1.0)
        after = _cpu_ticks(w.proc.pid)
        if before is not None and after is not None:
            assert after - before < IDLE_CPU_TICKS * WAIT_SCALE, \
                "the editor should be idle while it waits, used %d ticks in 1s" \
                % (after - before)
        w.key(F8, delay=0.5)
        assert "debugger is starting" in w.display(drain=0)[-1], \
            "F8 during the start should be refused on the status line:\n%s" \
            % _screen(w)
        w.key(ALT_1, delay=0.4)         # Messages is on top: back to p.c
        w.key("Q", delay=0.3)
        w.key(ESC, delay=0.5)
        assert _wait_for(w, lambda: "gdb start cancelled" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Esc should end the start and say so:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "the silent debugger (pid %d) should be gone" % pid
        w.save()
        assert "Q  int x = 3;" in w.text(), \
            "a key typed during the start should edit the source"
        assert (tmp_path / SILENT_DEBUGGER_LOG).read_text() == "", \
            "no key may be written to a debugger that has not answered"


# Debug > Quit's two entries, the Ctrl-G letter and the function key that
# asks, both end a start that waits as Esc does.
SETTLE_AFTER_QUIT_S = 3     # the line it used to add came one or two seconds later
QUIT_DURING_START = [("ctrl-g-q", (CTRL_G, "q")), ("ctrl-f2", ("\x1b[1;5Q",))]


# @scenario SC-debug-17
@pytest.mark.parametrize("keys", [k for _, k in QUIT_DURING_START],
                         ids=[n for n, _ in QUIT_DURING_START])
def test_quit_during_the_start_says_the_start_was_cancelled(tmp_path, keys):
    """Quit while gdb has not answered ends the start as Esc does: Messages
    says "gdb start cancelled", never that gdb stopped answering, and the
    debugger is gone."""
    _need("gcc")
    env = _silent_gdb_env(tmp_path, LONG_START_TIMEOUT_S)
    with _c_session(tmp_path, env_extra=env) as w:
        pid = _start_silent_session(w)
        w.key(ALT_1, delay=0.4)         # Messages is on top: back to p.c
        w.key(*keys, delay=0.5)
        assert _wait_for(w, lambda: "gdb start cancelled" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Quit should end the start and say it was cancelled:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "the silent debugger (pid %d) should be gone" % pid
        w._drain(SETTLE_AFTER_QUIT_S)
        # with the cancel: we_debug.c e_d_start_cancel
        assert "stopped answering" not in _screen(w), \
            "the user ended the start, gdb did not stop:\n%s" % _screen(w)


# @scenario SC-debug-17
def test_a_debugger_that_never_answers_ends_at_the_deadline(tmp_path):
    """Left alone, a start that gets no answer ends at the deadline with a
    line that names the debugger and the time; the editor takes keys."""
    _need("gcc")
    env = _silent_gdb_env(tmp_path, SHORT_START_BASE_S)
    with _c_session(tmp_path, env_extra=env) as w:
        pid = _start_silent_session(w)
        expected = "gdb did not answer within %d s" % SHORT_START_TIMEOUT_S
        assert _wait_for(w, lambda: expected in _screen(w), STEP_TIMEOUT_S), \
            "the start should end at the deadline:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "the silent debugger (pid %d) should be gone" % pid
        w.key("Q", delay=0.3)
        w.save()
        assert "Q  int x = 3;" in w.text(), "the editor should take keys again"


# A debug adapter that never answers, on each transport a fake can stand in
# for: Rust's gdb speaks DAP on its stdin/stdout (the editor writes the
# initialize request and waits for the answer), Go's dlv is told a port and
# must dial back in (the editor waits for the connection).  Each fake is the
# adapter's name first on PATH, running `cat` into a log and never writing.
DAP_RUST_PROG = (
    "fn main() {\n"
    "    let x = 3;\n"
    "    println!(\"{}\", x);\n"
    "}\n"
)
DAP_GO_PROG = (
    "package main\n"
    "\n"
    "func main() {\n"
    "    x := 3\n"
    "    _ = x\n"
    "}\n"
)
# Rust is compiled by the editor before gdb starts: a stand-in rustc writes
# the binary the -o option names, so no toolchain is needed.
FAKE_RUSTC = (
    "#!/bin/sh\n"
    "while [ $# -gt 0 ]; do\n"
    "  if [ \"$1\" = -o ]; then : > \"$2\"; fi\n"
    "  shift\n"
    "done\n"
)
# "line" is where the cursor goes before Run, "typed" that line after a Q.
SILENT_ADAPTERS = {
    "stdio": {"adapter": gdb_program(), "file": "main.rs", "prog": DAP_RUST_PROG,
              "line": 2, "typed": "Q    let x = 3;"},
    "reverse-tcp": {"adapter": "dlv", "file": "main.go", "prog": DAP_GO_PROG,
                    "line": 4, "typed": "Q    x := 3"},
}


def _write_script(path, text):
    path.write_text(text)
    path.chmod(0o755)


def _silent_adapter_env(tmp_path, adapter, timeout_s):
    """The adapter's name first on PATH as a program that reads its input
    into a log and never writes, a stand-in rustc, and the start deadline.
    The adapter's own output stays open on descriptor 3, so the editor sees
    an adapter that is silent, not one that has hung up.  The second exec
    redirects descriptor 3 again because NetBSD's sh closes it on exec."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    _write_script(bindir / adapter, "#!/bin/sh\nexec 3>&1\nexec cat 3>&3 > %s\n"
                  % (tmp_path / SILENT_DEBUGGER_LOG))
    _write_script(bindir / "rustc", FAKE_RUSTC)
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
            **gui_owner.product_env("XWPE_DEBUG_START_TIMEOUT", timeout_s)}


def _dap_session(tmp_path, transport, timeout_s):
    spec = SILENT_ADAPTERS[transport]
    env = _silent_adapter_env(tmp_path, spec["adapter"], timeout_s)
    return WpeSession(str(tmp_path), spec["prog"], filename=spec["file"],
                      wait=1.5, env_extra=env)


def _start_silent_adapter(w, transport):
    """Ctrl-G R on the source, and wait for the waiting line; return the PID
    of the silent adapter (its program is `cat`)."""
    adapter = SILENT_ADAPTERS[transport]["adapter"]
    _move_down(w, SILENT_ADAPTERS[transport]["line"] - 1)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: "starting %s" % adapter in _screen(w),
                     START_TIMEOUT_S), \
        "a waiting line should say the adapter is starting:\n%s" % _screen(w)
    assert _wait_for(w, lambda: _children(w, "cat"), STEP_TIMEOUT_S), \
        "the silent adapter never became a cat:\n%s" % _screen(w)
    pids = _children(w, "cat")
    assert len(pids) == 1, "expected one silent adapter, saw %s" % pids
    return pids[0]


def _adapter_log(tmp_path):
    return (tmp_path / SILENT_DEBUGGER_LOG).read_text()


# @scenario SC-debug-17
@pytest.mark.parametrize("transport", sorted(SILENT_ADAPTERS))
def test_esc_ends_a_debug_adapter_that_never_answers(tmp_path, transport):
    """A debug adapter that never answers does not hold the editor: the
    waiting line counts, the editor takes keys, a debugger key is refused on
    the status line, Esc ends the adapter and Messages says the start was
    cancelled; nothing past the initialize request reached the adapter."""
    adapter = SILENT_ADAPTERS[transport]["adapter"]
    with _dap_session(tmp_path, transport, LONG_START_TIMEOUT_S) as w:
        pid = _start_silent_adapter(w, transport)
        assert _wait_for(w, lambda: re.search(r"starting %s \.\.\. [1-9]\d*s"
                                              % adapter, _screen(w)),
                         STEP_TIMEOUT_S), \
            "the waiting line should count the seconds:\n%s" % _screen(w)
        w.key(F8, delay=0.5)
        assert "debugger is starting" in w.display(drain=0)[-1], \
            "F8 during the start should be refused on the status line:\n%s" \
            % _screen(w)
        w.key(ALT_1, delay=0.4)         # back to the source window
        w.key("Q", delay=0.3)
        w.key(ESC, delay=0.5)
        assert _wait_for(w, lambda: "%s start cancelled" % adapter
                         in _screen(w), STEP_TIMEOUT_S), \
            "Esc should end the start and say so:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "the silent adapter (pid %d) should be gone" % pid
        w.save()
        assert SILENT_ADAPTERS[transport]["typed"] in w.text(), \
            "a key typed during the start should edit the source"
        assert '"launch"' not in _adapter_log(tmp_path), \
            "nothing past initialize may be sent to an adapter that has " \
            "not answered"


# @scenario SC-debug-17
@pytest.mark.parametrize("transport", sorted(SILENT_ADAPTERS))
def test_a_debug_adapter_that_never_answers_ends_at_the_deadline(tmp_path,
                                                                 transport):
    """Left alone, an adapter start that gets no answer ends at the deadline
    with a line that names the adapter and the time; the editor takes keys."""
    adapter = SILENT_ADAPTERS[transport]["adapter"]
    with _dap_session(tmp_path, transport, SHORT_START_BASE_S) as w:
        pid = _start_silent_adapter(w, transport)
        expected = "%s did not answer within %d s" % (adapter,
                                                      SHORT_START_TIMEOUT_S)
        assert _wait_for(w, lambda: expected in _screen(w), STEP_TIMEOUT_S), \
            "the start should end at the deadline:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "the silent adapter (pid %d) should be gone" % pid
        w.key(ALT_1, delay=0.4)
        w.key("Q", delay=0.3)
        w.save()
        assert SILENT_ADAPTERS[transport]["typed"] in w.text(), \
            "the editor should take keys again"


# A dlv stand-in that dials back in and answers initialize, then either says
# nothing more ("silent", a long build) or refuses the launch the way dlv
# does when the package does not build ("fail").  It writes its PID to a file
# so the test can check that exact process.
FAKE_DLV = r'''#!%(python)s -I
import json, os, socket, sys
MODE = %(mode)r
BUILD_ERROR = %(error)r
with open(%(pidfile)r, "w") as f:
    f.write(str(os.getpid()))
addr = [a for a in sys.argv if a.startswith("--client-addr=")][0]
host, port = addr.split("=", 1)[1].rsplit(":", 1)
conn = socket.create_connection((host, int(port)))
pending = b""

def read_message():
    global pending
    while True:
        if b"\r\n\r\n" in pending:
            head, rest = pending.split(b"\r\n\r\n", 1)
            size = int(head.split(b":")[1])
            if len(rest) >= size:
                pending = rest[size:]
                return json.loads(rest[:size])
        chunk = conn.recv(4096)
        if not chunk:
            return None
        pending += chunk

def answer(request, success, **extra):
    body = dict(seq=0, type="response", request_seq=request["seq"],
                command=request["command"], success=success, **extra)
    data = json.dumps(body).encode()
    conn.sendall(b"Content-Length: %%d\r\n\r\n" %% len(data) + data)

def say(text):
    body = dict(seq=0, type="event", event="output", body=dict(category="stderr", output=text))
    data = json.dumps(body).encode()
    conn.sendall(b"Content-Length: %%d\r\n\r\n" %% len(data) + data)

while True:
    request = read_message()
    if request is None:
        break
    if request.get("command") == "initialize":
        answer(request, True, body={})
    elif request.get("command") == "launch" and MODE == "fail":
        answer(request, False, message="Failed to launch",
               body={"error": {"id": 3000, "format": BUILD_ERROR}})
    elif request.get("command") == "launch" and MODE in ("refuse", "refuse-big", "refuse-line"):
        say("warning: symbols are old\n")
        if MODE == "refuse-big":
            say("FIRSTLINE\n" + "z" * 9000 + "\nLASTLINE\n")
        if MODE == "refuse-line":
            say("q" * 9000 + "\n")
        answer(request, False, message="Failed to launch",
               body={"error": {"id": 3000, "format": "Cannot run the program: permission denied"
                               " Check the debug console for details."}})
'''
DLV_BUILD_ERROR = "main.go:4:5: undefined: nosuchname"
DLV_PIDFILE = "dlv.pid"


def _answering_dlv_env(tmp_path, mode, timeout_s):
    bindir = tmp_path / "bin"
    bindir.mkdir()
    _write_script(bindir / "dlv", FAKE_DLV % {
        "python": sys.executable, "mode": mode, "error": DLV_BUILD_ERROR,
        "pidfile": str(tmp_path / DLV_PIDFILE)})
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
            "XWPE_UI_TRACE": str(tmp_path / BOX_TRACE_NAME),
            **gui_owner.product_env("XWPE_DEBUG_START_TIMEOUT", timeout_s)}


BOX_TRACE_NAME = "ui.trace"


def _box_takes_enter(w, tmp_path):
    """Press Enter on the box that is up once the editor says its second of
    silence is over (it takes no key before), never after a pause of the row's."""
    trace = tmp_path / BOX_TRACE_NAME
    assert wait_trace(w, str(trace), NOTICE_QUIET_LINE, START_TIMEOUT_S), ui_trace_tail(trace)
    w.key("\r", delay=0.6)


def _answering_dlv_session(tmp_path, mode, timeout_s):
    env = _answering_dlv_env(tmp_path, mode, timeout_s)
    return WpeSession(str(tmp_path), DAP_GO_PROG, filename="main.go",
                      wait=1.5, env_extra=env)


def _run_go(w):
    _move_down(w, SILENT_ADAPTERS["reverse-tcp"]["line"] - 1)
    w.key(CTRL_G, "r", delay=1.0)


def _dlv_pid(w, tmp_path):
    pidfile = tmp_path / DLV_PIDFILE
    assert _wait_for(w, pidfile.exists, STEP_TIMEOUT_S), \
        "the dlv stand-in never ran:\n%s" % _screen(w)
    assert _wait_for(w, lambda: pidfile.read_text().strip() != "", STEP_TIMEOUT_S), \
        "the dlv stand-in wrote no pid:\n%s" % _screen(w)
    return int(pidfile.read_text())


def _type_in_source(w):
    w.key(ALT_1, delay=0.4)
    w.key("Q", delay=0.3)
    w.save()
    assert SILENT_ADAPTERS["reverse-tcp"]["typed"] in w.text(), \
        "the editor should take keys"


# @scenario SC-debug-17
def test_dlv_that_answered_is_not_ended_at_the_deadline(tmp_path):
    """Once dlv has answered initialize it is alive: a long build runs past
    the start deadline, the waiting line says it is building, and Esc still
    ends it."""
    with _answering_dlv_session(tmp_path, "silent",
                                SHORT_START_BASE_S) as w:
        _run_go(w)
        assert _wait_for(w, lambda: "dlv building" in _screen(w),
                         START_TIMEOUT_S), \
            "the waiting line should say dlv is building:\n%s" % _screen(w)
        pid = _dlv_pid(w, tmp_path)
        w._drain(SHORT_START_BASE_S + 2)
        assert "did not answer" not in _screen(w), \
            "a dlv that answered must not be ended at the deadline:\n%s" \
            % _screen(w)
        assert "dlv building" in _screen(w), \
            "the waiting line should still say dlv is building:\n%s" \
            % _screen(w)
        assert not _process_gone(pid), "dlv (pid %d) should still run" % pid
        w.key(ALT_1, delay=0.4)
        w.key(ESC, delay=0.5)
        # The driver's wait and not _wait_for: here Esc ends the build, and
        # the build's own end must not be waited for.
        assert wait_until(w, lambda: "dlv start cancelled" in _screen(w),
                          STEP_TIMEOUT_S), \
            "Esc should end the build and say so:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "dlv (pid %d) should be gone" % pid
        _type_in_source(w)


# @scenario SC-debug-17
def test_a_failed_dlv_launch_is_reported_and_ended(tmp_path):
    """dlv refusing the launch (the package does not build) ends the start:
    its error is shown in Messages, dlv is ended, and the editor takes keys."""
    with _answering_dlv_session(tmp_path, "fail", LONG_START_TIMEOUT_S) as w:
        _run_go(w)
        pid = _dlv_pid(w, tmp_path)
        assert _wait_for(w, lambda: DLV_BUILD_ERROR in _screen(w),
                         START_TIMEOUT_S), \
            "the build error should be shown in Messages:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "dlv (pid %d) should be gone" % pid
        _box_takes_enter(w, tmp_path)           # the box that says what was refused
        _type_in_source(w)


REFUSAL = "Cannot run the program: permission denied"


# @scenario SC-debug-17
def test_a_refusal_that_is_not_a_build_keeps_the_warning_before_it_and_boxes_its_words(tmp_path):
    """The adapter says a warning on stderr and then refuses the launch for a
    reason that is no build: Messages has both, the refusal last, without the
    sentence about the adapter's console, and the box gives the reason, not a
    word about a build."""
    with _answering_dlv_session(tmp_path, "refuse", LONG_START_TIMEOUT_S) as w:
        _run_go(w)
        assert _wait_for(w, lambda: REFUSAL in _screen(w), START_TIMEOUT_S), _screen(w)
        screen = _screen(w)
        assert "warning: symbols are old" in screen, screen
        assert "debug console" not in screen, screen
        assert "was not built" not in screen, screen
        assert screen.index("symbols are old") < screen.rindex(REFUSAL), screen


# @scenario SC-debug-17
def test_a_long_word_of_the_adapter_is_kept_from_its_end_with_a_mark(tmp_path):
    """More than 8 KB on stderr before the refusal: the end is kept, a line
    says that bytes were left out, and the reason stays last."""
    with _answering_dlv_session(tmp_path, "refuse-big", LONG_START_TIMEOUT_S) as w:
        _run_go(w)
        assert _wait_for(w, lambda: REFUSAL in _screen(w), START_TIMEOUT_S), _screen(w)
        _box_takes_enter(w, tmp_path)
        from wpe_driver import read_pane
        pane = "\n".join(r.rstrip() for r in read_pane(w, name="Messages"))
        assert "bytes of the adapter's words" in pane, pane[-600:]
        assert "LASTLINE" in pane and "FIRSTLINE" not in pane, pane[-600:]
        assert pane.rstrip().endswith(REFUSAL), pane[-300:]


# @scenario SC-debug-17
def test_one_long_line_of_the_adapter_is_cut_at_the_byte_not_dropped(tmp_path):
    """One line of more than 8 KB that ends in a line break, before the
    refusal: the end of it is kept (it used to be dropped whole, leaving only
    the mark), and the reason is still last."""
    with _answering_dlv_session(tmp_path, "refuse-line", LONG_START_TIMEOUT_S) as w:
        _run_go(w)
        assert _wait_for(w, lambda: REFUSAL in _screen(w), START_TIMEOUT_S), _screen(w)
        _box_takes_enter(w, tmp_path)
        from wpe_driver import read_pane
        pane = "\n".join(r.rstrip() for r in read_pane(w, name="Messages"))
        assert "qqqq" in pane, pane[-600:]
        assert pane.rstrip().endswith(REFUSAL), pane[-300:]


# @scenario SC-debug-29
def test_a_session_runs_and_steps_on_an_80x24_screen(tmp_path):
    """The whole Ctrl-G R / F8 cycle works on the smallest supported screen."""
    _need("gcc", "gdb")
    with _c_session(tmp_path, cols=80, rows=24) as w:
        _start_c_session(w)
        assert _step(w, F8, C_NEXT_LINE), \
            "F8 should move the mark on 80x24:\n%s" % _screen(w)


def _start_py_session(w):
    """Breakpoint on PY_BREAK_LINE, Ctrl-G R; the Python file switches the
    backend to pdb and says so on the status row, with nothing to dismiss."""
    _move_down(w, PY_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _status_row_says(w, "switching to pdb", STEP_TIMEOUT_S)
    assert _wait_for(w, lambda: _children(w, "python3"), START_TIMEOUT_S), \
        "pdb should be running:\n%s\n%s" % (_screen(w), w.process_report())


# @scenario SC-debug-19
def test_pdb_f8_steps_over_and_f7_steps_into(tmp_path):
    """The same keys on a Python file: F8 moves the mark to the next line,
    F7 on a call stops in the called function."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5) as w:
        _start_py_session(w)
        w._drain(2.0)
        assert _step(w, F8, PY_NEXT_LINE), \
            "F8 should move the mark to line %d:\n%s" % (PY_NEXT_LINE, _screen(w))
        assert _step(w, F7, PY_CALLEE_LINE), \
            "F7 should stop in sq() on line %d:\n%s" % (PY_CALLEE_LINE, _screen(w))


# @scenario SC-debug-30
def test_pdb_first_stop_on_the_breakpoint_is_marked(tmp_path):
    """Ctrl-G R on a Python file stops on the breakpoint with the line
    marked at once, as every later step is, without a key being pressed."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5) as w:
        _start_py_session(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "the first stop (line %d) should carry the current-line mark; " \
            "mark is on %s:\n%s" % (PY_BREAK_LINE, _mark_line(w), _screen(w))


# Full path lengths of the source under test: past the 128 bytes the debugger
# start used to keep, past the 256-byte lines it used to read, and close to
# PATH_MAX (4096 on Linux) with every directory name well under NAME_MAX.
LONG_PATH_BYTES = [200, 400, 4000]
# jdb is checked at the two shorter lengths only: it names classes, not paths.
JDB_LONG_PATH_BYTES = [200, 400]


DEEP_NAME_SLACK = 45    # the longest a path may overshoot `total`


PDB_CACHE_SLACK = 48    # py_compile writes __pycache__/p.cpython-3NN.pyc.<temp>
                        # beside the source: about 46 bytes more than p.py

def _capped_path_bytes(tmp_path, total, extra=0):
    """`total`, or the longest path the platform allows (PATH_MAX is 1024 on
    BSD, 4096 on Linux) if that is shorter, so the row tests a path at the
    limit and not past it.  `extra` keeps that many bytes free for files the
    tool writes beside the source."""
    limit = procinfo.path_max(tmp_path)
    return min(total, limit - DEEP_NAME_SLACK - 1 - extra)


def _deep_name(tmp_path, leaf, total, extra=0):
    """leaf under nested directories (deep_folder.at_least) until the full path
    is `total` bytes; creates the directories and returns the relative name.
    The rows are about a path NEAR `total`, so a test folder that is already
    that long makes the premise unreachable and the row skips by name."""
    total = _capped_path_bytes(tmp_path, total, extra)
    deep_folder.premise_not_past(tmp_path, total)
    deep = deep_folder.at_least(tmp_path, total, leaf=leaf)
    rel = os.path.relpath(os.path.join(deep, leaf), str(tmp_path))
    assert total <= len(os.path.join(str(tmp_path), rel)) < total + DEEP_NAME_SLACK
    return rel


# @scenario SC-debug-30
@pytest.mark.parametrize("total", LONG_PATH_BYTES)
def test_pdb_starts_on_a_source_under_a_very_long_path(tmp_path, total):
    """A Python file in a very deep directory still starts pdb and stops,
    marked, on its breakpoint (the path was cut short before)."""
    _need("python3")
    name = _deep_name(tmp_path, "p.py", total, PDB_CACHE_SLACK)
    with WpeSession(str(tmp_path), PY_PROG, filename=name, wait=1.5) as w:
        _start_py_session(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "pdb should stop on line %d of a long-path file; mark is on " \
            "%s:\n%s" % (PY_BREAK_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-01
@pytest.mark.parametrize("total", LONG_PATH_BYTES)
def test_gdb_starts_on_a_source_under_a_very_long_path(tmp_path, total):
    """A C file in a very deep directory builds, starts gdb and stops,
    marked, on its breakpoint: gdb's stop line carries the whole path."""
    _need("gcc", "gdb")
    name = _deep_name(tmp_path, "p.c", total)
    with WpeSession(str(tmp_path), C_PROG, filename=name, wait=1.5) as w:
        _start_c_session(w)
        assert _children(w, "gdb"), "gdb should be running while stopped"


# @scenario SC-debug-20
@pytest.mark.parametrize("total", JDB_LONG_PATH_BYTES)
def test_jdb_starts_on_a_source_under_a_very_long_path(tmp_path, total):
    """A Java file in a very deep directory starts jdb and stops, marked,
    on its breakpoint.  Coverage only: jdb is given and answers with class
    names, never the file's path, so this passed before the debugger start
    took long paths as well and guards no fix of its own."""
    _need("jdb", "javac")
    name = _deep_name(tmp_path, "P.java", total)
    with WpeSession(str(tmp_path), JAVA_PROG, filename=name, wait=1.5) as w:
        _start_java_session(w)


# A step whose program prints more than the debugger reader's buffer holds
# before pdb's next prompt: a long line and then an ordinary one, or one line
# with no end at all, so that pdb's stop line is glued to the program's
# output.  Line numbers are 1-based lines of the program built from each row.
PY_FLOOD_ROWS = {
    "long-then-ended": "print('x' * 6000, end=''); print('y' * 6000)",
    "one-unended-line": "print('x' * 20000, end='')",
}
PY_FLOOD_BREAK_LINE = 2
PY_FLOOD_NEXT_LINE = 3
PY_FLOOD_LAST_LINE = 4


def _py_flood_prog(flood):
    return ("x = 1\n"
            "%s\n"
            "x = 2\n"
            "print('DONE', x)\n" % flood)


def _start_py_session_on(w, line):
    """Breakpoint on @line, Ctrl-G R, and wait for the marked stop there."""
    _move_down(w, line - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _children(w, "python3"), START_TIMEOUT_S), \
        "pdb should be running:\n%s\n%s" % (_screen(w), w.process_report())
    assert _wait_for(w, lambda: _mark_line(w) == line, STEP_TIMEOUT_S), \
        "pdb should stop on line %d; mark is on %s:\n%s" \
        % (line, _mark_line(w), _screen(w))


# @scenario SC-debug-19
@pytest.mark.parametrize("flood", sorted(PY_FLOOD_ROWS))
def test_pdb_steps_over_a_line_that_prints_more_than_the_reader_holds(
        tmp_path, flood):
    """F8 over a line that prints thousands of bytes (with or without a line
    end before pdb's prompt) moves the mark to the next line, the session
    stays open, and the next F8 still steps."""
    _need("python3")
    prog = _py_flood_prog(PY_FLOOD_ROWS[flood])
    with WpeSession(str(tmp_path), prog, filename="p.py", wait=1.5) as w:
        _start_py_session_on(w, PY_FLOOD_BREAK_LINE)
        assert _step(w, F8, PY_FLOOD_NEXT_LINE), \
            "F8 over the long output should stop on line %d; mark is on " \
            "%s:\n%s" % (PY_FLOOD_NEXT_LINE, _mark_line(w), _screen(w))
        assert _children(w, "python3"), \
            "pdb should still run after the long output:\n%s\n%s" \
            % (_screen(w), w.process_report())
        assert _step(w, F8, PY_FLOOD_LAST_LINE), \
            "the next F8 should stop on line %d:\n%s" \
            % (PY_FLOOD_LAST_LINE, _screen(w))


# A program that makes pdb print a prompt longer than any line the editor
# reads, with no line end before it: the shape of a program that prints a
# long line without a newline just before pdb asks for its next command.
# Every answer pdb gives from line 3 on ends that way.
PY_LONG_PROMPT_PROG = (
    "import gc, pdb\n"
    "[setattr(o, 'prompt', 'x' * 6000 + '(Pdb) ') for o in gc.get_objects()"
    " if isinstance(o, pdb.Pdb)]\n"
    "x = 3\n"
    "y = x * x\n"
    "print('DONE', y)\n"
)
PY_LONG_PROMPT_BREAK_LINE = 4     # y = x * x


# @scenario SC-debug-28
def test_pdb_watch_reads_an_answer_ended_by_a_prompt_after_a_long_line(
        tmp_path):
    """A watch is read even when pdb's prompt comes right after a line longer
    than the reader's buffer, with no line end between them: the Watches
    window shows the value, the editor stays responsive, and F8 refreshes it
    (the reader used to wait for a line end that never came)."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_LONG_PROMPT_PROG, filename="p.py",
                    wait=1.5) as w:
        _start_py_session_on(w, PY_LONG_PROMPT_BREAK_LINE)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: _watch_value(w, "x") == 3,
                         STEP_TIMEOUT_S), \
            "the Watches window should show x: 3:\n%s" % _screen(w)
        _add_watch(w, "y")          # y = x * x has not run yet
        assert _wait_for(w, lambda: _watch_row(w, "y") is not None,
                         STEP_TIMEOUT_S), \
            "the Watches window should show a row for y:\n%s" % _screen(w)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _watch_value(w, "y") == 9,
                         STEP_TIMEOUT_S), \
            "after y = x * x ran, the watch should read 9:\n%s" % _screen(w)
        assert _children(w, "python3"), \
            "pdb should still be running:\n%s" % w.process_report()


def _deep_dir(tmp_path, total):
    """A directory under nested 40-byte directories whose path is at least
    `total` bytes; created, and returned as a string."""
    return deep_folder.at_least(tmp_path, total)


# The error stream line gdb writes when it declines a script that sits next
# to the program: it names the script's whole path, so in a deep directory it
# is longer than the buffer the start reads the error stream into.
GDB_DECLINED_SCRIPT = "p.e-gdb.gdb"
GDB_STDERR_PATH_BYTES = 400


# @scenario SC-debug-01
def test_gdb_start_reads_an_error_line_longer_than_its_buffer(tmp_path):
    """gdb warns on its error stream, naming a 400-byte path, while it
    starts: the session still stops, marked, on the breakpoint (the reader
    wrote one byte past its buffer on such a line; the sanitizer build is
    the one that sees it)."""
    _need("gcc", "gdb")
    deep = _deep_dir(tmp_path, GDB_STDERR_PATH_BYTES)
    with open(os.path.join(deep, GDB_DECLINED_SCRIPT), "w") as script:
        script.write("echo never run\\n\n")
    with WpeSession(deep, C_PROG, filename="p.c", wait=1.5) as w:
        _start_c_session(w)
        assert w.alive(), "the editor died while gdb started"
        assert _children(w, "gdb"), "gdb should be running while stopped"


def _watch_row(w, name):
    """The Watches window's text after "name: ", or None while it shows none."""
    pat = re.compile(r"(?:^|\s)%s: (\S.*)$" % re.escape(name))
    for row in w.display(drain=0):
        m = pat.search(row[1:].rstrip(" x^av"))
        if m:
            return m.group(1)
    return None


def _add_watch(w, expr):
    w.key(CTRL_G, "w", delay=0.8)
    for ch in expr:
        w.key(ch, delay=0.05)
    w.key("\r", delay=0.5)


WINDOW_CLOSED_READ_ONLY_LINE = "Read-only window: the text is unchanged"
RAW_DELETE = "\033[3~"


def _pane_key_did_not_refuse(w):
    """A pane's own key never turns into the read-only edit refusal."""
    assert WINDOW_CLOSED_READ_ONLY_LINE not in _screen(w), _screen(w)


# @scenario SC-window-closed-05
def test_delete_removes_the_selected_watch_without_an_edit_refusal(tmp_path):
    """Del belongs to Watches: it removes the entry instead of editing text."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: _watch_row(w, "x") is not None,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(RAW_DELETE, delay=0.5)
        _pane_key_did_not_refuse(w)
        assert _wait_for(w, lambda: _watch_row(w, "x") is None,
                         STEP_TIMEOUT_S), \
            "Del should remove the watch:\n%s" % _screen(w)


# @scenario SC-window-closed-05
def test_enter_opens_the_watch_edit_dialog_without_an_edit_refusal(tmp_path):
    """Enter in Watches opens the entry's dialog, even though the pane is closed."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: _watch_row(w, "x") is not None,
                         STEP_TIMEOUT_S), _screen(w)
        w.key("\r", delay=0.8)
        _pane_key_did_not_refuse(w)
        assert _wait_for(w, lambda: "Edit Watch" in _screen(w), STEP_TIMEOUT_S), \
            "Enter should open the watch edit dialog:\n%s" % _screen(w)


# @scenario SC-window-closed-05
def test_enter_follows_a_stack_frame_without_an_edit_refusal(tmp_path):
    """Enter on a caller frame follows it rather than inserting a line break."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _stop_in_the_function(w, C_CALLEE_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "k", delay=0.5)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 2, STEP_TIMEOUT_S), \
            "Ctrl-G K should list both frames:\n%s" % _screen(w)
        w.key(DOWN, delay=0.4)
        w.key("\r", delay=0.8)
        _pane_key_did_not_refuse(w)
        assert _wait_for(w, lambda: _mark_line(w) == C_NEXT_LINE,
                         STEP_TIMEOUT_S), \
            "Enter should follow the caller to line %d (mark on %s):\n%s" \
            % (C_NEXT_LINE, _mark_line(w), _screen(w))


# @scenario SC-window-closed-05
def test_enter_in_empty_messages_says_nothing(tmp_path):
    """Messages owns Enter on 'No Messages': no error to follow, no refusal."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        w.menu(ALT.WINDOW, "m", delay=0.5)
        assert _wait_for(w, lambda: "No Messages" in _screen(w), STEP_TIMEOUT_S), \
            "Messages should be empty at the start:\n%s" % _screen(w)
        before = _screen(w)
        w.key("\r", delay=0.5)
        _pane_key_did_not_refuse(w)
        assert _screen(w) == before, _screen(w)


# A C program with a function whose name is longer than the debugger
# readers' buffers (E_D_LINE_MAX, PATH_MAX + 512 bytes, and twice that for
# the reader of a run or a step): gdb prints a watch on a pointer to it, its
# frame in "bt" and a stop in it, each as one line of over 12000 bytes.  The
# name is pasted together by the preprocessor so that no source line is long
# and the source window never shows a run of z: only the name's end has them.
LONG_NAME_PROG = (
    "int leaf(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
    "#define CAT_(a, b) a##b\n"
    "#define CAT(a, b) CAT_(a, b)\n"
    "#define A1 aa\n"
    + "".join("#define A%d CAT(A%d, A%d)\n" % (i, i - 1, i - 1)
              for i in range(2, 14))
    + "#define Z1 zz\n"
    + "".join("#define Z%d CAT(Z%d, Z%d)\n" % (i, i - 1, i - 1)
              for i in range(2, 8))
    + "#define LONG_NAME CAT(CAT(A13, A12), Z7)\n"
    "int LONG_NAME(int v)\n"
    "{\n"
    "  return leaf(v) + 1;\n"
    "}\n"
    "int (*g)(int) = LONG_NAME;\n"
    "int main(void)\n"
    "{\n"
    "  return g(3);\n"
    "}\n"
)
LONG_NAME_BREAK_LINE = 3          # return v * v; in leaf
LONG_NAME_END = "z" * 10          # the name's end, never on a source line
PGDN = "\033[6~"
PGDN_MAX = 400                    # more pages than the longest row fills
PGDN_SAME_MAX = 60                # more pages than the name's one repeated letter fills


def _start_long_name_session(w):
    """Breakpoint in leaf, Ctrl-G R, and wait for the marked stop there."""
    _move_down(w, LONG_NAME_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == LONG_NAME_BREAK_LINE,
                     START_TIMEOUT_S), \
        "Ctrl-G R should stop on line %d:\n%s" \
        % (LONG_NAME_BREAK_LINE, _screen(w))


def _page_down_to(w, text):
    """Page the active window down until @text is on the screen or the window
    ends, and say whether it is.  The Watches and Stack windows take PgDn,
    not Ctrl-PgDn, so the paging stops where the screen stops changing.  One
    unchanged screen is not the end: the pages of one long name all look the
    same, and the frame names the line of the text, which is one line there."""
    before = None
    same = 0
    for _ in range(PGDN_MAX):
        screen = _screen(w)
        same = same + 1 if screen == before else 0
        if text in screen or same > PGDN_SAME_MAX:
            break
        before = screen
        w.key(PGDN, delay=0.1)
    return text in _screen(w)


def _shows_the_long_name_end(w):
    """Page the active window down to the long name's last characters and
    say whether they are on the screen."""
    return _page_down_to(w, LONG_NAME_END)


# @scenario SC-debug-10
def test_gdb_watch_shows_a_value_longer_than_the_reader_holds(tmp_path):
    """A watch whose value gdb prints as one line of over 12000 bytes shows
    the whole value in the Watches window, its end included.  A guard on the
    whole-line read: a reader that cuts long lines fails it; the older
    reader, which handed such a line out in pieces the watch put back
    together, passed it too."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), LONG_NAME_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_long_name_session(w)
        _add_watch(w, "g")
        assert _wait_for(w, lambda: _watch_row(w, "g") is not None,
                         STEP_TIMEOUT_S), \
            "the Watches window should show a row for g:\n%s" % _screen(w)
        assert _shows_the_long_name_end(w), \
            "the end of g's value (the name's run of z) should be in the " \
            "Watches window:\n%s" % _screen(w)
        assert _children(w, "gdb"), "gdb should still be running"


# @scenario SC-debug-33
def test_gdb_stack_shows_a_row_longer_than_the_reader_holds(tmp_path):
    """A "bt" row of over 12000 bytes (a frame of a function with a very long
    name) is shown in the Stack window to its end, and the frame below it
    still follows it.  A guard on the whole-line read: a reader that cuts
    long lines fails it; the older reader, which handed the row out in
    pieces, passed it too."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), LONG_NAME_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_long_name_session(w)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: " Stack " in _screen(w), STEP_TIMEOUT_S), \
            "Ctrl-G K should open the Stack window:\n%s" % _screen(w)
        assert _shows_the_long_name_end(w), \
            "the end of the long frame row (the name's run of z) should be " \
            "in the Stack window:\n%s" % _screen(w)
        assert _page_down_to(w, "in main ()"), \
            "main's frame should follow the long row:\n%s" % _screen(w)
        assert _children(w, "gdb"), "gdb should still be running"


# Lines of LONG_NAME_PROG inside the long-named function and in main.  gdb
# names a stop there with a line longer than the readers' buffers, its
# "at p.c:N" at the end: "Breakpoint 1, aaa...zzz (v=3) at .../p.c:30".
# gdb only keeps "at p.c:N" on that line when it does not wrap its output,
# which the editor asks of every gdb it starts, so no init file of the row's
# own is needed for it.
LONG_NAME_BODY_LINE = 30          # return leaf(v) + 1;
LONG_NAME_CALL_LINE = 35          # return g(3); in main
LONG_NAME_ROWS = 60               # the source window shows every line


def _long_name_session(tmp_path, **kw):
    """A session on LONG_NAME_PROG, tall enough for the source window to show
    every line of it."""
    return WpeSession(str(tmp_path), LONG_NAME_PROG, filename="p.c",
                      wait=1.5, rows=LONG_NAME_ROWS, **kw)


def _stop_on(w, line):
    """Breakpoint on @line, Ctrl-G R, and wait for the marked stop there."""
    _move_down(w, line - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == line, START_TIMEOUT_S), \
        "Ctrl-G R should stop, marked, on line %d (mark on %s):\n%s" \
        % (line, _mark_line(w), _screen(w))


# @scenario SC-debug-01
def test_gdb_run_marks_a_stop_whose_line_is_longer_than_the_reader_holds(
        tmp_path):
    """A breakpoint inside a function whose name makes gdb's stop line over
    12000 bytes long: Ctrl-G R marks the line, read from the end of the stop
    line (it was cut, and the stop was not marked)."""
    _need("gcc", "gdb")
    with _long_name_session(tmp_path) as w:
        _stop_on(w, LONG_NAME_BODY_LINE)
        assert _children(w, "gdb"), "gdb should still be running"


# @scenario SC-debug-02
def test_gdb_step_into_a_function_whose_stop_line_is_longer_than_the_reader(
        tmp_path):
    """F7 from main into the long-named function marks its first line: the
    step's stop line is over 12000 bytes long and names the line at its
    end."""
    _need("gcc", "gdb")
    with _long_name_session(tmp_path) as w:
        _stop_on(w, LONG_NAME_CALL_LINE)
        assert _step(w, F7, LONG_NAME_BODY_LINE), \
            "F7 should step into the long-named function and mark line %d " \
            "(mark on %s):\n%s" % (LONG_NAME_BODY_LINE, _mark_line(w),
                                    _screen(w))


# A Python function renamed to over 12000 characters: pdb names a stop in it
# as "> .../p.py(2)aaa...zzz()", the position at the start of the line.
PY_LONG_NAME_PROG = (
    "def sq(v):\n"
    "    return v * v\n"
    "\n"
    "sq.__code__ = sq.__code__.replace(co_name='a' * 12000 + 'z' * 256)\n"
    "y = sq(3)\n"
    "print('DONE', y)\n"
)
PY_LONG_NAME_CALL_LINE = 5        # y = sq(3)
PY_LONG_NAME_BODY_LINE = 2        # return v * v


# @scenario SC-debug-19
def test_pdb_steps_through_a_function_whose_stop_line_is_longer(tmp_path):
    """F7 into a function whose name makes pdb's stop line over 12000 bytes
    long, then F8, marks its lines: pdb names the position at the start of
    the line, so the reader's head keeps it."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_LONG_NAME_PROG, filename="p.py",
                    wait=1.5) as w:
        _start_py_session_on(w, PY_LONG_NAME_CALL_LINE)
        assert _step(w, F7, PY_CALLEE_LINE), \
            "F7 should stop on the def line (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        assert _step(w, F8, PY_LONG_NAME_BODY_LINE), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (PY_LONG_NAME_BODY_LINE, _mark_line(w), _screen(w))


def _py_print_then_step(text, end="\\n"):
    """A program that prints @text on line 3 between two plain lines."""
    return ("x = 1\n"
            "y = 2\n"
            "print(%r, end=\"%s\")\n"
            "z = 3\n" % (text, end))


# Programs whose answers from pdb hold "> name(N" outside its stop line: in
# the "-> source" line that follows it, in a return value pdb prints on the
# stop line itself ("> .../p.py(2)f()->'x > g(5)'"), or in the program's
# output, glued to the stop line or not.  Each row is (program, breakpoint
# line, then each key with the line it must mark).
PY_RETURN_ARROW_STEPS = [(F7, 1), (F8, 2), (F8, 2), (F8, 4)]
PY_ARROW_ROWS = {
    "comparison-with-a-call": (
        "def f(n):\n"
        "    return n\n"
        "x = 5\n"
        "if x > f(1):\n"
        "    print(x)\n",
        3, [(F8, 4), (F8, 5)]),
    "printed-arrow-and-call": (
        _py_print_then_step("> word(3)"), 2, [(F8, 3), (F8, 4)]),
    "printed-stop-like-text": (
        _py_print_then_step("> step(3)"), 2, [(F8, 3), (F8, 4)]),
    "printed-source-like-text": (
        _py_print_then_step("-> x > g(7)"), 2, [(F8, 3), (F8, 4)]),
    "output-glued-to-the-stop": (
        _py_print_then_step("abc > k(2)", end=""), 2, [(F8, 3), (F8, 4)]),
    "return-value-with-an-arrow-and-a-call": (
        "def f():\n"
        "    return \"x > g(5)\"\n"
        "y = f()\n"
        "print(y)\n",
        3, PY_RETURN_ARROW_STEPS),
    "return-value-with-a-source-arrow": (
        "def f():\n"
        "    return \"-> a > h(4)\"\n"
        "y = f()\n"
        "print(y)\n",
        3, PY_RETURN_ARROW_STEPS),
    # F7 into code run by exec() or eval(): pdb names it "<string>(0)" (3.14)
    # and the session steps on to the program's next line.
    "step-into-exec": (
        "x = 1\n"
        "exec(\"y = 2\\nz = 3\")\n"
        "w = 4\n",
        2, [(F7, 3)]),
    "step-into-eval": (
        "x = 1\n"
        "v = eval(\"x + 1\")\n"
        "w = 4\n",
        2, [(F7, 3)]),
}
KEY_NAMES = {F7: "F7", F8: "F8"}


# @scenario SC-debug-19
@pytest.mark.parametrize("row", sorted(PY_ARROW_ROWS))
def test_pdb_step_onto_a_line_holding_an_arrow_and_a_call(tmp_path, row):
    """Each step marks the line pdb stopped on: a "> f(1" in pdb's "-> source"
    line, in a return value on the stop line, or in the program's output is
    not taken for a stop in a file "f"."""
    _need("python3")
    prog, break_line, steps = PY_ARROW_ROWS[row]
    with WpeSession(str(tmp_path), prog, filename="p.py", wait=1.5) as w:
        _start_py_session_on(w, break_line)
        for key, line in steps:
            w.key(key, delay=0.3)
            assert _wait_for(w, lambda: _mark_line(w) == line,
                             STEP_TIMEOUT_S), \
                "%s should mark line %d (mark on %s):\n%s" \
                % (KEY_NAMES[key], line, _mark_line(w), _screen(w))


# A source under a directory whose name holds "(1)": pdb's stop line reads
# "> .../a b(1)/p.py(3)<module>()", with a "(digits)" before the line's own.
PY_PAREN_DIR = "a b(1)"


# @scenario SC-debug-19
def test_pdb_steps_in_a_source_under_a_directory_named_with_a_number(
        tmp_path):
    """F8 marks the next line of a Python file under "a b(1)/": the "(1)" of
    the directory is not taken for the line pdb stopped on."""
    _need("python3")
    os.makedirs(os.path.join(str(tmp_path), PY_PAREN_DIR))
    name = os.path.join(PY_PAREN_DIR, "p.py")
    with WpeSession(str(tmp_path), _py_print_then_step("hello"),
                    filename=name, wait=1.5) as w:
        _start_py_session_on(w, 2)
        assert _step(w, F8, 3), \
            "F8 should mark line 3 (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


# A step over a line that prints 5 MB under pdb, which shares its output
# pipe with the program: pdb must wait for the editor to read, not fail.
PY_FLOOD_PROG = (
    "a = 0\n"
    "x = 1\n"
    "print('x' * 5000000)\n"
    "y = 2\n"
)
PY_FLOOD_TIMEOUT_S = 30


# @scenario SC-debug-19
def test_pdb_steps_over_a_line_that_prints_megabytes(tmp_path):
    """F8 over print('x' * 5000000) marks the next line and pdb still runs
    (pdb wrote to a non-blocking pipe, failed with BlockingIOError and the
    session ended as if the program had exited)."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_FLOOD_PROG, filename="p.py",
                    wait=1.5) as w:
        _start_py_session_on(w, 2)
        assert _step(w, F8, 3), \
            "F8 should mark line 3 (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == 4, PY_FLOOD_TIMEOUT_S), \
            "F8 over the 5 MB print should mark line 4 (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        assert _children(w, "python3"), "pdb should still be running"


def _py_gate_line(gate):
    """The gate's Python line for pass 1 at column 0: the owner writes it
    indented, as a function's body, and the programs below wait at the top
    level of their own source, where an indent is a syntax error."""
    return gate.line("py", fixed_pass=1).lstrip()


def _py_stay_line(gate):
    """The gate's Python stay line at column 0, for the same reason."""
    return gate.stay_line("py").lstrip()


def _gated_program(gate, program, lang):
    """@program with its gate lines filled in for @gate, so a program that
    only has to be alive waits at a stay line the row never opens, and one
    that has to go on waits until the row says so.  A program of @lang py
    waits at the top level of its own source, where the owner's indent is a
    syntax error.  A program with no gate line comes back as it went in."""
    if lang == "py":
        return program.replace(program_gate.STAY_MARKER, _py_stay_line(gate))
    return gate.fill_markers(program, lang)


# A call that runs on until the row lets it go: the callee waits at a gate
# (tests/program_gate.py) instead of sleeping eight seconds, so how long the
# editor waits for pdb's answer is the row's own decision.  The breakpoint is
# on the call and not on the gate's own line: pdb stops at a breakpoint on
# the line a gate holds on, inside the gate's lambda, and the step ends there.
PY_LONG_LINE_PROG = (
    "import os, time\n"
    "def wait():\n"
    "    " + program_gate.MARKER + "\n"
    "a = 0\n"
    "wait()\n"
    "y = 2\n"
)
PY_LONG_LINE = 5              # wait()
PY_LONG_LINE_RUN_S = 20


# @scenario SC-debug-05
def test_pdb_f8_over_a_line_that_runs_long_marks_the_next_line(tmp_path):
    """F8 over a call that runs on until the row lets it go marks the line
    after it once the step is done, and the editor refuses debugger keys
    meanwhile: a step is not abandoned because the line takes a while."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(PY_LONG_LINE_PROG, "py", fixed_pass=1),
                    filename="p.py", wait=1.5) as w:
        _start_py_session_on(w, PY_LONG_LINE)
        w.key(F8, delay=0.3)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_LONG_LINE + 1,
                         PY_LONG_LINE_RUN_S), \
            "F8 over the long line should mark line %d (mark on %s):\n%s" \
            % (PY_LONG_LINE + 1, _mark_line(w), _screen(w))


def _says_the_program_is_running(w):
    """Ctrl-G K while the program runs is refused with a line on the status
    row and opens no Stack window: the key belongs to the editor."""
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                     STEP_TIMEOUT_S), \
        "Ctrl-G K should be refused with a line on the status row:\n%s" \
        % _screen(w)
    # with the refusal: we_debug.c e_d_refuse_while_running
    assert " Stack " not in _screen(w), \
        "no Stack window should open:\n%s" % _screen(w)


# A function that runs on until the row lets it go: its body waits at a gate
# instead of sleeping eight seconds.  The breakpoint is on the statement
# before the gate, not on the gate's own line (see PY_LONG_LINE_PROG).
PY_SLOW_CALL_PROG = (
    "import os, time\n"
    "def slow(v):\n"
    "    b = v\n"
    "    " + program_gate.MARKER + "\n"
    "    return v * v\n"
    "y = slow(3)\n"
    "print(y)\n"
)
PY_SLOW_BODY_LINE = 3         # b = v, in slow() before its gate
PY_SLOW_CALLER_LINE = 6       # y = slow(3)
PY_SLOW_AFTER_LINE = 7


# @scenario SC-debug-34
def test_pdb_finish_over_a_long_call_marks_the_caller(tmp_path):
    """Ctrl-G F from inside a function that runs on until the row lets it go
    marks the caller's line when it returns, and the editor keeps its keys
    meanwhile: neither "return" nor "up" is abandoned because the call takes
    a while."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(PY_SLOW_CALL_PROG, "py", fixed_pass=1),
                    filename="p.py", wait=1.5) as w:
        _start_py_session_on(w, PY_SLOW_BODY_LINE)
        _go_to_line(w, PY_SLOW_AFTER_LINE)
        w.key(CTRL_G, "f", delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_SLOW_CALLER_LINE,
                         PY_LONG_LINE_RUN_S), \
            "Ctrl-G F should mark line %d (mark on %s):\n%s" \
            % (PY_SLOW_CALLER_LINE, _mark_line(w), _screen(w))


# A line that runs on until the row lets it go, between the breakpoint and
# the cursor.
PY_GOTO_LONG_PROG = (
    "import os, time\n"
    "a = 0\n"
    + program_gate.MARKER + "\n"
    "y = 2\n"
    "z = 3\n"
)
PY_GOTO_LONG_BREAK_LINE = 2
PY_GOTO_LONG_CURSOR_LINE = 5


# @scenario SC-debug-06
def test_pdb_go_to_cursor_over_a_long_line_keeps_the_editors_keys(tmp_path):
    """F4 to a line past one that runs on until the row lets it go: the
    editor refuses debugger keys with the running line meanwhile, then the
    cursor's line is marked and Go to cursor's own breakpoint is gone."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill_with(PY_GOTO_LONG_PROG, _py_gate_line(gate)),
                    filename="p.py", wait=1.5) as w:
        _start_py_session_on(w, PY_GOTO_LONG_BREAK_LINE)
        _go_to_line(w, PY_GOTO_LONG_CURSOR_LINE)
        assert _wait_for(w, lambda: "F4 Go to cursor" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the bar should offer F4 Go to cursor:\n%s" % _screen(w)
        w.key(F4, delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_GOTO_LONG_CURSOR_LINE,
                         PY_LONG_LINE_RUN_S), \
            "F4 should mark line %d (mark on %s):\n%s" \
            % (PY_GOTO_LONG_CURSOR_LINE, _mark_line(w), _screen(w))
        assert PY_GOTO_LONG_CURSOR_LINE not in _breakpoint_lines(w), \
            "Go to cursor's breakpoint should be gone at the stop:\n%s" \
            % _screen(w)


# F7 into code run by exec(): pdb stops in <string>, which has no source, and
# the editor steps on to the script's next line.  The exec'd code waits at a
# gate the row opens instead of sleeping seven seconds, so the row decides
# how long the editor waits for pdb.  Its marker is not alone on a line of
# the program, so the row replaces it itself rather than through gate.fill.
PY_INTERNAL_PROG = (
    "a = 0\n"
    "exec('import os, time\\n" + program_gate.MARKER + "\\nz = 2')\n"
    "y = 2\n"
)
PY_INTERNAL_CALL_LINE = 2
PY_INTERNAL_NEXT_LINE = 3


# @scenario SC-debug-05
def test_pdb_f7_into_code_without_source_steps_on_to_the_next_line(tmp_path):
    """F7 on a line that runs exec() stops in Python's own <string>: the
    editor steps on, with the keys free, and marks the next line of the
    script once the exec'd code is done."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    prog = PY_INTERNAL_PROG.replace(program_gate.MARKER, _py_gate_line(gate))
    with WpeSession(str(tmp_path), prog, filename="p.py",
                    wait=1.5) as w:
        _start_py_session_on(w, PY_INTERNAL_CALL_LINE)
        w.key(F7, delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_INTERNAL_NEXT_LINE,
                         PY_LONG_LINE_RUN_S), \
            "F7 should end on line %d (mark on %s):\n%s" \
            % (PY_INTERNAL_NEXT_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-36
def test_pdb_keys_reach_the_editor_while_the_program_runs(tmp_path):
    """While the Python program runs, Ctrl-G K says on the status row that
    the program is running and opens no Stack window, as under gdb: the key
    belongs to the editor, and pdb is asked nothing until the program
    stops."""
    _need("python3")
    spec = _staying_spec(tmp_path, "pdb")
    with WpeSession(str(tmp_path), spec["text"], filename=spec["file"],
                    wait=2.0) as w:
        _move_down(w, spec["line"] - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == spec["line"],
                         spec["start_s"]), \
            "pdb should stop on line %d:\n%s" % (spec["line"], _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert spec["gate"].arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line before Ctrl-G K"
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should be refused with a line on the status row:\n%s" \
            % _screen(w)
        # with the refusal: we_debug.c e_d_refuse_while_running
        assert " Stack " not in _screen(w), \
            "no Stack window should open:\n%s" % _screen(w)


# A program with no terminal of its own (a68g's) takes no input from the
# editor: the status row offers only Quit.
QUIT_ONLY_LINE = "The program is running: Debug > Quit ends the session"
TAKES_INPUT_LINE ="The program is running: type its input in Messages"
TYPED_WHILE_RUNNING = "QZQ"


# @scenario SC-debug-35
def test_pdb_text_typed_while_the_program_runs_goes_to_the_program(tmp_path):
    """While the Python program runs, letters typed in Messages are its
    input, as under gdb, and not text for the file: its terminal echoes them
    in Messages, and Ctrl-G K's status row says where to type."""
    _need("python3")
    spec = _staying_spec(tmp_path, "pdb")
    with WpeSession(str(tmp_path), spec["text"], filename=spec["file"],
                    wait=2.0) as w:
        _move_down(w, spec["line"] - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == spec["line"],
                         spec["start_s"]), \
            "pdb should stop on line %d:\n%s" % (spec["line"], _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert spec["gate"].arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line before Ctrl-G K"
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: JDB_RUNNING_LINE in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should say %r under pdb:\n%s" \
            % (JDB_RUNNING_LINE, _screen(w))
        w.key(CTRL_G, "p", delay=0.4)
        w.key(TYPED_WHILE_RUNNING, delay=0.8)
        assert _wait_for(w, lambda: any(TYPED_WHILE_RUNNING in row for row in
                                        _messages_lines(w)), STEP_TIMEOUT_S), \
            "the letters should be on the program's terminal:\n%s" % _screen(w)
        w.key("\0331", delay=0.4)                   # Alt-1: his file, which the save key writes
        saved = w.saved_text()
        assert saved == spec["text"], \
            "the letters typed for the program are in the file:\n%s" % saved


# A breakpoint whose gdb commands print a million-element array, about 8 MB
# in 100000 lines of 80 columns, in one burst, and go on.
FLOOD_COMMANDS_LINE = 6           # i = 1;  the printing breakpoint
FLOOD_STOP_LINE = 8               # i = 3;  the user's breakpoint
FLOOD_C_PROG = (
    "int big[1000000];\n"
    "int main(void)\n"
    "{\n"
    "  int i;\n"
    "  for (i = 0; i < 1000000; i++) big[i] = i;\n"
    "  i = 1;\n"
    "  i = 2;\n"
    "  i = 3;\n"
    "  return i;\n"
    "}\n"
)
FLOOD_GDBINIT = (
    "set breakpoint pending on\n"
    "set print elements unlimited\n"
    "set print repeats unlimited\n"
    "set max-value-size unlimited\n"
    "set width 80\n"
    "break p.c:%d\n"
    "commands\n"
    "silent\n"
    "print big[0]@990000\n"              # not its end: NetBSD's gdb refuses a read that reaches it
    "continue\n"
    "end\n" % FLOOD_COMMANDS_LINE
)
FLOOD_TIMEOUT_S = 60
FLOOD_HOLD_S = 6                  # longer than gdb takes to print it all


def _hold_the_editor(w, seconds):
    """Stop the editor's own process for @seconds, as a long redraw or a
    slow terminal would, so whatever the debugger prints meanwhile has to
    wait in the pipe."""
    os.kill(w.proc.pid, signal.SIGSTOP)
    try:
        gui_owner.hold_for(seconds, "the stopped editor to stay stopped while "
                                    "the debugger writes")
    finally:
        os.kill(w.proc.pid, signal.SIGCONT)


# @scenario SC-debug-01
def test_gdb_run_through_megabytes_of_breakpoint_output_reaches_the_stop(
        tmp_path):
    """A breakpoint's commands print 100000 lines (about 8 MB) and continue
    while the editor is busy elsewhere: once it reads again, the session
    reads them all, stops on the next breakpoint, marked, and gdb still runs.
    The editor is held stopped during the burst so the pipe really fills:
    gdb wrote to a non-blocking pipe and dropped what did not fit, the stop
    line among it, and the session waited for ever."""
    _need("gcc", "gdb")
    (tmp_path / ".gdbinit").write_text(FLOOD_GDBINIT)
    with WpeSession(str(tmp_path), FLOOD_C_PROG, filename="p.c",
                    wait=1.5) as w:
        _move_down(w, FLOOD_STOP_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.2)
        assert _wait_for(w, lambda: "Starting program" in _screen(w),
                         START_TIMEOUT_S), \
            "gdb should start the program:\n%s" % _screen(w)
        _hold_the_editor(w, FLOOD_HOLD_S)
        assert _wait_for(w, lambda: _mark_line(w) == FLOOD_STOP_LINE,
                         FLOOD_TIMEOUT_S), \
            "the run should stop, marked, on line %d (mark on %s):\n%s" \
            % (FLOOD_STOP_LINE, _mark_line(w), _screen(w))
        assert _children(w, "gdb"), "gdb should still be running"


# A program that is running, not stopped: it waits for a line on its stdin.
BLOCKED_C_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  char line[100];\n"
    "  printf(\"READY\\n\");\n"
    "  if (fgets(line, sizeof line, stdin))\n"
    "    printf(\"GOT:%s\", line);\n"
    "  line[0] = 0;\n"
    "  return line[0];\n"
    "}\n"
)


BLOCKED_BREAK_LINE = 8            # line[0] = 0;  after the line is read


def _start_blocked_run(w):
    """A breakpoint after the read, then Ctrl-G R: gdb runs the program,
    which waits on its stdin; return once it printed READY, so it is
    running, not stopped."""
    _move_down(w, BLOCKED_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=0.2)
    assert _wait_for(w, lambda: _messages_hold(w, "READY"), START_TIMEOUT_S), \
        "the program should be running and print READY:\n%s" % _screen(w)
    _wait_for_the_pause_bar(w)


# @scenario SC-debug-18
def test_debug_quit_from_the_menu_while_the_program_runs_ends_the_session(
        tmp_path):
    """Debug > Quit (Alt-D, Q) while the program is running ends gdb and
    leaves the editor usable. The menu key was typed into the program's
    console as a character (Alt-D arrived as a g with a breve), so gdb ran
    on and Messages showed that character."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), BLOCKED_C_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_blocked_run(w)
        assert _children(w, "gdb"), "gdb should be running"
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Debug > Quit should end gdb while the program runs:\n%s" \
            % _screen(w)
        assert "ğ" not in _screen(w), \
            "the menu key must not be typed into the program:\n%s" % _screen(w)
        w.key("Q", delay=0.3)
        w.save()
        assert "Q" in w.text(), \
            "typing after the session should edit the source"


# @scenario SC-debug-18
def test_ctrl_g_q_while_the_program_runs_ends_the_session(tmp_path):
    """Ctrl-G Q (Quit) ends a running session too."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), BLOCKED_C_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_blocked_run(w)
        w.key(CTRL_G, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Ctrl-G Q should end gdb while the program runs:\n%s" \
            % _screen(w)


# @scenario SC-debug-35
def test_text_typed_while_the_program_runs_reaches_the_program(tmp_path):
    """The user types a line in Messages, including a character above Latin-1,
    and Enter while the program waits for input: the program reads and prints
    it back. Only the editor's own keys stay with the editor."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), BLOCKED_C_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_blocked_run(w)
        w.key(CTRL_G, "p", delay=0.4)
        w.key("h", "i", "ğ", delay=0.15)
        w.key("\r", delay=0.3)
        assert _wait_for(w, lambda: "GOT:hiğ" in _screen(w),
                         STEP_TIMEOUT_S), \
            "the program should read what was typed:\n%s" % _screen(w)


LATE_READER_RETURN_LINE = 17      # return 0;  after the count is printed
LATE_READER_COUNT_RE = re.compile(r"COUNT:(\d+)")
PASTE_TIMEOUT_S = 90              # the editor forwards a paste key by key


# @scenario SC-debug-35
def test_text_pasted_before_the_program_reads_reaches_it_whole(tmp_path):
    """A paste larger than the pty holds, typed while the program under
    gdb is not yet reading: every byte reaches the program once it reads.
    With the pty master non-blocking the editor's write met a full pty and
    the rest of the paste was lost."""
    _need("gcc", "gdb")
    go = tmp_path / "go"
    with WpeSession(str(tmp_path), late_reader_c_program(str(go)),
                    filename="p.c", wait=1.5) as w:
        _go_to_line(w, LATE_READER_RETURN_LINE)      # by number: a long folder name wraps a line above it
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.2)
        assert _wait_for(w, lambda: _messages_hold(w, "READY"), START_TIMEOUT_S), \
            "the program should be running and print READY:\n%s" % _screen(w)
        w.paste(paste_text(), go.touch)
        assert end_paste_until(
            w, lambda: LATE_READER_COUNT_RE.search(_screen(w)),
            PASTE_TIMEOUT_S), \
            "the program should count what was pasted:\n%s" % _screen(w)
        got = int(LATE_READER_COUNT_RE.search(_screen(w)).group(1))
        assert got == PASTE_LINES * PASTE_BYTES_PER_LINE, \
            "the program read %d of the %d bytes pasted for it" \
            % (got, PASTE_LINES * PASTE_BYTES_PER_LINE)


RUNNING_REFUSAL = "The program is running"
BLOCKED_AFTER_LINE = 9            # the return: clang gives the closing brace no line of its own
EDITOR_BUSY_KEY_S = 0.5           # the key waits this long for the editor
GDB_STEP_COMMANDS = ("CMD n", "CMD s")   # the gdb stub's log of F8 and F7


def _key_to_a_busy_editor(w, key):
    """Type @key while the editor's own process is stopped, as on a loaded
    machine, and let it go on: the key is read, and its answer drawn, only
    after a screen read the same moment would already have been made."""
    os.kill(w.proc.pid, signal.SIGSTOP)
    try:
        os.write(w.master_fd, key.encode())
        w._drain(EDITOR_BUSY_KEY_S)
    finally:
        os.kill(w.proc.pid, signal.SIGCONT)


def _gdb_stub_steps(tmp_path):
    """How many steps the gdb stub passed on to gdb."""
    return sum(1 for line in _gdb_stub_log(tmp_path).splitlines()
               if line in GDB_STEP_COMMANDS)


def _answer_the_blocked_program(w):
    """Type the line the blocked program waits for, in Messages, and wait for
    its stop."""
    w.key(CTRL_G, "p", delay=0.4)
    w.key("x", delay=0.15)
    w.key("\r", delay=0.3)
    assert _wait_for(w, lambda: _mark_line(w) == BLOCKED_BREAK_LINE,
                     STEP_TIMEOUT_S), \
        "the run should stop on line %d (mark on %s):\n%s" \
        % (BLOCKED_BREAK_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-36
def test_a_step_while_the_program_runs_is_refused_and_the_session_keeps_its_place(
        tmp_path):
    """F8 while the program waits for input says so on the status row and
    sends gdb nothing: after the program is answered and stops, the next F8
    marks the following line (the step used to go to gdb mid-run, and the
    next F8 then ended the session).  The F8 reaches an editor that is
    busy, so the refusal is waited for, not read once."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), BLOCKED_C_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env("")) as w:
        _start_blocked_run(w)
        _key_to_a_busy_editor(w, F8)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "F8 should be refused with a line on the status row:\n%s" \
            % _screen(w)
        assert _gdb_stub_steps(tmp_path) == 0, \
            "gdb should be sent no step while the program runs:\n%s" \
            % _gdb_stub_log(tmp_path)
        _answer_the_blocked_program(w)
        assert _step(w, F8, BLOCKED_AFTER_LINE), \
            "the next F8 should mark line %d (mark on %s):\n%s" \
            % (BLOCKED_AFTER_LINE, _mark_line(w), _screen(w))
        assert _gdb_stub_steps(tmp_path) == 1, \
            "gdb should be sent the second F8's step alone, the refused " \
            "one neither at once nor at the stop:\n%s" \
            % _gdb_stub_log(tmp_path)


# @scenario SC-debug-36
def test_show_stack_while_the_program_runs_is_refused(tmp_path):
    """Ctrl-G K while the program runs says so on the status row and opens
    no Stack window; gdb is asked nothing until the program stops."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), BLOCKED_C_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_blocked_run(w)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should be refused with a line on the status row:\n%s" \
            % _screen(w)
        # with the refusal: we_debug.c e_d_refuse_while_running
        assert " Stack " not in _screen(w), \
            "no Stack window should open:\n%s" % _screen(w)
        _answer_the_blocked_program(w)


# A program that prints a line every tick of the gate (tests/program_gate.py)
# until the row opens pass 1, so it stops without a key from the user and no
# clock of the program's own decides how long it prints.
CHATTY_BODY = 'printf("tick %d\\n", i)'
CHATTY_LAST = '(void)0'
CHATTY_C_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    + program_gate.MARKER + "\n"
    "  return 0;\n"
    "}\n"
)
CHATTY_BREAK_LINE = 6             # return 0;  once the gate is open
CHATTY_OUTPUT_PAINTS_S = 1.5      # the program's lines repaint Messages


# @scenario SC-debug-36
def test_a_refused_step_stays_said_while_the_program_prints(tmp_path):
    """F8 while the program prints line after line is refused, and the
    status row keeps saying so while Messages fills; the program's stop
    puts the stepping keys back on its own.  The refusal used to be
    painted and wiped by the next line the program printed, so the user
    saw F8 do nothing."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(CHATTY_C_PROG, gate.ticker_line(
        "c", CHATTY_BODY, CHATTY_LAST))
    with WpeSession(str(tmp_path), prog, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env("")) as w:
        _move_down(w, CHATTY_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.2)
        assert _wait_for(w, lambda: "tick " in _screen(w), START_TIMEOUT_S), \
            "the program should be running and printing:\n%s" % _screen(w)
        w.key(F8, delay=0.2)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "F8 should be refused with a line on the status row:\n%s" \
            % _screen(w)
        w._drain(CHATTY_OUTPUT_PAINTS_S)
        # with the refusal kept until the next key: we_prog.c e_status_say_until_key
        assert RUNNING_REFUSAL in _screen(w), \
            "the refusal should stay while the program prints:\n%s" \
            % _screen(w)
        assert _gdb_stub_steps(tmp_path) == 0, \
            "gdb should be sent no step while the program runs:\n%s" \
            % _gdb_stub_log(tmp_path)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == CHATTY_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "the run should stop on line %d (mark on %s):\n%s" \
            % (CHATTY_BREAK_LINE, _mark_line(w), _screen(w))
        assert _wait_for(w, lambda: RUNNING_REFUSAL not in _screen(w),
                         STEP_TIMEOUT_S), \
            "the stop should take the refusal off the status row:\n%s" \
            % _screen(w)


# The build keys of the Run menu. Each one asks whether to end the debug
# session first, as Turbo C asked to reset the program before a rebuild.
F9 = "\033[20~"                   # Make
ALT_C = "\033c"                   # Compile
ALT_U = "\033u"                   # Run (Ctrl-F9)
ALT_K = "\033k"                   # Execute Make
QUIT_DEBUGGING_QUESTION = "Quit Debugging"


def _ask_to_build_and_answer(w, key, answer):
    """Press a build key during a session, wait for the question whether to
    end the session, and answer it."""
    w.key(key, delay=0.5)
    assert _wait_for(w, lambda: QUIT_DEBUGGING_QUESTION in _screen(w),
                     STEP_TIMEOUT_S), \
        "the build key should ask whether to quit debugging:\n%s" % _screen(w)
    w.key(answer, delay=0.6)


# @scenario SC-debug-37
def test_a_build_declined_while_the_program_runs_keeps_the_session(tmp_path):
    """F9 while the program waits for input, answered No: the session goes
    on as if F9 had not been pressed. The program, once answered, stops on
    the breakpoint with the line marked, and F8 steps (the build used to
    drop gdb's answers before asking, so the stop was never seen and every
    debugger key said the program was running until Debug > Quit)."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), BLOCKED_C_PROG, filename="p.c",
                    wait=1.5) as w:
        _start_blocked_run(w)
        _ask_to_build_and_answer(w, F9, "n")
        assert _children(w, "gdb"), \
            "No should leave gdb running:\n%s" % _screen(w)
        _answer_the_blocked_program(w)
        assert _step(w, F8, BLOCKED_AFTER_LINE), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (BLOCKED_AFTER_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-37
@pytest.mark.parametrize("key,answer", [
    (F9, "n"), (F9, ESC), (ALT_C, "n"), (ALT_U, "n"), (ALT_K, "n"),
], ids=["f9-no", "f9-esc", "alt-c-no", "alt-u-no", "alt-a-no"])
def test_a_build_declined_at_a_stop_keeps_the_session(tmp_path, key, answer):
    """A build key at a stop, answered No or Esc: the mark stays and F8
    steps to the next line (the build used to drop gdb's answers before
    asking, and F8 then said it could not watch the debugger's answer)."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _ask_to_build_and_answer(w, key, answer)
        assert _mark_line(w) == C_BREAK_LINE and _children(w, "gdb"), \
            "declining should leave the session at its stop:\n%s" % _screen(w)
        assert _step(w, F8, C_NEXT_LINE), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (C_NEXT_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-37
def test_a_build_accepted_at_a_stop_ends_the_session_and_builds(tmp_path):
    """F9 at a stop, answered Yes: gdb ends, the mark goes and the build
    runs (the program was just built, so it says there is nothing to
    build)."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _ask_to_build_and_answer(w, F9, "y")
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Yes should end gdb:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "nothing to build" in _screen(w),
                         STEP_TIMEOUT_S), \
            "the build should run after the session ends:\n%s" % _screen(w)
        assert _mark_line(w) is None, \
            "the current-line mark should go:\n%s" % _screen(w)


# @scenario SC-debug-37
def test_a_build_declined_at_a_pdb_stop_keeps_the_session(tmp_path):
    """Parity with gdb: F9 at a pdb stop, answered No, leaves pdb at its
    stop and F8 steps to the next line."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5) as w:
        _start_py_session(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         START_TIMEOUT_S), \
            "pdb should stop on line %d:\n%s" % (PY_BREAK_LINE, _screen(w))
        _ask_to_build_and_answer(w, F9, "n")
        assert _children(w, "python3"), \
            "No should leave pdb running:\n%s\n%s" \
            % (_screen(w), w.process_report())
        assert _step(w, F8, PY_NEXT_LINE), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (PY_NEXT_LINE, _mark_line(w), _screen(w))


# Programs that print, then wait at a stay line (tests/program_gate.py) that
# the row never opens.  The breakpoint is on the print: after the stop there,
# Ctrl-G R leaves the program running (not stopped) for as long as the row
# needs, and no clock of the program's own decides how long that is.  "lang"
# is the gate's name of the language, "line" the line of the print.
STAYING_PROGS = {
    "pdb": {"file": "p.py", "line": 2, "child": "python3", "env": {},
            "need": ("python3",), "start_s": 15, "lang": "py",
            "prog": "import os, time\nprint('ready', flush=True)\n"
                    + program_gate.STAY_MARKER + "\nx = 1\n"},
    "jdb": {"file": "P.java", "line": 3, "child": "jdb", "env": {},
            "need": ("jdb", "javac"), "start_s": 30, "lang": "java",
            "prog": "public class P {\n"
                    "    public static void main(String[] a) throws Exception {\n"
                    "        System.out.println(\"ready\");\n"
                    "        " + program_gate.STAY_MARKER + "\n"
                    "        int x = 3;\n"
                    "    }\n}\n"},
    # The gate's Go line writes and stat()s through "os", so the program
    # imports it: one line more than the sleep did, and the print moves down.
    "dlv": {"file": "main.go", "line": 10, "child": "dlv", "env": {},
            "need": ("dlv", "go"), "start_s": 40, "lang": "go",
            "prog": "package main\n\nimport (\n\t\"fmt\"\n\t\"os\"\n"
                    "\t\"time\"\n)\n\n"
                    "func main() {\n\tfmt.Println(\"ready\")\n"
                    "\t" + program_gate.STAY_MARKER + "\n\tx := 3\n"
                    "\tfmt.Println(x)\n}\n"},
    "lldb-dap": {"file": "main.rs", "line": 2, "child": "lldb-dap",
                 "env": {"XWPE_DAP_ADAPTER": "lldb"}, "lang": "rust",
                 "need": ("rustc", "lldb-dap"), "start_s": 60,
                 "prog": "fn main() {\n    println!(\"ready\");\n"
                         "    " + program_gate.STAY_MARKER + "\n"
                         "    let x = 3;\n    println!(\"{}\", x);\n}\n"},
    "gdb-dap": {"file": "main.rs", "line": 2, "child": "gdb",
                "env": {"XWPE_DAP_ADAPTER": "gdb"}, "lang": "rust",
                "need": ("rustc", "gdb"), "start_s": 60,
                "prog": "fn main() {\n    println!(\"ready\");\n"
                        "    " + program_gate.STAY_MARKER + "\n"
                        "    let x = 3;\n    println!(\"{}\", x);\n}\n"},
}
RUNNING_SETTLE_S = 10   # the program is held at its stay, past its output


def _staying_spec(tmp_path, debugger):
    """The STAYING_PROGS entry of @debugger with two keys the row needs:
    "gate", the gate of @tmp_path whose stay line the program waits at (the
    row never opens it, so the program is alive for as long as the row
    needs), and "text", the program to write with that line filled in."""
    spec = dict(STAYING_PROGS[debugger])
    spec["gate"] = program_gate.ProgramGate(tmp_path)
    spec["text"] = _gated_program(spec["gate"], spec["prog"], spec["lang"])
    return spec


# Quit's longest way to end an adapter (we_dap.h, we_child.h): 2 s for the
# answer to `disconnect`, the 2 s grace, SIGKILL and its 1 s kill grace.
QUIT_DISCONNECT_S = 2.0
QUIT_END_GRACE_S = 2.0
QUIT_KILL_GRACE_S = 1.0
QUIT_LADDER_S = QUIT_DISCONNECT_S + QUIT_END_GRACE_S + QUIT_KILL_GRACE_S
# The editor's own slack under a sanitizer on a loaded machine: the keys of
# Debug > Quit read late, the loop's timers fired late.
QUIT_MARGIN_S = 5.0


# @scenario SC-debug-18
def test_debug_quit_while_the_program_runs_under_a68g(tmp_path):
    """a68g reads the keyboard while the program runs: Debug > Quit ends it.
    (A program held at a gate that the row never opens stands in for the
    long run.)"""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    prog = ("print ((\"rea\" + \"dy\", new line));\nINT n := 0;\n"
            + gate.stay_line("a68") + "\nINT x := 3;\n"
            "print ((x + n, new line))\n")
    with WpeSession(str(tmp_path), prog, filename="p.a68", wait=2.0) as w:
        _move_down(w, 3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _children(w, "a68g"), START_TIMEOUT_S), \
            "a68g should be running:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "ready" in _screen(w), START_TIMEOUT_S), \
            "the program should have started and printed:\n%s" % _screen(w)
        assert gate.arrived(w, program_gate.STAY_PASS), \
            "the program should be running at its stay line before Quit"
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "a68g"), STEP_TIMEOUT_S), \
            "Debug > Quit should end a68g while the program runs:\n%s" \
            % _screen(w)


# A program that waits at a gate line (tests/program_gate.py) instead of
# looping on a68g's own clock: the row decides when the program goes on, so a
# slow host cannot end the loop before the row has looked.  A gate line is one
# source line, so the lines of the program keep the numbers the rows name; a
# stop is on a plain statement before it (a68g does not stop on a line that
# opens a closed clause).  A68_HELD_QUIET_S is a quiet look, past the five seconds the
# editor used to wait for a68g, with the program held: nothing happens in it.
A68_GATE = program_gate.MARKER + "\n"
A68_HELD_QUIET_S = 6
A68_LONG_RUN_S = 40


def _a68_gated(gate, program):
    """@program with each of its marker lines replaced by the gate line of
    the next pass (1, then 2, ...)."""
    lines = program.split("\n")
    n = 0
    for i, text in enumerate(lines):
        if text.strip() == program_gate.MARKER:
            n += 1
            lines[i] = gate.line("a68", fixed_pass=n)
    return "\n".join(lines)


A68_LONG_PROG = (
    "INT y := 0;\n"
    "y := 1;\n"
    + A68_GATE +
    "y := 2;\n"
    "print ((y, new line))\n"
)
A68_LONG_FIRST_LINE = 2      # y := 1;  the first stop
A68_LONG_AFTER_LINE = 4      # y := 2;  past the gate


def _start_a68_session_on(w, first_line, later_line):
    """Breakpoints on @first_line and @later_line, Ctrl-G R, and wait for
    the marked stop on the first."""
    _go_to_line(w, first_line)
    w.key(CTRL_G, "b", delay=0.4)
    _go_to_line(w, later_line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == first_line, START_TIMEOUT_S), \
        "a68g should stop on line %d; mark is on %s:\n%s" \
        % (first_line, _mark_line(w), _screen(w))


# @scenario SC-debug-05
def test_a68g_continue_to_a_breakpoint_far_away_marks_it(tmp_path):
    """Ctrl-G R to a breakpoint that the program reaches only after more
    than five seconds marks it when it is reached: the editor does not give
    up on a68g after five seconds."""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68_gated(gate, A68_LONG_PROG),
                    filename="p.a68", wait=1.5) as w:
        _start_a68_session_on(w, A68_LONG_FIRST_LINE, A68_LONG_AFTER_LINE)
        w.key(CTRL_G, "r", delay=0.5)
        w._drain(A68_HELD_QUIET_S)       # held: nothing happens meanwhile
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == A68_LONG_AFTER_LINE,
                         A68_LONG_RUN_S), \
            "Ctrl-G R should mark line %d (mark on %s):\n%s" \
            % (A68_LONG_AFTER_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-36
def test_a68g_keys_reach_the_editor_while_the_program_runs(tmp_path):
    """While the Algol 68 program runs, Ctrl-G K says on the status row that
    the program is running and opens no Stack window: the key belongs to the
    editor, and a68g is told nothing until the program stops."""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68_gated(gate, A68_LONG_PROG),
                    filename="p.a68", wait=1.5) as w:
        _start_a68_session_on(w, A68_LONG_FIRST_LINE, A68_LONG_AFTER_LINE)
        w.key(CTRL_G, "r", delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == A68_LONG_AFTER_LINE,
                         A68_LONG_RUN_S), \
            "the stop should be marked once the program gets there " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))


# @scenario SC-debug-48
def test_text_typed_while_an_algol_program_runs_goes_into_the_file(tmp_path):
    """a68g gives its program no terminal of its own: the refused key's line
    offers only Debug > Quit, and what he types is text for his file."""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68_gated(gate, A68_LONG_PROG),
                    filename="p.a68", wait=1.5) as w:
        _start_a68_session_on(w, A68_LONG_FIRST_LINE, A68_LONG_AFTER_LINE)
        w.key(CTRL_G, "r", delay=0.5)
        assert gate.arrived(w, 1), "the program never reached its gate"
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: QUIT_ONLY_LINE in _screen(w), STEP_TIMEOUT_S), \
            "Ctrl-G K should be refused with %r:\n%s" % (QUIT_ONLY_LINE, _screen(w))
        w.key(TYPED_WHILE_RUNNING, delay=0.3)
        assert TYPED_WHILE_RUNNING in w.saved_text(), "his text is not in his file:\n" + _screen(w)


# A procedure whose call waits at a gate until the row lets it go.
A68_SLOW_CALL_PROG = (
    "PROC busy = (INT k) INT:\n"
    "BEGIN\n"
    "   INT j = k;\n"
    "   " + A68_GATE +
    "   j\n"
    "END;\n"
    "INT a := 1;\n"
    "INT y := busy (a);\n"
    "INT z := 2;\n"
    "print ((y, z, new line))\n"
)
A68_SLOW_BODY_LINE = 3       # INT j = k;  in busy, before its gate
A68_SLOW_CALL_LINE = 8       # INT y := busy (a);
A68_SLOW_AFTER_LINE = 9      # INT z := 2;


# @scenario SC-debug-05
def test_a68g_f8_over_a_call_that_runs_long_marks_the_next_line(tmp_path):
    """F8 on a call that runs on until the row lets it go marks the line
    after it once the call returns, and the editor refuses debugger keys
    meanwhile."""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68_gated(gate, A68_SLOW_CALL_PROG),
                    filename="p.a68", wait=1.5) as w:
        _go_to_line(w, A68_SLOW_CALL_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == A68_SLOW_CALL_LINE,
                         START_TIMEOUT_S), \
            "a68g should stop on line %d; mark is on %s:\n%s" \
            % (A68_SLOW_CALL_LINE, _mark_line(w), _screen(w))
        w.key(F8, delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == A68_SLOW_AFTER_LINE,
                         A68_LONG_RUN_S), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (A68_SLOW_AFTER_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-34
def test_a68g_finish_over_a_long_call_marks_the_caller(tmp_path):
    """Ctrl-G F from inside a procedure that runs on until the row lets it
    go marks the line after the call when it returns, and the editor
    refuses debugger keys meanwhile."""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68_gated(gate, A68_SLOW_CALL_PROG),
                    filename="p.a68", wait=1.5) as w:
        _go_to_line(w, A68_SLOW_BODY_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == A68_SLOW_BODY_LINE,
                         START_TIMEOUT_S), \
            "a68g should stop on line %d; mark is on %s:\n%s" \
            % (A68_SLOW_BODY_LINE, _mark_line(w), _screen(w))
        _go_to_line(w, A68_SLOW_AFTER_LINE)
        w.key(CTRL_G, "f", delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == A68_SLOW_AFTER_LINE,
                         A68_LONG_RUN_S), \
            "Ctrl-G F should mark line %d (mark on %s):\n%s" \
            % (A68_SLOW_AFTER_LINE, _mark_line(w), _screen(w))


# The program prints while the user has closed Messages and opened the File
# Manager; it runs on to a far breakpoint.  The program waits at two gate
# lines (pass 1 before the print, pass 2 after it): the row lets it print
# while the File Manager is open and knows when it has.
A68_PRINT_PROG = (
    "INT y := 0;\n"
    "y := 1;\n"
    + A68_GATE +
    "print ((\"late\", new line));\n"
    + A68_GATE +
    "y := 2;\n"
    "print ((y, new line))\n"
)
A68_PRINT_FIRST_LINE = 2
A68_PRINT_STOP_LINE = 6
A68_PRINT_QUIET_S = 1        # a quiet look after the print was written


# @scenario SC-debug-36
def test_a68g_output_while_a_box_is_open_opens_no_window_over_it(tmp_path):
    """Messages closed, the File Manager open, the program prints: no new
    Messages window opens over the File Manager, Esc closes it, and after
    the stop Ctrl-G K opens the Stack window."""
    _need("a68g")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68_gated(gate, A68_PRINT_PROG),
                    filename="p.a68", wait=1.5) as w:
        _start_a68_session_on(w, A68_PRINT_FIRST_LINE, A68_PRINT_STOP_LINE)
        w.key(CTRL_G, "r", delay=0.5)
        w.key(F6, delay=0.5)             # Messages on top
        w.key(CTRL_W, delay=0.5)
        assert _wait_for(w, lambda: " Messages " not in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-W should have closed Messages:\n%s" % _screen(w)
        w.key(F3, delay=0.8)
        gate.open(1)                     # the program prints now
        assert gate.arrived(w, 2), "the program never printed and went on"
        w._drain(A68_PRINT_QUIET_S)
        assert " Messages " not in _screen(w), \
            "no Messages window should open over the File Manager:\n%s" \
            % _screen(w)
        w.key(ESC, delay=0.8)
        gate.open(2)
        assert _wait_for(w, lambda: _mark_line(w) == A68_PRINT_STOP_LINE,
                         A68_LONG_RUN_S), \
            "the stop should be marked on line %d (mark on %s):\n%s" \
            % (A68_PRINT_STOP_LINE, _mark_line(w), _screen(w))
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 1,
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should open the Stack window:\n%s" % _screen(w)


# A program whose own text is a68g's prompt, with no line end, as a68g
# writes it at a stop; then it runs on to a far stop.
A68_FAKE_TEXT = "print ((\"(a68g) \"));\n"
# The same, after the line a68g writes just before its prompt.
A68_FAKE_THREAD_TEXT = ("print ((\"This is the main thread\", new line, "
                        "\"(a68g) \"));\n")
A68_FAKE_STOP_LINE = 5
A68_FAKE_SEEN = "(a68g)"     # what the editor shows once it has read the text


def _a68g_fake_prog(gate, fake_text):
    """A program that prints @fake_text, waits at a gate and then goes on to
    line A68_FAKE_STOP_LINE."""
    return ("INT y := 0;\n" + fake_text +
            "y := 1;\n" +
            gate.line("a68", fixed_pass=1) + "\n"
            "y := 2;\n"
            "print ((y, new line))\n")


def _assert_the_fake_prompt_does_not_end_the_run(tmp_path, fake_text):
    """Run to the far breakpoint past @fake_text: debugger keys are still
    refused after it, and the real stop is the one marked."""
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _a68g_fake_prog(gate, fake_text),
                    filename="p.a68", wait=1.5) as w:
        _go_to_line(w, A68_FAKE_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _children(w, "a68g"), START_TIMEOUT_S), \
            "a68g should be running:\n%s" % _screen(w)
        assert gate.arrived(w, 1), "the program never reached its gate"
        # The editor has read the fake prompt when it shows it; only then
        # does the refusal below test anything.
        assert _wait_for(w, lambda: A68_FAKE_SEEN in _screen(w),
                         STEP_TIMEOUT_S), \
            "the editor should have read the program's text:\n%s" % _screen(w)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == A68_FAKE_STOP_LINE,
                         A68_LONG_RUN_S), \
            "the real stop, line %d, should be marked (mark on %s):\n%s" \
            % (A68_FAKE_STOP_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-05
def test_a68g_program_text_with_the_prompt_does_not_end_the_run(tmp_path):
    """A program that prints "(a68g) " and no line end, exactly what a68g
    prints when it stops, does not stop the run there: debugger keys are
    still refused while the program runs on, and the real stop, on the far
    breakpoint, is the one that is marked."""
    _need("a68g")
    _assert_the_fake_prompt_does_not_end_the_run(tmp_path, A68_FAKE_TEXT)


# @scenario SC-debug-05
def test_a68g_program_text_with_the_thread_line_and_prompt_runs_on(tmp_path):
    """A program that prints a68g's thread line and then its prompt does not
    stop the run either: a real stop also has the numbered source line and
    the column marker before them."""
    _need("a68g")
    _assert_the_fake_prompt_does_not_end_the_run(tmp_path,
                                                  A68_FAKE_THREAD_TEXT)


# @scenario SC-debug-18
@pytest.mark.parametrize("debugger", [
    "jdb",
    "pdb",
    "dlv",
    "lldb-dap",
    "gdb-dap",
])
def test_debug_quit_while_the_program_runs_under_every_debugger(
        tmp_path, debugger):
    """Parity with gdb: Debug > Quit (Alt-D, Q) ends the session while the
    program is running, whichever debugger runs it."""
    spec = _staying_spec(tmp_path, debugger)
    _need(*spec["need"])
    if debugger == "dlv":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), spec["text"], filename=spec["file"],
                    wait=2.0, env_extra=spec["env"] or None) as w:
        _move_down(w, spec["line"] - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == spec["line"],
                         spec["start_s"]), \
            "%s should stop on line %d:\n%s" \
            % (spec["child"], spec["line"], _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert spec["gate"].arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line before Quit"
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, spec["child"]),
                         QUIT_LADDER_S + QUIT_MARGIN_S), \
            "Debug > Quit should end %s while the program runs:\n%s" \
            % (spec["child"], _screen(w))


# ---- the debug adapters on the run controller -----------------------------
#
# One program per language, two breakpoints in it: the line that prints
# "ready" and the line that prints "done".  Between them it waits at a gate
# line (tests/program_gate.py) or prints a tick every tenth of a second until
# the row lets it go, and it writes its own PID to a file first.

DAP_ADAPTERS = ["dlv", "lldb-dap", "gdb-dap"]
DAP_CASES = {
    "dlv": {"file": "main.go", "lang": "go", "env": {},
            "need": ("dlv", "go"), "child": "dlv", "start_s": 40},
    "lldb-dap": {"file": "main.rs", "lang": "rust",
                 "env": {"XWPE_DAP_ADAPTER": "lldb"},
                 "need": ("rustc", "lldb-dap"), "child": "lldb-dap",
                 "start_s": 60},
    "gdb-dap": {"file": "main.rs", "lang": "rust",
                "env": {"XWPE_DAP_ADAPTER": "gdb"},
                "need": ("rustc", "gdb"), "child": "gdb", "start_s": 60},
}
DAP_PIDFILE = "program.pid"
DAP_TRACE = "ui.trace"
DAP_FAR_RUN_S = 40
DAP_TICK_LAST_LINE = "TICK 59"
# The program holds at a gate line until the row lets it go (hold), stays at
# one for as long as the row lasts (stay), or prints a tick every tenth of a
# second until the row lets it go (ticker): no clock of its own to race.
DAP_QUIET_S = 2               # a quiet look while the program is held

GO_DAP_HEAD = (
    "package main\n\nimport (\n\t\"fmt\"\n\t\"os\"\n\t\"strconv\"\n"
    "\t\"time\"\n)\n\nfunc main() {\n"
    "\tos.WriteFile(%(pidfile)s, []byte(strconv.Itoa(os.Getpid())), 0644)\n"
    "\tfmt.Println(\"ready\")\n")
GO_DAP_TICK = 'fmt.Println("TICK", i)'
GO_DAP_TICK_LAST = 'fmt.Println("%s")' % DAP_TICK_LAST_LINE
GO_DAP_TAIL = "\tfmt.Println(\"done\")\n}\n"
RUST_DAP_HEAD = (
    "fn main() {\n"
    "    std::fs::write(%(pidfile)s, std::process::id().to_string()).unwrap();\n"
    "    println!(\"ready\");\n")
RUST_DAP_TICK = 'println!("TICK {}", i)'
RUST_DAP_TICK_LAST = 'println!("%s")' % DAP_TICK_LAST_LINE
RUST_DAP_TAIL = "    println!(\"done\");\n}\n"
DAP_PROGRAM_PARTS = {"go": (GO_DAP_HEAD, GO_DAP_TAIL),
                     "rust": (RUST_DAP_HEAD, RUST_DAP_TAIL)}
DAP_TICK_BODIES = {"go": (GO_DAP_TICK, GO_DAP_TICK_LAST),
                   "rust": (RUST_DAP_TICK, RUST_DAP_TICK_LAST)}


def _dap_middle(case, gate, how):
    """The one line between the "ready" and "done" prints, the way @how
    names it: a hold or a stay of @gate, or a ticker that prints until the
    row opens the gate."""
    lang = case["lang"]
    lines = {"hold": gate.line(lang, fixed_pass=1),
             "stay": gate.stay_line(lang),
             "ticker": gate.ticker_line(lang, *DAP_TICK_BODIES[lang])}
    return lines[how] + "\n"


def _dap_program(case, pidfile, middle):
    """The source text, with the file name of the PID file and @middle in
    it, and the 1-based lines of its "ready" and "done" prints."""
    head, tail = DAP_PROGRAM_PARTS[case["lang"]]
    quoted = '"%s"' % pidfile
    text = (head % {"pidfile": quoted}) + middle + tail
    lines = text.splitlines()
    ready = [i + 1 for i, l in enumerate(lines) if '"ready"' in l][0]
    done = [i + 1 for i, l in enumerate(lines) if '"done"' in l][0]
    return text, ready, done


class DapRun:
    """A session on one adapter's program: its editor, its two lines and the
    file the program writes its PID to.  Between its two lines the program
    does what @how says: "hold" (until the row opens gate 1), "stay" (until
    the row ends) or "ticker" (prints until the row opens gate 1).  With
    @trace the editor writes its trace (what it said on the status row, its
    buffer's records) to self.trace."""

    def __init__(self, tmp_path, adapter, how, trace=False):
        self.case = DAP_CASES[adapter]
        _need(*self.case["need"])
        if self.case["lang"] == "go":
            (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
        self.pidfile = tmp_path / DAP_PIDFILE
        self.gate = program_gate.ProgramGate(tmp_path)
        middle = _dap_middle(self.case, self.gate, how)
        self.text, self.ready, self.done = _dap_program(
            self.case, str(self.pidfile), middle)
        self.trace = str(tmp_path / DAP_TRACE)
        env = dict(self.case["env"])
        if trace:
            env["XWPE_UI_TRACE"] = self.trace
        self.session = WpeSession(
            str(tmp_path), self.text, filename=self.case["file"], wait=2.0,
            env_extra=env or None)

    def pid(self):
        """The program's own PID, from the file it wrote."""
        return int(self.pidfile.read_text())

    def stop_on_ready(self, w, also_done=False, while_starting=None):
        """A breakpoint on the "ready" line (and the "done" line), Ctrl-G R,
        what @while_starting does before the adapter answers, and wait for the
        mark on the first."""
        _go_to_line(w, self.ready)
        w.key(CTRL_G, "b", delay=0.5)
        if also_done:
            _go_to_line(w, self.done)
            w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        if while_starting:
            while_starting()
        assert _wait_for(w, lambda: _mark_line(w) == self.ready,
                         self.case["start_s"]), \
            "the adapter should stop on line %d:\n%s" \
            % (self.ready, _screen(w))


def _run_on_towards_done(run, w):
    """Both breakpoints, stop on the first, then Ctrl-G R: the program runs
    on towards the second."""
    run.stop_on_ready(w, also_done=True)
    w.key(CTRL_G, "r", delay=0.5)


def _kill_program_if_left(run):
    """After a failed row: end the program the adapter left behind, by the
    PID it wrote itself.  The adapter may end the program between the look
    and the kill, as it does once the editor has closed; a program already
    gone is the state this wants."""
    try:
        pid = run.pid()
    except (OSError, ValueError):
        return
    if _process_gone(pid):
        return
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


# @scenario SC-debug-47
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_quit_while_running_leaves_no_program_under_every_adapter(
        tmp_path, adapter):
    """Debug > Quit while the program sleeps ends the adapter and the
    program itself: its PID is gone, not left running under init."""
    run = DapRun(tmp_path, adapter, how="stay")
    try:
        with run.session as w:
            run.stop_on_ready(w)
            w.key(CTRL_G, "r", delay=0.5)
            w._drain(RUNNING_SETTLE_S)
            pid = run.pid()
            assert not _process_gone(pid), "the program should be running"
            w.menu(ALT.DEBUG, "q", delay=0.5)
            assert _wait_for(w, lambda: not _children(w, run.case["child"]),
                             STEP_TIMEOUT_S), \
                "Debug > Quit should end the adapter:\n%s" % _screen(w)
            assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
                "the program (pid %d) should be gone after Quit:\n%s" \
                % (pid, _screen(w))
    finally:
        _kill_program_if_left(run)


# @scenario SC-debug-38
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_continue_to_a_breakpoint_far_away_is_marked_under_every_adapter(
        tmp_path, adapter):
    """Ctrl-G R to a breakpoint the program reaches only when the row lets
    it: the editor takes keys meanwhile, and the stop is marked when it is
    reached.  The editor's keys are what this row guards; the late mark
    already worked with the blocking wait, so it is kept here as a guard."""
    run = DapRun(tmp_path, adapter, how="hold")
    with run.session as w:
        _run_on_towards_done(run, w)
        _says_the_program_is_running(w)
        run.gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == run.done, DAP_FAR_RUN_S), \
            "the stop on line %d should be marked (mark on %s):\n%s" \
            % (run.done, _mark_line(w), _screen(w))
        w.key(CTRL_G, "r", delay=0.5)    # the session goes on: to the end
        assert _wait_for(w, lambda: not _children(w, run.case["child"]),
                         STEP_TIMEOUT_S), \
            "Ctrl-G R after the late stop should run the program out:\n%s" \
            % _screen(w)


# @scenario SC-debug-36
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_keys_reach_the_editor_while_the_program_runs_under_every_adapter(
        tmp_path, adapter):
    """While the program sleeps, Ctrl-G K is refused on the status row with
    the line that says where its input is typed, no Stack window opens, and
    the letters the user types in his file go into the file."""
    run = DapRun(tmp_path, adapter, how="stay")
    try:
        with run.session as w:
            run.stop_on_ready(w)
            w.key(CTRL_G, "r", delay=0.5)
            w._drain(RUNNING_SETTLE_S)
            w.key(CTRL_G, "k", delay=0.8)
            assert _wait_for(w, lambda: TAKES_INPUT_LINE in _screen(w),
                             STEP_TIMEOUT_S), \
                "Ctrl-G K should be refused with %r:\n%s" \
                % (TAKES_INPUT_LINE, _screen(w))
            # with the refusal: we_debug.c e_d_refuse_while_running
            assert " Stack " not in _screen(w), \
                "no Stack window should open:\n%s" % _screen(w)
            w.key(*TYPED_WHILE_RUNNING, delay=0.15)
            w.save()
            assert TYPED_WHILE_RUNNING in w.text(), \
                "typing while the program runs should edit the source"
    finally:
        _kill_program_if_left(run)


# A line as dlv's helper writes it to the terminal dlv was started on.  The
# stand-in in front of dlv prints what its start names, then waits at its gate:
# the editor has shown the line, or only its waiting line, before dlv answers.
DLV_HELPER_LINE = "Got a connection, launched process __debug_bin."
DLV_STARTS = {"slow": "", "says-a-line": DLV_HELPER_LINE}
DLV_START_GATE = 2


def _dlv_run_that_starts(tmp_path, monkeypatch, start):
    """A run whose dlv starts the way @start names; the program stays between
    its two lines."""
    _need(*DAP_CASES["dlv"]["need"])
    bindir = tmp_path / "bin"
    bindir.mkdir()
    monkeypatch.setitem(DAP_CASES["dlv"], "env", {
        "PATH": "%s:%s" % (bindir, os.environ["PATH"])})
    run = DapRun(tmp_path, "dlv", how="stay")
    says = "echo '%s'\n" % DLV_STARTS[start] if DLV_STARTS[start] else ""
    (bindir / "dlv").write_text(
        "#!/bin/sh\n%s%s\nexec '%s' \"$@\"\n"
        % (says, run.gate.line("sh", fixed_pass=DLV_START_GATE),
           shutil.which("dlv")))
    (bindir / "dlv").chmod(0o755)
    return run


def _stop_once_the_start_is_seen(run, w, start):
    """The first stop, with dlv let go only when the editor shows Messages and
    the line of its start."""
    def let_dlv_go():
        assert run.gate.arrived(w, DLV_START_GATE), \
            "the editor should start dlv:\n%s" % _screen(w)
        assert _wait_for(w, lambda: " Messages " in _screen(w) and
                         DLV_STARTS[start] in _screen(w), STEP_TIMEOUT_S), \
            "Messages should show the start:\n%s" % _screen(w)
        run.gate.open(DLV_START_GATE)

    run.stop_on_ready(w, while_starting=let_dlv_go)


# @scenario SC-debug-36
@pytest.mark.parametrize("start", list(DLV_STARTS))
def test_letters_go_to_the_file_however_dlv_starts(tmp_path, monkeypatch,
                                                   start):
    """dlv takes its time, or its helper writes a line of its own to the
    terminal: at the first stop the user is in his file, and what he types
    there while the program runs on goes into the file."""
    run = _dlv_run_that_starts(tmp_path, monkeypatch, start)
    try:
        with run.session as w:
            _stop_once_the_start_is_seen(run, w, start)
            w.key(CTRL_G, "r", delay=0.5)
            w._drain(RUNNING_SETTLE_S)
            w.key(*TYPED_WHILE_RUNNING, delay=0.15)
            w.save()
            assert TYPED_WHILE_RUNNING in w.text(), \
                "typing while the program runs should edit the source"
    finally:
        _kill_program_if_left(run)


# @scenario SC-debug-36
def test_closing_messages_after_a_line_of_dlvs_helper_keeps_the_file_open(
        tmp_path, monkeypatch):
    """The helper's line opened Messages at the start.  Once the program runs
    on from the first stop, F6 and Ctrl-W close Messages: the user was in his
    file, so F6 brings Messages up, and the file's window stays open."""
    run = _dlv_run_that_starts(tmp_path, monkeypatch, "says-a-line")
    title = " %s " % run.case["file"]
    try:
        with run.session as w:
            _stop_once_the_start_is_seen(run, w, "says-a-line")
            w.key(CTRL_G, "r", delay=0.5)
            w._drain(RUNNING_SETTLE_S)
            w.key(F6, delay=0.3)
            w.key(CTRL_W, delay=0.3)
            assert _wait_for(w, lambda: " Messages " not in _screen(w) and
                             title in _screen(w), STEP_TIMEOUT_S), \
                "Messages should be closed and the file open:\n%s" % _screen(w)
    finally:
        _kill_program_if_left(run)


# A watch asked at a stop while the adapter is held with SIGSTOP: any
# expression does, the adapter cannot answer until it is let go.
DAP_HELD_WATCH = "1+1"
DAP_WAITING_FOR_EVALUATE = "to answer `"
DAP_QUIT_LATE = "did not answer `disconnect`"
# What the editor's trace holds for each letter typed into the source.
DAP_TYPED_RECORD = "replay=none change=a"
DAP_RUN_SETTLE_S = 2          # the program has gone on into its sleep


def _dap_adapter_pid(w, run):
    """The adapter's PID: the editor's own child of the adapter's name."""
    pids = _children(w, run.case["child"])
    assert pids, "the adapter should be a child of the editor:\n%s" \
        % _screen(w)
    return pids[0]


def _dap_let_go(pid):
    """Let an adapter held with SIGSTOP go on; nothing once it is gone."""
    if pid is None:
        return
    try:
        os.kill(pid, signal.SIGCONT)
    except ProcessLookupError:
        pass


def _keys_reach_the_editor_while_the_watch_is_owed(w):
    """The adapter owes a watch's value: Ctrl-G K is kept behind the waiting
    line (which names what is waited for and the kept Show stack), no Stack
    window opens meanwhile, and the letters typed in the source window go
    into the file."""
    w.key(CTRL_G, "k", delay=0.5)
    assert _status_row_says(w, DAP_WAITING_FOR_EVALUATE, STEP_TIMEOUT_S), \
        "the waiting line should be on the status row:\n%s" % _screen(w)
    assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
        "the waiting line should end with the kept Show stack:\n%s" \
        % _screen(w)
    # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
    assert " Stack " not in _screen(w), \
        "Ctrl-G K must wait for the adapter's answer:\n%s" % _screen(w)
    w.key(ALT_1, delay=0.4)
    w.key(*TYPED_WHILE_RUNNING, delay=0.15)
    w.save()
    assert TYPED_WHILE_RUNNING in w.text(), \
        "a key typed while the adapter answered did not reach the editor:\n%s" \
        % _screen(w)


# @scenario SC-debug-69
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_keys_reach_the_editor_while_it_answers_under_an_adapter(tmp_path,
                                                                 adapter):
    """At a stop a watch is added while the adapter is held with SIGSTOP, so
    its value is owed: the editor keeps its keys (Ctrl-G K is refused with
    the waiting line, letters go into the file), and once the adapter is let
    go the watch is shown."""
    run = DapRun(tmp_path, adapter, how="stay")
    pid = None
    try:
        with run.session as w:
            run.stop_on_ready(w)
            pid = _dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGSTOP)
            _add_watch(w, DAP_HELD_WATCH)
            _keys_reach_the_editor_while_the_watch_is_owed(w)
            _dap_let_go(pid)
            assert _wait_for(w, lambda: (DAP_HELD_WATCH + ":") in _screen(w),
                             STEP_TIMEOUT_S), \
                "once the adapter answers the watch should be shown:\n%s" \
                % _screen(w)
    finally:
        _dap_let_go(pid)
        _kill_program_if_left(run)


# The Scala adapter lives in the build server, which other sessions may
# share, so it is not held: its watch takes its time in the program instead.
SCALA_SLOW_WATCH_PROG = (
    "object P:\n"
    "  def slow(): Int =\n"
    "    Thread.sleep(8000)\n"
    "    7\n"
    "  def main(args: Array[String]): Unit =\n"
    "    val x = 3\n"
    "    println(x)\n"
)
SCALA_SLOW_WATCH_PROG = program_gate.sleeping_program(
    SCALA_SLOW_WATCH_PROG, "the watch is slow to evaluate: the sleep is what "
    "the row proves")
SCALA_SLOW_WATCH_LINE = 7
SCALA_SLOW_WATCH = "slow()"
SCALA_SLOW_WATCH_S = 90       # the expression is compiled, then sleeps


# @scenario SC-debug-69
def test_scala_keys_reach_the_editor_while_it_answers(tmp_path):
    """At a stop a watch whose value takes seconds to compute is added: the
    editor keeps its keys while the Scala adapter answers (Ctrl-G K is
    refused with the waiting line, letters go into the file), and the
    watch is shown when the answer comes."""
    _need("scala-cli")
    with WpeSession(str(tmp_path), SCALA_SLOW_WATCH_PROG, filename="p.scala",
                    wait=2.0) as w:
        _go_to_line(w, SCALA_SLOW_WATCH_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == SCALA_SLOW_WATCH_LINE,
                         SCALA_START_TIMEOUT_S), \
            "the Scala adapter should stop on line %d:\n%s" \
            % (SCALA_SLOW_WATCH_LINE, _screen(w))
        _add_watch(w, SCALA_SLOW_WATCH)
        _keys_reach_the_editor_while_the_watch_is_owed(w)
        assert _wait_for(w, lambda: (SCALA_SLOW_WATCH + ":") in _screen(w),
                         SCALA_SLOW_WATCH_S), \
            "the watch should be shown when the adapter answers:\n%s" \
            % _screen(w)


# @scenario SC-debug-70
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_quit_while_running_takes_keys_during_disconnect_under_an_adapter(
        tmp_path, adapter):
    """Debug > Quit while the program runs and the adapter is held, so it
    never answers `disconnect`: the editor takes keys at once, while the
    adapter is still there; at Quit's deadline the status row says so and
    the adapter is ended and reaped."""
    run = DapRun(tmp_path, adapter, how="stay", trace=True)
    pid = None
    try:
        with run.session as w:
            run.stop_on_ready(w)
            w.key(CTRL_G, "r", delay=0.5)
            assert run.gate.arrived(w, program_gate.STAY_PASS), \
                "the program should be running, held at its gate"
            pid = _dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGSTOP)
            # One write: Quit, the source window, the letters, Save.  The
            # editor owes Quit's `disconnect` for a time of its own; the keys
            # land inside it on any host, and the trace says which came first.
            w.burst(ALT.DEBUG, "q", ALT_1, *TYPED_WHILE_RUNNING,
                    ALT.FILE, "s")
            assert _wait_for(w, lambda: TYPED_WHILE_RUNNING in w.text(),
                             STEP_TIMEOUT_S), \
                "keys typed while Quit waits for the adapter should edit " \
                "the source:\n%s" % _screen(w)
            gui_owner.trace_order(
                run.trace, DAP_TYPED_RECORD, DAP_QUIT_LATE, STEP_TIMEOUT_S,
                count=len(TYPED_WHILE_RUNNING))
            assert _status_row_says(w, DAP_QUIT_LATE, STEP_TIMEOUT_S), \
                "the status row should say the adapter did not answer:\n%s" \
                % _screen(w)
            assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
                "the adapter should be ended and reaped:\n%s" % _screen(w)
    finally:
        _dap_let_go(pid)
        _kill_program_if_left(run)


DAP_END_KEY_EVERY_S = 0.05    # a key typed this often during the end
DAP_END_BOUND_S = 12          # the save, then at most 6 s for the adapter
DAP_END_WAITED_S = 2.5        # `disconnect` unanswered 2 s, SIGTERM held 1 s


def _type_until_the_editor_ends(w):
    """Type a key every DAP_END_KEY_EVERY_S until the editor has ended;
    returns the seconds it took and the clock ticks it used meanwhile."""
    editor = w.proc.pid
    ticks = {"first": _cpu_ticks(editor)}
    ticks["last"] = ticks["first"]
    watch = gui_owner.Stopwatch()

    def type_a_key_and_see_if_it_ended():
        try:
            os.write(w.master_fd, b"x")
        except OSError:
            pass
        now = _cpu_ticks(editor)
        if now is not None:
            ticks["last"] = now
        return w.proc.poll() is not None

    assert wait_until(w, type_a_key_and_see_if_it_ended, DAP_END_BOUND_S,
                      what="the editor to end while keys are typed",
                      turn_s=DAP_END_KEY_EVERY_S), "the editor did not end"
    return watch.took(), ticks["last"] - ticks["first"]


# @scenario SC-debug-70
def test_keys_during_the_editors_end_neither_cut_its_wait_nor_spin(tmp_path):
    """SIGTERM at a dlv stop with dlv held, so it never answers
    `disconnect`: after the save the editor keeps its loop running until
    the adapter is ended, and keys typed all the while neither end that
    wait early (which would leave the adapter behind) nor keep the editor
    busy."""
    run = DapRun(tmp_path, "dlv", how="stay")
    pid = None
    try:
        with run.session as w:
            run.stop_on_ready(w)
            pid = _dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGSTOP)
            os.kill(w.proc.pid, signal.SIGTERM)
            took, used = _type_until_the_editor_ends(w)
            w.ended_within(STEP_TIMEOUT_S, "the editor to have ended")
            assert took >= DAP_END_WAITED_S, \
                "a key ended the wait for the adapter early (%.2f s)" % took
            assert used < IDLE_CPU_TICKS * took * WAIT_SCALE, \
                "the editor was busy while it ended (%d ticks)" % used
        assert _process_gone(pid), "the editor left the adapter behind"
    finally:
        _dap_let_go(pid)
        _kill_program_if_left(run)


ADAPTER_DIED_FMT = "%s ended unexpectedly (exit status %d)"
SIGNAL_STATUS_BASE = 128      # a status the shell's way: 128 + the signal


def _adapter_died_line(run):
    """The line a session ends with when its adapter was SIGKILLed."""
    return ADAPTER_DIED_FMT % (run.case["child"],
                               SIGNAL_STATUS_BASE + signal.SIGKILL)


# @scenario SC-debug-73
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_adapter_end_is_an_event(tmp_path, adapter):
    """The adapter is killed (SIGKILL) at a stop, then F8: the session ends
    with the line that names the adapter and its exit status, as for a line
    debugger that died, never "End of Debugging"; the status is the one the
    owner of the editor's children reported, and the adapter is reaped."""
    run = DapRun(tmp_path, adapter, how="stay")
    try:
        with run.session as w:
            run.stop_on_ready(w)
            pid = _dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGKILL)
            w.key(F8, delay=0.5)
            expected = _adapter_died_line(run)
            assert _wait_for(w, lambda: expected in _screen(w),
                             STEP_TIMEOUT_S), \
                "the end should say the adapter (pid %d) died:\n%s" \
                % (pid, _screen(w))
            assert "End of Debugging" not in _screen(w), _screen(w)
            assert _mark_line(w) is None, _screen(w)
            assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
                "the killed adapter should be reaped"
    finally:
        _kill_program_if_left(run)


# @scenario SC-debug-74
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_quit_right_after_the_adapter_died_still_says_how(tmp_path, adapter):
    """The adapter is killed at a stop and Debug > Quit is typed the moment
    the editor has reaped it, before the editor has read the end of its
    transport and, often, before the end was reported: the session still
    ends with the line that the adapter died and its exit status.  (Which
    of the two the Quit meets is not under the row's control; the order
    itself, the reaped adapter's status read before Quit lets it go, is
    pinned by test_dap's
    test_an_adapter_reaped_but_not_reported_is_known_gone_with_its_status.)"""
    run = DapRun(tmp_path, adapter, how="stay")
    try:
        with run.session as w:
            run.stop_on_ready(w)
            pid = _dap_adapter_pid(w, run)
            os.kill(pid, signal.SIGKILL)
            assert _wait_for_state(pid, procinfo.GONE, STEP_TIMEOUT_S), \
                "the editor should reap the killed adapter (state %s)" \
                % procinfo.run_state(pid)
            os.write(w.master_fd, (ALT.DEBUG + "q").encode())
            expected = _adapter_died_line(run)
            assert _wait_for(w, lambda: expected in _screen(w),
                             STEP_TIMEOUT_S), \
                "Quit should still say the adapter (pid %d) died:\n%s" \
                % (pid, _screen(w))
            assert "End of Debugging" not in _screen(w), _screen(w)
            assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
                "the killed adapter should be reaped"
    finally:
        _kill_program_if_left(run)


def _wait_for_state(pid, state, timeout):
    """Wait until @pid is in run state @state, looking every POLL_S.

    The owner's wait reads the editor's terminal between two looks, and only
    its master side, which takes what the editor writes; what the editor
    reads (its keys, the adapter's transport) is untouched.  The row that
    calls it types Quit within one poll of the reap, as before, and which of
    the two orders Quit meets is still not under its control."""
    return gui_owner.holds_within(
        lambda: procinfo.run_state(pid) == state,
        "process %d in run state %r" % (pid, state), timeout, poll=POLL_S)


# @scenario SC-debug-18
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_a_stop_while_the_file_manager_is_open_waits_for_it_under_an_adapter(
        tmp_path, adapter):
    """The File Manager is opened while the program runs on towards its
    second breakpoint: the stop arrives under it, is held, and is shown
    with the mark once Esc closes the File Manager."""
    run = DapRun(tmp_path, adapter, how="hold")
    with run.session as w:
        _run_on_towards_done(run, w)
        _open_the_file_manager(w)
        run.gate.open(1)
        assert run.gate.passed(w, 1), "the program never passed its gate"
        w._drain(DAP_QUIET_S)            # the stop arrives under the box
        assert FILE_MANAGER_FIELD in _screen(w), \
            "the File Manager should still be drawn after the stop " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))
        w.key(ESC, delay=0.6)
        assert FILE_MANAGER_FIELD not in _screen(w), \
            "Esc should close the File Manager:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == run.done, STEP_TIMEOUT_S), \
            "Esc should show the stop, mark on line %d (mark on %s):\n%s" \
            % (run.done, _mark_line(w), _screen(w))


# @scenario SC-debug-36
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_output_with_messages_closed_leaves_the_editor_idle_under_an_adapter(
        tmp_path, adapter):
    """Messages is closed while the program prints a line every tenth of a
    second on its way to the second breakpoint: no window opens, the editor
    stays idle, the stop is marked, and everything the program printed is
    on the User Screen (Alt-F5).  The program prints until the row has
    looked, then prints its last line and goes on to the breakpoint."""
    run = DapRun(tmp_path, adapter, how="ticker")
    with run.session as w:
        _run_on_towards_done(run, w)
        w.key(F6, delay=0.3)             # Messages on top, when it is open
        if " Messages " in _screen(w):
            w.key(CTRL_W, delay=0.3)
        assert _wait_for(w, lambda: " Messages " not in _screen(w), START_TIMEOUT_S), \
            "Messages should be closed:\n%s" % _screen(w)
        _assert_idle(w, CPU_SAMPLE_S, "while the program prints")
        assert " Messages " not in _screen(w), \
            "no Messages window should open while the program runs:\n%s" \
            % _screen(w)
        run.gate.open(1)                 # the last line, then the stop
        assert _wait_for(w, lambda: _mark_line(w) == run.done, DAP_FAR_RUN_S), \
            "the stop on line %d should be marked (mark on %s):\n%s" \
            % (run.done, _mark_line(w), _screen(w))
        w.key(ALT_F5, delay=1.0)
        assert _wait_for(w, lambda: DAP_TICK_LAST_LINE in _screen(w),
                         STEP_TIMEOUT_S), \
            "Alt-F5 should show what the program printed:\n%s" % _screen(w)
        w.key("\r", delay=0.8)


# @scenario SC-debug-05
def test_go_to_cursor_as_the_first_command_stops_at_the_cursor_under_dlv(
        tmp_path):
    """Go to cursor before any session starts dlv and runs on to the
    cursor's line, with no breakpoint set.  It stopped at the start of main,
    the adapter's own entry stop.  The program waits at a gate on the way, so
    the row says when it reaches the cursor's line."""
    run = DapRun(tmp_path, "dlv", how="hold")
    with run.session as w:
        _go_to_line(w, run.done)
        w.key(CTRL_G, "u", delay=1.0)
        assert run.gate.arrived(w, 1), \
            "Go to cursor should run the program to its gate, not stop at " \
            "the adapter's entry stop:\n%s" % _screen(w)
        run.gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == run.done,
                         run.case["start_s"]), \
            "Go to cursor should stop on line %d (mark on %s):\n%s" \
            % (run.done, _mark_line(w), _screen(w))
        assert _children(w, "dlv"), "dlv should still run the session"


# @scenario SC-debug-05
def test_go_to_cursor_as_the_first_command_gives_dlv_its_breakpoint_once(tmp_path, monkeypatch):
    """The cursor's breakpoint goes with the start and not again while the
    program runs to main: dlv halts it to take a list, and a halt just there
    was told as a pause, one time in seven on a loaded machine."""
    log, bindir = tmp_path / "dlv.log", tmp_path / "dlvbin"
    _need(*DAP_CASES["dlv"]["need"])
    bindir.mkdir()
    (bindir / "dlv").write_text("#!/bin/sh\nexec '%s' \"$@\" --log --log-output=dap --log-dest='%s'\n"
                                % (shutil.which("dlv"), log))
    (bindir / "dlv").chmod(0o755)
    monkeypatch.setitem(DAP_CASES["dlv"], "env", {"PATH": "%s:%s" % (bindir, os.environ["PATH"])})
    run = DapRun(tmp_path, "dlv", how="hold")
    with run.session as w:
        _go_to_line(w, run.done)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: log.exists() and '"event":"stopped"' in log.read_text(), run.case["start_s"]), _screen(w)
        given = [line for line in log.read_text().split('"event":"stopped"')[0].splitlines()
                 if "from client" in line and '"line":%d}' % run.done in line]
    assert len(given) == 1, "\n".join(given)


# ---- the end of a program under a stdio adapter ---------------------------
#
# A gdb stand-in: answers every request, and after configurationDone says
# the program printed one line, exited with code 3 and terminated.  What it
# does at `disconnect` is its mode: "leave" writes 30 KB of output after the
# answer and exits (gdb's output thread after the writer's answer), "stay"
# answers and goes on, "hang" never answers.
FAKE_GDB_DAP = r'''#!%(python)s -I
import json, os, signal, sys, threading, time
MODE = %(mode)r
out = sys.stdout.buffer
inp = sys.stdin.buffer

def read_message():
    head = b""
    while not head.endswith(b"\r\n\r\n"):
        c = inp.read(1)
        if not c:
            return None
        head += c
    size = int(head.split(b":")[1])
    return json.loads(inp.read(size))

def send(obj):
    data = json.dumps(obj).encode()
    with sending:
        out.write(b"Content-Length: %%d\r\n\r\n" %% len(data) + data)
        out.flush()

def event(name, body=None):
    send(dict(seq=0, type="event", event=name, body=body or {}))

def answer(request, body=None):
    send(dict(seq=0, type="response", request_seq=request["seq"],
              command=request["command"], success=True, body=body or {}))

sending = threading.Lock()
# The modes that stop at a line and then leave the mark "late", write it
# "never", or are "gone" before it.
STOPPING = MODE in ("late", "never", "gone")
stop_line = 2
source = None
MINE = ["see Breakpoint 1 at 0x40: file x.c, line 8.",
        "Breakpoint 1 at 0x10: mine"]

def late_mark():
    for i in range(5):       # longer in all than any one wait for a word
        time.sleep(0.6)
        event("output", {"category": "stdout", "output": "slow %%d\n" %% i})
    for mine in MINE:        # the program's own lines, shaped as gdb's words
        event("output", {"category": "stdout", "output": mine + "\n"})
    event("output", {"category": "stdout", "output": "name? \x1e\x1f\n"})

def gone():
    time.sleep(1.2)          # after the stop is told, before gdb is given up
    os._exit(0)

while True:
    request = read_message()
    if request is None:
        break
    command = request["command"]
    if command == "evaluate" and "os.write(1" in request["arguments"]["expression"]:
        answer(request)      # as gdb does: the mark it was asked to write comes back
        if MODE == "late":
            threading.Thread(target=late_mark, daemon=True).start()
        elif MODE == "gone":
            threading.Thread(target=gone, daemon=True).start()
        elif MODE != "never":
            event("output", {"category": "stdout", "output": "\x1e\x1f\n"})
        continue
    if STOPPING and command == "setBreakpoints":
        source = request["arguments"]["source"]["path"]
    if STOPPING and command == "stackTrace":
        answer(request, {"stackFrames": [{"id": 1, "name": "main", "column": 1,
                                          "line": stop_line,
                                          "source": {"path": source}}]})
        continue
    if STOPPING and command in ("configurationDone", "next"):
        answer(request)
        stop_line += command == "next"
        event("stopped", {"reason": "breakpoint", "threadId": 1})
        continue
    if command == "disconnect":
        if MODE == "hang":
            continue
        answer(request)
        if MODE == "leave":
            for i in range(300):
                event("output", {"category": "stdout",
                                 "output": "%%03d %%s\n" %% (i, "x" * 96)})
            event("output", {"category": "stdout", "output": "LASTWORD\n"})
            os._exit(0)
        continue
    answer(request)
    if command == "configurationDone" and MODE.startswith("close"):
        os.close(1)          # its output closes before the report of its end
        if MODE == "closeexit":
            signal.signal(signal.SIGALRM, lambda *args: os._exit(3))
            signal.setitimer(signal.ITIMER_REAL, 0.3)
        while True:
            signal.pause()
    if command == "configurationDone":
        event("process", {"name": "p", "isLocalProcess": False})
        event("output", {"category": "stdout", "output": "FIRSTWORD\n"})
        event("exited", {"exitCode": 3})
        event("terminated")
if MODE == "stay":
    while True:          # answered, and stays, with or without its input
        signal.pause()
'''
FAKE_GDB_DAP = program_gate.sleeping_program(
    FAKE_GDB_DAP, "a gdb that passes its lines on late is what the rows prove")
END_NOT_ANSWERED = "did not answer"
MARK_REST_LOOKS = 5          # turns of a wait, two seconds or more
MARK_REST_CPU_S = 0.5        # over them: a busy loop takes more, idle none


def _fake_gdb_session(tmp_path, mode, pty=False):
    """A session under the stand-in gdb.  It carries the program's words in its
    messages, as gdb does only when there is no pty to be had, so none is
    given; with @pty the program has its terminal, as a user's does, and the
    stand-in's words are the adapter's own."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    _write_script(bindir / gdb_program(), FAKE_GDB_DAP % {
        "python": sys.executable, "mode": mode})
    _write_script(bindir / "rustc", FAKE_RUSTC)
    env = {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
           "XWPE_DAP_ADAPTER": "gdb"}
    if not pty:
        env["XWPE_TEST_FAULT"] = "openpty:9"
    return WpeSession(str(tmp_path), DAP_RUST_PROG, filename="main.rs",
                      wait=1.5, env_extra=env)


def _stop_under_the_stand_in(w):
    _go_to_line(w, 2)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == 2, START_TIMEOUT_S), \
        "the run should stop at line 2:\n%s" % _screen(w)


def _step_to_line_3(w):
    w.key(F8, delay=0.3)
    assert _wait_for(w, lambda: _mark_line(w) == 3, STEP_TIMEOUT_S), \
        "the step should be taken:\n%s" % _screen(w)


def _assert_at_rest(w):
    used = []

    def calm():
        used.append(procinfo.cpu_seconds(w.proc.pid))
        return len(used) > MARK_REST_LOOKS \
            and used[-1] - used[-1 - MARK_REST_LOOKS] < MARK_REST_CPU_S

    assert _wait_for(w, calm, STEP_TIMEOUT_S), \
        "the editor should come to rest at the stop, CPU so far %s" % used[-8:]


def _a_late_mark_shows_its_text(folder):
    """gdb is slow to pass its lines on: the prompt written before the stop
    is in Messages with no key pressed."""
    with _fake_gdb_session(folder, "late") as w:
        _stop_under_the_stand_in(w)
        assert _wait_for(w, lambda: "name?" in _screen(w), STEP_TIMEOUT_S), \
            "the prompt should be shown at this stop:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "see Breakpoint 1 at" in _screen(w)
                         and "Breakpoint 1 at 0x10: mine" in _screen(w),
                         STEP_TIMEOUT_S), \
            "the program's own lines should be shown whole:\n%s" % _screen(w)
        _assert_at_rest(w)


def _a_mark_that_never_comes_holds_nothing(folder):
    """gdb answers and writes no mark: F8 is taken while the line is due, and
    the editor rests and quits."""
    with _fake_gdb_session(folder, "never") as w:
        _stop_under_the_stand_in(w)
        _step_to_line_3(w)
        _assert_at_rest(w)
        w.key(CTRL_G, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Ctrl-G Q should end the session:\n%s" % _screen(w)


def _an_adapter_gone_while_a_mark_is_due_is_told(folder):
    """gdb leaves while its line is waited for: the editor ends the session
    with no key pressed, takes the mark off the source and does not spin."""
    with _fake_gdb_session(folder, "gone") as w:
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)    # gdb may have left before a look
        assert _wait_for(w, lambda: not _children(w, "gdb")
                         and _mark_line(w) is None, START_TIMEOUT_S), \
            "the session of the adapter that left should be over:\n%s" \
            % _screen(w)
        _assert_at_rest(w)


# @scenario SC-debug-05
def test_the_line_gdb_owes_at_a_stop_late_never_or_lost(tmp_path):
    """A program with no terminal, stopped while gdb still owes the line it
    left unfinished: the line may come late, never, or gdb may leave first."""
    stories = {"late": _a_late_mark_shows_its_text,
               "never": _a_mark_that_never_comes_holds_nothing,
               "gone": _an_adapter_gone_while_a_mark_is_due_is_told}
    for name, story in stories.items():
        folder = tmp_path / name
        folder.mkdir()
        story(folder)


def _run_to_the_program_end(w):
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: "Program exited with code 3" in _screen(w),
                     START_TIMEOUT_S), \
        "Messages should say the program exited with code 3:\n%s" % _screen(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("mode,pty", [("leave", False), ("stay", False), ("stay", True)],
                         ids=["leave", "stay", "stay-with-pty"])
def test_a_normal_end_under_a_stdio_adapter_says_nothing_of_disconnect(
        tmp_path, mode, pty):
    """The program prints, exits and the adapter is done (it left after a
    burst of output, or it stays): Messages ends with the exit once, and no
    line says the adapter did not answer `disconnect`.  With a terminal for the
    program, what the adapter says under "stdout" is not shown as its words."""
    with _fake_gdb_session(tmp_path, mode, pty) as w:
        _run_to_the_program_end(w)
        assert _wait_for(w, lambda: _screen(w).count("Program exited") == 1,
                         STEP_TIMEOUT_S), \
            "the end is told once:\n%s" % _screen(w)
        unwanted = [END_NOT_ANSWERED] + (["FIRSTWORD"] if pty else [])
        assert not _wait_for(w, lambda: any(t in _screen(w) for t in unwanted),
                             DAP_QUIET_S + 3), \
            "a normal end says neither that the adapter did not answer nor, " \
            "with a terminal, the adapter's own words:\n%s" % _screen(w)
        if mode == "leave":
            screen = _screen(w)
            assert "LASTWORD" in screen, \
                "the adapter's last output should be in Messages:\n%s" \
                % screen
            assert screen.index("LASTWORD") < screen.index("Program exited"), \
                "the last output comes before the end:\n%s" % screen


DIED_WITH_STATUS = "gdb ended unexpectedly (exit status 3)"
DIED_NO_STATUS = "gdb ended unexpectedly"


# @scenario SC-debug-73
def test_an_adapter_whose_output_closes_before_its_exit_has_its_status_said(
        tmp_path):
    """The adapter closes its output and exits 300 ms later with status 3:
    the line that says it ended unexpectedly waits for the report of its
    end, so it names the status."""
    with _fake_gdb_session(tmp_path, "closeexit") as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: DIED_WITH_STATUS in _screen(w),
                         START_TIMEOUT_S), \
            "the line should name the status of the adapter's end:\n%s" \
            % _screen(w)


# @scenario SC-debug-73
def test_an_adapter_that_closes_its_output_and_lives_on_is_ended_and_said(
        tmp_path):
    """The adapter closes its output and stays: within the bound the line is
    said without a status, once, and the adapter is gone."""
    with _fake_gdb_session(tmp_path, "closehang") as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: DIED_NO_STATUS in _screen(w),
                         START_TIMEOUT_S), \
            "the end should be said within the bound:\n%s" % _screen(w)
        said = [r for r in _messages_whole(w) if DIED_NO_STATUS in r]
        assert len(said) == 1, "the line is said once:\n%s" % _screen(w)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "the owner should have ended the adapter"


# @scenario SC-debug-05
def test_an_adapter_that_hangs_after_the_program_end_is_told_within_the_bound(
        tmp_path):
    """The adapter never answers `disconnect`: the program's end is still
    told, once, within the bound, and the editor takes keys meanwhile."""
    with _fake_gdb_session(tmp_path, "hang") as w:
        w.key(CTRL_G, "r", delay=1.0)
        w.key(ALT_1, delay=0.4)
        w.key("Q", delay=0.3)               # a key typed during the wait
        assert _wait_for(w, lambda: "Program exited with code 3" in _screen(w),
                         START_TIMEOUT_S), \
            "the end should be told though the adapter never answers:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: _screen(w).count("Program exited") == 1,
                         STEP_TIMEOUT_S), \
            "the end is told once:\n%s" % _screen(w)
        w.save()
        assert "Q" in w.text(), "the key typed during the wait was lost"


# ---- breakpoints of files in other folders and under two names -----------

SUB_GO_MAIN = (
    "package main\n"
    "\n"
    "import (\n"
    "\t\"fmt\"\n"
    "\t\"dapdemo/sub\"\n"
    ")\n"
    "\n"
    "func main() {\n"
    "\tfmt.Println(\"start\")\n"
    "\tsub.Helper()\n"
    "\tfmt.Println(\"end\")\n"
    "}\n"
)
SUB_GO_UTIL = (
    "package sub\n"
    "\n"
    "import \"fmt\"\n"
    "\n"
    "func Helper() {\n"
    "\tfmt.Println(\"in sub helper\")\n"
    "}\n"
)
SUB_GO_END_LINE = 11        # fmt.Println("end") in main.go
SUB_GO_UTIL_LINE = 6        # fmt.Println("in sub helper") in sub/util.go


# @scenario SC-debug-05
def test_a_breakpoint_in_a_file_of_another_folder_stops_there_under_dlv(
        tmp_path):
    """main.go and sub/util.go, a breakpoint in each before Run: the run
    stops in sub/util.go first.  The file was named from the top window's
    folder, so the adapter never found it."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "util.go").write_text(SUB_GO_UTIL)
    with WpeSession(str(tmp_path), SUB_GO_MAIN, filename="main.go",
                    wait=2.0) as w:
        _toggle_breakpoint_at(w, SUB_GO_END_LINE)
        _open_source_in_folder(w, "sub", "util.go")
        _toggle_breakpoint_at(w, SUB_GO_UTIL_LINE)
        w.key(ALT_1, delay=0.5)             # Run from main.go's folder
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "in sub helper"),
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop in sub/util.go first (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))


# @scenario SC-debug-05
def test_a_file_open_under_two_names_keeps_every_marked_line_under_dlv(
        tmp_path):
    """util.go and ln/alias.go, a link to it, each with a breakpoint: the
    adapter has one list for the file, with both lines, so both stop."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    (tmp_path / "util.go").write_text(TWO_GO_UTIL)
    (tmp_path / "ln").mkdir()
    os.symlink("../util.go", str(tmp_path / "ln" / "alias.go"))
    with WpeSession(str(tmp_path), TWO_GO_MAIN, filename="main.go",
                    wait=2.0) as w:
        _open_source_file(w, "util.go")
        _toggle_breakpoint_at(w, TWO_GO_UTIL_LINE)
        _open_source_in_folder(w, "ln", "alias.go")
        _toggle_breakpoint_at(w, TWO_GO_UTIL_EARLY)
        w.key(ALT_1, delay=0.5)             # Run from main.go's folder
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, TWO_GO_EARLY_TEXT),
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop on the alias's line (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, TWO_GO_UTIL_TEXT),
                         START_TIMEOUT_S), \
            "Continue should stop on util.go's line too (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))


# A dlv stand-in that answers every request and writes each one to a log
# (the command, and for setBreakpoints the file and its lines), so a row can
# read what the editor sent and in which order.
RECORDING_DLV = r'''#!%(python)s -I
import json, socket, sys
addr = [a for a in sys.argv if a.startswith("--client-addr=")][0]
host, port = addr.split("=", 1)[1].rsplit(":", 1)
conn = socket.create_connection((host, int(port)))
log = open(%(log)r, "a", buffering=1)
pending = b""

def read_message():
    global pending
    while True:
        if b"\r\n\r\n" in pending:
            head, rest = pending.split(b"\r\n\r\n", 1)
            size = int(head.split(b":")[1])
            if len(rest) >= size:
                pending = rest[size:]
                return json.loads(rest[:size])
        chunk = conn.recv(4096)
        if not chunk:
            return None
        pending += chunk

while True:
    request = read_message()
    if request is None:
        break
    command = request["command"]
    args = request.get("arguments") or {}
    if command == "setBreakpoints":
        lines = [b["line"] for b in args.get("breakpoints", [])]
        log.write("setBreakpoints %%s %%s\n" %% (args["source"]["path"], lines))
    else:
        log.write(command + "\n")
    body = dict(seq=0, type="response", request_seq=request["seq"],
                command=command, success=True, body={})
    data = json.dumps(body).encode()
    conn.sendall(b"Content-Length: %%d\r\n\r\n" %% len(data) + data)
'''
RECORDING_DLV_LOG = "dap-requests.log"


# @scenario SC-debug-05
def test_go_to_cursor_as_the_first_command_goes_to_dlv_with_the_start(
        tmp_path):
    """Ctrl-G U before any session: the cursor's line is in the breakpoints
    the adapter is given before configurationDone, not set afterwards when
    the program may already have passed it."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    log = tmp_path / RECORDING_DLV_LOG
    _write_script(bindir / "dlv", RECORDING_DLV % {
        "python": sys.executable, "log": str(log)})
    env = {"PATH": str(bindir) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), GO_FIRST_CURSOR_PROG, filename="main.go",
                    wait=1.5, env_extra=env) as w:
        _move_down(w, GO_FIRST_CURSOR_LINE - 1)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: log.exists() and
                         "configurationDone" in log.read_text(),
                         STEP_TIMEOUT_S), \
            "the adapter never reached configurationDone:\n%s" % _screen(w)
        before = log.read_text().split("configurationDone")[0]
        wanted = "main.go [%d]" % GO_FIRST_CURSOR_LINE
        assert wanted in before, \
            "the cursor's line should be in the start's breakpoints " \
            "(sent before configurationDone):\n%s" % log.read_text()


GO_FIRST_CURSOR_PROG = (
    "package main\n"
    "\n"
    "func init() {\n"
    "    println(\"init\")\n"
    "}\n"
    "\n"
    "func main() {\n"
    "    println(\"main\")\n"
    "}\n"
)
GO_FIRST_CURSOR_LINE = 4     # println("init"): runs before main.main

def _messages_rows(w):
    """The screen rows from Messages' frame to the bottom, as drawn now."""
    rows = list(w.display(drain=0))
    for i, text in enumerate(rows):
        if " Messages " in text:
            return rows[i:]
    return rows


# @scenario SC-debug-01
def test_the_file_manager_leaves_nothing_drawn_over_messages_after_a_stop(
        tmp_path):
    """At a stop, F3 opens the File Manager and Esc closes it: Messages is
    cell for cell what it was before, from its frame down."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        before = _messages_rows(w)
        w.key(F3, delay=1.2)
        assert _wait_for(w, lambda: _messages_rows(w) != before,
                         STEP_TIMEOUT_S), \
            "F3 should open the File Manager over Messages:\n%s" % _screen(w)
        w.key(ESC, delay=1.0)
        assert _wait_for(w, lambda: _messages_rows(w) == before,
                         STEP_TIMEOUT_S), \
            "closing the File Manager should leave Messages as it was:" \
            "\n--- before\n%s\n--- after\n%s" \
            % ("\n".join(before), "\n".join(_messages_rows(w)))


# The mark on a terminal of eight colours: the colour the driver names for
# the 256-colour terminals (CURRENT_LINE_BG) does not exist there, so the
# mark takes the plain colour of the same hue.
CURRENT_LINE_BG_EIGHT_COLOURS = "green"


# @scenario SC-debug-01
def test_the_stop_is_marked_on_a_terminal_of_eight_colours(tmp_path):
    """On TERM=xterm (eight colours) the stop is still marked on its line,
    in plain green; the driver's bright green is the 256-colour mark and
    never appears there."""
    _need("gcc", "gdb")
    with _c_session(tmp_path, env_extra={"TERM": "xterm"}) as w:
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: w.rows_with_bg(
            CURRENT_LINE_BG_EIGHT_COLOURS), START_TIMEOUT_S), \
            "the stop should be marked in %s on eight colours (colours on " \
            "screen: %s):\n%s" \
            % (CURRENT_LINE_BG_EIGHT_COLOURS,
               [(y, sorted({c.bg for c in w.screen.buffer[y].values()}))
                for y in w.source_rows()], _screen(w))
        rows = w.rows_with_bg(CURRENT_LINE_BG_EIGHT_COLOURS)
        assert rows[0] - 1 == C_BREAK_LINE, \
            "the mark should sit on line %d (rows %s):\n%s" \
            % (C_BREAK_LINE, rows, _screen(w))


JAVA_CALL_LINE = 7          # int y = sq(x);  in JAVA_PROG
JAVA_CALLEE_LINE = 3        # return v * v;   in sq
A68_CALL_LINE = 7           # INT y := sq (x);  in GOTO_A68
A68_CALLEE_LINE = 2         # BEGIN: a68g enters sq on the block's opening


# @scenario SC-debug-01
def test_f7_steps_into_a_called_method_under_jdb(tmp_path):
    """F7 on a call stops inside the called method, as under gdb."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java",
                    wait=1.5) as w:
        _go_to_line(w, JAVA_CALL_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JAVA_CALL_LINE,
                         JDB_START_TIMEOUT_S), \
            "Ctrl-G R should stop on line %d:\n%s" \
            % (JAVA_CALL_LINE, _screen(w))
        assert _step(w, F7, JAVA_CALLEE_LINE), \
            "F7 should stop inside sq() on line %d (mark on %s):\n%s" \
            % (JAVA_CALLEE_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-01
def test_f7_steps_into_a_called_procedure_under_a68g(tmp_path):
    """F7 on a call stops inside the called procedure, as under gdb."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68",
                    wait=1.5) as w:
        _go_to_line(w, A68_CALL_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == A68_CALL_LINE,
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop on line %d:\n%s" \
            % (A68_CALL_LINE, _screen(w))
        assert _step(w, F7, A68_CALLEE_LINE), \
            "F7 should stop inside sq on line %d (mark on %s):\n%s" \
            % (A68_CALLEE_LINE, _mark_line(w), _screen(w))


GOTO_FIRST_PY_LINE = 7      # z = sq(y) in GOTO_PY
GOTO_FIRST_A68_LINE = 8     # INT z := sq (y); in GOTO_A68


# @scenario SC-debug-06
def test_go_to_cursor_as_the_first_command_stops_at_the_cursor_under_pdb(
        tmp_path):
    """Ctrl-G U before any session starts pdb and runs on to the cursor's
    line, with no breakpoint set; a later continue runs to the end."""
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5) as w:
        _move_down(w, GOTO_FIRST_PY_LINE - 1)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GOTO_FIRST_PY_LINE,
                         GOTO_TIMEOUT_S), \
            "Go to cursor should stop on line %d (mark on %s):\n%s" \
            % (GOTO_FIRST_PY_LINE, _mark_line(w), _screen(w))
        assert not _breakpoint_lines(w), \
            "no breakpoint should be left in the margin:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _pdb_ended(w), GOTO_TIMEOUT_S), \
            "a continue should run to the end, not stop again:\n%s" \
            % _screen(w)


# @scenario SC-debug-06
def test_go_to_cursor_as_the_first_command_stops_at_the_cursor_under_a68g(
        tmp_path):
    """Ctrl-G U before any session starts a68g and runs on to the cursor's
    line, with no breakpoint set; a later continue runs to the end."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68",
                    wait=1.5) as w:
        _move_down(w, GOTO_FIRST_A68_LINE - 1)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GOTO_FIRST_A68_LINE,
                         GOTO_TIMEOUT_S), \
            "Go to cursor should stop on line %d (mark on %s):\n%s" \
            % (GOTO_FIRST_A68_LINE, _mark_line(w), _screen(w))
        assert not _breakpoint_lines(w), \
            "no breakpoint should be left in the margin:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "a68g"), GOTO_TIMEOUT_S), \
            "a continue should run to the end, not stop again:\n%s" \
            % _screen(w)


# ---- a Go to cursor start that did not come to be ------------------------

F2 = "\033OQ"                     # Save
BROKEN_GO = (
    "package main\n"
    "\n"
    "func main() {\n"
    "\tx := 3\n"
    "\tprintln(\"a\")\n"
    "\tprintln(\"b\")\n"
    "}\n"
)
BROKEN_GO_CURSOR_LINE = 6          # println("b")
BROKEN_GO_MEND_LINE = 7            # the closing brace: "_ = x" goes above it
BROKEN_GO_ENTRY_LINES = (3, 4)     # where dlv's stop at the start of main is
BROKEN_PY = "x = 3\nprint(x\n\nprint(x)\n"
BROKEN_PY_CURSOR_LINE = 4
BROKEN_PY_MEND_LINE = 3            # the empty line: ")" closes print(x


# @scenario SC-debug-05
def test_a_go_to_cursor_start_that_failed_leaves_the_next_run_alone_under_dlv(
        tmp_path):
    """Go to cursor on Go code that does not build says so; the code is
    mended and saved, Ctrl-G R stops at the start of main.  The cursor's
    breakpoint of the failed start must not make it run on past that stop."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), BROKEN_GO, filename="main.go", wait=2.0,
                    env_extra={"XWPE_UI_TRACE": str(tmp_path / BOX_TRACE_NAME)}) as w:
        _go_to_line(w, BROKEN_GO_CURSOR_LINE)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: "declared and not used: x" in _screen(w),
                         START_TIMEOUT_S), \
            "the compiler's words should be said:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "was not built" in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        _box_takes_enter(w, tmp_path)           # the box that says what to do
        _go_to_line(w, BROKEN_GO_MEND_LINE)
        w.key("_ = x\r", delay=0.4)
        w.key(F2, delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) in BROKEN_GO_ENTRY_LINES,
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop at the start of main, not run on (mark " \
            "on %s):\n%s" % (_mark_line(w), _screen(w))


# @scenario SC-debug-06
def test_a_go_to_cursor_start_that_failed_leaves_the_next_run_alone_under_pdb(
        tmp_path):
    """The same under pdb: a Python file that does not compile, Go to
    cursor, mend, save, Ctrl-G R stops on the first line."""
    _need("python3")
    with WpeSession(str(tmp_path), BROKEN_PY, filename="p.py",
                    wait=1.5) as w:
        _go_to_line(w, BROKEN_PY_CURSOR_LINE)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: "error" in _screen(w).lower(),
                         START_TIMEOUT_S), \
            "the compile error should be said:\n%s" % _screen(w)
        _go_to_line(w, BROKEN_PY_MEND_LINE)
        w.key(")", delay=0.4)
        w.key(F2, delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "Program exited" in _screen(w)
                         or _mark_line(w) is not None, GOTO_TIMEOUT_S), \
            "Ctrl-G R should run:\n%s" % _screen(w)
        assert _mark_line(w) is None, \
            "Ctrl-G R with no breakpoint runs to the end, not to the " \
            "cursor's line of the failed start (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


# A program that waits at a gate line (tests/program_gate.py) between its two
# breakpoints, so after a continue it is running, not stopped, until the row
# lets it go on to the second one.
GATED_C_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  " + program_gate.MARKER + "\n"
    "  x = x + 1;\n"
    "  printf(\"%d\\n\", x);\n"
    "  return 0;\n"
    "}\n"
)
GATED_FIRST_LINE = 5      # int x = 3;
GATED_AFTER_LINE = 7      # x = x + 1;  past the gate
GATED_QUIET_S = 2         # a quiet look: the stop arrives under the window
CTRL_W = "\x17"           # close the window on top


# @scenario SC-debug-18
def test_closing_the_window_while_the_program_runs_keeps_the_editor(
        tmp_path):
    """Ctrl-W closes the source window while gdb's program runs on towards
    the next breakpoint: when it stops, the stop is marked in the file
    opened again, and the editor and gdb are still there.  The stop used to
    be shown through the window that was closed, freed memory."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        w.key(CTRL_W, delay=0.5)
        _let_the_program_stop(w, gate)
        assert _wait_for(w, lambda: _mark_line(w) == GATED_AFTER_LINE,
                         STEP_TIMEOUT_S), \
            "the stop on line %d should be marked after the window closed " \
            "(editor alive: %s):\n%s" \
            % (GATED_AFTER_LINE, w.alive(), _screen(w))
        assert w.alive(), "the editor should still run"
        assert _children(w, "gdb"), "gdb should still run the session"


def _close_every_window(w):
    """Ctrl-W until the desk is empty (only the menu bar is left)."""
    for _ in range(4):
        w.key(CTRL_W, delay=0.5)


# @scenario SC-debug-18
@pytest.mark.parametrize("keys_between", ["none", "esc", "menu"])
def test_a_stop_with_no_window_open_is_shown_under_dlv(tmp_path,
                                                       keys_between):
    """Every window is closed while dlv's program runs towards its second
    breakpoint.  The stop is desk work: it is shown on its own, whatever
    the user did meanwhile (nothing, Esc, the Debug menu opened), the source
    window opens again and the line is marked."""
    run = DapRun(tmp_path, "dlv", how="hold", trace=True)
    with run.session as w:
        run.stop_on_ready(w, also_done=True)
        w.key(CTRL_G, "r", delay=1.0)
        assert run.gate.arrived(w, 1), \
            "the program should wait at its gate:\n%s" % _screen(w)
        _close_every_window(w)
        if keys_between == "esc":
            w.key(ESC, delay=0.4)
        elif keys_between == "menu":
            w.key(ALT.DEBUG, delay=0.4)
        run.gate.open(1)
        if keys_between == "menu":
            # An open menu keeps the stop until it is closed.
            w._drain(DAP_QUIET_S)
            w.key(ESC, delay=0.4)
            w.key(ESC, delay=0.4)
        assert _wait_for(w, lambda: _mark_line(w) == run.done,
                         run.case["start_s"]), \
            _wait_failed(w, "the stop on line %d should be shown with no "
                         "window open (mark on %s)"
                         % (run.done, _mark_line(w)))
        w._drain(DAP_QUIET_S)
        shown = [l for l in gui_owner.read_trace(run.trace).splitlines()
                 if l == "stop shown line %d" % run.done]
        assert len(shown) == 1, \
            "the stop is shown once, not %d times" % len(shown)
        assert _children(w, "dlv"), "dlv should still run the session"


# A program that prints a line every tenth of a second, on its way to the
# next breakpoint, until the row lets it go (one ticker line, on a gate).
TICKING_C_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int i = 0;\n"
    + program_gate.MARKER + "\n"
    "  i = 99;\n"
    "  return 0;\n"
    "}\n"
)
TICKING_FIRST_LINE = 5    # int i = 0;
TICKING_AFTER_LINE = 7    # i = 99;  after the ticker
TICKING_LAST_LINE = "TICK 59"
TICKING_BODY = 'printf("TICK %d\\n", i)'
TICKING_LAST = 'printf("%s\\n")' % TICKING_LAST_LINE
CPU_SAMPLE_S = 2.0


def _cpu_used_over(w, seconds):
    """CPU ticks the editor used while it sat @seconds reading the screen,
    or None when its process is gone."""
    before = _cpu_ticks(w.proc.pid)
    w._drain(seconds)
    after = _cpu_ticks(w.proc.pid)
    if before is None or after is None:
        return None
    return after - before


def _assert_idle(w, seconds, what):
    """The editor used no more CPU over @seconds than an idle one does."""
    used = _cpu_used_over(w, seconds)
    if used is None:
        return
    assert used < IDLE_CPU_TICKS * seconds * WAIT_SCALE, \
        "the editor should be idle %s, used %d ticks in %.1fs" \
        % (what, used, seconds)


# @scenario SC-debug-36
def test_gdb_output_with_messages_closed_leaves_the_editor_idle(tmp_path):
    """Messages is closed while gdb's program prints on its way to the next
    breakpoint: the editor stays idle meanwhile, the stop is marked, and
    everything the program printed is on the User Screen (Alt-F5).  The
    output nobody read kept the pty readable, so the editor woke without
    end and used a whole core until the program stopped."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(TICKING_C_PROG, gate.ticker_line(
        "c", TICKING_BODY, TICKING_LAST))
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _move_down(w, TICKING_FIRST_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        _move_down(w, TICKING_AFTER_LINE - TICKING_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == TICKING_FIRST_LINE,
                         START_TIMEOUT_S), \
            "gdb should stop on line %d:\n%s" % (TICKING_FIRST_LINE, _screen(w))
        w.key(CTRL_G, "r", delay=0.3)
        w.key(F6, delay=0.3)             # Messages on top
        w.key(CTRL_W, delay=0.3)
        assert _wait_for(w, lambda: " Messages " not in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-W should have closed Messages:\n%s" % _screen(w)
        _assert_idle(w, CPU_SAMPLE_S, "while the program prints")
        gate.open(1)                     # the last line, then the stop
        assert _wait_for(w, lambda: _mark_line(w) == TICKING_AFTER_LINE,
                         STEP_TIMEOUT_S), \
            "the stop on line %d should be marked (mark on %s):\n%s" \
            % (TICKING_AFTER_LINE, _mark_line(w), _screen(w))
        w.key(ALT_F5, delay=1.0)
        assert _wait_for(w, lambda: TICKING_LAST_LINE in _screen(w),
                         STEP_TIMEOUT_S), \
            "Alt-F5 should show what the program printed:\n%s" % _screen(w)
        w.key("\r", delay=0.8)


# @scenario SC-debug-13
def test_the_editor_is_idle_after_a_gdb_session_ended(tmp_path):
    """Once the program ran to its end and gdb is gone, the editor sleeps
    until a key: no descriptor of the ended session wakes it."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "gdb should be gone after the program ended:\n%s" % _screen(w)
        _assert_idle(w, CPU_SAMPLE_S, "after the session ended")
        w.key("Q", delay=0.3)
        w.save()
        assert "Q  int x = 3;" in w.text(), \
            "typing after the session should edit the source"


# A java launcher that says a lot before it starts the real VM, as a
# wrapper script that reports its settings would: it prints a line every
# tenth of a second on a gate's ticker (tests/program_gate.py) until the row
# lets it go, then runs the VM.  It prints while jdb starts, before the VM
# connects, and the row is what ends the printing, not a count of ticks.
FAKE_JAVA_TALKS = "#!/bin/sh\n%s\nexec '%s' \"$@\"\n"
JDB_TALK_TICK = 'echo "VMTICK $i"'
JDB_TALK_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 3;\n"
    "        System.out.println(x);\n"
    "    }\n"
    "}\n"
)
JDB_TALK_BREAK_LINE = 3       # int x = 3;
JDB_TALK_QUIET_S = 4          # a quiet look, past the launcher's own start
JDB_TALK_START_S = 30         # javac, the launcher and the VM


# @scenario SC-debug-17
def test_jdb_start_with_messages_closed_leaves_the_editor_idle(tmp_path):
    """Messages is closed while jdb starts and the java launcher prints:
    the editor stays idle, and the start goes on to the stop.  What the
    launcher printed was left unread with Messages closed, so the pty woke
    the editor without end until the VM connected."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    env = _fake_jdk_env(tmp_path, FAKE_JAVA_TALKS % (
        gate.ticker_line("sh", JDB_TALK_TICK, JDB_TALK_TICK), _jdk_java()))
    with WpeSession(str(tmp_path), JDB_TALK_PROG, filename="P.java",
                    wait=2.0, env_extra=env) as w:
        _move_down(w, JDB_TALK_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: WAITING_FOR_JDB in _screen(w),
                         JDB_TALK_START_S), \
            "the start should wait for the VM:\n%s" % _screen(w)
        w.key(CTRL_W, delay=0.5)         # Messages is on top while it starts
        assert _wait_for(w, lambda: " Messages " not in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-W should have closed Messages:\n%s" % _screen(w)
        w._drain(JDB_TALK_QUIET_S)       # the launcher prints, unread, from here
        _assert_idle(w, CPU_SAMPLE_S, "while the java launcher prints")
        gate.open(1)                     # the launcher runs the VM now
        assert _wait_for(w, lambda: _mark_line(w) == JDB_TALK_BREAK_LINE,
                         JDB_TALK_START_S), \
            "the start should go on to the stop on line %d (mark on %s):" \
            "\n%s" % (JDB_TALK_BREAK_LINE, _mark_line(w), _screen(w))


GATED_NEXT_LINE = 8      # printf(...);  one F8 after the second stop
FILE_MANAGER_FIELD = "Name"
ALT_O = "\033o"           # the Options menu
OPTIONS_MENU_ROWS = ("Adjust Colors", "Save Options", "Compiler",
                     "Debugger")
ALT_0 = "\0330"           # the Window list
WINDOW_LIST_TITLE = "Windows"
OPENED_FILE = "q.c"       # a second file, opened from the File Manager
OPENED_FILE_TEXT = "/* opened from the file manager */\nint q;\n"


def _run_on_towards_the_second_stop(w, gate):
    """Stop gdb on GATED_FIRST_LINE, then continue: the program waits at
    @gate's line until the row opens it, and the editor takes keys
    meanwhile."""
    _move_down(w, GATED_FIRST_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    _move_down(w, GATED_AFTER_LINE - GATED_FIRST_LINE)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == GATED_FIRST_LINE,
                     START_TIMEOUT_S), \
        "gdb should stop on line %d:\n%s" % (GATED_FIRST_LINE, _screen(w))
    w.key(CTRL_G, "r", delay=0.5)
    assert gate.arrived(w, 1), "the program never reached its gate"


# The same program for the three line debuggers: a gate between two lines.
NOWIN_PROGRAMS = {
    "gdb": {"text": GATED_C_PROG, "lang": "c", "file": "p.c", "first": 5,
            "after": 7, "need": ("gcc", "gdb"), "child": "gdb",
            "start_s": START_TIMEOUT_S},
    "pdb": {"text": "import os, time\nx = 3\ndef hold():\n"
            + program_gate.MARKER + "\nhold()\nx = x + 1\nprint(x)\n",
            "lang": "py", "file": "p.py", "first": 2,
            "after": 6, "need": ("python3",), "child": "python3",
            "start_s": START_TIMEOUT_S},
    "jdb": {"text": "public class P {\n"
            "    public static void main(String[] a) throws Exception {\n"
            "        int x = 3;\n"
            "        " + program_gate.MARKER + "\n"
            "        x = x + 1;\n"
            "    }\n"
            "}\n", "lang": "java", "file": "P.java", "first": 3,
            "after": 5, "need": ("jdb", "javac"), "child": "jdb",
            "start_s": 25},
    # a68g names no file in its stops: the source is opened again from the
    # path it was started on.
    "a68g": {"text": "INT y := 0;\ny := 1;\n" + program_gate.MARKER +
             "\ny := 2;\nprint ((y, new line))\n",
             "lang": "a68", "file": "p.a68", "first": 2, "after": 4,
             "need": ("a68g",), "child": "a68g", "start_s": START_TIMEOUT_S},
}


# @scenario SC-debug-18
@pytest.mark.parametrize("debugger", sorted(NOWIN_PROGRAMS))
def test_a_stop_with_no_window_open_is_shown_under_the_line_debuggers(
        tmp_path, debugger):
    """Every window is closed while the program runs towards its second
    breakpoint: the stop is shown on its own, the source window opens again
    and the line is marked, with no key typed."""
    spec = NOWIN_PROGRAMS[debugger]
    _need(*spec["need"])
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(spec["text"],
                                                     spec["lang"]),
                    filename=spec["file"], wait=1.5,
                    env_extra={"XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
                    ) as w:
        _go_to_line(w, spec["first"])
        w.key(CTRL_G, "b", delay=0.4)
        _go_to_line(w, spec["after"])
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == spec["first"],
                         spec["start_s"]), \
            "%s should stop on line %d:\n%s" \
            % (debugger, spec["first"], _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert gate.arrived(w, 1), "the program never reached its gate"
        _close_every_window(w)
        gate.open(1)
        assert gate.passed(w, 1), "the program never passed its gate"
        assert _wait_for(w, lambda: _mark_line(w) == spec["after"],
                         STEP_TIMEOUT_S * 2), \
            _wait_failed(w, "the stop on line %d should be shown with no "
                         "window open (mark on %s)"
                         % (spec["after"], _mark_line(w)))
        assert _children(w, spec["child"]), \
            "%s should still run the session" % debugger


# @scenario SC-debug-18
@pytest.mark.parametrize("cols", [80, 40])
def test_a_source_gone_from_the_disk_is_said_under_gdb(tmp_path, cols):
    """Every window is closed and the program's source is taken from the
    disk while the program runs towards its next stop: the row names the file
    and the line and says it is not on this disk, no box opens, and the session
    goes on (it used to skip the file as a library's and run on), on a screen of
    40 columns too."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5, cols=cols) as w:
        _go_to_line(w, GATED_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _go_to_line(w, GATED_AFTER_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GATED_FIRST_LINE,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert gate.arrived(w, 1), "the program never reached its gate"
        _close_every_window(w)
        os.remove(str(tmp_path / "p.c"))
        gate.open(1)
        assert _wait_for(w, lambda: "in p.c:%d, which is not on this disk" % GATED_AFTER_LINE in _bottom_row(w)
                         and "Can't find" not in _screen(w), START_TIMEOUT_S), \
            _wait_failed(w, "the stop in a source gone from the disk should "
                         "say so")
        assert _children(w, "gdb"), "gdb should still run the session"


# A threaded program that runs: a second thread, and a loop in main.
THREAD_GATE_PROG = (
    "#include <pthread.h>\n"
    "#include <unistd.h>\n"
    "volatile int n;\n"
    "static void *run(void *a)\n"
    "{\n"
    "  for (;;)\n"
    "    usleep(1000);\n"
    "  return a;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  pthread_t t;\n"
    "  pthread_create(&t, 0, run, 0);\n"
    "  for (;;)\n"
    "  {\n"
    "    n++;\n"
    "    usleep(1000);\n"
    "  }\n"
    "  return 0;\n"
    "}\n"
)
THREAD_GATE_PROG = program_gate.sleeping_program(
    THREAD_GATE_PROG, "the threads run on their own clock while the row "
    "stops them: the sleep is the subject")
THREAD_GATE_FIRST = 13      # pthread_create(...)
THREAD_GATE_AFTER = 16      # n++;


# @scenario SC-debug-10
def test_a_breakpoint_set_while_a_threaded_program_runs_is_no_signal(tmp_path):
    """Threads make gdb name the interrupt the editor sends to apply a
    breakpoint: Thread 1 "p" received signal SIGINT.  That is the editor's
    own stop, not a signal of the program: no box, and the program then
    stops on the breakpoint."""
    _need("gcc", "gdb")
    folder = tmp_path / ".config" / "xwpe"
    folder.mkdir(parents=True)
    (folder / "xwperc").write_text("[Language/C]\nLibraries : -lpthread\n")    # a library of its own on NetBSD
    with WpeSession(str(tmp_path), THREAD_GATE_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, THREAD_GATE_FIRST)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == THREAD_GATE_FIRST,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.5)
        _go_to_line(w, THREAD_GATE_AFTER)
        w.key(CTRL_G, "b", delay=0.6)
        assert not _wait_for(w, lambda: "SIGINT" in _screen(w), GATED_QUIET_S), \
            "the editor's own interrupt is no signal of the program:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == THREAD_GATE_AFTER,
                         START_TIMEOUT_S), \
            "the program should stop on the new breakpoint (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


ABORT_PROG = (
    "#include <stdlib.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 1;\n"
    "  abort();\n"
    "  return x;\n"
    "}\n"
)
ABORT_LINE = 5              # abort();  the stop is inside libc, below it

# A second thread stops the program: gdb's report then reads Thread 2 "p"
# received signal ..., which the line interface used to take for no signal.
THREAD_PROG = (
    "#include <pthread.h>\n"
    "#include <stdlib.h>\n"
    "static void *run(void *a)\n"
    "{\n"
    "  %s\n"
    "  return a;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  pthread_t t;\n"
    "  pthread_create(&t, NULL, run, NULL);\n"
    "  pthread_join(t, NULL);\n"
    "  return 0;\n"
    "}\n"
)
THREAD_SIGNAL_LINE = 5      # the line of the signal, in the thread
THREAD_MAIN_LINE = 11       # pthread_create(...);  where Run first stops
THREAD_SIGNALS = {"SIGSEGV": "*(volatile int *)0 = 1;", "SIGABRT": "abort();"}


def _compiler_with_threads(tmp_path):
    """The environment in which the editor's compiler links the thread
    library.  The BSDs keep it apart from libc and want it named, as a user
    does in his compiler options."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    for name in ("gcc", "cc"):
        real = shutil.which(name)
        if real:
            tool = bindir / name
            tool.write_text('#!/bin/sh\nexec "%s" "$@" -lpthread\n' % real)
            tool.chmod(0o755)
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", "")}


# @scenario SC-debug-01
@pytest.mark.parametrize("signal_name", sorted(THREAD_SIGNALS))
def test_a_signal_in_a_second_thread_is_named_and_marked(tmp_path,
                                                          signal_name):
    """The program's second thread dies of a signal: a box names it, the
    session goes on and the mark is on the thread's own line (it said
    "Program exited." with no box)."""
    _need("gcc", "gdb")
    text = THREAD_PROG % THREAD_SIGNALS[signal_name]
    with WpeSession(str(tmp_path), text, filename="p.c", wait=1.5,
                    env_extra=_compiler_with_threads(tmp_path)) as w:
        _go_to_line(w, THREAD_MAIN_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == THREAD_MAIN_LINE,
                         START_TIMEOUT_S), \
            "Run should stop on line %d:\n%s" % (THREAD_MAIN_LINE, _screen(w))
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: signal_name in _screen(w),
                         START_TIMEOUT_S), \
            "a box should name %s:\n%s" % (signal_name, _screen(w))
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == THREAD_SIGNAL_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on line %d (mark on %s):\n%s" \
            % (THREAD_SIGNAL_LINE, _mark_line(w), _screen(w))
        assert _children(w, "gdb"), "gdb should still run the session"


# Finish in a thread's own function: gdb lists libc's start_thread above it,
# which has no source here, so, as under pdb and jdb that count only the
# user's frames, the function is the outermost one and Finish says so.
THREAD_BODY_STATEMENT = "volatile int r = 3; r++;"


# FreeBSD's gdb ends a thread's stack with a row at address 0, and NetBSD's
# with rows at whatever numbers lie on the stack: they lie in no library.
# The stand-in passes everything on and writes those rows for whatever the
# system's own gdb lists above the thread library's frame.
THREAD_STACK_ENDS = {"address-zero": "0x0000000000000000",
                     "stray-numbers": "0x0000000000400000 0x000000000e80afff 0x0000000000000000"}
THREAD_STACK_END_GDB = r'''
import os, re, select, signal, subprocess, sys
signal.signal(signal.SIGINT, signal.SIG_IGN)
ends = list(enumerate(os.environ["XWPE_STACK_END"].split(), 2))
end_rows = "".join("#%d  %s in ?? ()\n" % e for e in ends).encode()
end_records = ",".join('frame={level="%d",addr="%s",func="??"}' % e for e in ends).encode() + b"]"
gdb = subprocess.Popen([os.environ["XWPE_REAL_GDB"]] + sys.argv[1:],
                       stdin=subprocess.PIPE, stdout=subprocess.PIPE)
out = gdb.stdout.fileno()
rows = re.compile(rb'^#2  .*\n(?:#\d+  .*\n)*', re.M)
records = re.compile(rb'frame=\{level="2",.*\](?=\r?\n)')


def ended(text):
    return records.sub(end_records, rows.sub(end_rows, text))


held = b""
fds = [0, out]
while out in fds:
    for fd in select.select(fds, [], [])[0]:
        data = os.read(fd, 65536)
        if fd == 0 and data:
            os.write(gdb.stdin.fileno(), data)
        elif fd == 0:
            gdb.stdin.close()
            fds.remove(0)
        elif not data:
            fds.remove(out)
        else:
            held += data
            if held.endswith((b"(gdb) ", b"(gdb) \n")) or b"#" not in held:
                os.write(1, ended(held))
                held = b""
os.write(1, held)
'''


def _gdb_whose_thread_stacks_end(tmp_path, env, stack_end):
    """@env with the stand-in above as gdb, in the folder it puts first."""
    env["XWPE_STACK_END"] = THREAD_STACK_ENDS[stack_end]
    stub = tmp_path / "bin" / gdb_program()
    stub.write_text("#!%s\n%s" % (sys.executable, THREAD_STACK_END_GDB))
    stub.chmod(0o755)
    env["XWPE_REAL_GDB"] = shutil.which(gdb_program())
    return env


# @scenario SC-debug-34
@pytest.mark.parametrize("stack_end", ["the-systems-own", *THREAD_STACK_ENDS])
def test_finish_in_a_threads_own_function_says_it_is_the_outermost(tmp_path,
                                                                   stack_end):
    """However the system's gdb writes the end of a thread's stack.  Taken
    for the user's code, a row with no function sent Finish out of the
    thread's function and on to an address gdb cannot run to, and the session
    hung."""
    _need("gcc", "gdb")
    text = THREAD_PROG % THREAD_BODY_STATEMENT
    env = _compiler_with_threads(tmp_path)
    if stack_end in THREAD_STACK_ENDS:
        env = _gdb_whose_thread_stacks_end(tmp_path, env, stack_end)
    with WpeSession(str(tmp_path), text, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _go_to_line(w, THREAD_SIGNAL_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == THREAD_SIGNAL_LINE,
                         START_TIMEOUT_S), \
            _wait_failed(w, "Run should stop in the thread's function")
        w.key(CTRL_G, "f", delay=0.5)
        assert _wait_for(w, lambda: FINISH_OUTERMOST_LINE in
                         _messages_lines(w), STEP_TIMEOUT_S), \
            "Finish in the thread's function should say so:\n%s" % _screen(w)
        assert _mark_line(w) == THREAD_SIGNAL_LINE, \
            "the session should stay stopped (mark on %s)" % _mark_line(w)


# Finish when the caller is the user's own but its source cannot be read (a
# file moved after the stop, a source compiled under another name), and when
# a library calls the user's function (qsort and its comparison): none of
# them is the outermost frame, and Finish runs.
MOVED_HEADER = ("static int middle(int v)\n{\n  int r = leaf(v);\n"
                "  return r + 1;\n}\n")
MOVED_PROG = (
    "#include <stdio.h>\n"
    "int leaf(int v)\n"
    "{\n"
    "  return v + 1;\n"
    "}\n"
    "#include \"middle.h\"\n"
    "int main(void)\n"
    "{\n"
    "  int q = middle(3);\n"
    "  printf(\"%d\\n\", q);\n"
    "  return 0;\n"
    "}\n")
RENAMED_PROG = (
    "#include <stdio.h>\n"
    "int leaf(int v)\n"
    "{\n"
    "  return v + 1;\n"
    "}\n"
    "#line 1 \"/build/elsewhere/gen.y\"\n"
    "int main(void)\n"
    "{\n"
    "  int q = leaf(3);\n"
    "  printf(\"%d\\n\", q);\n"
    "  return 0;\n"
    "}\n")
QSORT_PROG = (
    "#include <stdlib.h>\n"
    "#include <stdio.h>\n"
    "int cmp(const void *a, const void *b)\n"
    "{\n"
    "  return *(const int *)a - *(const int *)b;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  int v[2] = {2, 1};\n"
    "  qsort(v, 2, sizeof v[0], cmp);\n"
    "  printf(\"%d\\n\", v[0]);\n"
    "  return 0;\n"
    "}\n")
# name, source, the line Run stops on, whether middle.h is written and then
# moved away
FINISH_CALLERS = [
    ("moved-file", MOVED_PROG, 4, True),
    ("renamed-source", RENAMED_PROG, 4, False),
    ("library-callback", QSORT_PROG, 5, False),
]


# @scenario SC-debug-34
@pytest.mark.parametrize("name,source,line,moves", FINISH_CALLERS,
                         ids=[c[0] for c in FINISH_CALLERS])
def test_finish_in_a_function_the_user_called_is_never_the_outermost(
        tmp_path, name, source, line, moves):
    _need("gcc", "gdb")
    if moves:
        (tmp_path / "middle.h").write_text(MOVED_HEADER)
    with WpeSession(str(tmp_path), source, filename="p.c", wait=1.5) as w:
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == line, START_TIMEOUT_S), \
            _wait_failed(w, "Run should stop on line %d" % line)
        if moves:
            os.rename(str(tmp_path / "middle.h"), str(tmp_path / "moved.txt"))
        w.key(CTRL_G, "f", delay=0.5)
        w._drain(NOTHING_MORE_S)
        # with the answer: we_debug.c e_d_gdb_finish_now
        assert FINISH_OUTERMOST_LINE not in _messages_lines(w), \
            "a caller the user wrote is not the outermost frame:\n%s" \
            % _screen(w)


# @scenario SC-debug-01
def test_a_signal_stop_inside_library_code_marks_the_line_that_called_it(
        tmp_path):
    """The program aborts: SIGABRT stops it in the C library, which has no
    source.  A box names the signal; once it is closed the mark is on the
    user's own line, the one that called abort()."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), ABORT_PROG, filename="p.c", wait=1.5,
                    env_extra={"XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
                    ) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == ABORT_LINE - 1,
                         START_TIMEOUT_S), \
            "the first Run should stop at the start of main:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "SIGABRT" in _screen(w),
                         START_TIMEOUT_S), \
            "a box should name the signal that stopped the program:\n%s" \
            % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == ABORT_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on line %d, the caller's (mark on %s):\n%s" \
            % (ABORT_LINE, _mark_line(w), _screen(w))


# FreeBSD throws away what a program wrote last unless it is read before the program is gone: there gdb holds it at
# its exit until the editor has read it, and the terminal of a program under jdb has a process that waits for the
# editor.  The seams give other systems the same.
ENDS_WAIT_FOR_THE_EDITOR = sys.platform.startswith("freebsd")
LAST_WORDS = pytest.mark.parametrize("kept", [False, True], ids=["as-here", "last-words-kept"])
KEEPS_LAST_WORDS = {"XWPE_TEST_FAULT": "gdb-holds-the-end:1,terminal-outlives:1"}


# @scenario SC-debug-18
@LAST_WORDS
def test_the_end_of_the_program_with_no_window_open_ends_the_session(tmp_path, kept):
    """Every window is closed while gdb's program runs on to its end: the
    session ends on its own (gdb is gone) and the editor still takes keys."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5, env_extra=KEEPS_LAST_WORDS if kept else {}) as w:
        _move_down(w, GATED_FIRST_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GATED_FIRST_LINE,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert gate.arrived(w, 1), "the program never reached its gate"
        _close_every_window(w)
        gate.open(1)
        assert _wait_for(w, lambda: not _children(w, "gdb"), START_TIMEOUT_S), \
            _wait_failed(w, "the session should end with the program")
        assert w.alive(), "the editor should still run"


def _let_the_program_stop(w, gate):
    """Let the program go on to its second breakpoint and give the stop a
    quiet look to arrive under whatever the row has opened."""
    gate.open(1)
    assert gate.passed(w, 1), "the program never passed its gate"
    w._drain(GATED_QUIET_S)


def _assert_the_stop_is_shown_and_f8_steps(w, how):
    """The source is on top marked on the stop, and F8 steps from it."""
    assert _wait_for(w, lambda: _mark_line(w) == GATED_AFTER_LINE,
                     STEP_TIMEOUT_S), \
        "%s should show the stop, mark on line %d (mark on %s):\n%s" \
        % (how, GATED_AFTER_LINE, _mark_line(w), _screen(w))
    assert _step(w, F8, GATED_NEXT_LINE), \
        "F8 should mark line %d (mark on %s):\n%s" \
        % (GATED_NEXT_LINE, _mark_line(w), _screen(w))


def _open_the_file_manager(w):
    w.key(F3, delay=0.5)
    assert _wait_for(w, lambda: FILE_MANAGER_FIELD in _screen(w),
                     STEP_TIMEOUT_S), \
        "the File Manager should be open:\n%s" % _screen(w)


# @scenario SC-debug-18
def test_a_stop_while_the_file_manager_is_open_waits_for_it(tmp_path):
    """The File Manager is opened while gdb's program runs on towards
    the next breakpoint.  The stop arrives under it: it must not draw the
    source over the File Manager or leave it open.  After Esc the source
    is on top with the mark on the stop, and F8 steps instead of typing
    into the File Manager's Name field."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        _open_the_file_manager(w)
        _let_the_program_stop(w, gate)
        w.key(ESC, delay=0.6)
        assert FILE_MANAGER_FIELD not in _screen(w), \
            "Esc should close the File Manager the stop arrived under:\n%s" \
            % _screen(w)
        _assert_the_stop_is_shown_and_f8_steps(w, "Esc")


# @scenario SC-debug-18
def test_a_stop_while_the_file_manager_is_open_shows_in_a_file_opened(
        tmp_path):
    """The File Manager is opened while gdb's program runs on towards
    the next breakpoint, and the user opens another file from it, its
    commonest way out.  The File Manager stays drawn whole after the stop
    arrives (the stop used to paint the source over it, the name then
    typed into the hidden box).  Once the file is open the stop is shown
    and F8 steps, instead of 'The program is running' for ever."""
    _need("gcc", "gdb")
    (tmp_path / OPENED_FILE).write_text(OPENED_FILE_TEXT)
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        _open_the_file_manager(w)
        _let_the_program_stop(w, gate)
        assert FILE_MANAGER_FIELD in _screen(w), \
            "the File Manager should still be drawn after the stop " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))
        w.key(OPENED_FILE, delay=0.6)
        w.key("\r", delay=1.2)
        _assert_the_stop_is_shown_and_f8_steps(w, "Opening %s" % OPENED_FILE)
        w.key(ALT_0, delay=0.8)
        assert _wait_for(w, lambda: OPENED_FILE in _screen(w),
                         STEP_TIMEOUT_S), \
            "%s should be open, listed in the Window list:\n%s" \
            % (OPENED_FILE, _screen(w))


# @scenario SC-debug-18
def test_a_stop_while_the_file_manager_is_open_shows_when_switching_away(
        tmp_path):
    """The File Manager is opened while gdb's program runs on towards
    the next breakpoint, and left with F6 instead of Esc.  The stop that
    arrived under it is shown then: the source is marked on the stop and
    F8 steps, instead of 'The program is running' for ever.  This row
    guards the hold itself: without the hold the stop shows at once and
    the row passes too."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        _open_the_file_manager(w)
        _let_the_program_stop(w, gate)
        w.key(F6, delay=1.0)
        _assert_the_stop_is_shown_and_f8_steps(w, "F6")


# @scenario SC-debug-18
def test_a_stop_while_a_menu_is_open_waits_for_it(tmp_path):
    """The Options menu is opened while gdb's program runs on towards
    the next breakpoint.  The stop arrives under the menu: the menu box
    stays drawn whole until Esc (the stop used to switch windows and
    paint the source over it), then the source is on top marked on the
    stop, and F8 steps."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        w.key(ALT_O, delay=0.5)
        _let_the_program_stop(w, gate)
        shown = _screen(w)
        for row in OPTIONS_MENU_ROWS:
            assert row in shown, \
                "the Options menu should still be drawn whole after the " \
                "stop time (missing %r):\n%s" % (row, shown)
        w.key(ESC, delay=0.6)
        _assert_the_stop_is_shown_and_f8_steps(w, "Esc")


# @scenario SC-debug-18
def test_a_stop_while_the_window_list_is_open_waits_for_it(tmp_path):
    """The Window list (Alt-0) is opened while gdb's program runs on
    towards the next breakpoint.  The list has its own key loop: the stop
    used to paint the source over it, and the next keys went to the hidden
    list.  The list stays drawn whole until Esc, then the source is on top
    marked on the stop, and F8 steps."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        w.key(ALT_0, delay=0.8)
        assert _wait_for(w, lambda: WINDOW_LIST_TITLE in _screen(w),
                         STEP_TIMEOUT_S), \
            "the Window list should be open:\n%s" % _screen(w)
        _let_the_program_stop(w, gate)
        assert WINDOW_LIST_TITLE in _screen(w), \
            "the Window list should still be drawn after the stop " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))
        w.key(ESC, delay=1.0)
        _assert_the_stop_is_shown_and_f8_steps(w, "Esc")


ALT_P = "\033p"           # the Project menu
PROJECT_FILE = "demo.prj"
PROJECT_TEXT = "CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tp.c\n"
PROJECT_WINDOW_TITLE = "Project: " + PROJECT_FILE


def _open_the_project_window(w):
    """Project > Open Project, then Enter twice: the picker's Files list,
    then the only project in it."""
    w.key(ALT_P, delay=0.6)
    w.key("p", delay=0.8)
    w.key("\r", delay=0.6)
    w.key("\r", delay=1.0)
    assert PROJECT_WINDOW_TITLE in _above_the_status_row(w), \
        "the Project window should be open:\n%s" % _screen(w)


def _above_the_status_row(w):
    """The screen without its status row, which names the open project
    whichever window is on top."""
    return "\n".join(w.display(drain=0)[:-1])


# @scenario SC-debug-18
def test_a_stop_while_the_project_window_is_open_waits_for_it(tmp_path):
    """The Project window is opened while gdb's program runs on towards
    the next breakpoint.  It has its own key loop, like the Window
    list: the stop used to paint the source over it, and F8 then went to
    the hidden window.  It stays drawn until Esc, then the source is on
    top marked on the stop, and F8 steps."""
    _need("gcc", "gdb")
    (tmp_path / PROJECT_FILE).write_text(PROJECT_TEXT)
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GATED_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _run_on_towards_the_second_stop(w, gate)
        _open_the_project_window(w)
        _let_the_program_stop(w, gate)
        assert PROJECT_WINDOW_TITLE in _above_the_status_row(w), \
            "the Project window should still be drawn after the stop " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))
        w.key(ESC, delay=1.0)
        _assert_the_stop_is_shown_and_f8_steps(w, "Esc")


C_CURSOR_FIRST_LINE = 11  # x = y + 1;  the cursor for Go to cursor
C_CURSOR_NEXT_LINE = 12   # return 0;  the line after the cursor's


def _go_to_cursor_as_the_first_command(w):
    """No breakpoint, cursor on line 11, Ctrl-G U before any session."""
    _move_down(w, C_CURSOR_FIRST_LINE - 1)
    w.key(CTRL_G, "u", delay=1.0)


# @scenario SC-debug-05
def test_go_to_cursor_as_the_first_command_starts_a_session_that_works(
        tmp_path):
    """Go to cursor before any session starts gdb and runs on to the
    cursor's line, and the session goes on: F8 marks the next line.  The
    session used to wait for ever: the start breakpoint's removal was sent
    while the program ran, and its answer swallowed the stop.  It then
    stopped at main and never reached the cursor."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _go_to_cursor_as_the_first_command(w)
        assert _wait_for(w, lambda: _mark_line(w) == C_CURSOR_FIRST_LINE,
                         START_TIMEOUT_S), \
            "Go to cursor should start the session and stop on line %d " \
            "(mark on %s):\n%s" \
            % (C_CURSOR_FIRST_LINE, _mark_line(w), _screen(w))
        assert _children(w, "gdb"), "gdb should still run the session"
        assert _step(w, F8, C_CURSOR_NEXT_LINE), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (C_CURSOR_NEXT_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-05
def test_go_to_cursor_as_the_first_command_stops_at_the_cursor(tmp_path):
    """Borland's F4 before any session runs to the cursor's line."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _go_to_cursor_as_the_first_command(w)
        assert _wait_for(w, lambda: _mark_line(w) == C_CURSOR_FIRST_LINE,
                         START_TIMEOUT_S), \
            "Go to cursor should stop on line %d (mark on %s):\n%s" \
            % (C_CURSOR_FIRST_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-05
def test_go_to_cursor_as_the_first_command_into_a_called_function(tmp_path):
    """The cursor is inside sq, which main calls: Go to cursor before any
    session runs on and stops on that line, the session alive.  It ran the
    program to its end, because gdb's until stops only in the frame that
    runs or an outer one."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _move_down(w, C_CALLEE_LINE - 1)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == C_CALLEE_LINE,
                         START_TIMEOUT_S), \
            "Go to cursor should stop on line %d in sq (mark on %s):\n%s" \
            % (C_CALLEE_LINE, _mark_line(w), _screen(w))
        assert _children(w, "gdb"), "gdb should still run the session"


# @scenario SC-debug-05
def test_go_to_cursor_at_a_stop_into_a_called_function(tmp_path):
    """Stopped in main before the call, the cursor moved up into sq: Go to
    cursor stops on that line.  until ran past it, to the end."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        for _ in range(C_BREAK_LINE - C_CALLEE_LINE):
            w.key(UP, delay=0.1)
        w.key(CTRL_G, "u", delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == C_CALLEE_LINE,
                         STEP_TIMEOUT_S), \
            "Go to cursor should stop on line %d in sq (mark on %s):\n%s" \
            % (C_CALLEE_LINE, _mark_line(w), _screen(w))
        assert _children(w, "gdb"), "gdb should still run the session"


# A program in two source files: main in p.c calls bb, which p.c takes in
# from b.c.  Line 5 of b.c is inside bb; line 5 of p.c is main's first line,
# where the session stops, so a line number read in the wrong file runs on
# to the end of the program.
TWO_FILE_MAIN_C = (
    "#include <stdio.h>\n"
    "#include \"b.c\"\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  int y = bb(x);\n"
    "  printf(\"OUTMARK %d\\n\", y);\n"
    "  return 0;\n"
    "}\n"
)
TWO_FILE_SECOND_C = (
    "int bb(int v)\n"
    "{\n"
    "  int r = v;\n"
    "  r = r + 1;\n"
    "  r = r * 2;\n"
    "  return r;\n"
    "}\n"
)
TWO_FILE_BREAK_LINE = 5    # int x = 3;  in p.c
TWO_FILE_TARGET_LINE = 5   # r = r * 2;  in b.c
TWO_FILE_TARGET_TEXT = "r = r * 2;"


def _marked_text(w):
    """The text of the screen row carrying the current-line mark, or None.

    A window opened over the first one sits a row lower, so its marked
    line number cannot be read from the screen row; its text can."""
    rows = w.rows_with_bg(CURRENT_LINE_BG)
    if not rows:
        return None
    return w.display(drain=0)[rows[0]]


# @scenario SC-debug-05
def test_go_to_cursor_in_another_source_file_stops_there(tmp_path):
    """Stopped in p.c, the user opens b.c and puts the cursor inside bb:
    Go to cursor stops on that line of b.c.  The bare line number was read
    in p.c, the file the program was stopped in."""
    _need("gcc", "gdb")
    (tmp_path / "b.c").write_text(TWO_FILE_SECOND_C)
    with WpeSession(str(tmp_path), TWO_FILE_MAIN_C, filename="p.c",
                    wait=1.5) as w:
        _move_down(w, TWO_FILE_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == TWO_FILE_BREAK_LINE,
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop on line %d of p.c:\n%s" \
            % (TWO_FILE_BREAK_LINE, _screen(w))
        w.key(F3, delay=1.2)
        w.key("b.c", delay=0.6)
        w.key("\r", delay=1.2)
        _move_down(w, TWO_FILE_TARGET_LINE - 1)
        w.key(CTRL_G, "u", delay=0.3)
        assert _wait_for(w, lambda: TWO_FILE_TARGET_TEXT
                         in (_marked_text(w) or ""), STEP_TIMEOUT_S), \
            "Go to cursor should stop on line %d of b.c (mark on %r):\n%s" \
            % (TWO_FILE_TARGET_LINE, _marked_text(w), _screen(w))
        assert _children(w, "gdb"), "gdb should still run the session"


REFUSED_SOURCE_COLS = 200   # wide: the sentence names the whole path of b.c
GDBINIT_BASENAMES = "set filename-display basename\n"
REFUSED_SOURCE_SAID = "Cannot open source"
REFUSED_SOURCE_WHY = "Permission denied"


SENTENCE_ROOM = 60          # "Cannot open source " and ": Permission denied." around the path


def _refused_source_cols(tmp_path):
    """Columns wide enough for the status row to hold the sentence whole."""
    return max(REFUSED_SOURCE_COLS, len(str(tmp_path)) + SENTENCE_ROOM)


def _refused_source_said(w):
    screen = _screen(w)
    return REFUSED_SOURCE_SAID in screen and REFUSED_SOURCE_WHY in screen


def _window_titled(w, name):
    """True when a window titled @name is drawn: its name sits between the
    frame's line characters."""
    return re.search(r"q %s q" % re.escape(name), _screen(w)) is not None


def _stop_in_a_source_the_system_refuses(tmp_path, w):
    """Stopped in main (p.c), b.c made unreadable, then F8 and F7 into bb:
    the stop is in the file the editor may not read."""
    file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
    _stop_on(w, TWO_FILE_BREAK_LINE)
    os.chmod(str(tmp_path / "b.c"), 0o000)
    w.key(F8, delay=1.0)
    w.key(F7, delay=1.0)


# @scenario SC-debug-05
def test_a_stop_in_a_source_the_system_refuses_is_said_once_on_the_status_row(tmp_path):
    """Stopped in p.c, b.c becomes 0000 and F7 steps into bb: the status row
    says "Cannot open source <path>: Permission denied." and no window opens
    for b.c.  Two more stops in b.c say nothing new and leave no box waiting:
    Ctrl-G Q then ends gdb at once (a pending box would have taken the key).
    On the unfixed tree a padlocked empty b.c window opened and nothing was
    said."""
    _need("gcc", "gdb")
    file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
    (tmp_path / "b.c").write_text(TWO_FILE_SECOND_C)
    with WpeSession(str(tmp_path), TWO_FILE_MAIN_C, filename="p.c",
                    wait=1.5, cols=_refused_source_cols(tmp_path)) as w:
        try:
            _stop_in_a_source_the_system_refuses(tmp_path, w)
            assert _wait_for(w, lambda: _refused_source_said(w), STEP_TIMEOUT_S), \
                "the stop in b.c should say why it is not shown:\n%s" % _screen(w)
            assert not _window_titled(w, "b.c"), \
                "no window should open for b.c:\n%s" % _screen(w)
            w.key(F8, delay=1.0)
            w._drain(RUNNING_SETTLE_S)          # the stop has been shown by now
            assert not _refused_source_said(w), \
                "a second stop in the same file said it again:\n%s" % _screen(w)
            w.key(F8, delay=1.0)
            w._drain(RUNNING_SETTLE_S)
            assert not _refused_source_said(w), \
                "a third stop in the same file said it again:\n%s" % _screen(w)
            assert not _window_titled(w, "b.c"), \
                "still no window for b.c:\n%s" % _screen(w)
            w.key(CTRL_G, "q", delay=0.8)
            assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
                "Ctrl-G Q should end gdb, so no box was waiting:\n%s" % _screen(w)
        finally:
            os.chmod(str(tmp_path / "b.c"), 0o600)


# @scenario SC-debug-05
def test_a_frame_picked_in_the_stack_window_in_a_refused_source_gets_a_box(tmp_path):
    """Stopped in bb of b.c (0000), Ctrl-G K, Enter on the top frame: the user
    asked for that source, so a box says "Cannot open source" and the reason,
    though the stop already said it on the status row; no window opens for
    b.c.  (The Alt-Q D twin needs a language server that indexed a header
    that is then made unreadable: a manual line until such a row exists.)

    gdb shows the file names of its frames by their base name here (the
    test HOME is the work folder): a long path that wraps over several rows
    of the Stack window is a different matter, not what this row is about,
    so the row holds for any length of the folder's path."""
    _need("gcc", "gdb")
    file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
    (tmp_path / "b.c").write_text(TWO_FILE_SECOND_C)
    (tmp_path / ".gdbinit").write_text(GDBINIT_BASENAMES)
    with WpeSession(str(tmp_path), TWO_FILE_MAIN_C, filename="p.c",
                    wait=1.5, cols=_refused_source_cols(tmp_path)) as w:
        try:
            _stop_in_a_source_the_system_refuses(tmp_path, w)
            assert _wait_for(w, lambda: _refused_source_said(w), STEP_TIMEOUT_S), \
                "the stop in b.c should say why it is not shown:\n%s" % _screen(w)
            w.key(CTRL_G, "k", delay=0.8)
            assert _wait_for(w, lambda: "#0  " in _screen(w), STEP_TIMEOUT_S), \
                "Ctrl-G K should list the frames:\n%s" % _screen(w)
            w.key("\r", delay=1.5)
            assert _wait_for(w, lambda: _refused_source_said(w), STEP_TIMEOUT_S), \
                "Enter on the frame should raise a box naming the source:\n%s" % _screen(w)
            w.key("\r", delay=0.8)
            assert not _window_titled(w, "b.c"), \
                "still no window for b.c:\n%s" % _screen(w)
        finally:
            os.chmod(str(tmp_path / "b.c"), 0o600)


# A function that stays at a gate line (tests/program_gate.py) the row never
# opens before it returns, so Finish and Go to cursor leave the program
# running, not stopped.
LONG_LEAF_C_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "static int leaf(int v)\n"
    "{\n"
    "  int r = v * 2;\n"
    + program_gate.STAY_MARKER + "\n"
    "  return r;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  int x = leaf(2);\n"
    "  printf(\"%d\\n\", x);\n"
    "  return 0;\n"
    "}\n"
)
LONG_LEAF_FIRST_LINE = 5   # int r = v * 2;  inside leaf
LONG_LEAF_AFTER_LINE = 7   # return r;  past the stay


def _long_leaf(tmp_path):
    """The gate of @tmp_path and LONG_LEAF_C_PROG with its stay line filled
    in, so a row that lets the program run on can ask the gate whether the
    program is held there instead of guessing by a drain."""
    gate = program_gate.ProgramGate(tmp_path)
    return gate, _gated_program(gate, LONG_LEAF_C_PROG, "c")


# @scenario SC-debug-18
def test_debug_quit_during_a_long_finish_under_gdb(tmp_path):
    """Stopped inside a function that sleeps, Finish (Ctrl-G F) lets the
    program run; Debug > Quit from the menu then ends gdb and the editor
    stays.  Finish used to wait for the stop in a loop that read no key."""
    _need("gcc", "gdb")
    gate, prog = _long_leaf(tmp_path)
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stop_on(w, LONG_LEAF_FIRST_LINE)
        w.key(CTRL_G, "f", delay=0.5)
        assert gate.arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line:\n%s" % _screen(w)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Debug > Quit should end gdb during Finish:\n%s" % _screen(w)
        assert w.alive(), "the editor should still run"


# @scenario SC-debug-18
def test_keys_are_refused_during_a_long_finish_under_gdb(tmp_path):
    """While Finish runs the program, F8 is refused with the line that says
    the program is running, and gdb keeps the session."""
    _need("gcc", "gdb")
    gate, prog = _long_leaf(tmp_path)
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stop_on(w, LONG_LEAF_FIRST_LINE)
        w.key(CTRL_G, "f", delay=0.5)
        assert gate.arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line:\n%s" % _screen(w)
        w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "F8 should say the program is running:\n%s" % _screen(w)
        assert _children(w, "gdb"), "gdb should still run the session"


# @scenario SC-debug-05
def test_debug_quit_during_a_long_go_to_cursor_under_gdb(tmp_path):
    """Go to cursor over a function that sleeps lets the program run;
    Debug > Quit from the menu ends gdb and the editor stays.  The run
    used to wait for the stop in a loop that read no key."""
    _need("gcc", "gdb")
    gate, prog = _long_leaf(tmp_path)
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stop_on(w, LONG_LEAF_FIRST_LINE)
        _move_down(w, LONG_LEAF_AFTER_LINE - LONG_LEAF_FIRST_LINE)
        w.key(CTRL_G, "u", delay=0.5)
        assert gate.arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line:\n%s" % _screen(w)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Debug > Quit should end gdb during Go to cursor:\n%s" \
            % _screen(w)
        assert w.alive(), "the editor should still run"


def _cursor_row_text(w):
    """The screen row the cursor is on."""
    return w.display(drain=0)[w.screen.cursor.y]


# @scenario SC-debug-33
def test_gdb_stack_enter_follows_a_row_longer_than_the_reader_holds(
        tmp_path):
    """Stopped in leaf, Ctrl-G K, Enter on the frame of the long-named
    function (a row of over 12000 bytes, wrapped over many window lines,
    its path among them) marks the call in it (the row was refused as having
    no source)."""
    _need("gcc", "gdb")
    with _long_name_session(tmp_path, cols=STACK_COLS) as w:
        _stop_on(w, LONG_NAME_BREAK_LINE)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: "#1  " in _screen(w), STEP_TIMEOUT_S), \
            "Ctrl-G K should list the long frame:\n%s" % _screen(w)
        for _ in range(PGDN_MAX):
            if "#1  " in _cursor_row_text(w):
                break
            w.key(DOWN, delay=0.1)
        assert "#1  " in _cursor_row_text(w), \
            "the cursor should reach the long frame's row:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == LONG_NAME_BODY_LINE,
                         STEP_TIMEOUT_S), \
            "Enter on the long frame should mark line %d (mark on %s):\n%s" \
            % (LONG_NAME_BODY_LINE, _mark_line(w), _screen(w))


# A C program two calls deep (main calls mid, mid calls leaf) in a folder
# whose path is long, and no init file of its own: these rows are about the
# rows gdb prints by itself.  gdb takes its terminal to be 80 columns wide
# when the editor talks to it over a pipe, and a frame row that does not fit
# comes back broken in two, its "at <path>:<line>" on a row with no "#" on
# it, so the "#N" row above names no source at all.
LONG_ROW_PATH_BYTES = 210    # over the 80 columns gdb wraps at, with its frame
LONG_ROW_ROWS = 40           # the whole listing fits, so no paging is needed
LONG_ROW_STACK_PROG = (
    "int leaf(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
    "int mid(int v)\n"
    "{\n"
    "  return leaf(v) + 1;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  return mid(3);\n"
    "}\n"
)
LONG_ROW_BREAK_LINE = 3       # return v * v;  in leaf, two calls deep
LONG_ROW_CALLER_LINE = 7      # return leaf(v) + 1;  the line frame #1 names
LONG_ROW_CALLER_FRAME = "#1  "   # the frame of the long-path file to follow
NOSOURCE_SAID = "No Source-Code"   # Enter on a row that names no source
ERROR_BOX_TITLE = "Error"          # the header of the editor's error box


def _stop_two_calls_deep_under_a_long_path(w):
    """Stopped in leaf, two calls deep, with the Stack window open and its
    caller's frame listed."""
    _stop_on(w, LONG_ROW_BREAK_LINE)
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: LONG_ROW_CALLER_FRAME in _screen(w),
                     STEP_TIMEOUT_S), \
        "Ctrl-G K should list the caller's frame:\n%s" % _screen(w)


def _cursor_on_the_caller_frame(w):
    """Move the Stack window's cursor down to the caller's frame row and say
    whether it got there."""
    for _ in range(PGDN_MAX):
        if LONG_ROW_CALLER_FRAME in _cursor_row_text(w):
            return True
        w.key(DOWN, delay=0.1)
    return LONG_ROW_CALLER_FRAME in _cursor_row_text(w)


def _follow_the_caller_frame(w):
    """Enter on the caller's frame: the source window of the long-path file
    shows that frame's own line marked."""
    assert _cursor_on_the_caller_frame(w), \
        "the cursor should reach the caller's frame row:\n%s" % _screen(w)
    w.key("\r", delay=0.8)
    assert _wait_for(w, lambda: _mark_line(w) == LONG_ROW_CALLER_LINE,
                     STEP_TIMEOUT_S), \
        "Enter on the caller's frame should mark line %d (mark on %s):\n%s" \
        % (LONG_ROW_CALLER_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-33
def test_gdb_stack_enter_follows_a_frame_whose_row_gdb_broke(tmp_path,
                                                             gdb_interface):
    """Stopped two calls deep in a file whose path is long, Ctrl-G K, Enter
    on the caller's frame: that file's source window shows the caller's line
    marked.  gdb broke the frame's row at the 80 columns it takes its
    terminal to have, and the row the editor kept for the "#1" line then
    named no source, so Enter said "No Source-Code" instead."""
    _need("gcc", "gdb")
    name = _deep_name(tmp_path, "p.c", LONG_ROW_PATH_BYTES)
    with WpeSession(str(tmp_path), LONG_ROW_STACK_PROG, filename=name,
                    wait=1.5, cols=STACK_COLS, rows=LONG_ROW_ROWS) as w:
        _stop_two_calls_deep_under_a_long_path(w)
        _follow_the_caller_frame(w)
        assert NOSOURCE_SAID not in _screen(w), \
            "the frame names its source, so no box should say otherwise:\n%s" \
            % _screen(w)
        assert _children(w, "gdb"), "gdb should still run the session"


# @scenario SC-debug-33
def test_gdb_stack_enter_over_the_console_opens_no_error_box(tmp_path):
    """The same frame followed over gdb's line interface, the one that reads
    the rows gdb itself printed: Enter opens no box at all, empty or not, and
    the caller's line is marked.  Over the machine interface the editor reads
    the frames out of records it never wraps, so this row speaks the line
    interface only."""
    _need("gcc", "gdb")
    name = _deep_name(tmp_path, "p.c", LONG_ROW_PATH_BYTES)
    with WpeSession(str(tmp_path), LONG_ROW_STACK_PROG, filename=name,
                    wait=1.5, cols=STACK_COLS, rows=LONG_ROW_ROWS,
                    env_extra={GDB_INTERFACE_ENV: GDB_LINE_ONLY}) as w:
        _stop_two_calls_deep_under_a_long_path(w)
        _follow_the_caller_frame(w)
        assert ERROR_BOX_TITLE not in _screen(w), \
            "Enter on the frame should open no Error box:\n%s" % _screen(w)
        assert _no_modal(w), \
            "no box should be left waiting for a key:\n%s" % _screen(w)
        assert _children(w, "gdb"), "gdb should still run the session"


# The Stack window names a frame's file by its last name and line, as VS Code
# and CLion do, and keeps the whole path for Enter.  The folder of the source
# is long, so a row that held the path would fill the window.
FRAME_FOLDER_BYTES = 303
FRAME_ROW_FILE_RE = r"#%d  (?:0x[0-9a-f]+ in )?\S+ \(.*?\) at (\S+)"
FRAME_LIBRARY_RE = r"#\d+  0x[0-9a-f]+ in \S+ \(\) from +(\S+)"
FRAME_LIBRARY_NAME = "libcb.so"
FRAME_LIBRARY_SOURCE = "int run(int (*f)(int)) { return f(3); }\n"
FRAME_LIBRARY_BUILD_S = 60       # one compile of that file
FRAME_CALLBACK_BREAK_LINE = 4
# A callback that a library not built with debug information calls: the frame
# of the library has no source, and gdb names the library it is in.  The
# library is loaded by its whole path, which is made at the row's start.
FRAME_CALLBACK_PROG = (
    "#include <dlfcn.h>\n"
    "static int cb(int v)\n"
    "{\n"
    "  return v + 1;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  void *h = dlopen(\"%s\", RTLD_NOW);\n"
    "  int (*run)(int (*)(int)) = (int (*)(int (*)(int)))dlsym(h, \"run\");\n"
    "  return run(cb);\n"
    "}\n"
)


def _build_the_library(tmp_path):
    """libcb.so, built without debug information in a folder
    FRAME_FOLDER_BYTES deep; its whole path."""
    source = tmp_path / "libcb.c"
    source.write_text(FRAME_LIBRARY_SOURCE)
    deep = deep_folder.at_least(tmp_path, FRAME_FOLDER_BYTES,
                                leaf=FRAME_LIBRARY_NAME)
    library = os.path.join(deep, FRAME_LIBRARY_NAME)
    gui_owner.run_tool(["gcc", "-shared", "-fPIC", "-o", library, str(source)],
                       FRAME_LIBRARY_BUILD_S, check=True)
    return library


def _deep_source(tmp_path, leaf):
    """The relative name of @leaf in a folder FRAME_FOLDER_BYTES deep (or one
    level under a test folder that is longer already); the folders are made."""
    deep = deep_folder.at_least(tmp_path, FRAME_FOLDER_BYTES, leaf=leaf)
    return os.path.relpath(os.path.join(deep, leaf), str(tmp_path))


def _frame_file_shown(w, number):
    """What follows "at " in the Stack row of frame @number ("p.c:3"), or
    None while the window shows no such row."""
    found = re.search(FRAME_ROW_FILE_RE % number, _screen(w))
    return found.group(1) if found else None


def _frame_libraries_shown(w):
    """The library name after "from " of every Stack row that has one."""
    return re.findall(FRAME_LIBRARY_RE, _screen(w))


# @scenario SC-debug-33
def test_gdb_stack_row_names_the_frames_file_by_its_last_name(tmp_path):
    """Stopped two calls deep in a file under a folder of 300 bytes or more,
    Ctrl-G K lists each frame as function, "at", file name and line, never
    the folder: the Stack window is a third of the screen and a row that
    held the path took most of it."""
    _need("gcc", "gdb")
    name = _deep_source(tmp_path, "p.c")
    with WpeSession(str(tmp_path), LONG_ROW_STACK_PROG, filename=name,
                    wait=1.5, cols=STACK_COLS, rows=LONG_ROW_ROWS) as w:
        _stop_two_calls_deep_under_a_long_path(w)
        for number, shown in ((0, "p.c:3"), (1, "p.c:7"), (2, "p.c:11")):
            assert _wait_for(w, lambda: _frame_file_shown(w, number) == shown,
                             STEP_TIMEOUT_S), \
                "frame #%d should read \"at %s\", it reads %r:\n%s" \
                % (number, shown, _frame_file_shown(w, number), _screen(w))


# @scenario SC-debug-33
def test_gdb_stack_row_names_a_library_by_its_last_name(tmp_path):
    """A frame in a shared library, between the user's callback and main,
    reads "from libcb.so" in the Stack window, not the library's path."""
    _need("gcc", "gdb")
    library = _build_the_library(tmp_path)
    with WpeSession(str(tmp_path), FRAME_CALLBACK_PROG % library,
                    filename="p.c", wait=1.5, cols=STACK_COLS,
                    rows=LONG_ROW_ROWS) as w:
        _stop_on(w, FRAME_CALLBACK_BREAK_LINE)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: _frame_libraries_shown(w), STEP_TIMEOUT_S), \
            "Ctrl-G K should list a frame of the library:\n%s" % _screen(w)
        assert set(_frame_libraries_shown(w)) == {FRAME_LIBRARY_NAME}, \
            "the library is named by its last name, %r:\n%s" \
            % (_frame_libraries_shown(w), _screen(w))


BLANK_FOLDER = "a b"
LONG_ROW_MAIN_LINE = 11       # return mid(3);  main's only line
LONG_ROW_MID_LINE = 7         # return leaf(v) + 1;


def _stop_two_calls_deep_by_tracing_in(w):
    """No breakpoint, so the row does not depend on how a breakpoint names a
    folder with a blank: F7 starts the session on main's line, two more F7
    go into mid and into leaf, and Ctrl-G K lists the frames."""
    w.key(F7, delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == LONG_ROW_MAIN_LINE,
                     START_TIMEOUT_S), \
        "F7 should start the session on line %d (mark on %s):\n%s" \
        % (LONG_ROW_MAIN_LINE, _mark_line(w), _screen(w))
    assert _step(w, F7, LONG_ROW_MID_LINE), \
        "F7 should go into mid (mark on %s):\n%s" % (_mark_line(w), _screen(w))
    assert _step(w, F7, LONG_ROW_BREAK_LINE), \
        "F7 should go into leaf (mark on %s):\n%s" % (_mark_line(w), _screen(w))
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: LONG_ROW_CALLER_FRAME in _screen(w),
                     STEP_TIMEOUT_S), \
        "Ctrl-G K should list the caller's frame:\n%s" % _screen(w)


# @scenario SC-debug-33
def test_gdb_stack_follows_a_frame_in_a_folder_with_a_blank(tmp_path):
    """The source is in a folder whose name holds a blank: the row reads
    "at p.c:3", and Enter on the caller's frame marks its line in that file
    (the part of the path after the blank was taken for the file)."""
    _need("gcc", "gdb")
    (tmp_path / BLANK_FOLDER).mkdir()
    with WpeSession(str(tmp_path), LONG_ROW_STACK_PROG,
                    filename=BLANK_FOLDER + "/p.c", wait=1.5,
                    cols=STACK_COLS, rows=LONG_ROW_ROWS) as w:
        _stop_two_calls_deep_by_tracing_in(w)
        assert _wait_for(w, lambda: _frame_file_shown(w, 0) == "p.c:3",
                         STEP_TIMEOUT_S), \
            "frame #0 should read \"at p.c:3\", it reads %r:\n%s" \
            % (_frame_file_shown(w, 0), _screen(w))
        _follow_the_caller_frame(w)
        assert NOSOURCE_SAID not in _screen(w), \
            "the frame names its source, so no box should say otherwise:\n%s" \
            % _screen(w)


TWO_P_FIRST = (
    "int leaf(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
)
TWO_P_SECOND = (
    "#include \"../a/p.c\"\n"
    "int mid(int v)\n"
    "{\n"
    "  return leaf(v) + 1;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  return mid(3);\n"
    "}\n"
)
TWO_P_MID_LINE = 4           # return leaf(v) + 1;  in b/p.c, frame #1
TWO_P_LEAF_LINE = 3          # return v * v;  in a/p.c, frame #0
TWO_P_MID_TEXT = "return leaf(v) + 1;"
TWO_P_LEAF_TEXT = "return v * v;"


WINDOWS_TO_CYCLE = 8            # more windows than a row opens


def _frame_under_the_cursor(w):
    """The number of the frame whose row holds the cursor, or None."""
    found = re.search(r"#(\d+)  ", _cursor_row_text(w))
    return int(found.group(1)) if found else None


def _cursor_on_frame(w, number, from_frame=-1):
    """Move the Stack window's cursor to the row of frame @number.  A frame's
    row wrapped over several lines has its number on the first only, so on
    another line the direction is the one from the frame last seen
    (@from_frame to begin with)."""
    last = from_frame
    for _ in range(PGDN_MAX):
        here = _frame_under_the_cursor(w)
        if here == number:
            return True
        if here is not None:
            last = here
        w.key(UP if last > number else DOWN, delay=0.1)
    return False


def _two_p_c_session(tmp_path):
    """b/p.c, which takes in a/p.c, in a session 160 columns wide."""
    (tmp_path / "a").mkdir()
    (tmp_path / "b").mkdir()
    (tmp_path / "a" / "p.c").write_text(TWO_P_FIRST)
    return WpeSession(str(tmp_path), TWO_P_SECOND, filename="b/p.c", wait=1.5,
                      cols=STACK_COLS, rows=LONG_ROW_ROWS)


def _stop_in_leaf_of_a_p_c(w):
    """Stopped in mid of b/p.c, F7 into leaf of a/p.c, Ctrl-G K."""
    _move_down(w, TWO_P_MID_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == TWO_P_MID_LINE,
                     START_TIMEOUT_S), \
        "Ctrl-G R should stop on line %d of b/p.c:\n%s" \
        % (TWO_P_MID_LINE, _screen(w))
    w.key(F7, delay=1.0)
    assert _wait_for(w, lambda: TWO_P_LEAF_TEXT in (_marked_text(w) or ""),
                     STEP_TIMEOUT_S), \
        "F7 should stop in leaf, in a/p.c:\n%s" % _screen(w)
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: "#1  " in _screen(w), STEP_TIMEOUT_S), \
        "Ctrl-G K should list the frames:\n%s" % _screen(w)


# @scenario SC-debug-33
def test_gdb_stack_rows_of_two_files_named_p_c_both_read_p_c(tmp_path):
    """Two files called p.c, in folders a and b, one calling the other: both
    frames read "p.c:N", their own line of their own file.  The bottom row
    tells them apart once it names the path of the frame under the cursor."""
    _need("gcc", "gdb")
    with _two_p_c_session(tmp_path) as w:
        _stop_in_leaf_of_a_p_c(w)
        for number, shown in ((0, "p.c:%d" % TWO_P_LEAF_LINE),
                              (1, "p.c:%d" % TWO_P_MID_LINE)):
            assert _wait_for(w, lambda: _frame_file_shown(w, number) == shown,
                             STEP_TIMEOUT_S), \
                "frame #%d should read \"at %s\", it reads %r:\n%s" \
                % (number, shown, _frame_file_shown(w, number), _screen(w))


# @scenario SC-debug-33
def test_gdb_stack_follows_each_of_two_frames_named_p_c(tmp_path):
    """Two files called p.c, in folders a and b, one including the other:
    Enter on each frame marks its own line in its own file.  Enter reads the
    whole path the debugger gave, never the short name, which could name
    either file."""
    _need("gcc", "gdb")
    with _two_p_c_session(tmp_path) as w:
        _stop_in_leaf_of_a_p_c(w)
        assert _cursor_on_frame(w, 1), \
            "the cursor should reach frame #1:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: TWO_P_MID_TEXT in (_marked_text(w) or ""),
                         STEP_TIMEOUT_S), \
            "Enter on frame #1 should mark %r of b/p.c (marked %r):\n%s" \
            % (TWO_P_MID_TEXT, _marked_text(w), _screen(w))
        _stack_window_on_top(w)
        assert _cursor_on_frame(w, 0, from_frame=1), \
            "the cursor should reach frame #0:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: TWO_P_LEAF_TEXT in (_marked_text(w) or ""),
                         STEP_TIMEOUT_S), \
            "Enter on frame #0 should mark %r of a/p.c (marked %r):\n%s" \
            % (TWO_P_LEAF_TEXT, _marked_text(w), _screen(w))


# A gdb session lists its frames and ends, a pdb session lists its own in the
# Stack window and ends, then gdb is chosen again in Debug > Options: nothing
# runs, and the window still shows pdb's rows.
OPTIONS_GDB_KEY = "\033g"      # the Gdb radio of the Debug options box


def _list_gdbs_frames_then_end_gdb(w, close_the_window):
    """Stop in p.c under gdb, list the frames, end the session; the Stack
    window is closed too when @close_the_window."""
    _move_down(w, C_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _window_mark_line(w, "p.c") == C_BREAK_LINE,
                     START_TIMEOUT_S), \
        "Ctrl-G R should stop on line %d of p.c:\n%s" \
        % (C_BREAK_LINE, _screen(w))
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: "#0  " in _screen(w), STEP_TIMEOUT_S), \
        "Ctrl-G K should list gdb's frame:\n%s" % _screen(w)
    if close_the_window:
        w.key(CTRL_W, delay=0.6)
    w.menu(ALT.DEBUG, "q", delay=0.5)
    assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
        "Debug > Quit should end gdb:\n%s" % _screen(w)


def _list_pdbs_frames_then_end_pdb(w):
    """Go to p.py (the first window), stop in it under pdb, list the frames,
    end the session."""
    w.key(ALT_1, delay=0.6)
    _move_down(w, PY_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _window_mark_line(w, "p.py") == PY_BREAK_LINE,
                     START_TIMEOUT_S), \
        "pdb should stop on line %d of p.py:\n%s" % (PY_BREAK_LINE, _screen(w))
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: "p.py:" in _screen(w), STEP_TIMEOUT_S), \
        "Ctrl-G K should list pdb's frame:\n%s" % _screen(w)
    w.menu(ALT.DEBUG, "q", delay=0.5)
    assert _wait_for(w, lambda: not _children(w, "python3"), STEP_TIMEOUT_S), \
        "Debug > Quit should end pdb:\n%s" % _screen(w)


def _stack_window_on_top(w):
    """Bring the Stack window to the top: the window whose cursor row is a
    frame's."""
    for _ in range(WINDOWS_TO_CYCLE):
        if _frame_under_the_cursor(w) is not None:
            return
        w.key(F6, delay=0.5)
    assert _frame_under_the_cursor(w) is not None, \
        "the Stack window should come to the top:\n%s" % _screen(w)


def _choose_gdb_in_the_debug_options(w):
    """Debug > Options: gdb, as a user who wants it for the next start does.
    Nothing starts, so no session lists a frame."""
    w.menu(ALT.DEBUG, "o", delay=0.8)
    w.key(OPTIONS_GDB_KEY, delay=0.4)
    w.key("\r", delay=0.8)


# @scenario SC-debug-33
@pytest.mark.parametrize("close_the_window", [False, True],
                         ids=["window-kept", "window-closed"])
def test_a_stack_window_of_another_debugger_is_not_read_as_gdbs(
        tmp_path, close_the_window):
    """The Stack window shows pdb's rows while gdb is the chosen debugger and
    nothing runs: Enter on frame 0 follows no frame.  The rows gdb listed in
    an earlier session were kept for Enter, and were taken for these (the
    editor opened the C file gdb's frame had named)."""
    _need("gcc", "gdb", "python3")
    (tmp_path / "p.py").write_text(PY_PROG)
    with _c_session(tmp_path, cols=STACK_COLS, rows=LONG_ROW_ROWS,
                    args=("p.py",)) as w:
        _list_gdbs_frames_then_end_gdb(w, close_the_window)
        _list_pdbs_frames_then_end_pdb(w)
        _stack_window_on_top(w)
        _choose_gdb_in_the_debug_options(w)
        w.key("\r", delay=0.8)
        assert _frame_under_the_cursor(w) == 0, \
            "Enter on pdb's row followed a frame of gdb's old listing, and " \
            "the source it named came to the top:\n%s" \
            % _screen(w)
        assert w.alive(), "wpe died"


# The bottom row, while the cursor is on a frame of the Stack window, names the
# whole path and line of that frame in place of the key hints.
UI_TRACE_ENV = "XWPE_UI_TRACE"
CURSOR_ROW_TRACE = "cursor-row "
WPE_CUT_MARK = "..."          # a line too long for the row starts with it
# The hints the Stack window's bar shows, and the entry a click must not run
# while the row shows a path.
STACK_BAR_HINTS = (" F1 Help  ^F7 Make Watch  F7 Trace F8 Step  ^F10 Run  "
                   "^W Close      Alt-X Quit")
STACK_BAR_CLOSE = "^W Close"


# The same two calls deep, with a name for the middle function long enough
# that its frame's row wraps over several lines of the Stack window.
WRAPPING_STACK_PROG = LONG_ROW_STACK_PROG.replace(
    "mid", "a_middle_function_whose_name_wraps_its_frame_row")


def _bottom_path_ends(w, ending):
    """The bottom row names a path that ends in @ending."""
    return _bottom_bar(w).rstrip().endswith(ending)


def _cursor_row_trace(trace):
    """The "cursor-row ..." lines the editor wrote, in order, without the
    keyword."""
    if not os.path.exists(trace):
        return []
    with open(trace) as lines:
        return [line.rstrip("\n")[len(CURSOR_ROW_TRACE):] for line in lines
                if line.startswith(CURSOR_ROW_TRACE)]


def _long_folder_session(tmp_path, trace):
    """A session two calls deep under a folder of FRAME_FOLDER_BYTES, tracing
    the bottom row."""
    name = _deep_source(tmp_path, "p.c")
    return WpeSession(str(tmp_path), WRAPPING_STACK_PROG, filename=name,
                      wait=1.5, cols=STACK_COLS, rows=LONG_ROW_ROWS,
                      env_extra={UI_TRACE_ENV: trace})


# @scenario SC-debug-33
def test_gdb_stack_bottom_row_names_the_whole_path_of_the_frame(tmp_path):
    """With the cursor on a frame the bottom row names its whole path and
    line, ending in the file name though the path is wider than the screen;
    it follows the cursor from frame to frame, also while the cursor is on
    the last line of a wrapped row, and the key hints come back when another
    window is on top.  Each change is one line of the trace."""
    _need("gcc", "gdb")
    trace = str(tmp_path / "ui.trace")
    with _long_folder_session(tmp_path, trace) as w:
        _stop_two_calls_deep_under_a_long_path(w)
        assert _wait_for(w, lambda: _bottom_path_ends(w, "p.c:3"),
                         STEP_TIMEOUT_S), \
            "frame #0: the bottom row should end in the path's p.c:3:\n%s" \
            % _screen(w)
        assert _bottom_bar(w).strip().startswith(WPE_CUT_MARK), \
            "a path wider than the row keeps its end:\n%s" % _screen(w)
        assert _cursor_on_frame(w, 1), \
            "the cursor should reach frame #1:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _bottom_path_ends(w, "p.c:7"),
                         STEP_TIMEOUT_S), \
            "frame #1: the bottom row should end in p.c:7:\n%s" % _screen(w)
        for _ in range(PGDN_MAX):
            if _frame_under_the_cursor(w) is None:
                break
            w.key(DOWN, delay=0.1)
        assert _frame_under_the_cursor(w) is None, \
            "the cursor should reach a wrapped line of frame #1:\n%s" \
            % _screen(w)
        assert _bottom_path_ends(w, "p.c:7"), \
            "on the last line of frame #1's row the bottom row still names " \
            "its path:\n%s" % _screen(w)
        w.key(ALT_1, delay=0.6)
        assert _wait_for(w, lambda: "p.c:" not in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the source window's key hints should be back:\n%s" % _screen(w)
        paths = _cursor_row_trace(trace)
        assert [p.endswith(e) for p, e in zip(paths, ("p.c:3", "p.c:7"))] \
            == [True, True] and paths[-1] == "-", \
            "the trace should hold the path of frame #0, of frame #1 and " \
            "the hints, once each: %r" % paths
        assert len(paths) == 3, "one line per change: %r" % paths


# @scenario SC-debug-33
def test_gdb_stack_enter_on_a_wrapped_line_follows_its_frame(tmp_path):
    """The cursor is on a line of frame #1's row that the window wrapped, so
    that line holds no frame number of its own: Enter follows the frame the
    line belongs to, marks its line in the source and opens no box."""
    _need("gcc", "gdb")
    trace = str(tmp_path / "ui.trace")
    with _long_folder_session(tmp_path, trace) as w:
        _stop_two_calls_deep_under_a_long_path(w)
        assert _cursor_on_frame(w, 1), \
            "the cursor should reach frame #1:\n%s" % _screen(w)
        for _ in range(PGDN_MAX):
            if _frame_under_the_cursor(w) is None:
                break
            w.key(DOWN, delay=0.1)
        assert _frame_under_the_cursor(w) is None, \
            "the cursor should reach a line the window wrapped:\n%s" \
            % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == LONG_ROW_CALLER_LINE
                         and ERROR_BOX_TITLE not in _screen(w),
                         STEP_TIMEOUT_S), \
            "Enter should mark line %d of the frame's file and open no " \
            "Error box (mark %s):\n%s" \
            % (LONG_ROW_CALLER_LINE, _mark_line(w), _screen(w))
        assert _no_modal(w), \
            "no box should be left waiting for a key:\n%s" % _screen(w)


# @scenario SC-debug-33
def test_gdb_stack_bottom_row_tells_two_files_named_p_c_apart(tmp_path):
    """Both frames read "p.c:N"; the bottom row names a/p.c for the first and
    b/p.c for the second, changing as the cursor moves."""
    _need("gcc", "gdb")
    with _two_p_c_session(tmp_path) as w:
        _stop_in_leaf_of_a_p_c(w)
        assert _wait_for(w, lambda: _bottom_path_ends(w, "a/p.c:3"),
                         STEP_TIMEOUT_S), \
            "frame #0 is in a/p.c:\n%s" % _screen(w)
        assert _cursor_on_frame(w, 1), \
            "the cursor should reach frame #1:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _bottom_path_ends(w, "b/p.c:4"),
                         STEP_TIMEOUT_S), \
            "frame #1 is in b/p.c:\n%s" % _screen(w)


# @scenario SC-debug-33
def test_gdb_stack_bottom_row_names_a_library_by_its_whole_path(tmp_path):
    """A frame in a library has no line: the row names its path alone."""
    _need("gcc", "gdb")
    library = _build_the_library(tmp_path)
    with WpeSession(str(tmp_path), FRAME_CALLBACK_PROG % library,
                    filename="p.c", wait=1.5, cols=STACK_COLS,
                    rows=LONG_ROW_ROWS) as w:
        _stop_on(w, FRAME_CALLBACK_BREAK_LINE)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: "#1  " in _screen(w), STEP_TIMEOUT_S), \
            "Ctrl-G K should list the frames:\n%s" % _screen(w)
        assert _cursor_on_frame(w, 1), \
            "the cursor should reach the library's frame:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _bottom_path_ends(w, FRAME_LIBRARY_NAME),
                         STEP_TIMEOUT_S), \
            "the bottom row should end in the library's path:\n%s" % _screen(w)


# @scenario SC-debug-33
def test_pdb_stack_bottom_row_names_the_whole_path_of_the_frame(tmp_path):
    """The same bottom row under pdb, whose rows read "at p.py:4"."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5,
                    cols=STACK_COLS) as w:
        _start_py_session(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: _bottom_path_ends(w, "p.py:%d" % PY_BREAK_LINE),
                         STEP_TIMEOUT_S), \
            "the bottom row should name the path of p.py:\n%s" % _screen(w)
        assert tmp_path.name + os.sep + "p.py" in _bottom_bar(w), \
            "the path of the file's folder, not only its name:\n%s" % _screen(w)


OPTIONS_PDB_KEY = "\033p"      # the Pdb radio of the Debug options box
STACK_BAR_WORD = "Make Watch"  # in the hints of the Stack and Watches windows


def _stack_window_bar_on_the_row(w):
    """Bring the Stack window to the top: the bottom row then holds its key
    hints or the path of a frame (the screen row of the cursor may hold the
    text of other windows, so the cursor does not tell the window)."""
    for _ in range(WINDOWS_TO_CYCLE):
        bar = _bottom_bar(w)
        if STACK_BAR_WORD in bar or re.search(r":\d+\s*$", bar):
            return
        w.key(F6, delay=0.5)


def _choose_pdb_in_the_debug_options(w):
    """Debug > Options: the Pdb radio, then Ok."""
    w.menu(ALT.DEBUG, "o", delay=0.8)
    w.key(OPTIONS_PDB_KEY, delay=0.4)
    w.key("\033o", delay=0.8)


# @scenario SC-debug-33
def test_a_gdb_listing_is_not_read_as_the_frames_pdb_listed(tmp_path):
    """pdb lists its frames and ends, gdb lists its own in the same Stack
    window and ends, then pdb is chosen in Debug > Options: the window shows
    gdb's rows, so the bottom row names no file of pdb's old frames.  The
    frames list of pdb was read for whatever rows the window held."""
    _need("gcc", "gdb", "python3")
    (tmp_path / "p.py").write_text(PY_PROG)
    with _c_session(tmp_path, cols=STACK_COLS, rows=LONG_ROW_ROWS,
                    args=("p.py",)) as w:
        _list_pdbs_frames_then_end_pdb(w)
        w.key(ALT_2, delay=0.6)
        _choose_gdb_in_the_debug_options(w)
        _list_gdbs_frames_then_end_gdb(w, False)
        w.key(ALT_1, delay=0.6)             # p.py on top: its box opens on pdb
        _choose_pdb_in_the_debug_options(w)
        _stack_window_bar_on_the_row(w)
        assert "p.py:" not in _bottom_bar(w) and ".c:" not in _bottom_bar(w), \
            "the bottom row names a frame of an earlier listing:\n%s" \
            % _screen(w)
        assert STACK_BAR_WORD in _bottom_bar(w), \
            "the Stack window's key hints should be on the row:\n%s" \
            % _screen(w)


# A middle frame without line information: a function written in assembler
# into a section of its own, so gdb lists it as "#1  0x... in helper ()".
NO_LINE_FRAME_PROG = (
    "#include <stdio.h>\n"
    "int leaf(void)\n"
    "{\n"
    "  return 42;\n"
    "}\n"
    "int helper(void);\n"
    "__asm__(\".pushsection .text.nodebug,\\\"ax\\\",@progbits\\n.globl helper\\n\"\n"
    "  \".type helper,@function\\nhelper:\\n.cfi_startproc\\npush %rbp\\n\"\n"
    "  \".cfi_def_cfa_offset 16\\n.cfi_offset 6,-16\\nmov %rsp,%rbp\\n\"\n"
    "  \".cfi_def_cfa_register 6\\ncall leaf\\npop %rbp\\n.cfi_def_cfa 7,8\\nret\\n\"\n"
    "  \".cfi_endproc\\n.size helper,.-helper\\n.popsection\\n\");\n"
    "int main(void)\n"
    "{\n"
    "  return helper() - 42;\n"
    "}\n"
)
NO_LINE_BREAK_LINE = 4
NO_LINE_MAIN_LINE = NO_LINE_FRAME_PROG.splitlines().index(
    "  return helper() - 42;") + 1
X86_64_MACHINES = ("x86_64", "AMD64")


# @scenario SC-debug-33
def test_gdb_stack_bottom_row_gives_the_hints_back_on_a_frame_with_no_file(
        tmp_path):
    """With the cursor on a frame that names no file (a function without line
    information) the key hints are on the bottom row; the path is back on the
    next frame that has one.  The row is repainted through the one painter,
    which puts the hints where the window says nothing."""
    _need("gcc", "gdb")
    if platform.machine() not in X86_64_MACHINES:
        pytest.skip("the frame without line information is x86-64 assembler")
    with WpeSession(str(tmp_path), NO_LINE_FRAME_PROG, filename="p.c",
                    wait=1.5, cols=STACK_COLS, rows=LONG_ROW_ROWS) as w:
        _stop_on(w, NO_LINE_BREAK_LINE)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: "#2  " in _screen(w), STEP_TIMEOUT_S), \
            "Ctrl-G K should list three frames:\n%s" % _screen(w)
        assert _cursor_on_frame(w, 1), \
            "the cursor should reach frame #1:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "F1 Help" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "frame #1 names no file: the hints should be on the row:\n%s" \
            % _screen(w)
        assert "p.c:" not in _bottom_bar(w), _screen(w)
        assert _cursor_on_frame(w, 2), \
            "the cursor should reach frame #2:\n%s" % _screen(w)
        assert _wait_for(
            w, lambda: _bottom_path_ends(w, "p.c:%d" % NO_LINE_MAIN_LINE),
            STEP_TIMEOUT_S), \
            "frame #2 names its path again:\n%s" % _screen(w)


def _click_the_close_entry(w):
    """Click where the Stack window's bar had its Close entry."""
    col = STACK_BAR_HINTS.index(STACK_BAR_CLOSE) + 1
    row = w.screen.lines
    w.key(_sgr(0, col, row, True), _sgr(0, col, row, False), delay=0.6)


# @scenario SC-debug-33
def test_a_click_on_the_bottom_row_runs_no_entry_while_it_shows_a_path(tmp_path):
    """While the row names a frame's path, a click on it, where the bar's
    Close entry would be, closes nothing: the path is not a bar.  With the
    hints back (the source window on top) the same row is a bar and a click
    on its Help entry opens the help."""
    _need("gcc", "gdb")
    trace = str(tmp_path / "ui.trace")
    with _long_folder_session(tmp_path, trace) as w:
        _stop_two_calls_deep_under_a_long_path(w)
        assert _wait_for(w, lambda: _bottom_path_ends(w, "p.c:3"),
                         STEP_TIMEOUT_S), _screen(w)
        _click_the_close_entry(w)
        assert _wait_for(w, lambda: " Stack " in _screen(w), STEP_TIMEOUT_S), \
            "the click on the path closed the Stack window:\n%s" % _screen(w)
        assert _bottom_path_ends(w, "p.c:3"), \
            "the path is still on the row:\n%s" % _screen(w)
        w.key(ALT_1, delay=0.6)
        assert _wait_for(w, lambda: "F1 Help" in _bottom_bar(w),
                         STEP_TIMEOUT_S), _screen(w)
        _click_bottom_bar(w, "F1 Help")
        assert _wait_for(w, lambda: " Help " in _screen(w), STEP_TIMEOUT_S), \
            "a click on a bar's Help entry should open the help:\n%s" \
            % _screen(w)


# @scenario SC-debug-28
def test_pdb_watch_shows_its_value_and_refreshes_at_the_next_stop(tmp_path):
    """Under pdb a watch opens the Watches window with pdb's answer, the
    editor stays responsive, and F8 refreshes it to the new value."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5) as w:
        _start_py_session(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         STEP_TIMEOUT_S), _screen(w)
        _add_watch(w, "x")          # x = 3 has not run yet
        assert _wait_for(w, lambda: _watch_row(w, "x") is not None,
                         STEP_TIMEOUT_S), \
            "the Watches window should show a row for x:\n%s" % _screen(w)
        assert _watch_value(w, "x") is None, \
            "x is not assigned yet, so no number should show:\n%s" % _screen(w)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _watch_value(w, "x") == 3, STEP_TIMEOUT_S), \
            "after x = 3 ran, the watch should read 3:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_NEXT_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on line %d of p.py, not in Watches:\n%s" \
            % (PY_NEXT_LINE, _screen(w))


# Line numbers below are 1-based source lines of JAVA_PROG.
JAVA_PROG = (
    "public class P {\n"
    "    static int sq(int v) {\n"
    "        return v * v;\n"
    "    }\n"
    "    public static void main(String[] a) {\n"
    "        int x = 3;\n"
    "        int y = sq(x);\n"
    "        System.out.println(\"OUTMARK \" + y);\n"
    "        x = y + 1;\n"
    "    }\n"
    "}\n"
)
JAVA_BREAK_LINE = 6       # int x = 3;
JAVA_NEXT_LINE = 7        # int y = sq(x);
JAVA_AFTER_SQ_LINE = 8    # System.out.println(...)
JDB_START_TIMEOUT_S = 25  # javac + the JVM under jdb, before scaling


def _messages_rows(w):
    """Text and backgrounds of the Messages window's rows, for comparing
    before and after a stop; empty when Messages is not on screen."""
    disp = w.display(drain=0)
    rows = []
    inside = False
    for y, line in enumerate(disp):
        if " Messages " in line:
            inside = True
            continue
        if inside and line.startswith("m"):
            break
        if inside:
            bgs = tuple(w.screen.buffer[y][x].bg
                        for x in range(1, w.screen.columns - 1))
            rows.append((line, bgs))
    return rows


def _run_switches_to_jdb(w):
    """Ctrl-G R on a Java file: the status row says that jdb takes over.  The
    line gives way as soon as the program prints or stops, so it is looked for
    from the key on: a pause stretched by the wait scale comes too late."""
    w.key_at_his_pace(CTRL_G, "r")
    assert _status_row_says(w, "switching to jdb", STEP_TIMEOUT_S), _screen(w)


def _start_java_session(w):
    """Breakpoint on JAVA_BREAK_LINE, Ctrl-G R; the Java file switches the
    backend to jdb and says so on the status row, then wait for the stop."""
    _move_down(w, JAVA_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    _run_switches_to_jdb(w)
    assert _wait_for(w, lambda: _children(w, "jdb"), START_TIMEOUT_S), \
        "jdb should be running:\n%s\n%s" % (_screen(w), w.process_report())
    assert _wait_for(w, lambda: _mark_line(w) == JAVA_BREAK_LINE,
                     JDB_START_TIMEOUT_S), \
        "jdb stopped; line %d of P.java should be marked:\n%s" \
        % (JAVA_BREAK_LINE, _screen(w))


# @scenario SC-debug-20
def test_jdb_stop_marks_the_source_window_never_messages(tmp_path):
    """jdb's breakpoint stop and the next F8 put the green bar in P.java;
    the Messages window below keeps its text and colours."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5) as w:
        _start_java_session(w)
        messages = _messages_rows(w)
        assert messages, "Messages should be on screen:\n%s" % _screen(w)
        assert _step(w, F8, JAVA_NEXT_LINE), \
            "F8 should move the mark to line %d of P.java:\n%s" \
            % (JAVA_NEXT_LINE, _screen(w))
        assert _messages_rows(w) == messages, \
            "the stop changed Messages (a mark painted there?):\n%s" % _screen(w)


# @scenario SC-debug-28
def test_jdb_watch_shows_its_value_and_refreshes_at_the_next_stop(tmp_path):
    """Under jdb a watch shows jdb's print answer and F8 refreshes it."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5) as w:
        _start_java_session(w)
        assert _step(w, F8, JAVA_NEXT_LINE), _screen(w)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: _watch_value(w, "x") == 3, STEP_TIMEOUT_S), \
            "the Watches window should show x: 3:\n%s" % _screen(w)
        _add_watch(w, "y")          # int y = sq(x) has not run yet
        assert _wait_for(w, lambda: _watch_row(w, "y") is not None,
                         STEP_TIMEOUT_S), \
            "the Watches window should show a row for y:\n%s" % _screen(w)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _watch_value(w, "y") == 9, STEP_TIMEOUT_S), \
            "after y = sq(x) ran, the watch should read 9:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == JAVA_AFTER_SQ_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on line %d of P.java:\n%s" \
            % (JAVA_AFTER_SQ_LINE, _screen(w))


# Line numbers below are 1-based source lines of RUST_PROG.
RUST_PROG = (
    "fn sq(v: i32) -> i32 {\n"
    "    v * v\n"
    "}\n"
    "fn main() {\n"
    "    let mut x = 3;\n"
    "    let y = sq(x);\n"
    "    println!(\"OUTMARK {}\", y);\n"
    "    x = y + 1;\n"
    "    println!(\"DONE {}\", x);\n"
    "}\n"
)
RUST_ONCE_LINE = 5          # let mut x = 3;  runs exactly once
RUST_LAST_OUTPUT = "DONE 10"  # what the program prints last, x = 3*3 + 1
RUST_START_TIMEOUT_S = 30   # rustc + the adapter, before scaling


# @scenario SC-debug-23
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_rust_dap_stops_on_a_breakpoint_on_a_line_that_runs_once(
        tmp_path, adapter, binary):
    """Under either DAP adapter, Ctrl-G R stops on a breakpoint whose line
    runs only once: the editor never continues a stop the user asked for."""
    _need("rustc", binary)
    with WpeSession(str(tmp_path), RUST_PROG, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        _move_down(w, RUST_ONCE_LINE - 1)
        w.key(CTRL_G, "b", delay=0.8)
        assert RUST_ONCE_LINE in _breakpoint_lines(w), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == RUST_ONCE_LINE,
                         RUST_START_TIMEOUT_S), \
            "Ctrl-G R should stop on line %d (%s):\n%s" \
            % (RUST_ONCE_LINE, binary, _screen(w))
        assert RUST_LAST_OUTPUT not in _screen(w), \
            "the program ran to its end past the breakpoint:\n%s" % _screen(w)


def _status_field_line(w):
    """The line number in the topmost source window's line:column field."""
    for row in w.display(drain=0)[2:]:
        if row.startswith("m"):
            m = re.search(r"\s(\d+):\d+\s", row)
            return int(m.group(1)) if m else None
    return None


# @scenario SC-debug-04
def test_the_line_column_field_follows_every_stop(tmp_path):
    """After F8 and F7 the window's line:column field names the line the
    green bar is on, without a key being pressed after the stop."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        for key, line in ((F8, C_NEXT_LINE), (F7, C_CALLEE_LINE)):
            assert _step(w, key, line), _screen(w)
            assert _wait_for(w, lambda: _status_field_line(w) == line,
                             STEP_TIMEOUT_S), \
                "the mark is on line %d, the field says %s:\n%s" \
                % (line, _status_field_line(w), _screen(w))


# @scenario SC-debug-14
def test_the_end_of_the_program_names_its_exit_code(tmp_path):
    """A C program that returns 3, run to its end: Messages says "Program
    exited with code 3" (gdb prints the code in octal)."""
    _need("gcc", "gdb")
    prog = C_PROG.replace("return 0;", "return 11;")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _start_c_session(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: "Program exited" in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: "Program exited with code 11" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Messages should name the exit code 11 (gdb says 013):\n%s" \
            % _screen(w)


# @scenario SC-debug-13
def test_a_normal_end_says_exit_code_zero(tmp_path):
    """gdb's "exited normally" is read as exit code 0."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: "Program exited with code 0" in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)


PY_EXIT_PROG = (
    "import sys\n"
    "x = 3\n"
    "sys.exit(x)\n"
)
PY_EXIT_BREAK_LINE = 2


# @scenario SC-debug-14
def test_pdb_names_the_code_of_sys_exit(tmp_path):
    """A Python script that ends with sys.exit(3), continued from a
    breakpoint: Messages says "Program exited with code 3"."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_EXIT_PROG, filename="p.py",
                    wait=1.5) as w:
        _move_down(w, PY_EXIT_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _status_row_says(w, "switching to pdb", STEP_TIMEOUT_S)
        assert _wait_for(w, lambda: _mark_line(w) == PY_EXIT_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: "Program exited with code 3" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Messages should name the exit code 3:\n%s" % _screen(w)


# @scenario SC-debug-16
def test_a_debugger_that_dies_is_named_with_its_exit_status(tmp_path):
    """gdb killed (SIGKILL) just as he presses F8: Messages and the status
    row say "gdb ended unexpectedly (exit status 137)", never "End of
    Debugging", and the session is gone."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _gdb_dies_under_f8(w)
        expected = "gdb ended unexpectedly (exit status %d)" \
            % (128 + signal.SIGKILL)
        assert _wait_for(w, lambda: expected in _screen(w), STEP_TIMEOUT_S), \
            "Messages should say the debugger died:\n%s" % _screen(w)
        assert expected in w.display(drain=0)[-1], \
            "the status row should say it too:\n%s" % _screen(w)
        assert "End of Debugging" not in _screen(w), _screen(w)
        assert _mark_line(w) is None, _screen(w)
        assert not _children(w, "gdb")


# @scenario SC-debug-12
def test_dap_program_output_has_no_carriage_return_mark(tmp_path):
    """Under lldb-dap the program's lines reach Messages without the "^M"
    the pty's CR LF used to leave at their end."""
    _need("rustc", "lldb-dap")
    with WpeSession(str(tmp_path), RUST_PROG, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb"}) as w:
        _move_down(w, RUST_ONCE_LINE - 1)
        w.key(CTRL_G, "b", delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == RUST_ONCE_LINE,
                         RUST_START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)       # on to the end
        assert _wait_for(w, lambda: RUST_LAST_OUTPUT in _screen(w),
                         RUST_START_TIMEOUT_S), _screen(w)
        rows = [r for r in w.display(drain=0) if "OUTMARK 9" in r or
                RUST_LAST_OUTPUT in r]
        assert rows and not any("^M" in r for r in rows), \
            "program output shows a literal ^M:\n%s" % _screen(w)


# Line numbers below are 1-based source lines of the files they name.
JAVA_PKG_MAIN = (
    "import com.x.Q;\n"
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 3;\n"
    "        int y = Q.sq(x);\n"
    "        int z = R.one();\n"
    "        System.out.println(\"OUTMARK \" + (y + z));\n"
    "    }\n"
    "}\n"
    "class R {\n"
    "    static int one() {\n"
    "        return 1;\n"
    "    }\n"
    "}\n"
)
JAVA_PKG_CLASS = (
    "package com.x;\n"
    "public class Q {\n"
    "    public static int sq(int v) {\n"
    "        return v * v;\n"
    "    }\n"
    "}\n"
)
JAVA_PKG_CALL_LINE = 5      # int y = Q.sq(x);
JAVA_PKG_CALLEE_TEXT = "return v * v;"   # line 4 of com/x/Q.java
JAVA_SECOND_CALL_LINE = 6   # int z = R.one();
JAVA_SECOND_TEXT = "return 1;"            # line 12 of P.java
JAVA_NOT_HERE_NOTE = "Q.java:4, which is not on this disk"


def _marked_text(w):
    """The screen text of the row carrying the current-line mark, wherever
    the marked window sits (a file the debugger opens is not at the top
    left), or "" when no row is marked."""
    for y in range(1, w.screen.lines - 1):
        row = w.screen.buffer[y]
        if any(row[x].bg == CURRENT_LINE_BG
               for x in range(1, w.screen.columns - 1)):
            return w.display(drain=0)[y]
    return ""


def _java_package_session(tmp_path, break_line, with_source=True):
    """P.java in the work directory calling com.x.Q from com/x/Q.java (and
    R, a second class written in P.java); stopped on break_line.  Without
    @with_source only the compiled Q is there, as in a library."""
    pkg = tmp_path / "com" / "x"
    pkg.mkdir(parents=True)
    source = pkg / "Q.java"
    source.write_text(JAVA_PKG_CLASS)
    if not with_source:
        gui_owner.run_tool(["javac", str(source)], JDB_START_TIMEOUT_S, check=True)
        source.unlink()
    w = WpeSession(str(tmp_path), JAVA_PKG_MAIN, filename="P.java", wait=1.5)
    try:
        _move_down(w, break_line - 1)
        w.key(CTRL_G, "b", delay=0.4)
        _run_switches_to_jdb(w)
        assert _wait_for(w, lambda: _mark_line(w) == break_line,
                         JDB_START_TIMEOUT_S), _screen(w)
    except BaseException:
        w.close()
        raise
    return w


# @scenario SC-debug-20
def test_jdb_stop_in_a_package_class_opens_its_source(tmp_path):
    """F7 into com.x.Q.sq() opens com/x/Q.java, which is neither open nor
    in the work directory, and marks the line; no "Can't find file"."""
    _need("jdb", "javac")
    with _java_package_session(tmp_path, JAVA_PKG_CALL_LINE) as w:
        w.key(F7, delay=0.3)
        assert _wait_for(w, lambda: JAVA_PKG_CALLEE_TEXT in _marked_text(w),
                         STEP_TIMEOUT_S), \
            "F7 should mark \"%s\" in com/x/Q.java:\n%s" \
            % (JAVA_PKG_CALLEE_TEXT, _screen(w))
        assert _wait_for(w, lambda: "package com.x;" in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        assert "Can't find" not in _screen(w), _screen(w)


# @scenario SC-debug-20
def test_jdb_stop_in_a_second_class_of_the_file_marks_its_line(tmp_path):
    """F7 into R, a second class written in P.java, marks its line there."""
    _need("jdb", "javac")
    with _java_package_session(tmp_path, JAVA_SECOND_CALL_LINE) as w:
        w.key(F7, delay=0.3)
        assert _wait_for(w, lambda: JAVA_SECOND_TEXT in _marked_text(w),
                         STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-20
def test_jdb_stop_without_source_says_so_once_and_runs_on(tmp_path):
    """F7 into Q, whose source is not there: the status row names the place
    in Q.java, no dialog opens at this or the next stop, and the session goes
    on."""
    _need("jdb", "javac")
    with _java_package_session(tmp_path, JAVA_PKG_CALL_LINE, with_source=False) as w:
        w.key(F7, delay=0.3)
        assert _wait_for(w, lambda: JAVA_NOT_HERE_NOTE in
                         w.display(drain=0)[-1], STEP_TIMEOUT_S), \
            "the status row should say the source is missing:\n%s" % _screen(w)
        assert "Can't find" not in _screen(w), _screen(w)
        w.key(F8, delay=0.3)
        w._drain(2.0)
        assert "Can't find" not in _screen(w), \
            "the next stop in R raised a dialog:\n%s" % _screen(w)
        assert _children(w, "jdb"), "the session should still run"


PY_WATCH_PROG = (
    "class M:\n"
    "    def __repr__(self):\n"
    "        return 'M(\\n  first,\\n  second)'\n"
    "m = M()\n"
    "x = 3\n"
    "y = 4\n"
)
PY_WATCH_BREAK_LINE = 6


# @scenario SC-debug-28
def test_pdb_one_line_watch_after_a_multi_line_one(tmp_path):
    """Two watches under pdb, the first answered over three lines, the
    second over one: both rows show their whole answer."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_WATCH_PROG, filename="p.py",
                    wait=1.5) as w:
        _move_down(w, PY_WATCH_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _status_row_says(w, "switching to pdb", STEP_TIMEOUT_S)
        assert _wait_for(w, lambda: _mark_line(w) == PY_WATCH_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        _add_watch(w, "m")
        _add_watch(w, "x")
        assert _wait_for(w, lambda: _watch_value(w, "x") == 3,
                         STEP_TIMEOUT_S), \
            "the one-line watch should read x: 3:\n%s" % _screen(w)
        row = _watch_row(w, "m") or ""
        assert row.startswith("M(") and "second)" in row, \
            "the multi-line watch should show its whole answer:\n%s" \
            % _screen(w)


# @scenario SC-debug-28
def test_a_debugger_without_watches_says_so(tmp_path):
    """An xwperc naming a debugger type the editor does not know: Ctrl-G W
    says on the status row that watches are not available, and no Watches
    window opens."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Programming]\nDebugger : 99\n")
    with _c_session(tmp_path) as w:
        _add_watch(w, "x")
        assert _wait_for(w, lambda: "watches are not available with"
                         in w.display(drain=0)[-1], STEP_TIMEOUT_S), \
            _screen(w)
        assert "Watches" not in w.display(drain=0)[1], _screen(w)


F4 = "\033OS"         # Search; Go to cursor while a debug session runs
ALT_2 = "\0332"       # window 2
ALT_C = "\033c"       # in Options > Editor: the Modern (VS Code) key style entry
# What the source window's bottom row names while a session runs.
DEBUG_BAR_LABELS = ("F7 Trace", "F8 Step", "F4 Go to cursor",
                    "^F7 Make Watch", "^F2 Quit", "Alt-X Quit")


def _bottom_bar(w):
    """The screen's bottom row: the active window's key hints, or the line a
    status message put there."""
    return w.display(drain=0)[-1]


def _status_row_says(w, text, timeout):
    """Wait until the bottom row carries @text.  A line the editor says while
    it goes on working stays there until the next key, so the ordinary wait
    sees it."""
    return _wait_for(w, lambda: text in _bottom_bar(w), timeout)


# A waiting line that the kept keys end is one row: the command is cut to
# make room for the tail, so a row looks for the words before the command and
# for the tail.
KEPT_STACK_TAIL = "kept: Show stack"


def _the_kept_stack_opens(w):
    """A Ctrl-G K kept while the debugger answered opens the Stack window
    once it is ready; the source window is then put back on top, where the
    rows read and save the file."""
    assert _wait_for(w, lambda: " Stack " in _screen(w), STEP_TIMEOUT_S), \
        "the kept Ctrl-G K should open the Stack window:\n%s" % _screen(w)
    _source_window_on_top(w)


def _waiting_head(words):
    """The part of the waiting line @words that stays whole when the kept
    keys end the line: up to the debugger's name.  The command is cut to make
    room, and left out once the seconds have two digits."""
    return words.split(" to answer")[0] + " "


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row)."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _click_bottom_bar(w, label):
    """Click the bottom-row entry whose label is @label."""
    bar = _bottom_bar(w)
    assert label in bar, "the bottom row should name %r:\n%s" % (label, _screen(w))
    col = bar.index(label) + 1
    row = w.screen.lines
    w.key(_sgr(0, col, row, True), _sgr(0, col, row, False), delay=0.6)


def _switch_to_cua(w):
    """Options > Editor > the second style (Modern; 1.6 called it CUA), Ok."""
    w.key(ALT.OPTIONS, delay=0.7)
    w.key("e", delay=0.9)
    w.key(ALT_C, delay=0.5)
    w.key("\r", delay=1.0)


def _select_sdb(w):
    """Debug > Options: pick Sdb, a debugger that is not installed here."""
    w.key(CTRL_G, "o", delay=0.6)
    w.key(DOWN, delay=0.3)          # focus moves to Sdb
    w.key(" ", delay=0.3)           # select it
    w.key("\033o", delay=0.5)       # Ok


def _source_window_on_top(w):
    """Make the source window the active one, so the bottom row is its bar."""
    w.key(ALT_1, delay=0.4)


# @scenario SC-debug-02
def test_the_source_bar_names_the_debugger_keys_while_a_session_runs(tmp_path):
    """While a session runs the source window's bottom row names the keys that
    drive it, as Turbo C's did; when the session ends the editing keys come
    back."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _source_window_on_top(w)
        assert "F4 Search" in _bottom_bar(w), \
            "with no session the bar should name the editing keys:\n%s" \
            % _screen(w)
        _start_c_session(w)
        _source_window_on_top(w)
        bar = _bottom_bar(w)
        for label in DEBUG_BAR_LABELS:
            assert label in bar, \
                "stopped in the debugger, the bottom row should name %r; " \
                "it reads:\n%r\n%s" % (label, bar, _screen(w))
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "Debug > Quit should end gdb"
        _source_window_on_top(w)
        assert "F4 Search" in _bottom_bar(w), \
            "the editing keys should come back when the session ends:\n%s" \
            % _screen(w)


# @scenario SC-debug-02
def test_the_modern_bar_names_the_modern_debugger_keys_in_a_session(tmp_path):
    """The Modern style (1.6's CUA) decided its debugger keys: while a session
    runs the source window's bar names them (F11 Into, F10 Over, ^F10 Go to
    cursor), and not the Borland ones."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        assert "^S Save" not in _bottom_bar(w), \
            "the session should start in the Borland style:\n%s" % _screen(w)
        # the session starts with the Borland keys (Ctrl-G R: the Modern style
        # has no debugger prefix), then the user switches the style in it
        _start_c_session(w)
        _source_window_on_top(w)
        _switch_to_cua(w)
        _source_window_on_top(w)
        bar = _bottom_bar(w)
        for label in ("F11 Into", "F10 Over", "^F10 Go to cursor"):
            assert label in bar, \
                "the Modern bar should name %r in a session:\n%s" % (label, _screen(w))
        assert "F7 Trace" not in bar, \
            "the Modern bar named a Borland debugger key:\n%s" % _screen(w)


# @scenario SC-debug-06
def test_f4_runs_to_the_cursor_while_a_session_runs(tmp_path):
    """F4 while stopped runs the program to the line under the cursor, the
    same command as Debug > Goto cursor, and the bar names it."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _source_window_on_top(w)
        assert "F4 Go to cursor" in _bottom_bar(w), \
            "the bar should name F4 as Go to cursor:\n%s" % _screen(w)
        _move_down(w, C_AFTER_PRINT_LINE - C_BREAK_LINE)
        w.key(F4, delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == C_AFTER_PRINT_LINE,
                         STEP_TIMEOUT_S), \
            "F4 should run to line %d:\n%s" % (C_AFTER_PRINT_LINE, _screen(w))


# @scenario SC-debug-06
def test_f4_stays_search_with_no_session(tmp_path):
    """With no debug session F4 still opens Find, as the editor's bar says."""
    _need("gcc")
    with _c_session(tmp_path) as w:
        w.key(F4, delay=0.6)
        assert _wait_for(w, lambda: "Find" in _screen(w), STEP_TIMEOUT_S), \
            "F4 with no session should open Find:\n%s" % _screen(w)


# @scenario SC-debug-27
def test_a_click_on_the_run_entry_of_the_watches_bar_runs(tmp_path):
    """Clicking "^F10 Run" on the Watches window's bar runs the program: the
    entry sends the key its label names, not the plain F10 that opens the
    menu."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: "Watches" in _screen(w), STEP_TIMEOUT_S), \
            "the Watches window should be open:\n%s" % _screen(w)
        _click_bottom_bar(w, "^F10 Run")
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "the click should run the program to its end and end gdb:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) is None, STEP_TIMEOUT_S), \
            "the current-line mark should go once the program ran:\n%s" \
            % _screen(w)


# @scenario SC-debug-27
def test_a_click_on_the_modern_make_watch_entry_makes_a_watch(tmp_path):
    """In the Modern style, clicking "^F7 Make Watch" opens the Add Watch
    dialog: the entry sends ^F7, the key its label names (1.6's CUA style
    named ^F5, which is Run now)."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _add_watch(w, "x")          # Ctrl-G W: the Borland debugger prefix
        assert _wait_for(w, lambda: "Watches" in _screen(w), STEP_TIMEOUT_S), \
            "the Watches window should be open:\n%s" % _screen(w)
        _switch_to_cua(w)
        _click_bottom_bar(w, "^F7 Make Watch")
        assert _wait_for(w, lambda: "Add Watch" in _screen(w),
                         STEP_TIMEOUT_S), \
            "the click should open the Add Watch dialog:\n%s" % _screen(w)


# @scenario SC-debug-31
def test_a_backend_switch_is_a_status_line_not_a_box(tmp_path):
    """Ctrl-G R on a Python file says on the status row which debugger starts;
    no modal has to be dismissed and the session goes on by itself."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5) as w:
        _move_down(w, PY_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _status_row_says(w, "switching to pdb", STEP_TIMEOUT_S), \
            "the status row should name the debugger that starts:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: _children(w, "python3"), START_TIMEOUT_S), \
            "pdb should start with no box to dismiss:\n%s\n%s" \
            % (_screen(w), w.process_report())
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         START_TIMEOUT_S), \
            "the session should go on to the breakpoint:\n%s" % _screen(w)
        w._drain(1.0)
        assert "switching to pdb" in _bottom_bar(w), \
            "the start's repaints should not erase the line before a key " \
            "is pressed:\n%s" % _screen(w)
        w.key(DOWN, delay=0.5)
        assert _wait_for(w, lambda: "F7 Trace" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the next key should bring the debugger's keys back:\n%s" \
            % _screen(w)


# @scenario SC-debug-32
def test_a_debugger_that_never_started_prints_no_end_line(tmp_path):
    """A debugger that is not on PATH: only the reason is printed, never
    "End of Debugging", because no session ever ran."""
    _need("gcc")
    require_absent("sdb")
    with _c_session(tmp_path) as w:
        _select_sdb(w)
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "'sdb' not in Path" in _screen(w),
                         START_TIMEOUT_S), \
            "the missing debugger should be named:\n%s" % _screen(w)
        w.key("\r", delay=0.5)
        w._drain(1.0)
        assert "End of Debugging" not in _screen(w), \
            "nothing started, so no session ended:\n%s" % _screen(w)


# @scenario SC-debug-32
def test_a_cancelled_start_prints_no_end_line(tmp_path):
    """Esc while the debugger is starting: only the cancel line is printed,
    never "End of Debugging", because the start never became a session."""
    _need("gcc")
    env = _silent_gdb_env(tmp_path, LONG_START_TIMEOUT_S)
    with _c_session(tmp_path, env_extra=env) as w:
        _start_silent_session(w)
        w.key(ALT_1, delay=0.4)         # Messages is on top: back to p.c
        w.key(ESC, delay=0.5)
        assert _wait_for(w, lambda: "gdb start cancelled" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Esc should end the start and say so:\n%s" % _screen(w)
        w._drain(1.0)
        assert "End of Debugging" not in _screen(w), \
            "a cancelled start ran no session, so none ended:\n%s" % _screen(w)


# @scenario SC-debug-32
def test_a_start_that_timed_out_prints_no_end_line(tmp_path):
    """A start that passed its deadline: only the deadline line is printed,
    never "End of Debugging", because the start never became a session."""
    _need("gcc")
    env = _silent_gdb_env(tmp_path, SHORT_START_BASE_S)
    with _c_session(tmp_path, env_extra=env) as w:
        _start_silent_session(w)
        expected = "gdb did not answer within %d s" % SHORT_START_TIMEOUT_S
        assert _wait_for(w, lambda: expected in _screen(w), STEP_TIMEOUT_S), \
            "the start should end at the deadline:\n%s" % _screen(w)
        w._drain(1.0)
        assert "End of Debugging" not in _screen(w), \
            "a start that timed out ran no session, so none ended:\n%s" \
            % _screen(w)


# @scenario SC-debug-13
def test_jdb_run_to_the_end_says_the_program_exited(tmp_path):
    """Under jdb, Ctrl-G R that runs the program to its end says so, as every
    other backend does."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5) as w:
        _start_java_session(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: "Program exited" in _screen(w),
                         JDB_START_TIMEOUT_S), \
            "Messages should say the program exited:\n%s" % _screen(w)
        assert _wait_for(w, lambda: not _children(w, "jdb"),
                         JDB_START_TIMEOUT_S), \
            "jdb should be gone after the program ended"


PRJ_TEXT = ("#\n"
            "# xwpe - project-file: p.prj\n"
            "CMP=\tgcc\n"
            "EXENAME=\tp\n"
            "FILES=\tp.c\n")


def _open_the_project(w):
    """The editor started on p.prj shows the project's file list; Enter opens
    its only file, p.c.  A second Enter would land in p.c as a new line and
    move every line below it."""
    assert _wait_for(w, lambda: "Project: p.prj" in _screen(w), STEP_TIMEOUT_S), \
        "the editor should open p.prj as a project:\n%s" % _screen(w)
    w.key("\r", delay=0.8)          # p.c


# @scenario SC-debug-09
def test_breakpoints_survive_an_editor_restart_through_the_project(tmp_path):
    """A breakpoint set with a project open is written to the project file and
    is back in the margin when the editor is started on that project again."""
    _need("gcc")
    (tmp_path / "p.c").write_text(C_PROG)
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    with WpeSession(str(tmp_path), PRJ_TEXT, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        assert _wait_for(w, lambda: "p.c" in _screen(w), STEP_TIMEOUT_S), \
            "the project should open p.c:\n%s" % _screen(w)
        w.key(ALT_2, delay=0.5)      # the project window is 1, p.c is 2
        _move_down(w, C_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.5)
        assert C_BREAK_LINE in _breakpoint_lines(w), \
            "the breakpoint should be in the margin:\n%s" % _screen(w)
        w.key("\033x", delay=1.0)    # Alt-X: the quit asks about the unwritten project list
        assert _wait_for(w, lambda: "project list has unsaved" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Alt-X should ask about the project list the breakpoint changed:\n%s" \
            % _screen(w)
        w.key("s", delay=0.4)        # S: Save all and quit, writing the project
        w.ended_within(STEP_TIMEOUT_S, "the quit to end the editor")
    saved = (tmp_path / "p.prj").read_text()
    assert "BREAKPOINTS" in saved, \
        "the project file should hold the breakpoint:\n%s" % saved
    # The session writes its seed to p.prj, so seed it with what was saved.
    with WpeSession(str(tmp_path), saved, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        assert _wait_for(w, lambda: C_BREAK_LINE in _breakpoint_lines(w),
                         STEP_TIMEOUT_S), \
            "the breakpoint should be back in the margin:\n%s" % _screen(w)


# @scenario SC-debug-05
def test_gdb_shows_a_projects_stop_after_a_file_of_a_subfolder_was_opened(
        tmp_path, gdb_interface):
    """The File Manager leaves the editor in the folder it last showed.  A
    project's program names its source from the project's folder: the stop is
    shown there, and the program does not run on past it."""
    _need("gcc", "gdb")
    project = PRJ_TEXT + "CMPFLAGS=\t-g\nBREAKPOINTS=\tp.c:%d\n" % C_BREAK_LINE
    (tmp_path / "p.c").write_text(C_PROG)
    (tmp_path / "p.prj").write_text(project)
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "other.c").write_text("int other;\n")
    with WpeSession(str(tmp_path), project, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        _open_source_in_folder(w, "sub", "other.c")
        _close_to_the_script(w, "int main")
        w.key(CTRL_G, "r", delay=1.0)
        _run_the_projects_program(w)
        assert _wait_for(w, lambda: "int x = 3" in (_marked_text(w) or ""),
                         START_TIMEOUT_S), _screen(w)


def _says_the_header_is_gone(w):
    """The row names the place in twice.h, no box opens, and the mark is on the line that called it."""
    assert _wait_for(w, lambda: re.search(r"Stopped in twice\.h:\d+, which is not on this disk", _bottom_row(w))
                     and "Can't find file" not in _screen(w)
                     and "twice(3)" in (_marked_text(w) or ""), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
def test_gdb_says_a_source_of_his_is_gone_after_a_file_elsewhere_was_opened(
        tmp_path, gdb_interface):
    """A header of the program's folder removed during the session: stepping
    into it says the file cannot be found and keeps the program where it is,
    also with the editor in a subfolder."""
    _need("gcc", "gdb")
    with _header_session(tmp_path, "") as w:
        _toggle_breakpoint_at(w, HEADER_MAIN_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, "twice(3)")
        (tmp_path / "sub").mkdir()
        (tmp_path / "sub" / "other.c").write_text("int other;\n")
        _open_source_in_folder(w, "sub", "other.c")
        (tmp_path / "twice.h").unlink()
        w.key(F7, delay=1.0)
        _says_the_header_is_gone(w)


# @scenario SC-debug-09
def test_a_project_keeps_the_file_line_of_a_breakpoint_below_a_wrapped_line(tmp_path):
    """The project file names the breakpoint by the line of the file, so it
    comes back on the same code, and no more on the fifth row, when a line
    above is shown in several rows."""
    _need("gcc")
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text(WRAPPED_COLUMNS)
    (tmp_path / "p.c").write_text(WRAPPED_ABOVE_PROG)
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    with WpeSession(str(tmp_path), PRJ_TEXT, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        assert _wait_for(w, lambda: "p.c" in _screen(w), STEP_TIMEOUT_S), \
            "the project should open p.c:\n%s" % _screen(w)
        w.key(ALT_2, delay=0.5)
        _go_to_line(w, 5)
        w.key(CTRL_G, "b", delay=0.5)
        assert _breakpoint_lines(w), \
            "the breakpoint should be in the margin:\n%s" % _screen(w)
        w.key("\033x", delay=1.0)
        assert _wait_for(w, lambda: "project list has unsaved" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Alt-X should ask about the project list:\n%s" % _screen(w)
        w.key("s", delay=0.4)        # S: Save all and quit, writing the project
        w.ended_within(STEP_TIMEOUT_S, "the quit to end the editor")
    saved = (tmp_path / "p.prj").read_text()
    assert "p.c:5" in saved, \
        "the project should name line 5 of the file:\n%s" % saved
    with WpeSession(str(tmp_path), saved, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        assert _wait_for(w, lambda: _breakpoint_lines(w), STEP_TIMEOUT_S), \
            "the breakpoint should be back in the margin:\n%s" % _screen(w)
        marked = w.display()[_breakpoint_lines(w)[0] + 1]
        assert "return a;" in marked, \
            "it should stand on line 5 of the file:\n%s" % _screen(w)


# Go to cursor on every debugger.  Each program calls one function twice; the
# user's breakpoint is on main's first statement and the cursor goes to a line
# of the function's body, in another frame than the stop.  F4 must stop there,
# and a later Ctrl-G R must run to the end without stopping there again.
GOTO_TIMEOUT_S = 25         # a JVM, a build or an adapter, before scaling
SCALA_START_TIMEOUT_S = 150 # a build server, cold, before scaling


def _dlv_stops_on(w, line):
    """Wait for dlv's stop on @line; its build is not counted (_wait_for)."""
    return _wait_for(w, lambda: _mark_line(w) == line, GOTO_TIMEOUT_S)

GOTO_PY = (
    "def sq(v):\n"
    "    r = v * v\n"
    "    return r\n"
    "\n"
    "x = 3\n"
    "y = sq(x)\n"
    "z = sq(y)\n"
    "print('END', z)\n"
)
GOTO_JAVA = (
    "public class P {\n"
    "    static int sq(int v) {\n"
    "        int r = v * v;\n"
    "        return r;\n"
    "    }\n"
    "    public static void main(String[] a) {\n"
    "        int x = 3;\n"
    "        int y = sq(x);\n"
    "        int z = sq(y);\n"
    "        System.out.println(\"END \" + z);\n"
    "    }\n"
    "}\n"
)
JAVA_RESTART_LINE = 8       # int y = sq(x); -- "stop in P.main" stops on 7
JAVA_SQ_LINE = 3            # int r = v * v;
GOTO_A68 = (
    "PROC sq = (INT v) INT:\n"
    "BEGIN\n"
    "   INT r = v * v;\n"
    "   r\n"
    "END;\n"
    "INT x := 3;\n"
    "INT y := sq (x);\n"
    "INT z := sq (y);\n"
    "print ((z, new line))\n"
)
GOTO_GO = (
    "package main\n"
    "\n"
    "import \"fmt\"\n"
    "\n"
    "func sq(v int) int {\n"
    "\tr := v * v\n"
    "\treturn r\n"
    "}\n"
    "\n"
    "func main() {\n"
    "\tx := 3\n"
    "\ty := sq(x)\n"
    "\tz := sq(y)\n"
    "\tfmt.Println(\"END\", z)\n"
    "}\n"
)
GO_SQ_LINE = 6              # r := v * v
GOTO_RUST = (
    "fn sq(v: i32) -> i32 {\n"
    "    let r = v * v;\n"
    "    r\n"
    "}\n"
    "fn main() {\n"
    "    let x = 3;\n"
    "    let y = sq(x);\n"
    "    let z = sq(y);\n"
    "    println!(\"END {}\", z);\n"
    "}\n"
)
GOTO_SCALA = (
    "object P:\n"
    "  def sq(v: Int): Int =\n"
    "    val r = v * v\n"
    "    r\n"
    "  def main(args: Array[String]): Unit =\n"
    "    val x = 3\n"
    "    val y = sq(x)\n"
    "    val z = sq(y)\n"
    "    println(s\"END $z\")\n"
)


def _go_to_line(w, line):
    """Search > Go to Line: put the cursor on @line of the window on top."""
    w.key(ALT.SEARCH, delay=0.5)
    w.key("g", delay=0.6)
    w.key(str(line))
    w.key("\r", delay=0.6)


def _go_to_cursor_and_run_on(w, break_line, cursor_line, ended, start_timeout):
    """Stop on the user's breakpoint, F4 to @cursor_line, then Ctrl-G R to the
    end: the mark lands on the cursor's line once and never again."""
    _go_to_line(w, break_line)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == break_line, start_timeout), \
        "Ctrl-G R should stop on line %d:\n%s\n%s" \
        % (break_line, _screen(w), w.process_report())
    _go_to_line(w, cursor_line)
    assert _wait_for(w, lambda: "F4 Go to cursor" in _bottom_bar(w),
                     STEP_TIMEOUT_S), \
        "the bar should offer F4 Go to cursor:\n%s" % _screen(w)
    w.key(F4, delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) == cursor_line, GOTO_TIMEOUT_S), \
        "F4 should stop on line %d:\n%s" % (cursor_line, _screen(w))
    assert break_line in _breakpoint_lines(w), \
        "the user's breakpoint should still be there:\n%s" % _screen(w)
    assert cursor_line not in _breakpoint_lines(w), \
        "Go to cursor's breakpoint should be gone at the stop:\n%s" % _screen(w)
    w.key(CTRL_G, "r", delay=0.5)
    assert _wait_for(w, ended, GOTO_TIMEOUT_S), \
        "Ctrl-G R should run to the end without stopping on line %d again " \
        "(mark on %s):\n%s" % (cursor_line, _mark_line(w), _screen(w))


def _pdb_ended(w):
    """pdb's end of program: its box says so before pdb is let go."""
    return "End of code" in _screen(w) or not _children(w, "python3")


# @scenario SC-debug-06
def test_f4_runs_to_the_cursor_under_pdb(tmp_path):
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5) as w:
        _go_to_cursor_and_run_on(w, 5, 2, lambda: _pdb_ended(w),
                                 START_TIMEOUT_S)


# @scenario SC-debug-06
def test_f4_keeps_the_users_breakpoint_on_the_cursor_line_under_pdb(tmp_path):
    """The user's own breakpoint on the cursor's line survives Go to cursor:
    the second call stops there again."""
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5) as w:
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=0.5)
        _go_to_line(w, 5)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == 5, START_TIMEOUT_S), \
            _screen(w)
        _go_to_line(w, 2)
        w.key(F4, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == 2, STEP_TIMEOUT_S), \
            _screen(w)
        w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == 3, STEP_TIMEOUT_S), \
            _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == 2, STEP_TIMEOUT_S), \
            "the user's breakpoint on line 2 should stop the second call:\n%s" \
            % _screen(w)


# @scenario SC-debug-06
def test_f4_runs_to_the_cursor_under_jdb(tmp_path):
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), GOTO_JAVA, filename="P.java", wait=1.5) as w:
        _go_to_cursor_and_run_on(w, 7, 3, lambda: not _children(w, "jdb"),
                                 JDB_START_TIMEOUT_S)


# @scenario SC-debug-06
def test_f4_runs_to_the_cursor_under_a68g(tmp_path):
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5) as w:
        _go_to_cursor_and_run_on(w, 6, 3, lambda: not _children(w, "a68g"),
                                 START_TIMEOUT_S)


TWO_FILE_MAIN = (
    "import m\n"
    "x = 3\n"
    "y = m.f(x)\n"
    "print('END', y)\n"
)
TWO_FILE_MODULE = (
    "def f(v):\n"
    "    r = v + 1\n"
    "    s = r * 2\n"
    "    return s\n"
)


def _window_mark_line(w, name):
    """The marked source line of the window titled @name, wherever it sits
    on screen (a window opened later is cascaded below the first)."""
    disp = w.display(drain=0)
    top = next((y for y, row in enumerate(disp) if " %s " % name in row), None)
    if top is None:
        return None
    for y in range(top + 1, len(disp)):
        row = w.screen.buffer[y]
        if disp[y].lstrip("x").startswith("m"):
            return None
        if any(row[x].bg == CURRENT_LINE_BG
               for x in range(2, w.screen.columns - 1)):
            return y - top
    return None


def test_the_driver_reads_the_mark_line_of_a_cascaded_window(tmp_path):
    """The rows that ask where a stop is shown ask WpeSession.mark_line(); in
    a window cascaded below the first it still answers the source line."""
    _need("python3")
    (tmp_path / "m.py").write_text(TWO_FILE_MODULE)
    with WpeSession(str(tmp_path), TWO_FILE_MAIN, filename="p.py",
                    wait=1.5) as w:
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == 2, START_TIMEOUT_S), \
            _screen(w)
        assert _step(w, F8, 3), _screen(w)
        w.key(F7, delay=0.5)
        # pdb stops on the "def" line, line 1 of m.py.
        assert _wait_for(w, lambda: _window_mark_line(w, "m.py") == 1,
                         STEP_TIMEOUT_S), \
            "F7 should mark line 1 of m.py:\n%s" % _screen(w)
        assert w.mark_line() == 1, \
            "mark_line() says %r:\n%s" % (w.mark_line(), _screen(w))


# @scenario SC-debug-02
def test_a_file_opened_during_a_session_gets_the_debugger_bar(tmp_path):
    """F7 into a function of another file opens that file with the
    debugger's keys on its bottom row, and F4 there runs to the cursor; when
    the session ends both files show their editing keys again."""
    _need("python3")
    (tmp_path / "m.py").write_text(TWO_FILE_MODULE)
    with WpeSession(str(tmp_path), TWO_FILE_MAIN, filename="p.py",
                    wait=1.5) as w:
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == 2, START_TIMEOUT_S), \
            _screen(w)
        assert _step(w, F8, 3), _screen(w)
        w.key(F7, delay=0.5)
        assert _wait_for(w, lambda: " m.py " in _screen(w), STEP_TIMEOUT_S), \
            "F7 should open m.py:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "F4 Go to cursor" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "m.py should show the debugger's keys:\n%s" % _screen(w)
        _go_to_line(w, 3)
        w.key(F4, delay=0.5)
        assert _wait_for(w, lambda: _window_mark_line(w, "m.py") == 3,
                         STEP_TIMEOUT_S), \
            "F4 in m.py should run to line 3:\n%s" % _screen(w)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "python3"),
                         STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: "F4 Search" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "m.py should show the editing keys after the session:\n%s" \
            % _screen(w)
        _source_window_on_top(w)
        assert _wait_for(w, lambda: "F4 Search" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "p.py should show the editing keys after the session:\n%s" \
            % _screen(w)


# @scenario SC-debug-07
def test_a_breakpoint_toggled_off_under_a68g_no_longer_stops(tmp_path):
    """Under a68g a breakpoint removed with Ctrl-G B while the session runs
    stops the program no more: Ctrl-G R goes on to the breakpoint that is
    left."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5) as w:
        for line in (6, 3, 8):
            _go_to_line(w, line)
            w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == 6, START_TIMEOUT_S), \
            _screen(w)
        _go_to_line(w, 3)
        w.key(CTRL_G, "b", delay=0.5)           # toggle line 3 off
        assert 3 not in _breakpoint_lines(w), _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) in (3, 8), STEP_TIMEOUT_S), \
            _screen(w)
        assert _mark_line(w) == 8, \
            "the program should stop only on line 8, not on the removed " \
            "breakpoint on line 3:\n%s" % _screen(w)


# @scenario SC-debug-06
def test_f4_runs_to_the_cursor_under_dlv(tmp_path):
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GOTO_GO, filename="main.go", wait=2.0) as w:
        _go_to_cursor_and_run_on(w, 11, 6, lambda: not _children(w, "dlv"),
                                 GOTO_TIMEOUT_S)


# @scenario SC-debug-06
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_f4_runs_to_the_cursor_under_a_rust_adapter(tmp_path, adapter, binary):
    _need("rustc", binary)
    with WpeSession(str(tmp_path), GOTO_RUST, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        _go_to_cursor_and_run_on(w, 6, 2, lambda: not _children(w, binary),
                                 RUST_START_TIMEOUT_S)


def _f7_into_the_callee(w, call_line, callee_text, start_s):
    """Stop on @call_line, F7: the stop is inside the called function (the
    marked row carries @callee_text)."""
    _go_to_line(w, call_line)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) is not None, start_s), \
        "Ctrl-G R should stop on line %d:\n%s" % (call_line, _screen(w))
    w.key(F7, delay=0.5)
    assert _wait_for(w, lambda: callee_text in (_marked_text(w) or ""),
                     GOTO_TIMEOUT_S), \
        "F7 should stop inside the called function (mark on %r):\n%s" \
        % (_marked_text(w), _screen(w))


# @scenario SC-debug-01
def test_f7_steps_into_a_called_function_under_dlv(tmp_path):
    """F7 on a call stops inside the called function under dlv."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GOTO_GO, filename="main.go", wait=2.0) as w:
        # dlv enters the function at its declaration line.
        _f7_into_the_callee(w, 12, "func sq(v int) int {", GOTO_TIMEOUT_S)


# @scenario SC-debug-01
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_f7_steps_into_a_called_function_under_a_rust_adapter(
        tmp_path, adapter, binary):
    """F7 on a call stops inside the called function under a Rust adapter."""
    _need("rustc", binary)
    with WpeSession(str(tmp_path), GOTO_RUST, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        _f7_into_the_callee(w, 7, "let r = v * v;", RUST_START_TIMEOUT_S)


# @scenario SC-debug-06
def test_f4_runs_to_the_cursor_under_scala(tmp_path):
    _need("scala-cli")
    with WpeSession(str(tmp_path), GOTO_SCALA, filename="p.scala",
                    wait=2.0) as w:
        _go_to_cursor_and_run_on(w, 6, 3,
                                 lambda: "Program exited" in _screen(w),
                                 SCALA_START_TIMEOUT_S)


# @scenario SC-debug-02
def test_a_debug_adapter_session_shows_the_debugger_bar(tmp_path):
    """A Go session started through dlv names the debugger's keys on the
    source window's bottom row once it stops, as every other session does."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GOTO_GO, filename="main.go", wait=2.0) as w:
        _go_to_line(w, 11)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _dlv_stops_on(w, 11), _screen(w)
        _source_window_on_top(w)
        assert _wait_for(w, lambda: "F7 Trace" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the source window should show the debugger's keys:\n%s" \
            % _screen(w)


# @scenario SC-debug-06
def test_f4_in_messages_does_not_run_the_program(tmp_path):
    """F4 with Messages on top during a session is not Go to cursor: the
    program stays stopped where it was."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(ALT_2, delay=0.5)                 # Messages on top
        assert "F4 Go to cursor" not in _bottom_bar(w), _screen(w)
        w.key(F4, delay=1.0)
        w.key("\033", delay=0.5)                # close Find if it opened
        w._drain(1.0)
        assert _children(w, "gdb"), \
            "the program should not have run to its end:\n%s" % _screen(w)
        _source_window_on_top(w)
        assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "the stop should still be on line %d:\n%s" \
            % (C_BREAK_LINE, _screen(w))


# Breakpoints changed while a session runs, on every debugger.  The same
# programs as Go to cursor.  The line a restarted session must stop on is
# never main's first statement: a debugger the user gave no breakpoint gets
# one of the editor's own there, so a test waiting on that line would also
# pass when the user's breakpoints were lost across the restart.  Each pair
# below is a line main reaches only after its first statement, and a line
# inside the function main calls there.
GOTO_C = (
    "#include <stdio.h>\n"
    "int sq(int v)\n"
    "{\n"
    "  int r = v * v;\n"
    "  return r;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  int y = sq(x);\n"
    "  int z = sq(y);\n"
    "  printf(\"END %d\\n\", z);\n"
    "  return 0;\n"
    "}\n"
)
C_RESTART_LINE = 10         # int y = sq(x); -- "b main" stops on 9, never here
C_SQ_LINE = 4               # int r = v * v;
HEALTH_LINE = 1             # where the cursor goes to prove the editor answers


def _takes_keys(w):
    """The editor still answers: Go to Line moves the cursor, and the
    line:column field follows."""
    _go_to_line(w, HEALTH_LINE)
    return _wait_for(w, lambda: _status_field_line(w) == HEALTH_LINE,
                     STEP_TIMEOUT_S)


END_BOXES = ("End of code", "Debugger stopped")


def _dismiss_the_end_box(w):
    """Some debuggers' end of program is said in a box: Enter closes it, so
    the next Ctrl-G R reaches the editor."""
    w._drain(1.0)
    if any(text in _screen(w) for text in END_BOXES):
        w.key("\r", delay=0.5)


def _runs_to_the_end_past(w, line, ended, timeout):
    """Wait for @ended; False as soon as the mark lands on @line instead."""
    landed = {"on_line": False}

    def line_marked_or_ended():
        landed["on_line"] = _mark_line(w) == line
        return landed["on_line"] or ended()

    over = wait_until(w, line_marked_or_ended, timeout,
                      what="the run to end past line %d" % line,
                      turn_s=POLL_S)
    return over and not landed["on_line"]


def _toggle_and_remove_in_a_session(w, first, second, ended, start_timeout):
    """Stopped on @first: (a) Ctrl-G B on @second arms it and Ctrl-G R stops
    there; (b) after a restart, Ctrl-G B on @second disarms it and Ctrl-G R
    runs to the end; (c) after another start, @second set again and Ctrl-G M
    removes every breakpoint, so Ctrl-G R runs to the end.  @ended is a
    factory: called before a run, it returns the test for that run's end."""
    _go_to_line(w, first)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == first, start_timeout), \
        "Ctrl-G R should stop on line %d:\n%s" % (first, _screen(w))
    # (a) a breakpoint set while the session runs stops the program
    _go_to_line(w, second)
    w.key(CTRL_G, "b", delay=0.5)
    assert second in _breakpoint_lines(w), _screen(w)
    w.key(CTRL_G, "r", delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) == second, GOTO_TIMEOUT_S), \
        "the breakpoint set during the session should stop the program on " \
        "line %d:\n%s" % (second, _screen(w))
    # (b) the same breakpoint toggled off stops it no more
    done = ended()
    w.key(CTRL_G, "q", delay=0.5)
    assert _wait_for(w, done, GOTO_TIMEOUT_S), \
        "Ctrl-G Q should end the session:\n%s" % _screen(w)
    _dismiss_the_end_box(w)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == first, start_timeout), \
        "the restarted session should stop on line %d:\n%s" \
        % (first, _screen(w))
    _go_to_line(w, second)
    w.key(CTRL_G, "b", delay=0.5)
    assert second not in _breakpoint_lines(w), _screen(w)
    assert _takes_keys(w), \
        "the editor should take keys after the breakpoint went:\n%s" \
        % _screen(w)
    done = ended()
    w.key(CTRL_G, "r", delay=0.5)
    assert _runs_to_the_end_past(w, second, done, GOTO_TIMEOUT_S), \
        "Ctrl-G R should run to the end, not stop on the removed breakpoint " \
        "on line %d (mark on %s):\n%s" % (second, _mark_line(w), _screen(w))
    # (c) Remove all breakpoints, the one set during the session included.
    # A session some adapters keep open after the end is ended first, so the
    # mark the next stop puts is not one left from this run.
    _dismiss_the_end_box(w)
    w.key(CTRL_G, "q", delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) is None, GOTO_TIMEOUT_S), \
        "no line should be marked once the session ended:\n%s" % _screen(w)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == first, start_timeout), \
        "the third session should stop on line %d:\n%s" % (first, _screen(w))
    _go_to_line(w, second)
    w.key(CTRL_G, "b", delay=0.5)
    assert second in _breakpoint_lines(w), _screen(w)
    w.key(CTRL_G, "m", delay=0.5)
    assert _breakpoint_lines(w) == [], \
        "Ctrl-G M should clear the margin:\n%s" % _screen(w)
    assert _takes_keys(w), \
        "the editor should take keys after Remove all:\n%s" % _screen(w)
    done = ended()
    w.key(CTRL_G, "r", delay=0.5)
    assert _runs_to_the_end_past(w, second, done, GOTO_TIMEOUT_S), \
        "after Remove all, Ctrl-G R should run to the end (mark on %s):\n%s" \
        % (_mark_line(w), _screen(w))


def _process_ended(w, name):
    """The end of a session whose debugger is the editor's child @name."""
    return lambda: (lambda: not _children(w, name))


def _last_message(w):
    """The last line of text in the Messages window, or "" when it has none."""
    lines = [row[1:-1].strip() for row, _ in _messages_rows(w)]
    lines = [line for line in lines if line]
    return lines[-1] if lines else ""


def _says_last(w, *texts):
    """The end of a run told by Messages: its last line becomes one of
    @texts, where it was another line before the run."""
    def says_end():
        return any(text in _last_message(w) for text in texts)

    def factory():
        before = _last_message(w)
        return lambda: says_end() and _last_message(w) != before
    return factory


# @scenario SC-debug-07
def test_breakpoints_changed_in_a_session_under_gdb(tmp_path):
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GOTO_C, filename="p.c", wait=1.5) as w:
        _toggle_and_remove_in_a_session(w, C_RESTART_LINE, C_SQ_LINE,
                                        _process_ended(w, "gdb"),
                                        START_TIMEOUT_S)


# @scenario SC-debug-07
def test_breakpoints_changed_in_a_session_under_pdb(tmp_path):
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5) as w:
        _toggle_and_remove_in_a_session(w, 5, 2,
                                        lambda: (lambda: _pdb_ended(w)),
                                        START_TIMEOUT_S)


# @scenario SC-debug-07
def test_breakpoints_changed_in_a_session_under_jdb(tmp_path):
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), GOTO_JAVA, filename="P.java", wait=1.5) as w:
        _toggle_and_remove_in_a_session(w, JAVA_RESTART_LINE, JAVA_SQ_LINE,
                                        _process_ended(w, "jdb"),
                                        JDB_START_TIMEOUT_S)


# @scenario SC-debug-07
def test_breakpoints_changed_in_a_session_under_a68g(tmp_path):
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5) as w:
        _toggle_and_remove_in_a_session(w, 6, 3, _process_ended(w, "a68g"),
                                        START_TIMEOUT_S)


# @scenario SC-debug-07
def test_breakpoints_changed_in_a_session_under_dlv(tmp_path):
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GOTO_GO, filename="main.go", wait=2.0) as w:
        _toggle_and_remove_in_a_session(w, 11, 6, _process_ended(w, "dlv"),
                                        GOTO_TIMEOUT_S)


# @scenario SC-debug-07
def test_remove_all_under_an_adapter_after_a_start_with_no_breakpoint(tmp_path):
    """Remove all in an adapter session that stopped at the program's start
    because the user had marked nothing: the one line he then marks goes, the
    margin clears, the program runs to its end and the editor still takes
    keys.  The session's first stop is the adapter's own, not a line of the
    user's, which is the case the other adapter tests do not reach."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GOTO_GO, filename="main.go", wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is not None, GOTO_TIMEOUT_S), \
            "the adapter should stop at the program's start:\n%s" % _screen(w)
        _go_to_line(w, GO_SQ_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        assert GO_SQ_LINE in _breakpoint_lines(w), _screen(w)
        w.key(CTRL_G, "m", delay=0.5)
        assert _breakpoint_lines(w) == [], \
            "Ctrl-G M should clear the margin:\n%s" % _screen(w)
        assert _takes_keys(w), \
            "the editor should take keys after Remove all:\n%s" % _screen(w)
        done = _process_ended(w, "dlv")()
        w.key(CTRL_G, "r", delay=0.5)
        assert _runs_to_the_end_past(w, GO_SQ_LINE, done, GOTO_TIMEOUT_S), \
            "after Remove all, Ctrl-G R should run to the end, not stop on " \
            "line %d (mark on %s):\n%s" \
            % (GO_SQ_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-07
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_breakpoints_changed_in_a_session_under_a_rust_adapter(
        tmp_path, adapter, binary):
    _need("rustc", binary)
    with WpeSession(str(tmp_path), GOTO_RUST, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        _toggle_and_remove_in_a_session(w, 6, 2, _process_ended(w, binary),
                                        RUST_START_TIMEOUT_S)


# @scenario SC-debug-07
def test_breakpoints_changed_in_a_session_under_scala(tmp_path):
    _need("scala-cli")
    with WpeSession(str(tmp_path), GOTO_SCALA, filename="p.scala",
                    wait=2.0) as w:
        _toggle_and_remove_in_a_session(w, 6, 3,
                                        _says_last(w, "End of Debugging",
                                                   "Program exited"),
                                        SCALA_START_TIMEOUT_S)


# Show stack, Finish function and the program's end on every debugger, with
# the programs of Go to cursor: the program stops in the body of sq, which
# main calls on CALL_LINE.  gdb is the reference: its Stack window lists
# "#0  sq (v=3) at p.c:4" over "#1  main () at p.c:10", Enter on a row marks
# that frame's line, Finish function marks the caller's line, and a program
# that ends says so in Messages.  The others must do the same.
FINISH_OUTERMOST_LINE = "Finish function: not meaningful in the outermost frame."
MODAL_MARKS = (" OK ", "End of code", "Debugger stopped")
FRAME_ROW = re.compile(r"#\d+  \S+(?: \S+)*")


def _stack_frames(w):
    """The Stack window's frame rows, top to bottom ("#0  sq at p.py:2")."""
    frames = []
    inside = False
    for line in w.display(drain=0):
        if " Stack " in line:
            inside = True
            continue
        if not inside:
            continue
        found = FRAME_ROW.search(line)
        if found:
            frames.append(found.group(0))
        elif frames:
            break
    return frames


def _messages_lines(w):
    """Every line of text in the Messages window."""
    return [row[1:-1].strip() for row, _ in _messages_rows(w)]


def _no_modal(w):
    """No box waits for a key: no OK button, no end-of-program box."""
    screen = _screen(w)
    return not any(mark in screen for mark in MODAL_MARKS)


def _stop_in_the_function(w, body_line, start_timeout):
    """Breakpoint on @body_line, Ctrl-G R, wait for the stop there."""
    _go_to_line(w, body_line)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == body_line, start_timeout), \
        _wait_failed(w, "Ctrl-G R should stop on line %d" % body_line)


def _shows_the_stack(w, body_line, inner, outer, call_line, start_timeout):
    """Stopped in sq: Ctrl-G K lists sq over its caller, each with its
    function and its file:line (@inner, @outer: texts each row holds), and
    Enter on the caller's row marks @call_line (None: the caller's row names
    no line to mark)."""
    _stop_in_the_function(w, body_line, start_timeout)
    w.key(CTRL_G, "k", delay=0.5)
    assert _wait_for(w, lambda: len(_stack_frames(w)) >= 2, STEP_TIMEOUT_S), \
        "Ctrl-G K should list at least two frames:\n%s" % _screen(w)
    frames = _stack_frames(w)
    assert frames[0].startswith("#0") and \
        all(text in frames[0] for text in inner), \
        "the innermost frame should come first, %s:\n%s" % (inner, _screen(w))
    assert frames[1].startswith("#1") and \
        all(text in frames[1] for text in outer), \
        "its caller should come next, %s:\n%s" % (outer, _screen(w))
    assert _no_modal(w), "Show stack should open no box:\n%s" % _screen(w)
    if call_line is None:
        return
    w.key(DOWN, delay=0.4)
    w.key("\r", delay=0.8)
    assert _wait_for(w, lambda: _mark_line(w) == call_line, STEP_TIMEOUT_S), \
        "Enter on the caller's row should mark line %d (mark on %s):\n%s" \
        % (call_line, _mark_line(w), _screen(w))


def _finishes_to_the_caller(w, body_line, caller_line, running, start_timeout):
    """Stopped in sq, the cursor moved away: Ctrl-G F marks @caller_line in
    the caller.  Ctrl-G F there, in the outermost frame, says so in one line
    and leaves the session where it was (@running: the session is alive)."""
    _stop_in_the_function(w, body_line, start_timeout)
    _go_to_line(w, HEALTH_LINE)
    w.key(CTRL_G, "f", delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) == caller_line, GOTO_TIMEOUT_S), \
        "Ctrl-G F should mark line %d of the caller (mark on %s):\n%s" \
        % (caller_line, _mark_line(w), _screen(w))
    assert _no_modal(w), "Finish function should open no box:\n%s" % _screen(w)
    w.key(CTRL_G, "f", delay=0.5)
    assert _wait_for(w, lambda: FINISH_OUTERMOST_LINE in _messages_lines(w),
                     STEP_TIMEOUT_S), \
        "Ctrl-G F in the outermost frame should say so in Messages:\n%s" \
        % _screen(w)
    assert _no_modal(w), \
        "the outermost frame should be said without a box:\n%s" % _screen(w)
    assert _mark_line(w) == caller_line and running(), \
        "the session should stay stopped on line %d (mark on %s):\n%s" \
        % (caller_line, _mark_line(w), _screen(w))


def _ends_with_one_line(w, body_line, end_line, ended, start_timeout):
    """Stopped in sq: Ctrl-G R runs to the end; Messages holds @end_line,
    no box waits for a key, the mark goes and the editor takes keys."""
    _stop_in_the_function(w, body_line, start_timeout)
    _go_to_line(w, body_line)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=0.5)
    assert _wait_for(w, lambda: end_line in _messages_lines(w),
                     GOTO_TIMEOUT_S), \
        _wait_failed(w, "Messages should say %r" % end_line)
    assert _no_modal(w), "the end should open no box:\n%s" % _screen(w)
    assert _wait_for(w, ended, GOTO_TIMEOUT_S), \
        _wait_failed(w, "the session should end with the program")
    assert _wait_for(w, lambda: _mark_line(w) is None, STEP_TIMEOUT_S), \
        _wait_failed(w, "no line should stay marked")
    assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)


STACK_COLS = 160   # the Stack window takes a third: room for a whole row


def _go_session(tmp_path, cols=80):
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    return WpeSession(str(tmp_path), GOTO_GO, filename="main.go", wait=2.0,
                      cols=cols)


def _rust_session(tmp_path, adapter, cols=80):
    return WpeSession(str(tmp_path), GOTO_RUST, filename="main.rs", wait=2.0,
                      cols=cols, env_extra={"XWPE_DAP_ADAPTER": adapter})


def _scala_session(tmp_path, cols=80):
    return WpeSession(str(tmp_path), GOTO_SCALA, filename="p.scala", wait=2.0,
                      cols=cols)


def _alive(w, name):
    return lambda: bool(_children(w, name))


# A line typed and not saved is part of the program the session debugs: Run
# saves the window first, as the build of C, Python and Java does, so the
# adapter (dlv, the compiler Rust is built with, the Scala build server) reads
# what the screen shows.  The typed text is a build error, which is the
# compiler's to say, and no stop shows the old program.
UNSAVED_TEXT = "zz "
SAVED_AT_RUN_S = 20          # the save happens before the build starts


def _text_on_disk(tmp_path, name):
    return (tmp_path / name).read_text()


def _runs_with_unsaved_text(w, tmp_path, name, line):
    """Type UNSAVED_TEXT at the start of @line without saving, press Run,
    and wait for the text to be in the file on disk."""
    _go_to_line(w, line)
    w.key(UNSAVED_TEXT, delay=0.3)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: UNSAVED_TEXT in _text_on_disk(tmp_path, name),
                     SAVED_AT_RUN_S), \
        "Run should save the window first; %s on disk:\n%s" \
        % (name, _text_on_disk(tmp_path, name))


# @scenario SC-debug-33
def test_run_under_dlv_saves_the_window_first(tmp_path):
    _need("dlv", "go")
    with _go_session(tmp_path) as w:
        _runs_with_unsaved_text(w, tmp_path, "main.go", GO_SQ_LINE)


# @scenario SC-debug-33
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_run_under_a_rust_adapter_saves_the_window_first(tmp_path, adapter,
                                                         binary):
    _need("rustc", binary)
    with _rust_session(tmp_path, adapter) as w:
        _runs_with_unsaved_text(w, tmp_path, "main.rs", RUST_MAIN_FIRST_LINE)


# @scenario SC-debug-33
def test_run_under_scala_saves_the_window_first(tmp_path):
    _need("scala-cli")
    with _scala_session(tmp_path) as w:
        _runs_with_unsaved_text(w, tmp_path, "p.scala", 3)


# The program writes the file "ran" and then waits to read a line, so the row
# knows when it runs without looking at any window.
RUST_SAYS_IT_RUNS = typed_rows.RUST.replace(
    "    std::io::stdin().read_line(&mut n)",
    "    std::fs::write(\"ran\", \"\").unwrap();\n"
    "    std::io::stdin().read_line(&mut n)")
RUST_AFTER_THE_READS = 9     # its println, past both reads: never reached
ALT_NOTES = "\0333"          # window 3; the File Manager that opened it is 2
ALT_HIS_MESSAGES = "\0334"   # window 4


# @scenario SC-debug-174
@pytest.mark.parametrize("name", ["gdb-dap", "lldb-dap"])
def test_a_window_picked_while_an_adapter_starts_stays_in_front(tmp_path, name):
    """A user who goes to another file while the debugger loads is still in it
    once the program runs; the start does not take him anywhere."""
    with typed_rows.Held(tmp_path, name, source=RUST_SAYS_IT_RUNS) as h:
        (tmp_path / "his" / "notes.txt").write_text("my notes\n")
        _open_a_second_file(h.w, "notes.txt")
        h.w.key(ALT_1, delay=0.4)
        _go_to_line(h.w, RUST_AFTER_THE_READS)
        h.w.key(CTRL_G, "b", delay=0.5)
        h.run()
        h.w.key(ALT_NOTES, delay=0.5)
        assert _wait_for(h.w, lambda: wpe_driver.active_window_title(
            h.w.display()).text.endswith("notes.txt"), STEP_TIMEOUT_S), h.text()
        h.go()
        assert _wait_for(h.w, (tmp_path / "his" / "ran").exists,
                         RUST_START_TIMEOUT_S), \
            "the program should run to its first read:\n%s" % h.text()
        # with the adapter's answer, before the program is let run: we_debug.c e_d_dap_start_give_back_front
        assert wpe_driver.active_window_title(
            h.w.display()).text.endswith("notes.txt"), \
            "the window he picked should still be in front:\n%s" % h.text()
        h.w.key(ALT_HIS_MESSAGES, delay=0.5)     # the program did run
        h.sees("name? ")


# Debug > Quit while Run builds the program for the session ends the build as
# Esc does, and the session never starts: a compiler that takes three seconds
# (tests/stubs/slowbuild) leaves the time to press it.
SLOW_BUILD_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                              "stubs", "slowbuild")
QUIT_DURING_BUILD = [("ctrl-g-q", (CTRL_G, "q")), ("ctrl-f2", ("\x1b[1;5Q",))]


# @scenario SC-debug-17
@pytest.mark.parametrize("keys", [k for _, k in QUIT_DURING_BUILD],
                         ids=[n for n, _ in QUIT_DURING_BUILD])
def test_quit_while_run_builds_the_program_cancels_the_session(tmp_path, keys):
    _need("gcc", "gdb")
    env = {"PATH": SLOW_BUILD_DIR + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), GOTO_C, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _go_to_line(w, C_SQ_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.3)
        w.key(*keys, delay=0.3)
        assert _wait_for(w, lambda: "cancelled" in _screen(w),
                         STEP_TIMEOUT_S), \
            "Quit should end the build and say so:\n%s" % _screen(w)
        w._drain(SETTLE_AFTER_QUIT_S)
        # with the cancel: we_cancel.c e_cancel_debug_start
        assert _mark_line(w) is None and "No debug session" not in _screen(w), \
            "no session may start after Quit (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        assert not _children(w, "gdb"), "a gdb is left after Quit"
        assert _wait_for(w, lambda: not _children(w, "gcc"), STEP_TIMEOUT_S), \
            "the compiler the build runs is left after Quit"


# The file was replaced on disk while the window holds new text; Run saves
# first and the editor asks before it overwrites.  Saying No or Esc leaves
# the older file on the disk: no session starts on it (it would stop on a
# line that shows other text).
REFUSED_SAVE_PROGS = {"rust": ("rustc", "main.rs", GOTO_RUST, 7), "gdb": ("gcc", "p.c", GOTO_C, 10)}
NO_SESSION_WAIT_S = 5       # after the start was said to end
NOT_SAVED_LINE = "%s was not saved: nothing was built"


def _replace_on_disk(tmp_path, name, text):
    """What another program does to the file: a new file under its name."""
    other = tmp_path / ("replacement-of-" + name)
    other.write_text(text)
    other.rename(tmp_path / name)


# @scenario SC-debug-33
@pytest.mark.parametrize("answer", ["n", ESC], ids=["no", "esc"])
@pytest.mark.parametrize("debugger", list(REFUSED_SAVE_PROGS))
def test_a_refused_save_does_not_start_a_session_on_the_old_file(
        tmp_path, debugger, answer):
    compiler, name, source, line = REFUSED_SAVE_PROGS[debugger]
    _need("gdb", compiler)
    trace = str(tmp_path / "ui.trace")
    with WpeSession(str(tmp_path), source, filename=name, wait=2.0,
                    env_extra={"XWPE_UI_TRACE": trace}) as w:
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.4)
        w.key("z", delay=0.3)
        _replace_on_disk(tmp_path, name, source)
        w.key(CTRL_G, "r", delay=1.5)
        w.key(answer, delay=1.0)
        assert _wait_for(w, lambda: NOT_SAVED_LINE % name in _screen(w),
                         STEP_TIMEOUT_S), \
            "the refused save should end the start and say so:\n%s" \
            % _screen(w)
        assert not _wait_for(w, lambda: "stop shown" in
                             (tmp_path / "ui.trace").read_text(),
                             NO_SESSION_WAIT_S), \
            "no session may start on the file of the disk:\n%s" % _screen(w)


# gdb's own word for a breakpoint set at a stop ("Breakpoint 2 at 0x...:
# file main.rs, line 7.") is the adapter's, never the program's output: it is
# not written to Messages, which stays closed as it was.
RUST_MARK_LINE = 7
GDB_MARK_WORDS = "Breakpoint 2 at"


# @scenario SC-debug-33
def test_a_breakpoint_set_at_a_stop_under_gdb_adds_no_program_output(tmp_path):
    _need("rustc", "gdb")
    with _rust_session(tmp_path, "gdb") as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == RUST_MAIN_FIRST_LINE,
                         RUST_START_TIMEOUT_S), \
            _wait_failed(w, "gdb should stop at the start of main")
        _go_to_line(w, RUST_MARK_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w._drain(NOTHING_MORE_S)
        # with the adapter's word: we_dap.c dap_output_event
        assert GDB_MARK_WORDS not in _screen(w), \
            "gdb's word for the mark is not program output:\n%s" % _screen(w)


EMPTY_LINE_RUST = (
    "fn main() {\n"
    "    let x = 3;\n"
    "\n"
    "    println!(\"END {}\", x);\n"
    "}\n"
    "\n"
    "\n"
)
EMPTY_LINE = 7     # past the last line of code: gdb has no code to bind it to
GDB_REFUSAL_WORDS = ("No compiled code", "(-source")


# @scenario SC-debug-164
def test_a_breakpoint_on_an_empty_line_at_a_stop_under_gdb_adds_no_program_output(tmp_path):
    """gdb answers a mark on a line with no code with words of its own ("No
    compiled code for line 3", "Breakpoint 2 ... pending"): they are not the
    program's, so Messages does not show them; the status row says that the
    mark is not placed."""
    _need("rustc", "gdb")
    with WpeSession(str(tmp_path), EMPTY_LINE_RUST, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "gdb"}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is not None,
                         RUST_START_TIMEOUT_S), \
            _wait_failed(w, "gdb should stop at the start of main")
        _go_to_line(w, EMPTY_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w._drain(NOTHING_MORE_S)
        screen = _screen(w)
        for words in GDB_REFUSAL_WORDS:
            assert words not in screen, \
                "gdb's word %r is not program output:\n%s" % (words, screen)
        assert "not confirmed" in _bottom_bar(w), \
            "the status row says the mark is not placed:\n%s" % screen


GDB_C_MARK_WORDS = ("Breakpoint 2 at", "Breakpoint 2,")


# @scenario SC-debug-33
def test_a_breakpoint_set_at_a_stop_under_gdb_adds_no_gdb_words_in_c(tmp_path):
    """The same under gdb's own interface for C: a breakpoint set at a stop
    puts none of gdb's sentences in Messages."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _go_to_line(w, C_BREAK_LINE + 1)
        w.key(CTRL_G, "b", delay=0.5)
        w._drain(NOTHING_MORE_S)
        screen = _screen(w)
        for words in GDB_C_MARK_WORDS:
            assert words not in screen, \
                "gdb's sentence %r is in Messages:\n%s" % (words, screen)


# Run or a step with no breakpoint stops at the start of the user's code
# under C, Java, Go and pdb; Rust ran away to the program's end instead.
RUST_MAIN_FIRST_LINE = 6    # let x = 3;
RUST_START_KEYS = [("run", (CTRL_G, "r")), ("f8", (F8,)), ("f7", (F7,))]


# @scenario SC-debug-01
@pytest.mark.parametrize("keys", [k for _, k in RUST_START_KEYS],
                         ids=[n for n, _ in RUST_START_KEYS])
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_a_rust_start_with_no_breakpoint_stops_at_the_start_of_main(
        tmp_path, adapter, binary, keys):
    _need("rustc", binary)
    with _rust_session(tmp_path, adapter) as w:
        w.key(*keys, delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == RUST_MAIN_FIRST_LINE,
                         RUST_START_TIMEOUT_S), \
            _wait_failed(w, "the start should stop on line %d of main "
                         "(mark on %s)" % (RUST_MAIN_FIRST_LINE, _mark_line(w)))
        assert _alive(w, binary)(), \
            "the session should still run:\n%s" % _screen(w)


# @scenario SC-debug-33
def test_show_stack_under_pdb(tmp_path):
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5,
                    cols=STACK_COLS) as w:
        _shows_the_stack(w, 2, ("sq", "p.py:2"), ("<module>", "p.py:6"), 6,
                         START_TIMEOUT_S)


# @scenario SC-debug-33
def test_show_stack_under_jdb(tmp_path):
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), GOTO_JAVA, filename="P.java", wait=1.5,
                    cols=STACK_COLS) as w:
        _shows_the_stack(w, JAVA_SQ_LINE, ("P.sq", "P.java:3"),
                         ("P.main", "P.java:8"), JAVA_RESTART_LINE,
                         JDB_START_TIMEOUT_S)


# @scenario SC-debug-33
def test_show_stack_under_a68g(tmp_path):
    """a68g names no call sites: the main program's row has no line."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5,
                    cols=STACK_COLS) as w:
        _shows_the_stack(w, 3, ("sq", "p.a68:3"), ("(main program) in p.a68",),
                         None, START_TIMEOUT_S)


# @scenario SC-debug-33
def test_show_stack_under_dlv(tmp_path):
    _need("dlv", "go")
    with _go_session(tmp_path, STACK_COLS) as w:
        _shows_the_stack(w, GO_SQ_LINE, ("main.sq", "main.go:6"),
                         ("main.main", "main.go:12"), 12, GOTO_TIMEOUT_S)


# @scenario SC-debug-33
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_show_stack_under_a_rust_adapter(tmp_path, adapter, binary):
    _need("rustc", binary)
    with _rust_session(tmp_path, adapter, STACK_COLS) as w:
        _shows_the_stack(w, 2, ("sq", "main.rs:2"), ("main", "main.rs:7"), 7,
                         RUST_START_TIMEOUT_S)


# @scenario SC-debug-33
def test_show_stack_under_scala(tmp_path):
    _need("scala-cli")
    with _scala_session(tmp_path, STACK_COLS) as w:
        _shows_the_stack(w, 3, ("sq", "p.scala:3"), ("main", "p.scala:7"), 7,
                         SCALA_START_TIMEOUT_S)


# pdb stands on the script's first statement when it starts.  A breakpoint
# there, or a step as the first key, makes that statement the stop (gdb, jdb
# and dlv stop at the start of the program for a step); "continue" from there
# used to run the script to its end.  A "#!" line first moves the statement
# to line 2.
PDB_FIRST_SOURCES = [
    ("plain", "x = 3\ny = 4\nprint(x + y)\n", 1),
    ("shebang", "#!/usr/bin/env python3\nx = 3\ny = 4\nprint(x + y)\n", 2),
]
PDB_FIRST_KEYS = [
    ("breakpoint", None),
    ("f7", F7),
    ("f8", F8),
]


# @scenario SC-debug-30
@pytest.mark.parametrize("key", [k for _, k in PDB_FIRST_KEYS],
                         ids=[n for n, _ in PDB_FIRST_KEYS])
@pytest.mark.parametrize("source,first", [(s, f) for _, s, f in PDB_FIRST_SOURCES],
                         ids=[n for n, _, _ in PDB_FIRST_SOURCES])
def test_pdb_stops_on_the_first_statement(tmp_path, source, first, key):
    """A breakpoint on the script's first statement stops there, and so does
    a step as the first key; the script is not run to its end."""
    _need("python3")
    with WpeSession(str(tmp_path), source, filename="p.py", wait=1.5) as w:
        if key is None:
            _go_to_line(w, first)
            w.key(CTRL_G, "b", delay=0.4)
            w.key(CTRL_G, "r", delay=1.0)
        else:
            w.key(key, delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == first, START_TIMEOUT_S), \
            _wait_failed(w, "pdb should stop on line %d (mark on %s)"
                         % (first, _mark_line(w)))
        assert _alive(w, "python3")(), \
            "the session should still run:\n%s" % _screen(w)


# @scenario SC-debug-34
def test_finish_function_under_pdb(tmp_path):
    """pdb's "return" stops at the end of sq; the caller's line is marked."""
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5) as w:
        _finishes_to_the_caller(w, 2, 6, _alive(w, "python3"),
                                START_TIMEOUT_S)


# @scenario SC-debug-34
def test_finish_function_under_gdb(tmp_path):
    """gdb (line interface and MI, the file's two parameters): Finish in sq
    marks the caller's line, and Finish in main, the outermost frame, says
    so in one line and leaves the session where it was."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GOTO_C, filename="p.c", wait=1.5) as w:
        _finishes_to_the_caller(w, C_SQ_LINE, C_RESTART_LINE,
                                _alive(w, "gdb"), START_TIMEOUT_S)


# @scenario SC-debug-34
def test_finish_function_under_jdb(tmp_path):
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), GOTO_JAVA, filename="P.java", wait=1.5) as w:
        _finishes_to_the_caller(w, JAVA_SQ_LINE, JAVA_RESTART_LINE,
                                _alive(w, "jdb"), JDB_START_TIMEOUT_S)


# @scenario SC-debug-34
def test_finish_function_under_a68g(tmp_path):
    """a68g stops at the caller's next unit, the line after the call."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5) as w:
        _finishes_to_the_caller(w, 3, 8, _alive(w, "a68g"), START_TIMEOUT_S)


# @scenario SC-debug-34
def test_finish_function_under_dlv(tmp_path):
    _need("dlv", "go")
    with _go_session(tmp_path) as w:
        _finishes_to_the_caller(w, GO_SQ_LINE, 12, _alive(w, "dlv"),
                                GOTO_TIMEOUT_S)


# @scenario SC-debug-34
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_finish_function_under_a_rust_adapter(tmp_path, adapter, binary):
    _need("rustc", binary)
    with _rust_session(tmp_path, adapter) as w:
        _finishes_to_the_caller(w, 2, 7, _alive(w, binary),
                                RUST_START_TIMEOUT_S)


# @scenario SC-debug-34
def test_finish_function_under_scala(tmp_path):
    _need("scala-cli")
    with _scala_session(tmp_path) as w:
        _finishes_to_the_caller(
            w, 3, 7, lambda: "End of Debugging" not in _messages_lines(w),
            SCALA_START_TIMEOUT_S)


# @scenario SC-debug-13
def test_pdb_end_is_one_line_with_the_exit_code(tmp_path):
    """A script that runs off its end exits with 0; its output is in
    Messages already, so the line names no other place to look."""
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5) as w:
        _ends_with_one_line(w, 2, "Program exited with code 0",
                            lambda: not _children(w, "python3"),
                            START_TIMEOUT_S)


# @scenario SC-debug-14
def test_pdb_sys_exit_is_one_line_with_its_code(tmp_path):
    _need("python3")
    with WpeSession(str(tmp_path), PY_EXIT_PROG, filename="p.py",
                    wait=1.5) as w:
        _ends_with_one_line(w, PY_EXIT_BREAK_LINE,
                            "Program exited with code 3",
                            lambda: not _children(w, "python3"),
                            START_TIMEOUT_S)


# @scenario SC-debug-13
def test_jdb_end_is_one_line(tmp_path):
    """jdb names no exit code: the plain line.  The program's output is in
    Messages already, so the line names no other place to look."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), GOTO_JAVA, filename="P.java", wait=1.5) as w:
        _ends_with_one_line(w, JAVA_SQ_LINE, "Program exited.",
                            lambda: not _children(w, "jdb"),
                            JDB_START_TIMEOUT_S)


# @scenario SC-debug-13
def test_a68g_end_is_one_line(tmp_path):
    """a68g names no exit code; its output is in Messages already."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5) as w:
        _ends_with_one_line(w, 3, "Program exited.",
                            lambda: not _children(w, "a68g"),
                            START_TIMEOUT_S)


# A program that takes a moment to end, so it can be held while the menu opens.
A68_SHORT_LOOP = (
    "INT s := 0;\n"
    "TO 100000 DO s +:= 1 OD;\n"
    "print ((s, newline))\n"
)


# @scenario SC-debug-13
def test_a68g_that_ends_behind_an_open_menu_is_an_end_and_no_death(tmp_path):
    """He opens a menu while his program runs, and it ends behind the menu:
    Messages says the program exited, never that a68g ended unexpectedly.
    a68g is gone before the editor shows its last words."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68_SHORT_LOOP, filename="p.a68", wait=1.5) as w:
        _stop_in_the_function(w, 1, START_TIMEOUT_S)
        (pid,) = _children(w, "a68g")
        os.kill(pid, signal.SIGSTOP)                 # held: it cannot end yet
        try:
            w.key(CTRL_G, "r", delay=0.5)
            w.key("\x1b[21~", delay=0.8)             # F10: the menu bar
        finally:
            os.kill(pid, signal.SIGCONT)
        assert _wait_for(w, lambda: not _children(w, "a68g"), GOTO_TIMEOUT_S), \
            _wait_failed(w, "a68g should end behind the menu")
        w.key(ESC, delay=0.8)
        assert _wait_for(w, lambda: "Program exited." in _messages_lines(w)
                         and "ended unexpectedly" not in _screen(w), GOTO_TIMEOUT_S), \
            _wait_failed(w, "Messages should say the program exited, and no death")
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)


# @scenario SC-debug-13
def test_a68g_that_is_killed_says_that_and_no_other_end(tmp_path):
    """a68g killed while it runs his program: one line says how the session ended,
    and none says that the program exited."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68_SHORT_LOOP, filename="p.a68", wait=1.5) as w:
        _stop_in_the_function(w, 1, START_TIMEOUT_S)
        (pid,) = _children(w, "a68g")
        os.kill(pid, signal.SIGSTOP)                 # held: it cannot end by itself
        w.key(CTRL_G, "r", delay=0.5)
        os.kill(pid, signal.SIGKILL)
        assert _wait_for(w, lambda: "ended unexpectedly" in " ".join(_messages_lines(w))
                         and "Program exited" not in _screen(w), GOTO_TIMEOUT_S), \
            _wait_failed(w, "Messages should say a68g died, and no other end")
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)


# @scenario SC-debug-13
def test_a68g_last_output_is_shown_when_its_end_is_known_first(tmp_path):
    """The editor is held while a68g prints the program's last line and exits,
    so it learns of both at once, as on a busy machine: Messages shows the
    line and that the program exited, not that a68g died."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5) as w:
        _stop_in_the_function(w, 3, START_TIMEOUT_S)
        _go_to_line(w, 3)
        w.key(CTRL_G, "b", delay=0.5)
        pid, = _children(w, "a68g")
        os.kill(pid, signal.SIGSTOP)
        try:
            w.key(CTRL_G, "r", delay=0.5)
            os.kill(w.proc.pid, signal.SIGSTOP)
            os.kill(pid, signal.SIGCONT)
            assert _wait_for(w, lambda: procinfo.run_state(pid) == "Z", GOTO_TIMEOUT_S), "a68g should run to its end"
        finally:
            os.kill(w.proc.pid, signal.SIGCONT)
        assert _wait_for(w, lambda: {"Program exited.", "End of Debugging"} <= set(_messages_lines(w))
                         and "+81" in _screen(w) and "unexpectedly" not in _screen(w), GOTO_TIMEOUT_S), \
            _wait_failed(w, "Messages should show the last line, say the program exited, and no more")


# @scenario SC-debug-13
def test_a68g_end_is_an_end_while_another_process_holds_its_output(tmp_path):
    """a68g has gone and a process it left behind still holds its output, so
    that output does not close: the program ran to its end all the same, and
    Messages says so at once, never that a68g ended unexpectedly."""
    _need("a68g")
    tools = tmp_path / "tools"
    tools.mkdir()
    stand_in = tools / "a68g"
    stand_in.write_text("#!/bin/sh\ncase \"$*\" in *--monitor*) sleep 300 & ;; esac\n"
                        "exec %s \"$@\"\n" % shutil.which("a68g"))
    stand_in.chmod(0o755)
    env = {"PATH": "%s:%s" % (tools, os.environ["PATH"])}
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5, env_extra=env) as w:
        _stop_in_the_function(w, 3, START_TIMEOUT_S)
        _go_to_line(w, 3)
        w.key(CTRL_G, "b", delay=0.5)
        pid, = _children(w, "a68g")
        holder, = procinfo.descendants(pid)
        w.key(CTRL_G, "r", delay=0.5)
        try:
            assert _wait_for(w, lambda: {"Program exited.", "End of Debugging"} <= set(_messages_lines(w))
                             and "+81" in _screen(w) and "unexpectedly" not in _screen(w), GOTO_TIMEOUT_S), \
                _wait_failed(w, "Messages should say the program exited, and no death")
            assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)
        finally:
            try:
                os.kill(holder, signal.SIGKILL)
            except ProcessLookupError:
                pass                      # it went with the session


# @scenario SC-debug-14
def test_dlv_end_is_one_line_with_the_exit_code(tmp_path):
    _need("dlv", "go")
    with _go_session(tmp_path) as w:
        _ends_with_one_line(w, GO_SQ_LINE, "Program exited with code 0",
                            lambda: not _children(w, "dlv"), GOTO_TIMEOUT_S)


# @scenario SC-debug-14
@pytest.mark.parametrize("adapter,binary", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_rust_adapter_end_is_one_line_with_the_exit_code(tmp_path, adapter,
                                                         binary):
    _need("rustc", binary)
    with _rust_session(tmp_path, adapter) as w:
        _ends_with_one_line(w, 2, "Program exited with code 0",
                            lambda: not _children(w, binary),
                            RUST_START_TIMEOUT_S)


# A signal that stops a Rust program inside a library: the stop's own words
# come first (a box that names the signal, as under C), and the mark goes to
# the user's own frame above, not to a library source the editor cannot read.
RUST_ABORTS = (
    "fn main() {\n"
    "    println!(\"before\");\n"
    "    let p = std::hint::black_box(0usize) as *mut i32;\n"
    "    unsafe { *p = 1; }\n"
    "}\n"
)
RUST_ABORTS_START_LINE = 2  # println!  the start of main
RUST_ABORTS_LINE = 4        # *p = 1;
RUST_ABORT_WORDS = "SIGABRT"


# @scenario SC-debug-01
@pytest.mark.parametrize("adapter,binary,marks", [("gdb", "gdb", True),
                                                  ("lldb", "lldb-dap", False)])
def test_a_signal_in_a_library_under_a_rust_adapter_is_named_and_marked(
        tmp_path, adapter, binary, marks):
    """The box names the signal first.  gdb gives the user's frame above the
    library's, so its line is marked; lldb-dap gives that frame no source
    (a module and an address), so nothing is marked and no second box names
    a file that is not here."""
    _need("rustc", binary)
    with WpeSession(str(tmp_path), RUST_ABORTS, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        w.key(CTRL_G, "r", delay=1.0)             # the stop at the start
        assert _wait_for(w, lambda: _mark_line(w) == RUST_ABORTS_START_LINE,
                         RUST_START_TIMEOUT_S), \
            _wait_failed(w, "Run should stop at the start of main")
        w.key(CTRL_G, "r", delay=1.0)             # on into the signal
        assert _wait_for(w, lambda: RUST_ABORT_WORDS in _screen(w),
                         RUST_START_TIMEOUT_S), \
            "a box should name the signal:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        if marks:
            assert _wait_for(w, lambda: _mark_line(w) == RUST_ABORTS_LINE,
                             STEP_TIMEOUT_S), \
                "the mark should be on the user's line %d (mark on %s):\n%s" \
                % (RUST_ABORTS_LINE, _mark_line(w), _screen(w))
            return
        assert _wait_for(w, lambda: "F8 Step" in _bottom_bar(w)
                         and "Can't find file" not in _screen(w), STEP_TIMEOUT_S), \
            "the stopped program's bar is drawn and no box names a file that is not here:\n%s" \
            % _screen(w)


# gdb lists the stop's frames and then stays silent at "info program", the
# question that names the signal (a stand-in swallows it): the stop is not
# lost.  After the question's short deadline the box says it plainly, and
# the mark is on the user's line.
SILENT_GDB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                              "stubs", "gdb-dap-silent")
PLAIN_SIGNAL_WORDS = "The program was stopped by a signal."


# gdb says yes to the end of the configuration and only then refuses to run the
# program (a stand-in gives it one that is not there): the start is over, and
# the box gives gdb's words; Pause is not shown for a program that never ran.
NO_PROGRAM_GDB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                  "stubs", "gdb-dap-no-program")


# @scenario SC-debug-17
def test_a_launch_gdb_refuses_after_it_accepted_the_start_ends_the_session(tmp_path):
    _need("rustc", "gdb")
    trace = tmp_path / "ui.trace"
    env = {"XWPE_DAP_ADAPTER": "gdb", "XWPE_UI_TRACE": str(trace),
           "PATH": NO_PROGRAM_GDB_DIR + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), RUST_ABORTS, filename="main.rs", wait=2.0,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "nonexistent-folder" in _screen(w),
                         RUST_START_TIMEOUT_S), \
            "gdb's words about the program that is not there should be said:\n%s" \
            % _screen(w)
        # A box the editor raised at the turn takes its Enter only after its second.
        assert wait_trace(w, trace, NOTICE_QUIET_LINE, START_TIMEOUT_S), ui_trace_tail(trace)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "the session should be over:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "Pause" not in _bottom_bar(w), STEP_TIMEOUT_S), \
            "the bar still names Pause for a program that never ran:\n%s" % _screen(w)


# gdb takes the start and then says nothing of the program: no answer to the launch, no process, no stop (gdb
# 17.1 did so for a program that is not there).  The bar shows a program that runs, and Pause has nobody to ask.
LAUNCH_WORD_S = 3
RUST_WAITS_FOR_HIM = ("fn main() {\n    let mut line = String::new();\n    std::io::stdin().read_line(&mut line).unwrap();\n"
                      "    println!(\"{}\", line.len());\n}\n")
RUST_BEHIND_THE_WAIT = 4         # the println!, reached once he has typed a line
LATE_LAUNCH_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stubs", "dap-late-launch")
SILENT_LAUNCH = "gdb has said nothing of your program in %s s: Debug > Quit ends it"


def _short_answer(env):
    """@env with a short time for the debugger's answers; (the environment, the seconds in the sentence)."""
    seconds = gui_owner.product_duration("XWPE_DEBUG_ANSWER_TIMEOUT", LAUNCH_WORD_S)
    return dict(env, **gui_owner.product_env("XWPE_DEBUG_ANSWER_TIMEOUT", LAUNCH_WORD_S)), seconds


# @scenario SC-debug-17
def test_a_gdb_that_says_nothing_of_the_program_is_named_with_the_way_out(tmp_path):
    _need("rustc", "gdb")
    env, seconds = _short_answer({"XWPE_DAP_ADAPTER": "gdb", "XWPE_STUB_LAUNCH_UNANSWERED": "1",
                                  "PATH": NO_PROGRAM_GDB_DIR + ":" + os.environ.get("PATH", "")})
    with WpeSession(str(tmp_path), RUST_ABORTS, filename="main.rs", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: SILENT_LAUNCH % seconds in _bottom_bar(w), RUST_START_TIMEOUT_S), _screen(w)
        w.key(CTRL_F2_KEY, delay=1.0)
        assert _wait_for(w, lambda: "Quit Debugger ?" in _screen(w), STEP_TIMEOUT_S), _screen(w)
        w.key("y", delay=1.0)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "the key the sentence names should end the session:\n%s" % _screen(w)


# @scenario SC-debug-17
@pytest.mark.parametrize("adapter,tool", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_a_program_that_runs_long_is_not_taken_for_a_silent_launch(tmp_path, adapter, tool):
    """The adapter named the program it started: however long it runs with no stop, nobody is told to leave."""
    _need("rustc", tool)
    trace = tmp_path / "ui.trace"
    env, _seconds = _short_answer({"XWPE_DAP_ADAPTER": adapter, "XWPE_UI_TRACE": str(trace)})
    with WpeSession(str(tmp_path), RUST_WAITS_FOR_HIM, filename="main.rs", wait=2.0, env_extra=env) as w:
        _toggle_breakpoint_at(w, RUST_BEHIND_THE_WAIT)     # his only one: nothing stops the program before it waits
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "Pause" in _bottom_bar(w), RUST_START_TIMEOUT_S), _screen(w)
        w._drain(2 * LAUNCH_WORD_S)
        assert "Pause" in _bottom_bar(w) and _mark_line(w) is None, "the program should wait:\n" + _screen(w)
        assert "said nothing of your program" not in trace.read_text(), ui_trace_tail(trace)


# @scenario SC-debug-17
@pytest.mark.parametrize("runs_on", [False, True], ids=["stopped", "running"])
def test_the_word_about_a_silent_launch_goes_when_the_program_is_there(tmp_path, runs_on):
    """A start that is only slow: the row names the keys again by itself, at the stop and while the program runs."""
    _need("rustc", "gdb")
    gate = tmp_path / "gate"
    os.mkfifo(str(gate))
    env, seconds = _short_answer({"XWPE_DAP_ADAPTER": "gdb", "XWPE_STUB_LATE_GATE": str(gate),
                                  "PATH": LATE_LAUNCH_DIR + ":" + os.environ.get("PATH", "")})
    word = SILENT_LAUNCH % seconds
    keys = "Pause" if runs_on else "F8 Step"
    with WpeSession(str(tmp_path), RUST_WAITS_FOR_HIM, filename="main.rs", wait=2.0, env_extra=env) as w:
        if runs_on:
            _toggle_breakpoint_at(w, RUST_BEHIND_THE_WAIT)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: word in _bottom_bar(w), RUST_START_TIMEOUT_S), _screen(w)
        gate.write_text("")                                # the stand-in lets gdb speak
        assert _wait_for(w, lambda: word not in _bottom_bar(w) and keys in _bottom_bar(w), STEP_TIMEOUT_S), \
            "the row should name the keys again:\n" + _screen(w)
        assert (_mark_line(w) is None) == runs_on, _screen(w)


# @scenario SC-debug-01
def test_a_gdb_that_goes_silent_at_the_signal_question_still_shows_the_stop(
        tmp_path):
    _need("rustc", "gdb")
    env = {"XWPE_DAP_ADAPTER": "gdb",
           "PATH": SILENT_GDB_DIR + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), RUST_ABORTS, filename="main.rs", wait=2.0,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)             # the stop at the start
        assert _wait_for(w, lambda: _mark_line(w) == RUST_ABORTS_START_LINE,
                         RUST_START_TIMEOUT_S), \
            _wait_failed(w, "Run should stop at the start of main")
        w.key(CTRL_G, "r", delay=1.0)             # on into the signal
        assert _wait_for(w, lambda: PLAIN_SIGNAL_WORDS in _screen(w),
                         RUST_START_TIMEOUT_S), \
            "the box should say the stop plainly:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == RUST_ABORTS_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on the user's line %d (mark on %s):\n%s" \
            % (RUST_ABORTS_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-49
def test_the_waiting_line_leaves_the_row_when_he_ends_an_adapters_session(tmp_path):
    """The same end as under gdb's own interfaces, while an adapter owes the answer."""
    _need("rustc", "gdb")
    env = {"XWPE_DAP_ADAPTER": "gdb", "PATH": SILENT_GDB_DIR + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), RUST_ABORTS, filename="main.rs", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == RUST_ABORTS_START_LINE, RUST_START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)             # into the signal, and the question nobody answers
        assert _status_row_says(w, WAITING_FOR_GDB, STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "q", delay=0.5)
        assert _wait_for(w, lambda: "F2 Save" in _bottom_bar(w), STEP_TIMEOUT_S), \
            "the row should name the keys once the session is over:\n%s" % _screen(w)


# A Go program that panics: dlv's stop says "panic" with the panic's text, and
# the box carries both before the mark.
GO_PANICS = (
    "package main\n\n"
    "import \"fmt\"\n\n"
    "func main() {\n"
    "\tfmt.Println(\"before\")\n"
    "\tpanic(\"boom\")\n"
    "}\n"
)
GO_PANICS_START_LINE = 5    # func main() {  where dlv stops at the start
GO_PANICS_LINE = 7
GO_PANIC_WORDS = "boom"


# @scenario SC-debug-01
def test_a_panic_under_dlv_is_named_and_marked(tmp_path):
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GO_PANICS, filename="main.go",
                    wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)             # the stop at the start
        assert _wait_for(w, lambda: _mark_line(w) == GO_PANICS_START_LINE,
                         GOTO_TIMEOUT_S), \
            _wait_failed(w, "Run should stop at the start of main")
        w.key(CTRL_G, "r", delay=1.0)             # on into the panic
        assert _wait_for(w, lambda: GO_PANIC_WORDS in _screen(w),
                         GOTO_TIMEOUT_S), \
            "a box should say the panic:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == GO_PANICS_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on line %d (mark on %s):\n%s" \
            % (GO_PANICS_LINE, _mark_line(w), _screen(w))


# A Rust program a signal kills: a signal counts as 128 plus its number, as
# in the shell, not the code 0 gdb's adapter says for it.
RUST_KILLED = (
    "fn sq(v: i32) -> i32 {\n"
    "    v * v\n"
    "}\n"
    "fn main() {\n"
    "    let x = sq(3);\n"
    "    println!(\"before {}\", x);\n"
    "    std::process::Command::new(\"sh\").args([\"-c\", \"kill -9 $PPID\"])"
    ".status().unwrap();\n"
    "}\n"
)
RUST_KILLED_LINE = 5
SIGKILL_EXIT = 128 + 9


# @scenario SC-debug-14
def test_a_rust_program_killed_under_gdb_ends_with_the_signals_code(tmp_path):
    _need("rustc", "gdb")
    with WpeSession(str(tmp_path), RUST_KILLED, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "gdb"}) as w:
        _ends_with_one_line(w, RUST_KILLED_LINE,
                            "Program exited with code %d" % SIGKILL_EXIT,
                            lambda: not _children(w, "gdb"),
                            RUST_START_TIMEOUT_S)


# @scenario SC-debug-14
def test_scala_end_is_one_line_with_the_exit_code(tmp_path):
    _need("scala-cli")
    with _scala_session(tmp_path) as w:
        _ends_with_one_line(w, 3, "Program exited with code 0",
                            lambda: "End of Debugging" in _messages_lines(w),
                            SCALA_START_TIMEOUT_S)


GO_EXIT_3 = GOTO_GO.replace("import \"fmt\"", "import (\n\t\"fmt\"\n\t\"os\"\n)") \
    .replace("\tfmt.Println(\"END\", z)\n", "\tfmt.Println(\"END\", z)\n\tos.Exit(3)\n")
GO_EXIT_3_SQ_LINE = GO_SQ_LINE + 3   # the import block took three more lines


# @scenario SC-debug-14
def test_dlv_end_names_a_nonzero_exit_code(tmp_path):
    """A Go program that ends with os.Exit(3): the line names code 3."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GO_EXIT_3, filename="main.go",
                    wait=2.0) as w:
        _ends_with_one_line(w, GO_EXIT_3_SQ_LINE, "Program exited with code 3",
                            lambda: not _children(w, "dlv"), GOTO_TIMEOUT_S)


# A program whose only breakpoint is in a function it never calls: it ends
# while the adapter starts, before any stop.
RUST_NEVER_STOPS = (
    "fn never() -> i32 {\n"
    "    let r = 7;\n"
    "    r\n"
    "}\n"
    "fn main() {\n"
    "    let x = 3;\n"
    "    println!(\"END {}\", x);\n"
    "}\n"
)
RUST_NEVER_LINE = 2
RUST_NEVER_START_LINE = 6   # let x = 3;  the start of main


def _first_command_shows_the_start(w, letter, binary):
    """Breakpoint on a line that never runs, then Ctrl-G @letter as the
    session's first command: a Rust program stops at the start of main (as C,
    Java and Go do), so it does not end during the start; the command shows
    that stop and the session goes on."""
    _go_to_line(w, RUST_NEVER_LINE)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, letter, delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == RUST_NEVER_START_LINE,
                     RUST_START_TIMEOUT_S), \
        _wait_failed(w, "the first command should show the start at line %d "
                     "(mark on %s)" % (RUST_NEVER_START_LINE, _mark_line(w)))
    assert _alive(w, binary)(), \
        "the session should still run:\n%s" % _screen(w)


# The two rows below kept their names (the manifest lists them): a Rust
# program no longer ends during the start, so what they assert is the start's
# stop and not the end.
# @scenario SC-debug-13
def test_an_adapter_program_that_ends_at_the_start_ends_at_the_first_step(
        tmp_path):
    _need("rustc", "lldb-dap")
    with WpeSession(str(tmp_path), RUST_NEVER_STOPS, filename="main.rs",
                    wait=2.0, env_extra={"XWPE_DAP_ADAPTER": "lldb"}) as w:
        _first_command_shows_the_start(w, "s", "lldb-dap")


# @scenario SC-debug-13
def test_an_adapter_program_that_ends_at_the_start_ends_at_the_first_finish(
        tmp_path):
    _need("rustc", "lldb-dap")
    with WpeSession(str(tmp_path), RUST_NEVER_STOPS, filename="main.rs",
                    wait=2.0, env_extra={"XWPE_DAP_ADAPTER": "lldb"}) as w:
        _first_command_shows_the_start(w, "f", "lldb-dap")


# A Java program whose line between two statements waits at a gate
# (tests/program_gate.py) instead of sleeping eight seconds, longer than the
# five seconds jdb's step commands used to wait for a stop: the row now
# decides how long jdb waits, and says so by opening the gate.
# Line numbers are 1-based source lines of JDB_SLOW_PROG.
JDB_SLOW_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int x = 1;\n"
    "        " + program_gate.MARKER + "\n"
    "        int y = x + 1;\n"
    "        System.out.println(y);\n"
    "    }\n"
    "}\n"
)
JDB_SLOW_FIRST_LINE = 3     # int x = 1;
JDB_SLOW_GATE_LINE = 4      # the gate line
JDB_SLOW_AFTER_LINE = 5     # int y = x + 1;  after the gate
JDB_SLOW_WAIT_S = 25        # the stop and the slow machine


# @scenario SC-debug-05
def test_jdb_continue_to_a_breakpoint_far_away_marks_it(tmp_path):
    """Stopped at the first breakpoint, Ctrl-G R runs the program past a line
    that waits for the row to the second breakpoint, and the stop there is
    marked."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(JDB_SLOW_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5) as w:
        _move_down(w, JDB_SLOW_FIRST_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        _move_down(w, JDB_SLOW_AFTER_LINE - JDB_SLOW_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SLOW_FIRST_LINE,
                         JDB_START_TIMEOUT_S), \
            "jdb should stop on line %d:\n%s" \
            % (JDB_SLOW_FIRST_LINE, _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        gate.open(1)                     # the program runs on to the next stop
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SLOW_AFTER_LINE,
                         JDB_SLOW_WAIT_S), \
            "the run should stop on line %d (mark on %s):\n%s" \
            % (JDB_SLOW_AFTER_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-05
def test_jdb_f8_over_a_line_that_runs_long_marks_the_next_line(tmp_path):
    """F8 on a line that runs on until the row lets it go marks the line
    after it, and the editor refuses debugger keys meanwhile."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(JDB_SLOW_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5) as w:
        _move_down(w, JDB_SLOW_GATE_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SLOW_GATE_LINE,
                         JDB_START_TIMEOUT_S), \
            "jdb should stop on line %d:\n%s" \
            % (JDB_SLOW_GATE_LINE, _screen(w))
        w.key(F8, delay=0.3)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SLOW_AFTER_LINE,
                         JDB_SLOW_WAIT_S), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (JDB_SLOW_AFTER_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-36
def test_jdb_keys_reach_the_editor_while_the_program_runs(tmp_path):
    """Ctrl-G K while the Java program runs says so on the status row and
    opens no Stack window; jdb is asked nothing until the program stops."""
    _need("jdb", "javac")
    spec = _staying_spec(tmp_path, "jdb")
    with WpeSession(str(tmp_path), spec["text"], filename=spec["file"],
                    wait=1.5) as w:
        _move_down(w, spec["line"] - 1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == spec["line"],
                         spec["start_s"]), \
            "jdb should stop on line %d:\n%s" % (spec["line"], _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert spec["gate"].arrived(w, program_gate.STAY_PASS), \
            "the program should be held at its stay line before Ctrl-G K"
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should be refused with a line on the status row:\n%s" \
            % _screen(w)
        # with the refusal: we_debug.c e_d_refuse_while_running
        assert " Stack " not in _screen(w), \
            "no Stack window should open:\n%s" % _screen(w)


def _start_jdb_session_on(w, line):
    """A breakpoint on @line, Ctrl-G R, and wait for jdb's first stop
    there."""
    _move_down(w, line - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == line,
                     JDB_START_TIMEOUT_S), \
        "jdb should stop on line %d (mark on %s):\n%s" \
        % (line, _mark_line(w), _screen(w))


# A method that runs on until the row lets it go, called from main.
JDB_SLOW_CALL_PROG = (
    "public class P {\n"
    "    static int slow(int v) throws Exception {\n"
    "        " + program_gate.MARKER + "\n"
    "        return v * v;\n"
    "    }\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int y = slow(3);\n"
    "        System.out.println(y);\n"
    "    }\n"
    "}\n"
)
JDB_SLOW_BODY_LINE = 3        # the gate line, in slow()
JDB_SLOW_CALLER_LINE = 7      # int y = slow(3);


# @scenario SC-debug-34
def test_jdb_finish_over_a_long_call_marks_the_caller(tmp_path):
    """Ctrl-G F from inside a method that runs on until the row lets it go
    marks the caller's line when it returns, and the editor keeps its keys
    meanwhile: "step up" is not abandoned because the call takes a while."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(JDB_SLOW_CALL_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5) as w:
        _start_jdb_session_on(w, JDB_SLOW_BODY_LINE)
        w.key(CTRL_G, "f", delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SLOW_CALLER_LINE,
                         JDB_SLOW_WAIT_S), \
            "Ctrl-G F should mark line %d (mark on %s):\n%s" \
            % (JDB_SLOW_CALLER_LINE, _mark_line(w), _screen(w))


JDB_GOTO_CURSOR_LINE = 6      # System.out.println(y);  after the gate


# @scenario SC-debug-06
def test_jdb_go_to_cursor_over_a_long_line_keeps_the_editors_keys(tmp_path):
    """F4 to a line past one that runs on until the row lets it go: the
    editor refuses debugger keys with the running line meanwhile, then the
    cursor's line is marked and Go to cursor's own breakpoint is gone."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(JDB_SLOW_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5) as w:
        _start_jdb_session_on(w, JDB_SLOW_FIRST_LINE)
        _go_to_line(w, JDB_GOTO_CURSOR_LINE)
        assert _wait_for(w, lambda: "F4 Go to cursor" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the bar should offer F4 Go to cursor:\n%s" % _screen(w)
        w.key(F4, delay=0.5)
        _says_the_program_is_running(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_GOTO_CURSOR_LINE,
                         JDB_SLOW_WAIT_S), \
            "F4 should mark line %d (mark on %s):\n%s" \
            % (JDB_GOTO_CURSOR_LINE, _mark_line(w), _screen(w))
        assert JDB_GOTO_CURSOR_LINE not in _breakpoint_lines(w), \
            "Go to cursor's breakpoint should be gone at the stop:\n%s" \
            % _screen(w)


# A class whose static initialiser waits at a gate (tests/program_gate.py)
# that the row opens only after the ten seconds the editor used to give the
# VM to reach its first breakpoint, so the start is slower than that deadline
# whatever the machine.
JDB_SLOW_START_PROG = (
    "public class P {\n"
    "    static {\n"
    + program_gate.MARKER + "\n"
    "    }\n"
    "    public static void main(String[] a) {\n"
    "        int x = 3;\n"
    "        System.out.println(x);\n"
    "    }\n"
    "}\n"
)
JDB_SLOW_START_LINE = 6       # int x = 3;
JDB_SLOW_START_WAIT_S = 45    # javac, then the VM once the gate is open
JDB_OLD_START_DEADLINE_S = 12  # past the ten the start used to be given


def _jdb_slow_start_program(gate):
    """JDB_SLOW_START_PROG with its static initialiser held at the gate's
    first pass, in the try block the program already has."""
    held = gate.line("java", fixed_pass=1).strip()
    line = "        try { " + held + " } catch (Exception e) { }"
    return gate.fill_with(JDB_SLOW_START_PROG, line)


# @scenario SC-debug-05
def test_jdb_first_run_reaches_a_breakpoint_after_a_slow_start(tmp_path):
    """The first Run of a program whose VM is held in its start past the
    ten seconds the editor used to allow still stops on the breakpoint
    there: the start has no deadline, and jdb is still the session's
    debugger."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _jdb_slow_start_program(gate),
                    filename="P.java", wait=1.5) as w:
        _move_down(w, JDB_SLOW_START_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert gate.arrived(w, 1, JDB_SLOW_START_WAIT_S), \
            "the VM should be held in its start:\n%s" % _screen(w)
        w._drain(JDB_OLD_START_DEADLINE_S)   # a quiet window past the deadline
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SLOW_START_LINE,
                         JDB_SLOW_START_WAIT_S), \
            "the run should stop on line %d (mark on %s):\n%s" \
            % (JDB_SLOW_START_LINE, _mark_line(w), _screen(w))
        assert _children(w, "jdb"), "jdb should still run the session"


JDB_CURSOR_LINE = 8           # System.out.println(...) of JAVA_PROG


# @scenario SC-debug-05
def test_jdb_go_to_cursor_as_the_first_command_stops_at_the_cursor(tmp_path):
    """Borland's F4 before any session starts jdb and runs on to the
    cursor's line, as it does under gdb, and the session goes on."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java",
                    wait=1.5) as w:
        _move_down(w, JDB_CURSOR_LINE - 1)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_CURSOR_LINE,
                         JDB_START_TIMEOUT_S), \
            "Go to cursor should start the session and stop on line %d " \
            "(mark on %s):\n%s" \
            % (JDB_CURSOR_LINE, _mark_line(w), _screen(w))
        assert _children(w, "jdb"), "jdb should still run the session"
        assert not _breakpoint_lines(w), \
            "no breakpoint should be left in the margin:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "jdb"), STEP_TIMEOUT_S), \
            "a continue should run to the program's end, not stop again " \
            "at main or the cursor:\n%s" % _screen(w)


# The Java program has a terminal of its own, so the status row offers
# typing its input while it runs, as under gdb.
JDB_RUNNING_LINE = "type its input in Messages"
# A program that reads one line from its input and prints it back.
JDB_READ_PROG = (
    "import java.io.*;\n"
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        System.out.println(\"READY\");\n"
    "        BufferedReader in = new BufferedReader(\n"
    "            new InputStreamReader(System.in));\n"
    "        System.out.println(\"GOT:\" + in.readLine());\n"
    "        int x = 3;\n"
    "    }\n"
    "}\n"
)
JDB_READ_BREAK_LINE = 8       # int x = 3;  after the line is read
JDB_TYPED_LINE = "hi there"


def _messages_hold(w, text):
    """True when a line of the Messages window on screen holds @text."""
    return any(text in line for line in _messages_lines(w))


def _start_jdb_reading_program(w):
    """A breakpoint after the read, then Ctrl-G R: return once the Java
    program printed READY in Messages and waits on its input."""
    _move_down(w, JDB_READ_BREAK_LINE - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _messages_hold(w, "READY"),
                     JDB_START_TIMEOUT_S), \
        "the program should run and print READY in Messages:\n%s" \
        % _screen(w)


# @scenario SC-debug-35
def test_jdb_text_typed_while_the_program_runs_reaches_it(tmp_path):
    """While the Java program waits for a line, Ctrl-G K's status row
    offers typing its input, the line typed and Enter reach the program,
    which prints it back in Messages and stops on the next breakpoint."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_READ_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_reading_program(w)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: JDB_RUNNING_LINE in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should say %r under jdb:\n%s" \
            % (JDB_RUNNING_LINE, _screen(w))
        w.key(CTRL_G, "p", delay=0.4)
        w.key(JDB_TYPED_LINE, delay=0.4)
        w.key("\r", delay=0.3)
        assert _wait_for(w, lambda: _messages_hold(w, "GOT:" + JDB_TYPED_LINE),
                         STEP_TIMEOUT_S), \
            "the program should read what was typed:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_READ_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "the run should stop on line %d (mark on %s):\n%s" \
            % (JDB_READ_BREAK_LINE, _mark_line(w), _screen(w))
        w.save()
        assert JDB_TYPED_LINE not in w.text(), \
            "the typed line belongs to the program, not the file:\n%s" \
            % w.text()


# @scenario SC-debug-18
@pytest.mark.parametrize("stage", ["running", "stopped"])
def test_debug_quit_under_jdb_leaves_no_java_process_behind(tmp_path, stage):
    """Debug > Quit ends the whole tree jdb started, the VM it launched
    included, whether the program runs or waits at a stop: no Java process
    outlives the session."""
    _need("jdb", "javac")
    spec = _staying_spec(tmp_path, "jdb")
    with WpeSession(str(tmp_path), spec["text"], filename=spec["file"],
                    wait=1.5) as w:
        _start_jdb_session_on(w, spec["line"])
        if stage == "running":
            w.key(CTRL_G, "r", delay=0.5)
            assert spec["gate"].arrived(w, program_gate.STAY_PASS), \
                "the VM should be held at its stay line before Quit"
        tree = procinfo.descendants(w.proc.pid)
        assert len(tree) >= 2, \
            "jdb and the VM it launched should be running: %s" % tree
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: procinfo.all_ended(tree),
                         STEP_TIMEOUT_S), \
            "no process of the session should be left (alive: %s):\n%s" \
            % ([p for p in tree if not procinfo.all_ended([p])], _screen(w))


# A program that prints without end, so the VM is busy writing to jdb's pipe
# when Quit comes.
JDB_FLOOD_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int i = 0;\n"
    "        while (true) {\n"
    "            System.out.println(\"flood \" + i++);\n"
    "        }\n"
    "    }\n"
    "}\n"
)
JDB_FLOOD_LINE = 3            # int i = 0;
JDB_FLOOD_SETTLE_S = 2        # let the flood get going


# @scenario SC-debug-18
def test_debug_quit_while_the_java_program_floods_leaves_no_process(tmp_path):
    """Debug > Quit while the Java program prints without end ends the whole
    tree jdb started, the VM included: a flood must not keep the VM alive
    after jdb is gone."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_FLOOD_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_session_on(w, JDB_FLOOD_LINE)
        w.key(CTRL_G, "r", delay=0.5)
        w._drain(JDB_FLOOD_SETTLE_S)
        tree = procinfo.descendants(w.proc.pid)
        assert len(tree) >= 2, \
            "jdb and the VM it launched should be running: %s" % tree
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: procinfo.all_ended(tree),
                         STEP_TIMEOUT_S), \
            "no process of the session should be left (alive: %s):\n%s" \
            % ([p for p in tree if not procinfo.all_ended([p])], _screen(w))


# An uncaught exception in a method main calls: jdb stops on the line that
# threw, as it does at a breakpoint.
JDB_THROW_PROG = (
    "public class P {\n"
    "    static void boom() {\n"
    "        throw new IllegalStateException(\"boom\");\n"
    "    }\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "        boom();\n"
    "        System.out.println(x);\n"
    "    }\n"
    "}\n"
)
JDB_THROW_LINE = 3            # throw new IllegalStateException(...)
JDB_THROW_BEFORE_LINE = 6     # int x = 1;
JDB_THROW_CALL_LINE = 7       # boom();
JDB_THROW_NEVER_LINE = 8      # a breakpoint the exception comes before
JDB_THROW_SAYS = "Uncaught exception: java.lang.IllegalStateException"


# @scenario SC-debug-05
@pytest.mark.parametrize("how", ["first_run", "continue", "step"])
def test_jdb_uncaught_exception_marks_the_line_that_threw(tmp_path, how):
    """An uncaught exception is a stop: the line that threw is marked, from
    the first Run, from a continue and from F8 over the call, and the
    editor does not stay "running"."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_THROW_PROG, filename="P.java",
                    wait=1.5) as w:
        if how == "first_run":
            _move_down(w, JDB_THROW_NEVER_LINE - 1)
            w.key(CTRL_G, "b", delay=0.4)
            w.key(CTRL_G, "r", delay=1.0)
        elif how == "continue":
            _start_jdb_session_on(w, JDB_THROW_BEFORE_LINE)
            w.key(CTRL_G, "r", delay=0.5)
        else:
            _start_jdb_session_on(w, JDB_THROW_CALL_LINE)
            w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_THROW_LINE,
                         JDB_START_TIMEOUT_S), \
            "the uncaught exception should mark line %d (mark on %s):\n%s" \
            % (JDB_THROW_LINE, _mark_line(w), _screen(w))
        assert _status_row_says(w, JDB_THROW_SAYS, STEP_TIMEOUT_S), \
            "the status row should name the exception:\n%s" % _screen(w)
        w.key(CTRL_G, "k", delay=0.8)
        assert RUNNING_REFUSAL not in _screen(w), \
            "the session should not be 'running' after the stop:\n%s" \
            % _screen(w)


# The program prints jdb's launch-failure words between two breakpoints.
JDB_UNABLE_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "        System.out.println(\"Unable to open config\");\n"
    "        int y = x + 1;\n"
    "    }\n"
    "}\n"
)
JDB_UNABLE_FIRST_LINE = 3
JDB_UNABLE_SECOND_LINE = 5


# @scenario SC-debug-05
def test_jdb_program_output_saying_unable_does_not_end_the_session(tmp_path):
    """A line of the program's own output that says "Unable to ..." is
    output, not a failed start: the next breakpoint is still marked."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_UNABLE_PROG, filename="P.java",
                    wait=1.5) as w:
        _move_down(w, JDB_UNABLE_FIRST_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        _move_down(w, JDB_UNABLE_SECOND_LINE - JDB_UNABLE_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_UNABLE_FIRST_LINE,
                         JDB_START_TIMEOUT_S), \
            "jdb should stop on line %d:\n%s" \
            % (JDB_UNABLE_FIRST_LINE, _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_UNABLE_SECOND_LINE,
                         STEP_TIMEOUT_S), \
            "the second breakpoint should be marked (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        assert _children(w, "jdb"), "jdb should still run the session"


# The program prints the words of jdb's stop lines and something that looks
# like its prompt, then waits for a line on its input (which the test gives
# when it chooses, not after a fixed time) before the next breakpoint.
JDB_FAKE_STOP_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int x = 1;\n"
    "        System.out.println(\"[app] Exception occurred: handled\");\n"
    "        System.out.println(\"Breakpoint hit: not jdb's\");\n"
    "        System.out.print(\"main[1] \");\n"
    "        System.out.flush();\n"
    "        new java.io.BufferedReader(new java.io.InputStreamReader("
    "System.in)).readLine();\n"
    "        int y = x + 1;\n"
    "    }\n"
    "}\n"
)
JDB_FAKE_STOP_FIRST_LINE = 3
JDB_FAKE_STOP_SECOND_LINE = 9     # after the read
JDB_FAKE_STOP_PRINTED = "Breakpoint hit: not jdb's"
JDB_FAKE_STOP_ANSWER = "go"       # the line that lets the program on


# @scenario SC-debug-05
def test_jdb_program_output_like_a_stop_is_not_taken_for_one(tmp_path):
    """Program output with jdb's stop words and a prompt-like "main[1] " is
    output: while the program waits for its input the session is still running
    (Ctrl-G K is refused), and the next breakpoint is marked once the
    program is given its line."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_FAKE_STOP_PROG, filename="P.java",
                    wait=1.5) as w:
        _move_down(w, JDB_FAKE_STOP_FIRST_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        _move_down(w, JDB_FAKE_STOP_SECOND_LINE - JDB_FAKE_STOP_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_FAKE_STOP_FIRST_LINE,
                         JDB_START_TIMEOUT_S), \
            "jdb should stop on line %d:\n%s" \
            % (JDB_FAKE_STOP_FIRST_LINE, _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _messages_hold(w, JDB_FAKE_STOP_PRINTED),
                         STEP_TIMEOUT_S), \
            "the program's stop-like lines should be in Messages:\n%s" \
            % _screen(w)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "the program still runs: Ctrl-G K should be refused:\n%s" \
            % _screen(w)
        w.key(CTRL_G, "p", delay=0.4)
        w.key(JDB_FAKE_STOP_ANSWER, delay=0.4)
        w.key("\r", delay=0.3)
        assert _wait_for(w,
                         lambda: _mark_line(w) == JDB_FAKE_STOP_SECOND_LINE,
                         STEP_TIMEOUT_S), \
            "the breakpoint after the sleep should be marked (mark on %s):" \
            "\n%s" % (_mark_line(w), _screen(w))


# A line the program never reaches.
JDB_NEVER_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 3;\n"
    "        if (x > 5) {\n"
    "            x = 0;\n"
    "        }\n"
    "        System.out.println(x);\n"
    "    }\n"
    "}\n"
)
JDB_NEVER_LINE = 5            # x = 0;


# @scenario SC-debug-05
def test_jdb_go_to_cursor_as_the_first_command_onto_a_line_never_reached(
        tmp_path):
    """Go to cursor before any session onto a line the program never
    reaches runs it to its end: Messages says so, jdb is gone and nothing
    of the session is left running."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_NEVER_PROG, filename="P.java",
                    wait=1.5) as w:
        _move_down(w, JDB_NEVER_LINE - 1)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: "Program exited" in _screen(w),
                         JDB_START_TIMEOUT_S), \
            "the session should end saying the program exited:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: not procinfo.descendants(w.proc.pid),
                         STEP_TIMEOUT_S), \
            "nothing of the session should be left: %s\n%s" \
            % (procinfo.descendants(w.proc.pid), _screen(w))


# ---- The Java program on a terminal of its own ---------------------------
#
# jdb waits for the program's VM on a loopback port and the editor starts
# the VM itself on the session's terminal, so what the program prints never
# mixes with what jdb says: it reaches Messages as it prints, and what the
# user types while it runs reaches the program, as under gdb.

# The program prints a line, then text without a newline, then stops.
JDB_EARLY_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "        System.out.println(\"EARLY OUT \" + x);\n"
    "        System.out.print(\"NO NEWLINE\");\n"
    "        int y = x + 1;\n"
    "        System.out.println(y);\n"
    "    }\n"
    "}\n"
)
JDB_EARLY_FIRST_LINE = 3      # int x = 1;  before both prints
JDB_EARLY_STOP_LINE = 6       # int y = x + 1;  after both prints


def _jdb_breakpoints_and_run(w, lines):
    """A breakpoint on each of @lines (ascending), then Ctrl-G R."""
    at = 1
    for line in lines:
        _move_down(w, line - at)
        w.key(CTRL_G, "b", delay=0.4)
        at = line
    w.key(CTRL_G, "r", delay=1.0)


# @scenario SC-debug-11
@pytest.mark.parametrize("how", ["first_run", "continue"])
def test_jdb_output_printed_before_a_breakpoint_reaches_messages(tmp_path,
                                                                 how):
    """What the Java program printed before it stopped, the text that has no
    newline yet included, is in Messages at the stop: from the first Run and
    from a continue."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_EARLY_PROG, filename="P.java",
                    wait=1.5) as w:
        if how == "continue":
            _jdb_breakpoints_and_run(w, [JDB_EARLY_FIRST_LINE,
                                         JDB_EARLY_STOP_LINE])
            assert _wait_for(w, lambda: _mark_line(w) == JDB_EARLY_FIRST_LINE,
                             JDB_START_TIMEOUT_S), \
                "jdb should stop on line %d:\n%s" \
                % (JDB_EARLY_FIRST_LINE, _screen(w))
            w.key(CTRL_G, "r", delay=0.5)
        else:
            _jdb_breakpoints_and_run(w, [JDB_EARLY_STOP_LINE])
        assert _wait_for(w, lambda: _mark_line(w) == JDB_EARLY_STOP_LINE,
                         JDB_START_TIMEOUT_S), \
            "jdb should stop on line %d (mark on %s):\n%s" \
            % (JDB_EARLY_STOP_LINE, _mark_line(w), _screen(w))
        assert _wait_for(w, lambda: _messages_hold(w, "EARLY OUT 1") and
                         _messages_hold(w, "NO NEWLINE"), STEP_TIMEOUT_S), \
            "Messages should show what the program printed:\n%s" % _screen(w)


# One source line prints two thousand lines.
JDB_LOOP_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int n = 3;\n"
    "        for (int i = 0; i < 2000; i++) "
    "System.out.println(\"LOOP \" + i);\n"
    "        int y = n + 1;\n"
    "    }\n"
    "}\n"
)
JDB_LOOP_LINE = 4             # the printing loop
JDB_LOOP_NEXT_LINE = 5        # int y = n + 1;
JDB_LOOP_LAST = "LOOP 1999"


# @scenario SC-debug-11
def test_jdb_f8_over_a_println_loop_marks_the_next_line_and_shows_the_output(
        tmp_path):
    """F8 over a line that prints two thousand lines marks the next line,
    and Messages ends with the last line printed."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_LOOP_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_session_on(w, JDB_LOOP_LINE)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_LOOP_NEXT_LINE,
                         JDB_SLOW_WAIT_S), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (JDB_LOOP_NEXT_LINE, _mark_line(w), _screen(w))
        assert _wait_for(w, lambda: _messages_hold(w, JDB_LOOP_LAST),
                         STEP_TIMEOUT_S), \
            "Messages should end with %r:\n%s" % (JDB_LOOP_LAST, _screen(w))


# A jdb that runs the real one, in a directory whose java is a stand-in:
# the editor starts the java it finds next to jdb.  The stand-in VM waits at
# a gate the row never opens (tests/program_gate.py), so it is alive for as
# long as the row needs and leaves when the row's teardown closes the gate.
FAKE_JDB = "#!/bin/sh\nexec '%s' \"$@\"\n"
FAKE_JAVA_WAITS = "#!/bin/sh\n" + program_gate.STAY_MARKER + "\n"
FAKE_JAVA_FAILS = "#!/bin/sh\necho 'stand-in VM refuses to start' >&2\nexit 3\n"
FAKE_JAVA_FAILS_SAYS = "stand-in VM refuses to start"
FAKE_JAVA_GONE_LINE = "java ended before jdb connected (exit status 3)"
WAITING_FOR_JDB = "jdb starting the Java VM"


def _fake_jdk_env(tmp_path, java_script):
    """The environment of a session whose jdb finds @java_script as its
    java, with a start deadline no test reaches."""
    bindir = tmp_path / "fakejdk"
    bindir.mkdir()
    _write_script(bindir / "jdb",
                  FAKE_JDB % shutil.which("jdb"))
    _write_script(bindir / "java", java_script)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            **gui_owner.product_env("XWPE_DEBUG_START_TIMEOUT",
                                    LONG_START_TIMEOUT_S)}


def _quit_while_the_vm_starts(w, gate, key):
    """The start waits for a VM that never connects: end it with @key.  The
    stand-in VM says it is at its gate, so the row does not guess that it is
    running by now."""
    assert _wait_for(w, lambda: WAITING_FOR_JDB in _screen(w) and
                     gate.has_arrived(program_gate.STAY_PASS),
                     JDB_START_TIMEOUT_S), \
        "the start should wait for the VM:\n%s" % _screen(w)
    tree = procinfo.descendants(w.proc.pid)
    if key == "esc":
        w.key(ESC, delay=0.5)
    else:
        w.menu(ALT.DEBUG, "q", delay=0.5)
    return tree


def _quit_while_the_program_reads(w):
    """The program waits on its input: end the session with Debug > Quit."""
    _start_jdb_reading_program(w)
    tree = procinfo.descendants(w.proc.pid)
    w.menu(ALT.DEBUG, "q", delay=0.5)
    return tree


# @scenario SC-debug-18
@pytest.mark.parametrize("how", ["starting", "starting_esc",
                                 "blocked_on_stdin"])
def test_debug_quit_under_jdb_leaves_nothing(tmp_path, how):
    """Debug > Quit, or Esc, while jdb waits for the VM, and Debug > Quit
    while the program waits for its input, end jdb and the VM: no process
    of the session is left."""
    _need("jdb", "javac")
    env = None
    gate = None
    prog = JDB_READ_PROG
    if how != "blocked_on_stdin":
        gate = program_gate.ProgramGate(tmp_path)
        env = _fake_jdk_env(tmp_path,
                            gate.fill_markers(FAKE_JAVA_WAITS, "sh"))
        prog = JAVA_PROG
    with WpeSession(str(tmp_path), prog, filename="P.java", wait=1.5,
                    env_extra=env) as w:
        if how == "blocked_on_stdin":
            tree = _quit_while_the_program_reads(w)
        elif how == "starting_esc":
            _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
            tree = _quit_while_the_vm_starts(w, gate, "esc")
        else:
            _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
            tree = _quit_while_the_vm_starts(w, gate, "quit")
        assert len(tree) >= 2, "jdb and the VM should be running: %s" % tree
        assert _wait_for(w, lambda: procinfo.all_ended(tree),
                         STEP_TIMEOUT_S), \
            "no process of the session should be left (alive: %s):\n%s" \
            % ([p for p in tree if not procinfo.all_ended([p])], _screen(w))
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)


# @scenario SC-debug-17
def test_jdb_vm_that_ends_before_connecting_says_why(tmp_path):
    """A VM that ends before it reaches jdb ends the start: Messages shows
    what it said and its exit status, and jdb is not left listening."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5,
                    env_extra=_fake_jdk_env(tmp_path, FAKE_JAVA_FAILS)) as w:
        _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
        assert _wait_for(w, lambda: _messages_hold(w, FAKE_JAVA_GONE_LINE),
                         JDB_START_TIMEOUT_S), \
            "Messages should say the VM ended:\n%s" % _screen(w)
        # with the VM's end line: we_debug.c e_d_jdb_vm_gone_line
        assert _messages_hold(w, FAKE_JAVA_FAILS_SAYS), \
            "Messages should show what the VM said:\n%s" % _screen(w)
        assert _wait_for(w, lambda: not procinfo.descendants(w.proc.pid),
                         STEP_TIMEOUT_S), \
            "nothing of the session should be left: %s\n%s" \
            % (procinfo.descendants(w.proc.pid), _screen(w))


# A jdb that is a script: what it prints first, then it waits.
STAND_IN_JDB_LISTEN = "Listening at address: localhost:%s"
STAND_IN_JDB_NO_PORT = STAND_IN_JDB_LISTEN % "99999"
STAND_IN_JDB_NO_PORT_NAMED = "jdb named no port to listen on"
WAITING_ROW = "(Esc cancels)"
STAND_IN_JDB_DIED_LINE = "jdb ended unexpectedly (exit status 5)"
VM_REFUSED_CONNECT = "java ended before jdb connected"
VM_CANNOT_ENTER = "cannot enter"
VM_PERMISSION_DENIED = "Permission denied"
WIDE_COLS = 220           # a whole temporary path fits on one Messages line


def _stand_in_jdb_env(tmp_path, body):
    """The environment of a session whose jdb is the shell script @body."""
    bindir = tmp_path / "standinjdb"
    bindir.mkdir()
    _write_script(bindir / "jdb", "#!/bin/sh\n" + body)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            **gui_owner.product_env("XWPE_DEBUG_START_TIMEOUT",
                                    LONG_START_TIMEOUT_S)}


def _stand_in_jdb_that_says(gate, say):
    """A stand-in jdb body that prints @say and then waits at @gate for as
    long as the row needs, instead of sleeping a fixed ten minutes."""
    return gate.fill_markers("%s\n%s\n" % (say, program_gate.STAY_MARKER),
                             "sh")


def _unused_port():
    """A loopback port nothing listens on."""
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _message_index(w, text):
    """The index in Messages of the first line holding @text, or -1."""
    for i, line in enumerate(_messages_lines(w)):
        if text in line:
            return i
    return -1


# @scenario SC-debug-17
def test_jdb_listen_line_with_no_port_keeps_jdbs_line_and_drops_the_wait(
        tmp_path):
    """jdb's listen line names port 99999: Messages shows jdb's line and the
    line that says no port was named, and the waiting row is gone."""
    _need("javac")
    gate = program_gate.ProgramGate(tmp_path)
    env = _stand_in_jdb_env(tmp_path, _stand_in_jdb_that_says(
        gate, "echo '%s'" % STAND_IN_JDB_NO_PORT))
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5,
                    env_extra=env) as w:
        _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
        assert _wait_for(w, lambda: _messages_hold(w, STAND_IN_JDB_NO_PORT_NAMED),
                         JDB_START_TIMEOUT_S), \
            "Messages should say no port was named:\n%s" % _screen(w)
        # with the reason line: we_debug.c e_d_jdb_start_on_listen_line
        assert _messages_hold(w, STAND_IN_JDB_NO_PORT), \
            "jdb's own line should stay in Messages:\n%s" % _screen(w)
        # with the reason line: we_debug.c e_d_start_end
        assert not _messages_hold(w, WAITING_ROW), \
            "the waiting row should be gone:\n%s" % _screen(w)
        assert _message_index(w, STAND_IN_JDB_NO_PORT) < \
            _message_index(w, STAND_IN_JDB_NO_PORT_NAMED), \
            "jdb's line comes before the reason:\n%s" % _screen(w)


# @scenario SC-debug-17
def test_jdb_listen_line_ending_in_cr_lf_still_names_its_port(tmp_path):
    """A listen line that ends "\\r\\n" has a valid port: the VM is started
    for it (here it finds nothing listening and says so), not refused as a
    line that names no port."""
    _need("javac")
    line = STAND_IN_JDB_LISTEN % _unused_port()
    gate = program_gate.ProgramGate(tmp_path)
    env = _stand_in_jdb_env(tmp_path, _stand_in_jdb_that_says(
        gate, "printf '%s\\r\\n'" % line))
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5,
                    env_extra=env) as w:
        _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
        assert _wait_for(w, lambda: _messages_hold(w, VM_REFUSED_CONNECT),
                         JDB_START_TIMEOUT_S), \
            "the VM should have been started for the port:\n%s" % _screen(w)
        # with the VM's line: we_debug.c e_d_jdb_start_on_listen_line
        assert not _messages_hold(w, STAND_IN_JDB_NO_PORT_NAMED), \
            "the port was valid:\n%s" % _screen(w)


# @scenario SC-debug-17
def test_jdb_that_dies_while_it_starts_says_its_exit_status(tmp_path):
    """jdb ends with status 5 before the VM reaches it: Messages says so, as
    it does for a jdb that dies while the program runs."""
    _need("javac")
    env = _stand_in_jdb_env(tmp_path, "echo 'something odd'\nexit 5\n")
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5,
                    env_extra=env) as w:
        _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
        assert _wait_for(w, lambda: _messages_hold(w, STAND_IN_JDB_DIED_LINE),
                         JDB_START_TIMEOUT_S), \
            "Messages should say how jdb ended:\n%s" % _screen(w)


# @scenario SC-debug-17
def test_jdb_vm_that_cannot_enter_its_directory_says_why(
        tmp_path, tmp_path_factory):
    """A VM that cannot change to the build's directory says why in
    Messages, in the same place as a java that cannot be run."""
    _need("javac")
    # The gate's folder is not under the directory the stand-in makes
    # unreadable, or the stay line could not look at it.
    gate = program_gate.ProgramGate(tmp_path_factory.mktemp("jdbgate"))
    body = ("D='%s'\n"
            "trap 'chmod 755 \"$D\"; exit 0' TERM\n"
            "chmod 000 \"$D\"\n"
            "echo '%s'\n"
            % (tmp_path, STAND_IN_JDB_LISTEN % _unused_port())
            + gate.stay_line("sh") + "\n")
    env = _stand_in_jdb_env(tmp_path, body)
    try:
        with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java",
                        wait=1.5, cols=WIDE_COLS, env_extra=env) as w:
            _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
            assert _wait_for(w, lambda: _messages_hold(w, VM_CANNOT_ENTER),
                             JDB_START_TIMEOUT_S), \
                "Messages should say the VM cannot enter its directory:\n%s" \
                % _screen(w)
            # with the sentence: we_child.c wpe_child_stop_saying
            assert _messages_hold(w, VM_PERMISSION_DENIED), \
                "and why:\n%s" % _screen(w)
    finally:
        tmp_path.chmod(0o755)


LONG_FOLDER_PART = 70      # cells of each of two folders above the one the VM cannot enter
NARROW_COLS = 80           # a Messages row that a path of 150 bytes does not fit


# @scenario SC-debug-17
def test_jdb_vm_that_cannot_enter_a_long_folder_says_why_on_one_row(
        tmp_path, tmp_path_factory):
    """The folder is longer than a Messages row: the sentence keeps the
    folder's last name and the reason, both on the one row."""
    _need("javac")
    folder = tmp_path / ("p" * LONG_FOLDER_PART) / ("q" * LONG_FOLDER_PART) / "last-name"
    folder.mkdir(parents=True)
    gate = program_gate.ProgramGate(tmp_path_factory.mktemp("jdbgate"))
    body = ("D='%s'\n"
            "trap 'chmod 755 \"$D\"; exit 0' TERM\n"
            "chmod 000 \"$D\"\n"
            "echo '%s'\n"
            % (folder, STAND_IN_JDB_LISTEN % _unused_port())
            + gate.stay_line("sh") + "\n")
    env = _stand_in_jdb_env(tmp_path, body)
    # The session's home is its own folder; the folder named here is not below
    # a home, or the sentence would shorten it to ~/.
    env["HOME"] = str(tmp_path_factory.mktemp("jdbhome"))
    try:
        with WpeSession(str(folder), JAVA_PROG, filename="P.java",
                        wait=1.5, cols=NARROW_COLS, env_extra=env) as w:
            _jdb_breakpoints_and_run(w, [JAVA_BREAK_LINE])
            assert _wait_for(w, lambda: _messages_hold(w, VM_CANNOT_ENTER),
                             JDB_START_TIMEOUT_S), \
                "Messages should say the VM cannot enter its directory:\n%s" \
                % _screen(w)
            one_row = [line for line in _messages_lines(w)
                       if VM_CANNOT_ENTER in line and "last-name" in line
                       and VM_PERMISSION_DENIED in line]
            assert one_row, \
                "the sentence, the folder's last name and the reason are " \
                "not on one Messages row:\n%s" % _screen(w)
    finally:
        folder.chmod(0o755)


# The program ends with a failure code.
JDB_EXIT3_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "        System.exit(3);\n"
    "    }\n"
    "}\n"
)
JDB_EXIT3_LINE = 3
JDB_EXIT3_END = "Program exited with code 3"
JDB_KILLED_END = "Program terminated with signal SIGKILL"
JDB_PLAIN_END = "Program exited."


# @scenario SC-debug-13
def test_jdb_end_names_the_exit_code_of_a_failing_program(tmp_path):
    """System.exit(3): the end line says the program exited with code 3."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_EXIT3_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_session_on(w, JDB_EXIT3_LINE)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _messages_hold(w, JDB_EXIT3_END),
                         STEP_TIMEOUT_S), \
            "Messages should say %r:\n%s" % (JDB_EXIT3_END, _screen(w))
        # with the end line: we_debug.c e_d_jdb_end_session
        assert not _messages_hold(w, JDB_PLAIN_END), \
            "the plain line would hide the code:\n%s" % _screen(w)


# @scenario SC-debug-13
def test_jdb_end_names_the_signal_that_killed_the_program(tmp_path):
    """The VM killed by SIGKILL (its exact PID, a child of the editor): the
    end line names the signal."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_READ_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_reading_program(w)
        vms = _vm_children(w)
        assert len(vms) == 1, "the editor's one java child: %s\n%s" \
            % (vms, w.process_report())
        os.kill(vms[0], signal.SIGKILL)
        assert _wait_for(w, lambda: _messages_hold(w, JDB_KILLED_END),
                         STEP_TIMEOUT_S), \
            "Messages should say %r:\n%s" % (JDB_KILLED_END, _screen(w))
        # with the end line: we_debug.c e_d_jdb_end_session
        assert not _messages_hold(w, JDB_PLAIN_END), \
            "the plain line would hide the signal:\n%s" % _screen(w)


# A java that runs the real VM and then lingers, as a wrapper script that
# cleans up after the VM does: the editor's child outlives the VM.  The
# wrapper lingers at a gate the row never opens, so it outlives the VM for as
# long as the row needs and Debug > Quit is what ends it.
FAKE_JAVA_OUTLIVES = ("#!/bin/sh\n'%s' \"$@\"\n"
                      + program_gate.STAY_MARKER + "\n")


def _jdk_java():
    """The java next to the real jdb, the one the editor would start."""
    return os.path.join(os.path.dirname(os.path.realpath(
        shutil.which("jdb"))), "java")


# Time for an end line that should not come yet to show if it were wrong.
JDB_NO_END_YET_S = 2


def _any_end_line(w):
    """True when Messages holds an end line of the program."""
    return _messages_hold(w, JDB_PLAIN_END) or \
        _messages_hold(w, JDB_EXIT3_END)


def _run_jdb_to_the_end_of_the_vm(w):
    """Stop on JDB_EXIT3_LINE, then Ctrl-G R: return the processes of the
    session once jdb has said the program ended and gone away."""
    _start_jdb_session_on(w, JDB_EXIT3_LINE)
    tree = procinfo.descendants(w.proc.pid)
    w.key(CTRL_G, "r", delay=0.5)
    assert _wait_for(w, lambda: not _children(w, "jdb"), STEP_TIMEOUT_S), \
        "jdb should end with the program:\n%s" % _screen(w)
    return tree


# @scenario SC-debug-13
def test_jdb_keeps_the_keys_while_a_java_wrapper_outlives_the_vm(tmp_path):
    """The VM ends while the java the editor started lives on: the session
    waits for that process without holding a key.  No end line yet; the
    editor answers; Ctrl-G K and Ctrl-G R say the program runs, and start
    nothing; Debug > Quit ends the session at once and leaves no process
    behind, the wrapper's wait included."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    env = _fake_jdk_env(tmp_path, gate.fill_markers(
        FAKE_JAVA_OUTLIVES % _jdk_java(), "sh"))
    with WpeSession(str(tmp_path), JDB_EXIT3_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        tree = _run_jdb_to_the_end_of_the_vm(w)
        w._drain(JDB_NO_END_YET_S)
        assert not _any_end_line(w), \
            "the process the editor started still runs:\n%s" % _screen(w)
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)
        _says_the_program_is_running(w)
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.8)
        assert _wait_for(w, lambda: RUNNING_REFUSAL in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-G R should say the program runs:\n%s" % _screen(w)
        assert not _children(w, "jdb"), \
            "Ctrl-G R should start no new session:\n%s" % _screen(w)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: procinfo.all_ended(tree) and
                         not procinfo.descendants(w.proc.pid),
                         STEP_TIMEOUT_S), \
            "no process of the session should be left (alive: %s)" \
            % procinfo.descendants(w.proc.pid)
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)


# A java wrapper that lives after the VM, held at a gate (tests/program_gate.py)
# until the row opens it, and ends with its own code.
FAKE_JAVA_ENDS_LATER = "#!/bin/sh\n'%s' \"$@\"\n%s\nexit 7\n"
JDB_WRAPPER_END = "Program exited with code 7"


# @scenario SC-debug-13
def test_jdb_end_line_waits_for_a_java_wrapper_and_gives_its_status(tmp_path):
    """The wrapper ends a few seconds after the VM with code 7: the end
    line comes then, with the wrapper's code, as a shell would report the
    command it ran; the editor took keys meanwhile."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    env = _fake_jdk_env(tmp_path, FAKE_JAVA_ENDS_LATER
                        % (_jdk_java(), gate.line("sh", fixed_pass=1)))
    with WpeSession(str(tmp_path), JDB_EXIT3_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        _run_jdb_to_the_end_of_the_vm(w)
        assert gate.arrived(w, 1), \
            "the wrapper should be waiting after the VM:\n%s" % _screen(w)
        assert _takes_keys(w), "the editor should take keys:\n%s" % _screen(w)
        # with the wrapper held at its gate: we_debug.c e_d_jdb_end_session
        assert not _messages_hold(w, JDB_WRAPPER_END), \
            "the end line should wait for the wrapper:\n%s" % _screen(w)
        gate.open(1)
        assert _wait_for(w, lambda: _messages_hold(w, JDB_WRAPPER_END),
                         STEP_TIMEOUT_S), \
            "Messages should say %r:\n%s" % (JDB_WRAPPER_END, _screen(w))
        assert _wait_for(w, lambda: not procinfo.descendants(w.proc.pid),
                         STEP_TIMEOUT_S), \
            "no process of the session should be left (alive: %s)" \
            % procinfo.descendants(w.proc.pid)


# Programs held at a gate, so the end comes when the row wants it: while the
# editor is held, or while a box is open and what a stop shows is kept.
JDB_GATED_EXIT3_PROG = ("public class P {\n    public static void main(String[] a) throws Exception {\n        int x = 1;\n"
                        + program_gate.MARKER + "\n        System.exit(3);\n    }\n}\n")
C_GATED_EXIT3_PROG = ("#include <stdio.h>\n#include <unistd.h>\nint main(void)\n{\n    int x = 1;\n"
                      + program_gate.MARKER + "\n    return x + 2;\n}\n")
C_GATED_LINE = 5
END_MOMENTS = pytest.mark.parametrize("moment", ["editor-held", "box-open"])


def _exits_with_3_said_once(w, gate, program, moment, kept):
    """The program, process @program, stands at its stop.  It ends with code 3
    at @moment: Messages says so once, and nothing else about the end.  @kept:
    its last process waits for the editor, which is not there for it yet."""
    w.key(CTRL_G, "r", delay=0.8)
    assert gate.arrived(w, 1), "the program should run to its gate:\n%s" % _screen(w)
    if moment == "box-open":
        w.menu(ALT.SEARCH, "f", delay=0.5)
        assert _wait_for(w, lambda: "Text to Find:" in _screen(w), STEP_TIMEOUT_S), _screen(w)
    else:
        os.kill(w.proc.pid, signal.SIGSTOP)
    try:
        gate.open(1)
        if kept or ENDS_WAIT_FOR_THE_EDITOR:
            w._drain(JDB_NO_END_YET_S)
        else:
            assert _wait_for(w, lambda: procinfo.all_ended(program), STEP_TIMEOUT_S), "the program should end"
    finally:
        os.kill(w.proc.pid, signal.SIGCONT)
    if moment == "box-open":
        w._drain(JDB_NO_END_YET_S)
        w.key(ESC, delay=0.8)
    assert _wait_for(w, lambda: "End of Debugging" in _messages_lines(w), STEP_TIMEOUT_S), _screen(w)
    w._drain(JDB_NO_END_YET_S)               # a second end line would show by now
    ends = [line for line in _messages_lines(w) if "exited" in line or "unexpectedly" in line]
    assert ends == [JDB_EXIT3_END], _screen(w)


# @scenario SC-debug-13
@END_MOMENTS
@LAST_WORDS
def test_jdb_says_the_programs_code_once_whenever_it_ends(tmp_path, moment, kept):
    """jdb goes with the program, and the editor learns of both at once."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(JDB_GATED_EXIT3_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5, env_extra=KEEPS_LAST_WORDS if kept else {}) as w:
        _start_jdb_session_on(w, JDB_EXIT3_LINE)
        _exits_with_3_said_once(w, gate, procinfo.descendants(w.proc.pid), moment, kept)


# @scenario SC-debug-13
@END_MOMENTS
@LAST_WORDS
def test_gdb_says_the_programs_code_once_whenever_it_ends(tmp_path, moment, kept):
    """gdb stays when the program ends: the same words, over both interfaces."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(C_GATED_EXIT3_PROG, "c", fixed_pass=1),
                    filename="p.c", wait=1.5, env_extra=KEEPS_LAST_WORDS if kept else {}) as w:
        _stop_in_the_function(w, C_GATED_LINE, START_TIMEOUT_S)
        program = set(procinfo.descendants(w.proc.pid)) - set(_children(w, "gdb"))
        assert program, "gdb should have started the program"
        _exits_with_3_said_once(w, gate, program, moment, kept)


# The program would write a file on the line after its stop.
JDB_AFTER_QUIT_FILE = "ran-after-quit"
JDB_AFTER_QUIT_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int x = 1;\n"
    "        new java.io.FileOutputStream(\"%s\").close();\n"
    "    }\n"
    "}\n" % JDB_AFTER_QUIT_FILE
)
JDB_AFTER_QUIT_LINE = 3
JDB_AFTER_QUIT_SETTLE_S = 3   # long enough for the program to run on


# @scenario SC-debug-18
def test_debug_quit_at_a_jdb_stop_runs_no_more_of_the_program(tmp_path):
    """Debug > Quit at a stop ends the Java program there: the line after
    the stop never runs."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_AFTER_QUIT_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_session_on(w, JDB_AFTER_QUIT_LINE)
        tree = procinfo.descendants(w.proc.pid)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: procinfo.all_ended(tree),
                         STEP_TIMEOUT_S), \
            "no process of the session should be left (alive: %s):\n%s" \
            % ([p for p in tree if not procinfo.all_ended([p])], _screen(w))
        w._drain(JDB_AFTER_QUIT_SETTLE_S)
        assert not (tmp_path / JDB_AFTER_QUIT_FILE).exists(), \
            "the program ran on after Quit and wrote %s" % JDB_AFTER_QUIT_FILE


# P.java holds no class P: javac builds Other only, and the VM cannot find
# the class it is asked to run.
JDB_NO_MAIN_PROG = (
    "class Other {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "    }\n"
    "}\n"
)
JDB_NO_MAIN_LINE = 3
# The VM's last words, still on screen above the end lines.
JDB_NO_MAIN_SAYS = "ClassNotFoundException: P"


# @scenario SC-debug-13
def test_jdb_missing_class_says_why_in_messages(tmp_path):
    """A program whose class the VM cannot find says why in Messages, in
    the VM's own words, the session ends and nothing is left running."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_NO_MAIN_PROG, filename="P.java",
                    wait=1.5) as w:
        _jdb_breakpoints_and_run(w, [JDB_NO_MAIN_LINE])
        assert _wait_for(w, lambda: _messages_hold(w, JDB_NO_MAIN_SAYS),
                         JDB_START_TIMEOUT_S), \
            "Messages should say why the program did not start:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: not procinfo.descendants(w.proc.pid),
                         STEP_TIMEOUT_S), \
            "nothing of the session should be left: %s\n%s" \
            % (procinfo.descendants(w.proc.pid), _screen(w))


# A method below a thousand lines of comment: jdb writes its line number
# with a thousands separator, line=1,005.
JDB_FAR_PAD = 1000
JDB_FAR_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int y = sq(3);\n"
    "    }\n"
    + "    //\n" * JDB_FAR_PAD +
    "    static int sq(int v) {\n"
    "        return v * v;\n"
    "    }\n"
    "}\n"
)
JDB_FAR_LINE = 4 + JDB_FAR_PAD + 2    # return v * v;
JDB_FAR_TEXT = "return v * v;"


# @scenario SC-debug-20
def test_jdb_breakpoint_beyond_line_999_is_marked(tmp_path):
    """A stop on line 1006 marks line 1006, not line 1."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_FAR_PROG, filename="P.java",
                    wait=1.5) as w:
        _go_to_line(w, JDB_FAR_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: JDB_FAR_TEXT in _marked_text(w),
                         JDB_START_TIMEOUT_S), \
            "the stop should mark %r:\n%s" % (JDB_FAR_TEXT, _screen(w))
        assert _status_field_line(w) == JDB_FAR_LINE, \
            "the stop should be on line %d, the field says %s:\n%s" \
            % (JDB_FAR_LINE, _status_field_line(w), _screen(w))


GERMAN_LOCALE = "de_DE.UTF-8"


LOCALE_LIST_S = 20               # `locale -a`


def _locale_installed(name):
    """True when `locale -a` lists @name (spelled utf8 or UTF-8)."""
    out = gui_owner.run_tool(["locale", "-a"], LOCALE_LIST_S).stdout.decode()
    wanted = name.lower().replace("-", "")
    return any(line.lower().replace("-", "") == wanted
               for line in out.split())


# @scenario SC-debug-20
def test_jdb_works_in_a_german_locale(tmp_path):
    """Under a German locale jdb is still understood: the breakpoint and the
    next F8 are marked, and the end says the program exited."""
    _need("jdb", "javac")
    if not _locale_installed(GERMAN_LOCALE):
        pytest.skip("no %s locale" % GERMAN_LOCALE)
    with WpeSession(str(tmp_path), JAVA_PROG, filename="P.java", wait=1.5,
                    env_extra={"LC_ALL": GERMAN_LOCALE,
                               "LANG": GERMAN_LOCALE}) as w:
        _start_jdb_session_on(w, JAVA_BREAK_LINE)
        assert _step(w, F8, JAVA_NEXT_LINE), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (JAVA_NEXT_LINE, _mark_line(w), _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _messages_hold(w, "Program exited"),
                         JDB_START_TIMEOUT_S), \
            "Messages should say the program exited:\n%s" % _screen(w)


# ---- Pause: Ctrl-Break, Ctrl-G I, Debug > Interrupt, the bar's entry -------
#
# The program prints "ready" and then sleeps (or loops, where the debugger has
# no sleep call).  The breakpoint is on the print; after the stop there,
# Ctrl-G R leaves the program running.  Pause then marks the line the program
# is on: for a sleeping program that is the line of the sleep call, in the
# user's code, not the library function underneath it.

CTRL_G_I = (CTRL_G, "i")          # Debug > Interrupt (pause)
PAUSED_LINE = "Paused"
PAUSE_TIMEOUT_S = 10

# The program holds at a stay line (tests/program_gate.py) that the row never
# opens; the text has the marker until _gdb_sleep_text fills it for a row.
GDB_SLEEP_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    + program_gate.STAY_MARKER + "\n"
    "  return 0;\n"
    "}\n"
)
GDB_SLEEP_BREAK_LINE = 5          # printf("READY\n")
GDB_SLEEP_LINE = 7                # the stay line


def _gdb_sleep_text(tmp_path):
    """GDB_SLEEP_PROG with its stay line filled in for a gate of @tmp_path,
    for a row that only needs the program alive and running."""
    gate = program_gate.ProgramGate(tmp_path)
    return _gated_program(gate, GDB_SLEEP_PROG, "c")

PY_STAY_PROG = STAYING_PROGS["pdb"]["prog"]
PY_STAY_BREAK_LINE = 2            # print('ready')
PY_STAY_LINE = 3                  # the stay line, where Pause finds it

A68_PAUSE_PROG = (
    "print ((\"rea\" + \"dy\", new line));\nINT n := 0;\n"
    "WHILE n < 2000000000 DO n +:= 1 OD;\nINT x := 3;\n"
    "print ((x, new line))\n"
)
A68_PAUSE_BREAK_LINE = 2          # INT n := 0;
A68_PAUSE_LINE = 3                # WHILE n < ... DO n +:= 1 OD;


PAUSE_SETTLE_S = 3            # the program has printed and gone to sleep


def _stop_then_run_on(w, break_line, start_s, in_messages=True):
    """Breakpoint on @break_line, Ctrl-G R to the stop, Ctrl-G R to run on;
    return once the program runs and has printed "ready".  Under gdb and
    a68g the word reaches Messages while it runs (the source holds it too,
    so only Messages is looked at); pdb shows its program's text at the
    next stop, so there the program is given time to print and sleep."""
    _go_to_line(w, break_line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == break_line, start_s), \
        "the session should stop on line %d (mark on %s):\n%s" \
        % (break_line, _mark_line(w), _screen(w))
    w.key(CTRL_G, "r", delay=0.5)
    if not in_messages:
        assert _wait_for(w, lambda: "^Brk Pause" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the program should run:\n%s" % _screen(w)
        w._drain(PAUSE_SETTLE_S)
        return
    assert _wait_for(w, lambda: _messages_hold(w, "ready")
                     or _messages_hold(w, "READY"), start_s), \
        "the program should run and print ready in Messages:\n%s" \
        % _screen(w)


def _bottom_row(w):
    return w.display(drain=0)[-1]


def _assert_paused_at(w, line, what):
    """The line is marked and the status row says Paused."""
    assert _wait_for(w, lambda: _mark_line(w) == line, PAUSE_TIMEOUT_S), \
        "%s should mark line %d (mark on %s):\n%s" \
        % (what, line, _mark_line(w), _screen(w))
    assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                     PAUSE_TIMEOUT_S), \
        "%s should say %r on the status row:\n%s" \
        % (what, PAUSED_LINE, _screen(w))


def _assert_debugger_takes_commands(w):
    """The pause is a real stop: Ctrl-G K opens the Stack window instead of
    being refused because the program is running."""
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: " Stack " in _screen(w), STEP_TIMEOUT_S), \
        "Stack should open at the pause:\n%s" % _screen(w)
    assert RUNNING_REFUSAL not in _screen(w), \
        "the program is stopped, not running:\n%s" % _screen(w)


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_gdb(tmp_path):
    """Ctrl-G I while the program sleeps stops it and marks the sleep call in
    main, not the library function gdb stopped in, and shows no error box
    for the interrupt."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=1.5) as w:
        _stop_then_run_on(w, GDB_SLEEP_BREAK_LINE, START_TIMEOUT_S)
        w.key(*CTRL_G_I, delay=0.5)
        _assert_paused_at(w, GDB_SLEEP_LINE, "Ctrl-G I")
        assert "SIGINT" not in _screen(w), \
            "the interrupt is not an error to show:\n%s" % _screen(w)
        _assert_debugger_takes_commands(w)


# A program that prints READY and then waits at a gate the row never opens
# (tests/program_gate.py), so Pause finds it at a line the row names and it
# is alive for as long as the row needs.
GDB_LOCAL_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int counter = 41;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  counter++;\n"
    + program_gate.STAY_MARKER + "\n"
    "  return counter;\n"
    "}\n"
)
GDB_LOCAL_BREAK_LINE = 6          # printf("READY\n")
GDB_LOCAL_STAY_LINE = 9           # the gate line


# @scenario SC-debug-45
def test_pause_under_gdb_leaves_watches_on_locals_working(tmp_path):
    """A watch on a local of main shows its value after Pause, as at a
    breakpoint: gdb stopped in the library function, so the frame of the
    marked line has to be the one the watch is evaluated in."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(GDB_LOCAL_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _go_to_line(w, GDB_LOCAL_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_LOCAL_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        _add_watch(w, "counter")
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _messages_hold(w, "READY"),
                         START_TIMEOUT_S), _screen(w)
        w._drain(PAUSE_SETTLE_S)
        w.key(*CTRL_G_I, delay=0.5)
        _assert_paused_at(w, GDB_LOCAL_STAY_LINE, "Ctrl-G I")
        assert _wait_for(w, lambda: "42" in (_watch_row(w, "counter") or ""),
                         STEP_TIMEOUT_S), \
            "the watch should read 42 after Pause (row %r):\n%s" \
            % (_watch_row(w, "counter"), _screen(w))


GDB_LOOP_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int i;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  for (i = 0; i < 100; i++)\n"
    "    sleep(3);\n"
    "  return 0;\n"
    "}\n"
)
GDB_LOOP_PROG = program_gate.sleeping_program(
    GDB_LOOP_PROG, "Pause interrupts the sleep(3) and it returns early: the "
    "sleep is what the row proves")
GDB_LOOP_BREAK_LINE = 6           # printf("READY\n")
GDB_LOOP_SLEEP_LINE = 9           # sleep(3)
GDB_LOOP_MID_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int i;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  for (i = 0; i < 100; i++) {\n"
    "    i += sleep(3);\n"
    "    puts(\"tick\");\n"
    "  }\n"
    "  return 0;\n"
    "}\n"
)
GDB_LOOP_MID_PROG = program_gate.sleeping_program(
    GDB_LOOP_MID_PROG, "the sleep returns the seconds left when Pause "
    "interrupts it, and the program adds them: the sleep is the subject")
# program, the line Pause marks, the line F8 must mark next
GDB_F8_AFTER_PAUSE = {
    "returns-to-a-line-start": (GDB_LOOP_PROG, GDB_LOOP_SLEEP_LINE,
                                GDB_LOOP_SLEEP_LINE - 1),
    "returns-mid-line": (GDB_LOOP_MID_PROG, 9, 10),
}


# @scenario SC-debug-45
@pytest.mark.parametrize("which", ["returns-to-a-line-start",
                                   "returns-mid-line"])
def test_f8_after_a_pause_in_a_blocking_call_marks_the_next_user_line(
        tmp_path, which):
    """F8 after Pause finishes the paused line, the rest of the blocking
    call, and stops in the user's code: the next line of the loop, not
    library code or a frame without source.  The call returns either to the
    start of a line or into the middle of the paused one."""
    _need("gcc", "gdb")
    prog, sleep_line, want = GDB_F8_AFTER_PAUSE[which]
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stop_then_run_on(w, GDB_LOOP_BREAK_LINE, START_TIMEOUT_S)
        w._drain(1.0)
        w.key(*CTRL_G_I, delay=0.5)
        _assert_paused_at(w, sleep_line, "Ctrl-G I")
        w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == want, PAUSE_TIMEOUT_S), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (want, _mark_line(w), _screen(w))


# @scenario SC-debug-45
def test_debug_interrupt_in_the_menu_pauses_the_program(tmp_path):
    """Debug > Interrupt (pause), Alt-D then I, does what the keys do: the
    menu is the pause a mouse user always has."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=1.5) as w:
        _stop_then_run_on(w, GDB_SLEEP_BREAK_LINE, START_TIMEOUT_S)
        w.menu(ALT.DEBUG, "i", delay=0.5)
        _assert_paused_at(w, GDB_SLEEP_LINE, "Debug > Interrupt (pause)")


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_pdb(tmp_path):
    """Ctrl-G I while the script waits at its stay line stops it there."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _gated_program(gate, PY_STAY_PROG, "py"),
                    filename="p.py", wait=1.5) as w:
        _stop_then_run_on(w, PY_STAY_BREAK_LINE, START_TIMEOUT_S,
                          in_messages=False)
        w.key(*CTRL_G_I, delay=0.5)
        _assert_paused_at(w, PY_STAY_LINE, "Ctrl-G I")
        _assert_debugger_takes_commands(w)


# A script that adds a byte to a file every tick, so the file's size tells
# whether the loop runs (pdb shows the script's own text only at a stop).
PY_TICK_BREAK_LINE = 2            # print('ready')
PY_TICK_PROG = (
    "import time\n"
    "print('ready', flush=True)\n"
    "while True:\n"
    "    with open(%r, 'a') as f:\n"
    "        f.write('x')\n"
    "    time.sleep(0.2)\n"
)
PY_TICK_PROG = program_gate.sleeping_program(
    PY_TICK_PROG, "the script ticks on its own: the file's growth is what "
    "shows the loop runs")
PY_TICK_MORE = 5                 # ticks that prove the loop runs again
# The same loop with a sleep long enough that the Pause of a loaded machine lands in it.
PY_PAUSE_SLEEP_S = 8
PY_PAUSE_PROG = (
    "import time\n"
    "print('ready', flush=True)\n"
    "while True:\n"
    "    with open(%%r, 'a') as f:\n"
    "        f.write('x')\n"
    "    time.sleep(%d)\n" % PY_PAUSE_SLEEP_S
)
PY_PAUSE_PROG = program_gate.sleeping_program(
    PY_PAUSE_PROG, "the Pause is what interrupts the sleep, and the row proves it stops the script there")


def _ticks(path):
    """How many ticks the script has written so far."""
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


# @scenario SC-debug-45
def test_continue_after_pause_resumes_under_pdb(tmp_path):
    """Ctrl-G I stops the looping script; Ctrl-G R then runs it again, which
    only the loop's own file writes can show."""
    _need("python3")
    ticks = str(tmp_path / "ticks")
    with WpeSession(str(tmp_path), PY_TICK_PROG % ticks, filename="p.py",
                    wait=1.5) as w:
        _stop_then_run_on(w, PY_TICK_BREAK_LINE, START_TIMEOUT_S,
                          in_messages=False)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the script:\n%s" % _screen(w)
        paused_at = _ticks(ticks)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _ticks(ticks) >= paused_at + PY_TICK_MORE,
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G R should run the script on (%d ticks at the pause, %d " \
            "now):\n%s" % (paused_at, _ticks(ticks), _screen(w))


PY_TICK_FIRST_LINE = 3            # while True:
PY_TICK_LAST_LINE = 6             # time.sleep(0.2)
PDB_OWN_FILES = ("pdb.py", "bdb.py")


# @scenario SC-debug-45
def test_pause_under_pdb_with_a_breakpoint_shows_the_scripts_line_not_pdbs(
        tmp_path):
    """With a breakpoint set, pdb's interrupt first stops inside its own
    files; the Pause shows a line of the loop, and the Stack window lists
    only the script's frames: no sigint_handler, no row of another file."""
    _need("python3")
    ticks = str(tmp_path / "ticks")
    # By its name alone: a long path would wrap the script's line, and the mark is counted in rows of the window.
    with WpeSession(str(tmp_path), PY_PAUSE_PROG % os.path.basename(ticks), filename="p.py",
                    wait=1.5, cols=STACK_COLS) as w:
        _stop_then_run_on(w, PY_TICK_BREAK_LINE, START_TIMEOUT_S,
                          in_messages=False)
        # The script says when it is in its sleep: it has written its tick and closed the
        # file, and sleeps for longer than a loaded machine takes to send the Pause.  So the
        # Pause lands in the sleep and never by luck inside open(), where it would stop in a
        # library frame; that case is the row below it (a stop in a frame that is not the script's).
        assert _wait_for(w, lambda: _ticks(ticks) >= 1, START_TIMEOUT_S), \
            "the loop should be in its sleep before the pause:\n%s" % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the script:\n%s" % _screen(w)
        mark = _mark_line(w)
        assert mark is not None and \
            PY_TICK_FIRST_LINE <= mark <= PY_TICK_LAST_LINE, \
            "the pause should mark a line of the loop (mark on %s):\n%s" \
            % (mark, _screen(w))
        _assert_debugger_takes_commands(w)
        for name in PDB_OWN_FILES:
            assert name not in _screen(w), \
                "the Stack window should show no frame of %s:\n%s" \
                % (name, _screen(w))
        frames = _stack_frames(w)
        assert frames, "the Stack window should list frames:\n%s" % _screen(w)
        assert not any(PDB_HANDLER in row for row in frames), \
            "the Stack window should not list pdb's handler:\n%s" % _screen(w)
        assert all(PY_SCRIPT_FILE in row for row in frames), \
            "every row should be a frame of the script:\n%s" % _screen(w)


# A script with a frame under the loop's, holding a local the loop's frame
# has not: a watch on it reads only in the frame the Stack window selected.
# The file is written by its descriptor: open() for text runs a line of Python's
# own codecs at each turn, and a Pause that falls there has that frame on top.
PY_NESTED_PROG = (
    "import os, time\n"
    "print('ready', flush=True)\n"
    "def tick(path):\n"
    "    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_APPEND)\n"
    "    while True:\n"
    "        os.write(fd, b'x')\n"
    "        time.sleep(0.2)\n"
    "def outer(path):\n"
    "    marker = 77\n"
    "    tick(path)\n"
    "outer(%r)\n"
)
PY_NESTED_PROG = program_gate.sleeping_program(
    PY_NESTED_PROG, "the loop runs on its own while the editor interrupts it")
PY_NESTED_MARKER = "77"
PY_NESTED_CALLER_ROW = 1          # "#1  outer", under the loop's "#0  tick"
PDB_HANDLER = "sigint_handler"
PY_SCRIPT_FILE = "p.py"

# A script that stands inside the library when the Pause comes: line 6 reads a codec's stream, and the
# codec (a frozen module) waits in the pipe's read, so the deepest frame of the script is not its own.
PY_FROZEN_BREAK_LINE = 2          # print('ready')
PY_FROZEN_READ_LINE = 6           # reader.read(1)
PY_FROZEN_PROG = (
    "import codecs, os\n"
    "print('ready', flush=True)\n"
    "r, w = os.pipe()\n"
    "reader = codecs.getreader('utf-8')(os.fdopen(r, 'rb'))\n"
    "open(%r, 'w').close()\n"
    "reader.read(1)\n"
)
PY_FROZEN_PROG = program_gate.sleeping_program(
    PY_FROZEN_PROG, "the script waits in a read that nothing answers: the Pause is what ends the wait")
FROZEN_FILE_REFUSAL = "Can't find file"


# @scenario SC-debug-45
def test_pause_under_pdb_in_a_library_frame_marks_the_scripts_own_line(tmp_path):
    """The script waits inside a read the codec module does for it.  The Pause marks the line of the
    script that called it and says Paused, and never an error box about a file of the library
    ("Can't find file <frozen codecs>")."""
    _need("python3")
    blocked = str(tmp_path / "blocked")
    # By its name alone: a long path would wrap the script's line, and the mark is counted in rows of the window.
    with WpeSession(str(tmp_path), PY_FROZEN_PROG % os.path.basename(blocked), filename="p.py",
                    wait=1.5, cols=STACK_COLS) as w:
        _stop_then_run_on(w, PY_FROZEN_BREAK_LINE, START_TIMEOUT_S,
                          in_messages=False)
        assert _wait_for(w, lambda: os.path.exists(blocked), START_TIMEOUT_S), \
            "the script should reach its read:\n%s" % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the script:\n%s" % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_FROZEN_READ_LINE
                         and FROZEN_FILE_REFUSAL not in _screen(w), PAUSE_TIMEOUT_S), \
            "the Pause should mark the script's line that called the read, with no word of a library " \
            "file the editor cannot open (mark on %s):\n%s" % (_mark_line(w), _screen(w))


# @scenario SC-debug-45
def test_pause_under_pdb_selects_the_right_frame_in_the_stack_window(tmp_path):
    """After a Pause with a breakpoint the Stack window starts at the script's
    loop; Enter on the row below it makes that frame the one the Watches read
    (marker is 77 there, undefined in the loop's frame), and Continue runs
    the script on."""
    _need("python3")
    ticks = str(tmp_path / "ticks")
    with WpeSession(str(tmp_path), PY_NESTED_PROG % ticks, filename="p.py",
                    wait=1.5, cols=STACK_COLS) as w:
        _stop_then_run_on(w, PY_TICK_BREAK_LINE, START_TIMEOUT_S,
                          in_messages=False)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the script:\n%s" % _screen(w)
        _add_watch(w, "marker")
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: len(_stack_frames(w)) > \
                         PY_NESTED_CALLER_ROW, STEP_TIMEOUT_S), \
            "Ctrl-G K should list the script's frames:\n%s" % _screen(w)
        frames = _stack_frames(w)
        assert "tick" in frames[0] and "outer" in frames[1], \
            "the rows should be tick over outer:\n%s" % _screen(w)
        for _ in range(PY_NESTED_CALLER_ROW):
            w.key(DOWN, delay=0.3)
        w.key("\r", delay=0.8)
        _watches_on_top(w)
        assert _wait_for(w, lambda: PY_NESTED_MARKER in
                         (_watch_row(w, "marker") or ""), STEP_TIMEOUT_S), \
            "marker should read 77 in the selected frame (row %r):\n%s" \
            % (_watch_row(w, "marker"), _screen(w))
        paused_at = _ticks(ticks)
        _source_window_on_top(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _ticks(ticks) >= paused_at + PY_TICK_MORE,
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G R should run the script on (%d ticks at the pause, %d " \
            "now):\n%s" % (paused_at, _ticks(ticks), _screen(w))


# A script with a function of the same name as pdb's SIGINT handler: only
# pdb's own handler is left out of the Stack window, never the script's.
PY_OWN_HANDLER_NAME_PROG = (
    "def leaf():\n"
    "    return 1\n"
    "def sigint_handler():\n"
    "    return leaf()\n"
    "sigint_handler()\n"
)
PY_OWN_HANDLER_NAME_LINE = 2      # return 1, in leaf
PY_OWN_HANDLER_NAME_ROWS = ("leaf", PDB_HANDLER, "<module>")


# @scenario SC-debug-45
def test_a_script_function_named_like_pdbs_handler_stays_in_the_stack_window(
        tmp_path):
    """A breakpoint in a function the script's own sigint_handler calls: the
    Stack window lists leaf, sigint_handler and the module, all of p.py."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_OWN_HANDLER_NAME_PROG, filename="p.py",
                    wait=1.5, cols=STACK_COLS) as w:
        _go_to_line(w, PY_OWN_HANDLER_NAME_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == PY_OWN_HANDLER_NAME_LINE,
                         START_TIMEOUT_S), \
            "the session should stop on line %d:\n%s" \
            % (PY_OWN_HANDLER_NAME_LINE, _screen(w))
        w.key(CTRL_G, "k", delay=0.8)
        rows = len(PY_OWN_HANDLER_NAME_ROWS)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= rows,
                         STEP_TIMEOUT_S), \
            "the Stack window should list %d frames:\n%s" % (rows, _screen(w))
        frames = _stack_frames(w)
        for row, func in zip(frames, PY_OWN_HANDLER_NAME_ROWS):
            assert func in row and PY_SCRIPT_FILE in row, \
                "the rows should be %r:\n%s" \
                % (PY_OWN_HANDLER_NAME_ROWS, _screen(w))


# A script that handles SIGINT itself is paused all the same, and its handler is
# not run.  pdb puts its own handler in while it continues and takes it out at
# the stop, so the script installs its handler after the run has begun.
PY_OWN_HANDLER_PROG = (
    "import signal, time\n"
    "got = []\n"
    "print('ready', flush=True)\n"
    "time.sleep(1)\n"
    "signal.signal(signal.SIGINT, lambda s, f: got.append(1))\n"
    "while not got:\n"
    "    time.sleep(0.1)\n"
    "x = 1\n"
)
PY_OWN_HANDLER_PROG = program_gate.sleeping_program(
    PY_OWN_HANDLER_PROG, "the script installs its handler after the run has "
    "begun and the interrupt lands in its sleep: the sleep is the subject")
PY_OWN_HANDLER_FIRST_LINE = 3    # print('ready')
PY_OWN_HANDLER_NEXT_LINE = 8      # x = 1, reached only when its handler ran
PY_OWN_HANDLER_LOOP_LINES = (6, 7)


# @scenario SC-debug-45
def test_pause_under_pdb_stops_a_script_with_its_own_sigint_handler(tmp_path):
    """The script handles SIGINT itself: Pause stops it in its loop, and its
    handler, which would let it go on to the breakpoint on line 8, is not run."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_OWN_HANDLER_PROG, filename="p.py",
                    wait=1.5) as w:
        _go_to_line(w, PY_OWN_HANDLER_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _go_to_line(w, PY_OWN_HANDLER_NEXT_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == PY_OWN_HANDLER_FIRST_LINE,
                         START_TIMEOUT_S), \
            "pdb should stop on line %d:\n%s" \
            % (PY_OWN_HANDLER_FIRST_LINE, _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: "^Brk Pause" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the program should run:\n%s" % _screen(w)
        w._drain(PAUSE_SETTLE_S)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) in PY_OWN_HANDLER_LOOP_LINES
                         and "Paused" in _bottom_row(w), PAUSE_TIMEOUT_S), \
            "the script should be paused in its loop (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_a68g(tmp_path):
    """Ctrl-G I while the Algol 68 loop runs stops it on the loop's line:
    a68g asks whether to terminate, and the editor answers no."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68_PAUSE_PROG, filename="p.a68",
                    wait=2.0) as w:
        _stop_then_run_on(w, A68_PAUSE_BREAK_LINE, START_TIMEOUT_S)
        w.key(*CTRL_G_I, delay=0.5)
        _assert_paused_at(w, A68_PAUSE_LINE, "Ctrl-G I")
        assert _children(w, "a68g"), \
            "a68g should still run, paused:\n%s" % _screen(w)
        assert "Terminate" not in _screen(w), \
            "the terminate question is the editor's to answer:\n%s" \
            % _screen(w)


# A Java program whose main loop never ends within the test, with a counter
# the Watches window can follow; jdb and the adapters pause it in the loop.
JDB_PAUSE_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        long n = 0;\n"
    "        System.out.println(\"ready\");\n"
    "        while (n < 4000000000000L) {\n"
    "            n++;\n"
    "        }\n"
    "        System.out.println(n);\n"
    "    }\n"
    "}\n"
)
GO_PAUSE_PROG = (
    "package main\n"
    "\n"
    "import \"fmt\"\n"
    "\n"
    "func main() {\n"
    "\tn := 0\n"
    "\tfmt.Println(\"ready\")\n"
    "\tfor n < 2000000000000 {\n"
    "\t\tn++\n"
    "\t}\n"
    "\tfmt.Println(n)\n"
    "}\n"
)
RUST_PAUSE_PROG = (
    "fn main() {\n"
    "    let mut n: u64 = 0;\n"
    "    println!(\"ready\");\n"
    "    while std::hint::black_box(n) < 4_000_000_000_000 {\n"
    "        n += 1;\n"
    "    }\n"
    "    println!(\"{}\", n);\n"
    "}\n"
)
SCALA_PAUSE_PROG = (
    "object P:\n"
    "  def main(args: Array[String]): Unit =\n"
    "    var n = 0L\n"
    "    println(\"ready\")\n"
    "    while n < 4000000000000L do\n"
    "      n += 1\n"
    "    println(n)\n"
)
# the line that prints "ready", and the lines of the loop that follows
JDB_PAUSE_LINES = (4, (5, 6))
GO_PAUSE_LINES = (7, (8, 9))
RUST_PAUSE_LINES = (3, (4, 5))
SCALA_PAUSE_LINES = (4, (5, 6))
PAUSE_RUN_BAR_S = 8


def _assert_paused_in_loop(w, loop, what):
    """The mark is on a line of the loop and the status row says Paused."""
    assert _wait_for(w, lambda: _mark_line(w) in loop, PAUSE_TIMEOUT_S), \
        "%s should mark a line of the loop %s (mark on %s):\n%s" \
        % (what, loop, _mark_line(w), _screen(w))
    assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                     PAUSE_TIMEOUT_S), \
        "%s should say %r on the status row:\n%s" \
        % (what, PAUSED_LINE, _screen(w))


def _wait_for_the_pause_bar(w):
    """The source window's bottom row names Pause: the program runs."""
    _source_window_on_top(w)
    assert _wait_for(w, lambda: "^Brk Pause" in _bottom_bar(w),
                     PAUSE_RUN_BAR_S), \
        "the program should run:\n%s" % _screen(w)


def _run_on_with_a_watch(w, break_line, start_s):
    """Breakpoint on @break_line, Ctrl-G R to the stop, a watch on n, then
    Ctrl-G R to run on into the loop; return once the program runs and has
    had time to print and loop."""
    _go_to_line(w, break_line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == break_line, start_s), \
        "the session should stop on line %d (mark on %s):\n%s" \
        % (break_line, _mark_line(w), _screen(w))
    _add_watch(w, "n")
    _source_window_on_top(w)
    w.key(CTRL_G, "r", delay=0.5)
    _wait_for_the_pause_bar(w)
    w._drain(PAUSE_SETTLE_S)


WATCHES_OWN_BAR_WORD = "Make Watch"


# @scenario SC-debug-02
def test_the_watches_and_stack_bars_name_pause_while_the_program_runs(tmp_path):
    """While the program runs, Trace, Step and Run are refused: the bar of
    every debug window names Pause, not the keys that are refused.  The
    Watches window's own bar names Make Watch, so it must not show while the
    program runs, in whichever window is on top."""
    case = BRK_LIVE_CASES["gdb"]
    with _live_session(tmp_path, case) as w:
        _run_on_with_a_watch(w, case["break"], case["start_s"])
        for number in ("1", "2", "3", "4"):
            w.key("\033" + number, delay=0.5)
            bar = _bottom_bar(w)
            assert WATCHES_OWN_BAR_WORD not in bar, \
                "window %s names a key that is refused while the program " \
                "runs:\n%s" % (number, _screen(w))
            assert "^Brk Pause" in bar, \
                "window %s does not name Pause while the program runs:\n%s" \
                % (number, _screen(w))
        _source_window_on_top(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) is not None, PAUSE_TIMEOUT_S), \
            _screen(w)
        _watches_on_top(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-10
def test_the_box_that_edits_a_watch_is_titled_edit_watch(tmp_path):
    """Ctrl-G E opens the box that changes a watch: its title says Edit
    Watch, as Ctrl-G W says Add Watch."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_G, "w", delay=0.8)
        assert _wait_for(w, lambda: "Add Watch" in _screen(w), STEP_TIMEOUT_S), \
            "Ctrl-G W should open the box titled Add Watch:\n%s" % _screen(w)
        w.key("\033", delay=0.4)
        _add_watch(w, "x")
        _watches_on_top(w)
        w.key(*WATCH_EDIT_KEYS, delay=0.8)
        assert _wait_for(w, lambda: "Edit Watch" in _screen(w) and
                         "Add Watch" not in _screen(w), STEP_TIMEOUT_S), \
            "the box that edits a watch should be titled Edit Watch:\n%s" % _screen(w)
        w.key("\033", delay=0.4)
        _quit_and_see_the_session_gone(w)


WRAPPED_ABOVE_PROG = ("// " + "x" * 100 + "\n"
                      "int main(void)\n"
                      "{\n"
                      "  int a = 1;\n"
                      "  return a;\n"
                      "}\n")
WRAPPED_COLUMNS = "[General]\nMaxColumn : 40\n"      # the first line is 3 rows
FILE_LINE_A = 4                                      # int a = 1;
FILE_LINE_CLOSE = 6                                  # the closing brace
ROWS_BEFORE_CLOSE = 8                                # rows above it: 3 + 1 + 1 + 1 + 1 + 1


def _wrapped_session(tmp_path):
    """The editor on a file whose first line is wider than Max. Columns: it
    is three rows, so a row number is no longer the file's line number."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text(WRAPPED_COLUMNS)
    return WpeSession(str(tmp_path), WRAPPED_ABOVE_PROG, filename="p.c", wait=1.5)


WRAPPED_PY = ("# " + "x" * 100 + "\n"
              "a = 1\n"
              "b = 2\n"
              "c = 3\n")
WRAPPED_PY_LINE = 3                                  # b = 2, a file's line


def _wrapped_py_session(tmp_path):
    """A Python file whose first line is three rows (Max. Columns 40)."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text(WRAPPED_COLUMNS)
    return WpeSession(str(tmp_path), WRAPPED_PY, filename="p.py", wait=1.5)


# @scenario SC-debug-07
def test_a_breakpoint_below_a_wrapped_line_stops_on_its_own_line_of_the_file(tmp_path):
    """The debugger is told the file's line, not the row's number: with a
    line three rows wide above it, the breakpoint on "return a;" is on line
    5 of the file and the program stops there."""
    _need("gcc", "gdb")
    with _wrapped_session(tmp_path) as w:
        _go_to_line(w, 5)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is not None, START_TIMEOUT_S), \
            "the program should stop on the breakpoint:\n%s" % _screen(w)
        marked = w.display()[w.row_of_source_line(_mark_line(w))]
        assert "return a;" in marked, \
            "the stop should be on the breakpoint's line:\n%s" % _screen(w)


# @scenario SC-debug-07
def test_a_pdb_breakpoint_below_a_wrapped_line_stops_on_its_own_line_of_the_file(tmp_path):
    """The same under pdb, which names a breakpoint by the file's line."""
    _need("python3")
    with _wrapped_py_session(tmp_path) as w:
        _go_to_line(w, WRAPPED_PY_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is not None, START_TIMEOUT_S), \
            "the script should stop on the breakpoint:\n%s" % _screen(w)
        marked = w.display()[w.row_of_source_line(_mark_line(w))]
        assert "b = 2" in marked, \
            "the stop should be on the breakpoint's line:\n%s" % _screen(w)


def _wrapped_session_of(tmp_path, text, filename, env=None):
    """The editor on @text, whose first line is wider than Max. Columns."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text(WRAPPED_COLUMNS)
    return WpeSession(str(tmp_path), text, filename=filename, wait=2.0,
                      env_extra=env)


WRAPPED_COMMENT = "// " + "x" * 100 + "\n"         # three or four rows at 40 columns

# Two comment lines of 34 and 28 characters: two rows at 40 columns, and
# joined (62 characters) still two rows, but one line of the file fewer.
JOIN_PROG = ("// " + "x" * 31 + "\n"
             "// " + "y" * 25 + "\n"
             "int main(void)\n"
             "{\n"
             "  int a = 1;\n"
             "  return a;\n"
             "}\n")
JOIN_BREAK_LINE = 6                                  # return a;


# @scenario SC-debug-07
def test_a_join_that_keeps_the_rows_moves_the_breakpoint_to_the_line_of_its_code(tmp_path):
    """Delete at the end of line 1 joins it with line 2; both still take two
    rows, so no row moves, yet "return a;" is line 5 of the file now and the
    debugger has to be told that line."""
    _need("gcc", "gdb")
    with _wrapped_session_of(tmp_path, JOIN_PROG, "p.c") as w:
        _go_to_line(w, JOIN_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _go_to_line(w, 1)
        w.key("\033[F", delay=0.3)           # End
        w.key(RAW_DELETE, delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _stops_on_text(w, "return a;", START_TIMEOUT_S), \
            "the stop should be on the breakpoint's code:\n%s" % _screen(w)


def _stops_on_text(w, text, timeout_s):
    """Wait for a stop, and say whether the marked row holds @text."""
    assert _wait_for(w, lambda: _mark_line(w) is not None, timeout_s), \
        "the program should stop on the breakpoint:\n%s" % _screen(w)
    return text in w.display()[w.row_of_source_line(_mark_line(w))]


# @scenario SC-debug-07
def test_a_jdb_breakpoint_below_a_wrapped_line_stops_on_its_own_line_of_the_file(tmp_path):
    """jdb is told "stop at P:line": the line of the file, with a long
    comment above the class shown in several rows."""
    _need("jdb", "javac")
    with _wrapped_session_of(tmp_path, WRAPPED_COMMENT + JAVA_PROG, "P.java") as w:
        _go_to_line(w, JAVA_BREAK_LINE + 1)
        w.key(CTRL_G, "b", delay=0.4)
        _run_switches_to_jdb(w)
        assert _stops_on_text(w, "int x = 3;", JDB_START_TIMEOUT_S), \
            "the stop should be on the breakpoint's line:\n%s" % _screen(w)


WRAPPED_RUST = WRAPPED_COMMENT + ("fn main() {\n"
                                  "    let n = 3;\n"
                                  "    println!(\"ready {}\", n);\n"
                                  "}\n")
WRAPPED_RUST_LINE = 3                                # let n = 3;


# @scenario SC-debug-07
@pytest.mark.parametrize("adapter", ["lldb-dap", "gdb-dap"])
def test_an_adapter_breakpoint_below_a_wrapped_line_stops_on_its_own_line_of_the_file(
        tmp_path, adapter):
    """A debug adapter is sent the line of the file in setBreakpoints."""
    case = DAP_CASES[adapter]
    _need(*case["need"])
    with _wrapped_session_of(tmp_path, WRAPPED_RUST, "main.rs", case["env"]) as w:
        _go_to_line(w, WRAPPED_RUST_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _stops_on_text(w, "let n = 3;", case["start_s"]), \
            "the stop should be on the breakpoint's line:\n%s" % _screen(w)


# @scenario SC-debug-03
def test_go_to_line_counts_the_lines_of_the_file_not_its_rows(tmp_path):
    """With a line wrapped over three rows above, Go to Line 4 is the file's
    line 4, "int a = 1;", and not the row the number would name."""
    with _wrapped_session(tmp_path) as w:
        _go_to_line(w, FILE_LINE_A)
        w.key("Q", delay=0.3)
        w.save()
        assert "Q  int a = 1;" in w.text(), \
            "Go to Line %d should land on the file's line %d:\n%s" \
            % (FILE_LINE_A, FILE_LINE_A, w.text())


# @scenario SC-debug-03
def test_the_frame_number_is_the_file_line_of_the_row(tmp_path):
    """The line:column in the window's frame counts the file's lines: with
    the first line over three rows, the closing brace is line 6, not the
    ninth row."""
    with _wrapped_session(tmp_path) as w:
        _move_down(w, ROWS_BEFORE_CLOSE)
        assert _wait_for(w, lambda: " %d:" % FILE_LINE_CLOSE in _screen(w),
                         STEP_TIMEOUT_S), \
            "the frame should read line %d:\n%s" % (FILE_LINE_CLOSE, _screen(w))


# @scenario SC-debug-03
def test_the_mark_of_a_stop_is_on_the_file_line_the_debugger_names(tmp_path):
    """gdb names lines of the file.  With a wrapped line above, the stop at
    the start of main marks the row of that line, not the row the line's
    number would name."""
    _need("gcc", "gdb")
    with _wrapped_session(tmp_path) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is not None, START_TIMEOUT_S), \
            _screen(w)
        marked = w.display()[w.row_of_source_line(_mark_line(w))]
        assert "int a = 1;" in marked, \
            "the stop should mark the row of the file's line %d:\n%s" \
            % (FILE_LINE_A, _screen(w))


KILLED_C_PROG = (
    "#include <signal.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  kill(getpid(), 9);\n"
    "  return 0;\n"
    "}\n"
)
KILLED_LINE = 5             # kill(getpid(), 9);
SIGNAL_WORD = "SIGKILL"


# @scenario SC-debug-18
def test_gdb_names_the_signal_that_killed_the_program(tmp_path):
    """A program a signal killed ends the session with a box that names the
    signal, as jdb's line does; "Program terminated" alone left the user to
    guess why.  Where gdb reports the kill as a stop first, he reads it
    there, on its line, and again at the end."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), KILLED_C_PROG, filename="p.c",
                    wait=1.5) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is not None, START_TIMEOUT_S), \
            "Run with no breakpoint should stop at main:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)           # run on: the program kills itself
        assert _wait_for(w, lambda: SIGNAL_WORD in _screen(w), START_TIMEOUT_S), \
            "the box should name the signal that killed the program:\n%s" \
            % _screen(w)
        stop_first = "received signal " + SIGNAL_WORD in _screen(w)
        w.key("\r", delay=0.5)
        if stop_first:
            assert _wait_for(w, lambda: _mark_line(w) == KILLED_LINE,
                             STEP_TIMEOUT_S), \
                "the kill is a stop here, on its line:\n%s" % _screen(w)
            w.key(CTRL_G, "r", delay=0.5)
            assert _wait_for(w, lambda: "terminated" in _screen(w)
                             and SIGNAL_WORD in _screen(w), START_TIMEOUT_S), \
                "the box should say what ended the program:\n%s" % _screen(w)
            w.key("\r", delay=0.5)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "the session should end with the program:\n%s" % _screen(w)


def _watches_on_top(w):
    """Bring the Watches window forward: the program's output may have
    opened Messages over it, whichever number each got."""
    for key in ("\0332", "\0333", "\0334"):
        if " Watches " in _screen(w):
            return
        w.key(key, delay=0.4)


def _pause_in_the_loop_twice(w, spec, start_s):
    """Pause marks a line of the loop and refreshes the watch; Continue and a
    second Pause mark the loop again with a newer value."""
    break_line, loop = spec
    _run_on_with_a_watch(w, break_line, start_s)
    w.key(*CTRL_G_I, delay=0.5)
    _assert_paused_in_loop(w, loop, "Ctrl-G I")
    _watches_on_top(w)
    assert _wait_for(w, lambda: _watch_value(w, "n") is not None,
                     STEP_TIMEOUT_S), \
        "the watch should show n after Pause:\n%s" % _screen(w)
    first = _watch_value(w, "n")
    _assert_debugger_takes_commands(w)
    _source_window_on_top(w)
    w.key(CTRL_G, "r", delay=0.5)
    _wait_for_the_pause_bar(w)
    w._drain(PAUSE_SETTLE_S)
    w.key(*CTRL_G_I, delay=0.5)
    _assert_paused_in_loop(w, loop, "the second Ctrl-G I")
    _watches_on_top(w)
    assert _wait_for(w, lambda: (_watch_value(w, "n") or 0) > first,
                     STEP_TIMEOUT_S), \
        "the watch should read more than %d after the second Pause (%s):\n%s" \
        % (first, _watch_value(w, "n"), _screen(w))


def _pause_in_the_loop_twice_then_quit(w, spec, start_s):
    """The two Pauses of _pause_in_the_loop_twice; Quit then leaves no
    process of the session behind."""
    _pause_in_the_loop_twice(w, spec, start_s)
    tree = procinfo.descendants(w.proc.pid)
    assert tree, "the debugger and the program should be running"
    w.menu(ALT.DEBUG, "q", delay=0.5)
    assert _wait_for(w, lambda: procinfo.all_ended(tree), STEP_TIMEOUT_S), \
        "no process of the session should be left after Quit (alive: %s):\n%s" \
        % ([p for p in tree if not procinfo.all_ended([p])], _screen(w))


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_jdb(tmp_path):
    """Ctrl-G I while the Java loop runs suspends the VM and marks the loop
    in P.java, with the watch refreshed; Continue resumes it and a second
    Pause marks the loop again."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_PAUSE_PROG, filename="P.java",
                    wait=1.5) as w:
        _pause_in_the_loop_twice_then_quit(w, JDB_PAUSE_LINES,
                                           JDB_START_TIMEOUT_S)


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_dlv(tmp_path):
    """The same under dlv, which may stop inside Go's runtime: the mark is
    the first line of main.go, and the row says Paused, not the stop's
    reason."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GO_PAUSE_PROG, filename="main.go",
                    wait=2.0) as w:
        _pause_in_the_loop_twice_then_quit(w, GO_PAUSE_LINES, GOTO_TIMEOUT_S)


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_lldb_dap(tmp_path):
    """The same under lldb-dap, which reports the pause as a SIGSTOP
    exception: the row says Paused all the same."""
    _need("rustc", "lldb-dap")
    with WpeSession(str(tmp_path), RUST_PAUSE_PROG, filename="main.rs",
                    wait=2.0, env_extra={"XWPE_DAP_ADAPTER": "lldb"}) as w:
        _pause_in_the_loop_twice_then_quit(w, RUST_PAUSE_LINES,
                                           RUST_START_TIMEOUT_S)
        assert "SIGSTOP" not in _screen(w), \
            "the adapter's word for the stop is not shown:\n%s" % _screen(w)


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_gdb_dap(tmp_path):
    """The same under gdb's adapter."""
    _need("rustc", "gdb")
    with WpeSession(str(tmp_path), RUST_PAUSE_PROG, filename="main.rs",
                    wait=2.0, env_extra={"XWPE_DAP_ADAPTER": "gdb"}) as w:
        _pause_in_the_loop_twice_then_quit(w, RUST_PAUSE_LINES,
                                           RUST_START_TIMEOUT_S)


# @scenario SC-debug-45
def test_pause_marks_where_the_program_is_under_scala(tmp_path):
    """The same under the Scala adapter."""
    _need("scala-cli")
    workdir = str(tmp_path)
    try:
        with WpeSession(workdir, SCALA_PAUSE_PROG, filename="p.scala",
                        wait=2.0) as w:
            _pause_in_the_loop_twice(w, SCALA_PAUSE_LINES,
                                     SCALA_START_TIMEOUT_S)
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


def _kill_jvm_programs_in(workdir):
    """End what runs in the session's folder, so a failed row leaves no
    program under the shared build server.  The program of a Debug session is
    the JVM the editor named; a Run is scala-cli's own JVM, which that name
    does not find, so every process of the folder, which the row alone owns,
    is ended."""
    for pid in procinfo.processes_in_folder(workdir):
        os.kill(pid, signal.SIGKILL)


def _quit_ends_the_scala_program(w, workdir):
    """Quit ends the program the build server runs for this session.  The
    program is Bloop's child, not the editor's, and Bloop itself is shared:
    it may be the editor's descendant (this session's launcher started it)
    and rightly outlives Quit, so the program is counted, not the editor's
    tree."""
    jvm = w.server_program()
    assert jvm is not None, \
        "the editor wrote no JDK line to its trace:\n%s" % w.process_report()
    programs = procinfo.processes_running(jvm, workdir)
    assert len(programs) == 1, \
        "one program JVM should run in %s (found %s)" % (workdir, programs)
    server = procinfo.parent_of(programs[0])
    w.menu(ALT.DEBUG, "q", delay=0.5)
    assert _wait_for(
        w, lambda: not procinfo.children_running(server, jvm, workdir),
        STEP_TIMEOUT_S), \
        "the program (pid %d) should end on Quit:\n%s" \
        % (programs[0], _screen(w))


GDB_SEGV_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int *p = 0;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  *p = 1;\n"
    "  return 0;\n"
    "}\n"
)
GDB_SEGV_BREAK_LINE = 5           # printf("READY\n")

GDB_LIBC_SEGV_PROG = (
    "#include <string.h>\n"
    "#include <stdio.h>\n"
    "int main(int argc, char **argv)\n"
    "{\n"
    "  char *p = argc > 5 ? argv[0] : 0;\n"
    "  printf(\"x\\n\");\n"
    "  return (int)strlen(p);\n"
    "}\n"
)
GDB_LIBC_SEGV_CALL_LINE = 7       # strlen(p), the crash is inside libc


# @scenario SC-debug-46
def test_a_crash_in_library_code_marks_the_users_own_line(tmp_path):
    """The program dies of SIGSEGV inside strlen, which has no source: once
    the box is dismissed the mark is on the user's line that made the call,
    the innermost frame with source."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_LIBC_SEGV_PROG, filename="p.c",
                    wait=1.5) as w:
        w.key(CTRL_G, "r", delay=1.0)          # the start's stop at main
        assert _wait_for(w, lambda: _mark_line(w) is not None,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.5)          # on to the crash
        assert _wait_for(w, lambda: "SIGSEGV" in _screen(w),
                         START_TIMEOUT_S), \
            "the signal's box should appear:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_LIBC_SEGV_CALL_LINE,
                         STEP_TIMEOUT_S), \
            "the mark should be on line %d, the call (mark on %s):\n%s" \
            % (GDB_LIBC_SEGV_CALL_LINE, _mark_line(w), _screen(w))


NOTICE_QUIET_LINE = "a second of silence is over"      # the editor's line when a box has had its second

# @scenario SC-debug-46
def test_a_signal_box_leaves_the_bottom_row_as_it_was(tmp_path):
    """A program that dies of a signal shows its box; while the box is up the
    bottom row is not redrawn with the stepping keys, as it was not before
    the bar followed the run (the row changes once the box is gone)."""
    _need("gcc", "gdb")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), GDB_SEGV_PROG, filename="p.c",
                    wait=1.5, env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        _go_to_line(w, GDB_SEGV_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_SEGV_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: "SIGSEGV" in _screen(w),
                         START_TIMEOUT_S), \
            "the signal's box should appear:\n%s" % _screen(w)
        under = _bottom_bar(w)
        assert "F8 Step" not in under, \
            "under the box the row must not name the stepping keys:\n%r" % under
        assert under.strip(), "under the box the row is never empty"
        # A box the editor raised at the turn takes its Enter only after its second: wait for the editor's line.
        assert wait_trace(w, trace, NOTICE_QUIET_LINE, START_TIMEOUT_S), ui_trace_tail(trace)
        assert _bottom_bar(w) == under, \
            "the row changed while the box waited:\n%r\n%r" % (under, _bottom_bar(w))
        w.key("\r", delay=1.0)
        assert _wait_for(w, lambda: "F8 Step" in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "once the box is gone the stepping bar is back:\n%s" % _screen(w)


# @scenario SC-debug-46
def test_the_running_bar_names_pause_and_its_click_pauses(tmp_path):
    """While the program runs the source window's bottom row names Pause and
    not the stepping keys; a click on "^Brk Pause" pauses the program (a
    terminal that never sends Ctrl-Break can still pause), and at the stop the
    stepping bar is back."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=1.5) as w:
        _stop_then_run_on(w, GDB_SLEEP_BREAK_LINE, START_TIMEOUT_S)
        # The program's output made Messages the window the user types in,
        # so the bar of the window on top is the one that must name Pause.
        bar = _bottom_bar(w)
        assert "^Brk Pause" in bar, \
            "while it runs the bar should name Pause:\n%r\n%s" \
            % (bar, _screen(w))
        for refused in ("F8 Step", "F4 Go to cursor", "^F8 Breakpoint",
                        "^F7 Watch"):
            assert refused not in bar, \
                "%r is refused while it runs, so the bar must not offer " \
                "it:\n%r" % (refused, bar)
        _click_bottom_bar(w, "^Brk Pause")
        _assert_paused_at(w, GDB_SLEEP_LINE, "a click on ^Brk Pause")
        _source_window_on_top(w)
        assert "F4 Go to cursor" in _bottom_bar(w), \
            "at the stop the stepping bar should be back:\n%s" % _screen(w)


# @scenario SC-debug-45
def test_pause_at_a_stop_or_without_a_session_only_says_so(tmp_path):
    """With no session, Pause says "No debug session", the line every
    debugger command says without one; at a stop it names the reason on the
    status row.  Either way the debugger is sent nothing: the mark stays,
    and F8 steps on."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: NO_DEBUG_SESSION_LINE in _bottom_row(w),
                         STEP_TIMEOUT_S), \
            "with no session Pause should say so:\n%s" % _screen(w)
        assert not _children(w, "gdb"), "Pause must not start a debugger"
        _start_c_session(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: "stopped" in _bottom_row(w),
                         STEP_TIMEOUT_S), \
            "at a stop Pause should say so:\n%s" % _screen(w)
        assert _mark_line(w) == C_BREAK_LINE, \
            "the mark must stay on line %d:\n%s" % (C_BREAK_LINE, _screen(w))
        assert _step(w, F8, C_NEXT_LINE), \
            "F8 should still step on from the stop:\n%s" % _screen(w)


NO_DEBUG_SESSION_LINE = "No debug session"       # edit.h, E_SAY_NO_DEBUG_SESSION
CTRL_F2_KEY = "\x1b[1;5Q"                         # Quit, from the keyboard


# @scenario SC-debug-45
def test_quit_from_its_key_with_no_session_says_the_same_line(tmp_path):
    """Ctrl-F2 reaches the same entry as Debug > Quit and Ctrl-G Q: with no
    session the status row says "No debug session"."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        w.key(CTRL_F2_KEY, delay=0.5)
        assert _wait_for(w, lambda: NO_DEBUG_SESSION_LINE in _bottom_row(w),
                         STEP_TIMEOUT_S), \
            "with no session Quit should say so:\n%s" % _screen(w)
        assert not _children(w, "gdb"), "Quit must not start a debugger"


# What Pause says while the session is on its way (we_debug.c, E_D_PAUSE_AT_START_LINE).
PAUSE_AT_START_LINE = "Pause asked: the program stops as soon as it starts"
HELD_COMPILER = '#!/bin/sh\nread _ < "%s"\nexec "%s" "$@"\n'


# @scenario SC-debug-45
def test_pause_while_the_program_compiles_is_kept_for_its_start(tmp_path):
    """A Rust session compiles first, in the background.  Until the compiler
    ends there is no program to pause: the status row says that the Pause is
    kept, and the program stops on the first line of its main."""
    _need("rustc", "gdb")
    release = tmp_path / "release"
    os.mkfifo(str(release))
    stub_dir = tmp_path / "stub"
    stub_dir.mkdir()
    stub = stub_dir / "rustc"
    stub.write_text(HELD_COMPILER % (release, shutil.which("rustc")))
    stub.chmod(0o755)
    env = {"PATH": "%s:%s" % (stub_dir, os.environ["PATH"])}
    with WpeSession(str(tmp_path), 'fn main() {\n    println!("x");\n}\n',
                    filename="main.rs", wait=1.5, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: "Compiling for debug" in _screen(w),
                         STEP_TIMEOUT_S), \
            "the session should be compiling:\n%s" % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSE_AT_START_LINE in _bottom_row(w),
                         STEP_TIMEOUT_S), \
            "Pause while compiling should say that it is kept:\n%s" % _screen(w)
        with open(str(release), "w") as fh:     # let the compiler end
            fh.write("go\n")
        assert _wait_for(w, lambda: "Paused" in _bottom_row(w) and _mark_line(w) in (1, 2),
                         START_TIMEOUT_S), \
            "the program should stand at its start:\n%s" % _screen(w)


# Prints which of SIGINT and SIGPIPE it has blocked and which it ignores, then
# sleeps.  A program started from a shell has neither.  It asks by calls every
# system has, not by /proc, which macOS and the BSDs lack.
SIGMASK_C_PROG = (
    "#include <signal.h>\n"
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include <string.h>\n"
    "#include <unistd.h>\n"
    "static int ignored(int number)\n"
    "{\n"
    "  struct sigaction now;\n"
    "  return sigaction(number, NULL, &now) != 0 || now.sa_handler == SIG_IGN;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  sigset_t set;\n"
    "  sigfillset(&set);\n"
    "  sigprocmask(SIG_BLOCK, NULL, &set);\n"
    "  printf(\"SIGINT_BLOCKED=%d SIGPIPE_BLOCKED=%d\\n\",\n"
    "         sigismember(&set, SIGINT), sigismember(&set, SIGPIPE));\n"
    "  printf(\"SIGINT_IGNORED=%d\\n\", ignored(SIGINT));\n"
    "  printf(\"SIGPIPE_IGNORED=%d\\n\", ignored(SIGPIPE));\n"
    "  fflush(stdout);\n"
    + program_gate.STAY_MARKER + "\n"
    "  return 0;\n"
    "}\n"
)


# @scenario SC-debug-45
def test_the_program_under_gdb_does_not_inherit_ignored_signals(tmp_path):
    """The editor ignores SIGINT and SIGPIPE; the program under gdb must not
    inherit that, nor have either blocked, or Pause's SIGINT cannot reach it
    and a program relying on SIGPIPE behaves differently than outside the
    editor."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _gated_program(gate, SIGMASK_C_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        w.key(CTRL_G, "r", delay=1.0)          # to the start of main
        assert _wait_for(w, lambda: _mark_line(w) is not None,
                         START_TIMEOUT_S), \
            "the session should stop at main:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)          # run on
        assert _wait_for(w, lambda: _messages_hold(w, "SIGPIPE_IGNORED="),
                         START_TIMEOUT_S), \
            "the program should print its signal mask:\n%s" % _screen(w)
        # with the program's text: we_debug.c e_d_program_wrote
        assert _messages_hold(w, "SIGINT_BLOCKED=0 SIGPIPE_BLOCKED=0"), \
            "the program must not start with SIGINT or SIGPIPE blocked:\n%s" \
            % _screen(w)
        # with the program's text: we_debug.c e_d_program_wrote
        assert _messages_hold(w, "SIGINT_IGNORED=0"), \
            "the program must not inherit an ignored SIGINT:\n%s" \
            % _screen(w)
        # with the program's text: we_debug.c e_d_program_wrote
        assert _messages_hold(w, "SIGPIPE_IGNORED=0"), \
            "the program must not inherit an ignored SIGPIPE:\n%s" \
            % _screen(w)


# The script runs sigstate (the program that names the signals it ignores)
# and writes whether SIGINT is one: Python gives its children SIGPIPE back,
# but a SIGINT the script was started with as ignored stays ignored in them.
# {sigstate} is the program's path.
PY_SIGMASK_PROG = (
    "import subprocess\n"
    "out = subprocess.run([{sigstate!r}], capture_output=True, text=True).stdout\n"
    "ignored = out[out.index('IGNORED:'):].splitlines()[0].split()\n"
    "open('sigmask.txt', 'w').write('SIGINT_IGNORED=%d' % int('INT' in ignored))\n"
    "x = 1\n"
)
PY_SIGMASK_RUN_LINE = 2           # the line that runs the shell
PY_SIGMASK_PRINT_LINE = 4         # the line that writes the mask


# @scenario SC-debug-45
def test_the_script_under_pdb_does_not_inherit_ignored_sigint(tmp_path):
    """The script's children start with SIGINT as the shell would give it:
    not ignored."""
    _need("python3")
    # Named from the folder the script runs in: a long path would wrap the
    # line, and the row looks for the mark on the lines of the screen.
    sigstate = "./" + os.path.basename(procinfo.sigstate_program(tmp_path))
    script = PY_SIGMASK_PROG.format(sigstate=sigstate)
    with WpeSession(str(tmp_path), script, filename="p.py",
                    wait=1.5) as w:
        _go_to_line(w, PY_SIGMASK_RUN_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == PY_SIGMASK_RUN_LINE,
                         START_TIMEOUT_S), \
            "pdb should stop on line %d:\n%s\n%s" \
            % (PY_SIGMASK_RUN_LINE, _screen(w), w.process_report())
        # Stepped, not continued: pdb takes SIGINT itself while it continues.
        assert _step(w, F8, PY_SIGMASK_PRINT_LINE - 1), \
            "F8 over the shell should mark line %d:\n%s" \
            % (PY_SIGMASK_PRINT_LINE - 1, _screen(w))
        assert _step(w, F8, PY_SIGMASK_PRINT_LINE), \
            "F8 should mark line %d:\n%s" \
            % (PY_SIGMASK_PRINT_LINE, _screen(w))
        w.key(F8, delay=0.5)
        mask_file = tmp_path / "sigmask.txt"
        assert _wait_for(w, mask_file.exists, STEP_TIMEOUT_S), \
            "the script should write its children's mask:\n%s" % _screen(w)
        assert mask_file.read_text() == "SIGINT_IGNORED=0", \
            "the script must not inherit an ignored SIGINT (%s):\n%s" \
            % (mask_file.read_text(), _screen(w))


# The programs under a debug adapter ask the system whether SIGINT is ignored,
# write it to a file, and then wait at a stay line the row never opens
# (tests/program_gate.py), so they are alive at the line the row breaks on.
# They ask by a call every system has, not by /proc, which macOS and the BSDs
# lack.  signal() answers what stood before, and 1 is SIG_IGN.  Go and Rust
# leave SIGINT alone unless it was ignored when they started.  SIGPIPE is not
# asked: Go's runtime takes it over and Rust's ignores it, whatever they were
# started with, and both give their children the default.  The Go program
# imports what the gate's own line uses ("fmt", "os" and "time"); Rust's line
# needs no import.
GO_SIGMASK_PROG = (
    "package main\n\n"
    "import (\"fmt\"; \"os\"; \"os/signal\"; \"syscall\"; \"time\")\n\n"
    "func ignored(s os.Signal) int {\n"
    "\tif signal.Ignored(s) {\n"
    "\t\treturn 1\n"
    "\t}\n"
    "\treturn 0\n"
    "}\n\n"
    "func main() {\n"
    "\ttext := fmt.Sprint(\"SIGINT_IGNORED=\", ignored(syscall.SIGINT))\n"
    "\tos.WriteFile(%(path)s, []byte(text), 0644)\n"
    "\t" + program_gate.STAY_MARKER + "\n"
    "}\n"
)
RUST_SIGMASK_PROG = (
    "extern \"C\" { fn signal(number: i32, action: usize) -> usize; }\n"
    "fn main() {\n"
    "    let before = unsafe { signal(2, 0) };\n"
    "    let text = format!(\"SIGINT_IGNORED={}\", (before == 1) as i32);\n"
    "    std::fs::write(%(path)s, text).unwrap();\n"
    "    " + program_gate.STAY_MARKER + "\n"
    "}\n"
)
SIGMASK_ADAPTER_PROGS = {"go": GO_SIGMASK_PROG, "rust": RUST_SIGMASK_PROG}


# @scenario SC-debug-45
@pytest.mark.parametrize("adapter", DAP_ADAPTERS)
def test_the_program_under_an_adapter_does_not_inherit_ignored_signals(
        tmp_path, adapter):
    """The adapter and the program it starts get the signals a shell gives
    them: SIGINT is not ignored, or Pause's interrupt could not reach the
    program.  SIGPIPE cannot be read from a Go or Rust program (see above);
    the gdb row asks it of a C program, and every debugger is started by the
    same code of the editor."""
    case = DAP_CASES[adapter]
    _need(*case["need"])
    if case["lang"] == "go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    mask_file = tmp_path / "sigmask.txt"
    text = SIGMASK_ADAPTER_PROGS[case["lang"]] % {"path": '"%s"' % mask_file}
    # The line the row breaks on is the stay line: found in the program as
    # written, before the gate fills its own text into it.
    stay_line = [i + 1 for i, row in enumerate(text.splitlines())
                 if program_gate.STAY_MARKER in row][0]
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _gated_program(gate, text, case["lang"]),
                    filename=case["file"], wait=2.0,
                    env_extra=case["env"] or None) as w:
        _go_to_line(w, stay_line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == stay_line,
                         case["start_s"]), \
            "the adapter should stop on line %d:\n%s" % (stay_line, _screen(w))
        got = mask_file.read_text()
        assert "SIGINT_IGNORED=0" in got, \
            "the program must not inherit an ignored SIGINT (%s)" % got


# ---- Ctrl-C typed in the terminal editor during a debug session ------------
#
# The terminal sends SIGINT for Ctrl-C to the processes of its foreground
# group.  The editor ignores it; the debugger and its program no longer do
# (they get the signals a shell gives them, so Pause can reach them), so they
# must not be in that group: a Ctrl-C typed by habit must leave the session
# as it was.

CTRL_C = "\x03"                   # the terminal's interrupt character
CTRL_C_SETTLE_S = 1.5             # the signal, had it been sent, has landed
STDIO_ADAPTERS = ["lldb-dap", "gdb-dap"]
PY_PRINT_LINE = 6                 # print('OUTMARK', y), after PY_NEXT_LINE


# @scenario SC-debug-45
def test_ctrl_c_at_a_gdb_stop_leaves_the_session_working(tmp_path):
    """Ctrl-C at a breakpoint under gdb does nothing: F8 then marks the
    next line, the program has not ended."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        w.key(CTRL_C, delay=0.3)
        w._drain(CTRL_C_SETTLE_S)
        assert _step(w, F8, C_NEXT_LINE), \
            "F8 after Ctrl-C should mark line %d (mark on %s):\n%s" \
            % (C_NEXT_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-45
def test_ctrl_c_at_a_pdb_stop_leaves_the_session_working(tmp_path):
    """Ctrl-C at a breakpoint under pdb does nothing: F8 then marks the
    next line instead of leaving the session hung."""
    _need("python3")
    with WpeSession(str(tmp_path), PY_PROG, filename="p.py", wait=1.5) as w:
        _start_py_session(w)
        assert _wait_for(w, lambda: _mark_line(w) == PY_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "pdb should stop on line %d:\n%s" % (PY_BREAK_LINE, _screen(w))
        w.key(CTRL_C, delay=0.3)
        w._drain(CTRL_C_SETTLE_S)
        assert _step(w, F8, PY_NEXT_LINE), \
            "F8 after Ctrl-C should mark line %d (mark on %s):\n%s" \
            % (PY_NEXT_LINE, _mark_line(w), _screen(w))
        assert _step(w, F8, PY_PRINT_LINE), \
            "the next F8 should mark line %d (mark on %s):\n%s" \
            % (PY_PRINT_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-45
@pytest.mark.parametrize("adapter", STDIO_ADAPTERS)
def test_ctrl_c_while_a_stdio_adapter_runs_leaves_the_session_working(
        tmp_path, adapter):
    """Ctrl-C while the program runs under an adapter on the editor's pipes
    does nothing: the adapter is still there and the breakpoint ahead is
    marked when the program reaches it."""
    run = DapRun(tmp_path, adapter, how="hold")
    try:
        with run.session as w:
            _run_on_towards_done(run, w)
            _says_the_program_is_running(w)
            w.key(CTRL_C, delay=0.3)
            w._drain(CTRL_C_SETTLE_S)
            assert _children(w, run.case["child"]), \
                "Ctrl-C should leave the adapter running:\n%s" % _screen(w)
            run.gate.open(1)
            assert _wait_for(w, lambda: _mark_line(w) == run.done,
                             DAP_FAR_RUN_S), \
                "the stop on line %d should be marked (mark on %s):\n%s" \
                % (run.done, _mark_line(w), _screen(w))
    finally:
        _kill_program_if_left(run)


# @scenario SC-debug-17
@pytest.mark.parametrize("transport", sorted(SILENT_ADAPTERS))
def test_ctrl_c_while_an_adapter_starts_leaves_it_running(tmp_path,
                                                          transport):
    """Ctrl-C while the editor waits for an adapter that has not answered
    yet leaves the adapter running and the waiting line in place; lldb-dap
    and gdb catch the signal themselves, an adapter that does not would
    otherwise die of it."""
    adapter = SILENT_ADAPTERS[transport]["adapter"]
    with _dap_session(tmp_path, transport, LONG_START_TIMEOUT_S) as w:
        pid = _start_silent_adapter(w, transport)
        w.key(CTRL_C, delay=0.3)
        w._drain(CTRL_C_SETTLE_S)
        assert not _process_gone(pid), \
            "Ctrl-C should leave the adapter (pid %d) running:\n%s" \
            % (pid, _screen(w))
        assert "starting %s" % adapter in _screen(w), \
            "the start should still be waiting:\n%s" % _screen(w)
        w.key(ESC, delay=0.5)
        assert _wait_for(w, lambda: _process_gone(pid), STEP_TIMEOUT_S), \
            "Esc should end the silent adapter (pid %d)" % pid


# ---- breakpoints set while the program runs, and what the debugger said ----
#
# A breakpoint the user sets or removes while the program runs is kept by the
# editor and told to the debugger at the next stop.  Until the debugger has
# confirmed it, the line is drawn as the outline of the red bar: the bar's red
# as the text colour, on the editor's own background.

BRK_STATE_SETTLE_S = 6            # the stop's sync and repaint have run
HOLLOW_WAIT_S = 6

# One case per backend: the program (it keeps running until Pause), the line
# of its first breakpoint, a line past the wait that the user marks while it
# runs, and "lang", the gate's name of the program's language.
BRK_RUN_CASES = {
    "gdb": {"file": "p.c", "prog": GDB_SLEEP_PROG, "lang": "c",
            "break": 5, "tail": 8,
            "need": ("gcc", "gdb"), "start_s": START_TIMEOUT_S, "env": {},
            "child": "gdb", "wait": 1.5, "gomod": False},
    "pdb": {"file": "p.py", "prog": STAYING_PROGS["pdb"]["prog"],
            "lang": "py", "break": 2, "tail": 4, "need": ("python3",),
            "start_s": START_TIMEOUT_S, "env": {}, "child": "python3",
            "wait": 1.5, "gomod": False},
    "a68g": {"file": "p.a68", "prog": A68_PAUSE_PROG, "lang": "a68",
             "break": 2, "tail": 4,
             "need": ("a68g",), "start_s": START_TIMEOUT_S, "env": {},
             "child": "a68g", "wait": 2.0, "gomod": False},
    "jdb": {"file": "P.java", "prog": STAYING_PROGS["jdb"]["prog"],
            "lang": "java", "break": 3, "tail": 5, "need": ("jdb", "javac"),
            "start_s": JDB_START_TIMEOUT_S, "env": {}, "child": "jdb",
            "wait": 1.5, "gomod": False},
    "dlv": {"file": "main.go", "prog": STAYING_PROGS["dlv"]["prog"],
            "lang": "go", "break": 10, "tail": 12, "need": ("dlv", "go"),
            "start_s": GOTO_TIMEOUT_S, "env": {}, "child": "dlv",
            "wait": 2.0, "gomod": True},
    "lldb-dap": {"file": "main.rs", "prog": STAYING_PROGS["lldb-dap"]["prog"],
                 "lang": "rust", "break": 2, "tail": 4,
                 "need": ("rustc", "lldb-dap"),
                 "start_s": RUST_START_TIMEOUT_S,
                 "env": {"XWPE_DAP_ADAPTER": "lldb"}, "child": "lldb-dap",
                 "wait": 2.0, "gomod": False},
    "gdb-dap": {"file": "main.rs", "prog": STAYING_PROGS["gdb-dap"]["prog"],
                "lang": "rust", "break": 2, "tail": 4,
                "need": ("rustc", "gdb"),
                "start_s": RUST_START_TIMEOUT_S,
                "env": {"XWPE_DAP_ADAPTER": "gdb"}, "child": "gdb",
                "wait": 2.0, "gomod": False},
}


def _run_into_the_program(w, break_line, start_s):
    """A breakpoint on @break_line, Ctrl-G R to the stop, Ctrl-G R to run on;
    return once the program runs (the bar names Pause) and has settled."""
    _go_to_line(w, break_line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == break_line, start_s), \
        "the session should stop on line %d (mark on %s):\n%s" \
        % (break_line, _mark_line(w), _screen(w))
    w.key(CTRL_G, "r", delay=0.5)
    _wait_for_the_pause_bar(w)
    w._drain(PAUSE_SETTLE_S)


def _unconfirmed_lines(w, fg=UNCONFIRMED_BREAKPOINT_FG):
    return w.unconfirmed_breakpoint_lines(fg=fg)


def _assert_hollow(w, line, what, fg=UNCONFIRMED_BREAKPOINT_FG):
    """@line is drawn as an unconfirmed breakpoint, not as the solid bar."""
    assert _wait_for(w, lambda: line in _unconfirmed_lines(w, fg),
                     HOLLOW_WAIT_S), \
        "%s: line %d should be drawn hollow (hollow %s, solid %s):\n%s" \
        % (what, line, _unconfirmed_lines(w, fg), _breakpoint_lines(w),
           _screen(w))
    assert line not in _breakpoint_lines(w), \
        "%s: line %d must not be the solid bar too:\n%s" \
        % (what, line, _screen(w))


def _assert_solid(w, line, what):
    """@line is drawn as the solid breakpoint bar, not hollow."""
    assert _wait_for(w, lambda: line in _breakpoint_lines(w), HOLLOW_WAIT_S), \
        "%s: line %d should be drawn solid (hollow %s, solid %s):\n%s" \
        % (what, line, _unconfirmed_lines(w), _breakpoint_lines(w),
           _screen(w))
    assert line not in _unconfirmed_lines(w), \
        "%s: line %d must not be hollow too:\n%s" % (what, line, _screen(w))


def _quit_and_see_the_session_gone(w):
    """Debug > Quit leaves none of the session's processes behind."""
    tree = procinfo.descendants(w.proc.pid)
    w.menu(ALT.DEBUG, "q", delay=0.5)
    assert _wait_for(w, lambda: procinfo.all_ended(tree), STEP_TIMEOUT_S), \
        "no process of the session should be left after Quit:\n%s" \
        % _screen(w)


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger", sorted(BRK_RUN_CASES))
def test_a_breakpoint_set_while_running_turns_solid_while_it_runs(
        tmp_path, debugger):
    """A breakpoint set while the program runs is not refused: the debugger
    is told at once and the line turns into the solid bar while the program
    still runs; after a stop (Pause here) it is still the solid bar."""
    case = BRK_RUN_CASES[debugger]
    _need(*case["need"])
    if case["gomod"]:
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    gate = program_gate.ProgramGate(tmp_path)
    prog = _gated_program(gate, case["prog"], case["lang"])
    with WpeSession(str(tmp_path), prog, filename=case["file"],
                    wait=case["wait"], env_extra=case["env"] or None) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _assert_solid(w, case["break"], "the breakpoint set at the start")
        _go_to_line(w, case["tail"])
        w.key(CTRL_G, "b", delay=0.6)
        assert RUNNING_REFUSAL not in _screen(w), \
            "a breakpoint is no debugger command to refuse:\n%s" % _screen(w)
        _assert_solid(w, case["tail"], "while the program runs")
        assert "^Brk Pause" in _bottom_bar(w), \
            "the program should still run:\n%s" % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the program:\n%s" % _screen(w)
        _assert_solid(w, case["tail"], "after the stop")
        _quit_and_see_the_session_gone(w)


# A loop that passes its breakpoint line once each time the row opens its
# gate (tests/program_gate.py), so a line unmarked just after a stop there is
# reached again only if the debugger still has the breakpoint.
GDB_HOT_LOOP_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int n = 0;\n"
    "  for (;;) {\n"
    + program_gate.MARKER + "\n"
    "    n++;\n"
    "    printf(\"N %d\\n\", n);\n"
    "    fflush(stdout);\n"
    "  }\n"
    "}\n"
)
GDB_HOT_LOOP_BREAK_LINE = 8       # n++, right after the gate
GDB_LOOP_PASSES = 2               # loop passes watched for a wrong stop
GDB_HOT_LOOP_QUIET_S = 3          # a quiet window after each pass


def _never_marked_at(w, line, seconds):
    """True when the current-line mark stays off @line for @seconds."""
    return not wait_until(w, lambda: _mark_line(w) == line, seconds,
                          what="the mark to land on line %d" % line,
                          turn_s=POLL_S)


# @scenario SC-debug-07
def test_a_breakpoint_removed_while_running_is_gone_at_the_next_stop(tmp_path):
    """A line unmarked while the program runs goes from the margin at once
    and from the debugger at the next stop: the loop then passes the line
    again and again without stopping there."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    gate.open(1)                         # the first pass reaches the stop
    with WpeSession(str(tmp_path), gate.fill(GDB_HOT_LOOP_PROG, "c"),
                    filename="p.c", wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, GDB_HOT_LOOP_BREAK_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)    # into the gate; the cursor stays
        assert gate.arrived(w, 2), \
            "the program should be held at its second pass:\n%s" % _screen(w)
        w.key(CTRL_G, "b", delay=0.6)    # on the breakpoint's line
        assert RUNNING_REFUSAL not in _screen(w), \
            "removing a breakpoint is no debugger command to refuse:\n%s" \
            % _screen(w)
        assert GDB_HOT_LOOP_BREAK_LINE not in \
            _breakpoint_lines(w) + _unconfirmed_lines(w), \
            "the line should be unmarked at once:\n%s" % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the program:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)    # run on from the pause
        for turn in range(GDB_LOOP_PASSES):
            gate.open(turn + 2)          # the loop passes the line again
            assert gate.passed(w, turn + 2), \
                "the program should pass its gate %d:\n%s" \
                % (turn + 2, _screen(w))
            assert _never_marked_at(w, GDB_HOT_LOOP_BREAK_LINE,
                                    GDB_HOT_LOOP_QUIET_S), \
                "the program must not stop on the removed line %d:\n%s" \
                % (GDB_HOT_LOOP_BREAK_LINE, _screen(w))
        _quit_and_see_the_session_gone(w)


NOT_IN_THE_PROGRAM_C = "/* a file the program does not contain */\nint q;\n"
NOT_IN_THE_PROGRAM_JAVA = "public class Q {\n    int q = 1;\n}\n"
# A line with only a comment has no unit: a68g sets no breakpoint on it.  (A
# blank line has none either, but draws nothing a hollow mark could show.)
A68_NO_UNIT_TEXT = "# only a comment #"
A68_BLANK_PROG = ("print ((\"hi\", new line));\n" + A68_NO_UNIT_TEXT +
                  "\nINT x := 3;\nprint ((x, new line))\n")
A68_NO_UNIT_LINE = 2
A68_BLANK_STOP_LINE = 3


def _open_a_second_file(w, name):
    """F3, the file's name, Enter: the file is open on top."""
    w.key(F3, delay=0.5)
    w.key(name, delay=0.6)
    w.key("\r", delay=1.2)


def _stop_on_a_breakpoint_at(w, line, start_s):
    """A breakpoint on @line, Ctrl-G R, and wait for the stop there."""
    _go_to_line(w, line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == line, start_s), \
        "the session should stop on line %d (mark on %s):\n%s" \
        % (line, _mark_line(w), _screen(w))


def _hollow_texts(w):
    """The text of each source row drawn as an unconfirmed breakpoint.  A
    second file opens in a window of its own, so the rows, not the line
    numbers of the first window, say which line it is."""
    rows = w.display(drain=0)
    return [rows[w.row_of_source_line(line)] for line in _unconfirmed_lines(w)]


def _assert_says_why_it_is_hollow(w, text, words):
    """The row holding @text is hollow and the status row holds the
    debugger's @words."""
    assert _wait_for(w, lambda: any(text in t for t in _hollow_texts(w)),
                     HOLLOW_WAIT_S), \
        "the row with %r should be drawn hollow (hollow rows %s):\n%s" \
        % (text, _hollow_texts(w), _screen(w))
    assert _wait_for(w, lambda: words in _bottom_row(w), HOLLOW_WAIT_S), \
        "the status row should say %r:\n%s" % (words, _screen(w))


# @scenario SC-debug-07
def test_a_refused_breakpoint_stays_hollow_and_says_why(tmp_path):
    """gdb knows no source file q.c: the breakpoint the user sets there is
    refused, the line stays drawn hollow, and the status row gives gdb's
    words, not a box."""
    _need("gcc", "gdb")
    (tmp_path / "q.c").write_text(NOT_IN_THE_PROGRAM_C)
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, GDB_SLEEP_BREAK_LINE, START_TIMEOUT_S)
        _open_a_second_file(w, "q.c")
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=1.0)
        _assert_says_why_it_is_hollow(w, "int q;", "No source file named q.c")
        assert "not set" in _bottom_row(w), \
            "the row should say the breakpoint is not set:\n%s" % _screen(w)


# @scenario SC-debug-07
def test_a_refused_breakpoint_stays_hollow_and_says_why_under_a68g(tmp_path):
    """a68g sets no breakpoint on a line with no unit (a blank line): the
    line stays hollow and the status row gives a68g's own words."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68_BLANK_PROG, filename="p.a68",
                    wait=2.0) as w:
        _stop_on_a_breakpoint_at(w, A68_BLANK_STOP_LINE, START_TIMEOUT_S)
        _go_to_line(w, A68_NO_UNIT_LINE)
        w.key(CTRL_G, "b", delay=1.0)
        _assert_says_why_it_is_hollow(w, A68_NO_UNIT_TEXT,
                                      "cannot set breakpoint in that line")


SCALA_COMMENT_TEXT = "// only a comment"
SCALA_COMMENT_LINE = 3
SCALA_STOP_LINE = 3


# @scenario SC-debug-07
def test_a_refused_breakpoint_stays_hollow_and_says_why_under_scala(tmp_path):
    """The Scala adapter takes no breakpoint on a comment line: the line
    stays hollow and the status row says so with its place.  The adapter
    answers setBreakpoints (captured 2026-12-22) with
    {"success": true, "body": {"breakpoints": [{"id": 2, "verified": false,
    "line": 3, "message": ""}]}}: not verified, an empty message and no
    reason, so the row says the debugger gave none."""
    _need("scala-cli")
    workdir = str(tmp_path)
    (tmp_path / "q.scala").write_text(
        "object Q:\n  val q = 1\n  " + SCALA_COMMENT_TEXT + "\n  val r = 2\n")
    try:
        with WpeSession(workdir, GOTO_SCALA, filename="p.scala",
                        wait=2.0) as w:
            _stop_on_a_breakpoint_at(w, SCALA_STOP_LINE,
                                     SCALA_START_TIMEOUT_S)
            _open_a_second_file(w, "q.scala")
            _go_to_line(w, SCALA_COMMENT_LINE)
            w.key(CTRL_G, "b", delay=1.0)
            _assert_says_why_it_is_hollow(w, SCALA_COMMENT_TEXT,
                                          "Breakpoint at line %d not confirmed:"
                                          " the debugger gave no reason"
                                          % SCALA_COMMENT_LINE)
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


DLV_NO_STATEMENT_TEXT = "var q int"
DLV_NO_STATEMENT_LINE = 3
DLV_REFUSED_WORDS = "please use a line with a statement"


# @scenario SC-debug-07
def test_a_refused_breakpoint_stays_hollow_and_says_why_under_dlv(tmp_path):
    """dlv takes no breakpoint on a declaration: the line stays drawn hollow
    and the status row gives dlv's words, not a box."""
    _need("dlv", "go")
    (tmp_path / "q.go").write_text(
        "package main\n\n" + DLV_NO_STATEMENT_TEXT + "\n")
    case = BRK_LIVE_CASES["dlv"]
    with _live_session(tmp_path, case) as w:
        _stop_on_a_breakpoint_at(w, case["break"], case["start_s"])
        _open_a_second_file(w, "q.go")
        _go_to_line(w, DLV_NO_STATEMENT_LINE)
        w.key(CTRL_G, "b", delay=1.0)
        _assert_says_why_it_is_hollow(w, DLV_NO_STATEMENT_TEXT,
                                      DLV_REFUSED_WORDS)
        # with the refusal said on the status row: we_debug.c e_d_brk_say_refusal
        assert ERROR_BOX_TITLE not in _screen(w), \
            "the refusal is said on the status row, not in a box:\n%s" \
            % _screen(w)
        _quit_and_see_the_session_gone(w)


NOT_IN_THE_PROGRAM_RS = "// a file the program does not contain\nfn q() {}\n"


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger,why", [
    ("gdb-dap", "the program has no code there yet"),
    ("lldb-dap", "the debugger gave no reason")], ids=["gdb-dap", "lldb-dap"])
def test_a_refused_breakpoint_stays_hollow_and_says_why_under_rust(
        tmp_path, debugger, why):
    """The adapter has no code for a file that is not part of the program:
    the line stays drawn hollow and the status row says so, not a box."""
    case = BRK_LIVE_CASES[debugger]
    (tmp_path / "q.rs").write_text(NOT_IN_THE_PROGRAM_RS)
    with _live_session(tmp_path, case) as w:
        _stop_on_a_breakpoint_at(w, case["break"], case["start_s"])
        _open_a_second_file(w, "q.rs")
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=1.0)
        _assert_says_why_it_is_hollow(
            w, "fn q() {}", "Breakpoint at line 2 not confirmed: " + why)
        # with the refusal said on the status row: we_debug.c e_d_brk_say_refusal
        assert ERROR_BOX_TITLE not in _screen(w), \
            "the refusal is said on the status row, not in a box:\n%s" \
            % _screen(w)
        _quit_and_see_the_session_gone(w)


PDB_COMMENT_TEXT = "# only a comment"
PDB_COMMENT_PROG = "x = 1\n" + PDB_COMMENT_TEXT + "\ny = 2\nprint(x + y)\n"
PDB_COMMENT_LINE = 2
PDB_COMMENT_STOP_LINE = 3


# @scenario SC-debug-07
def test_a_refused_breakpoint_stays_hollow_and_says_why_under_pdb(tmp_path):
    """pdb sets no breakpoint on a comment line: the line stays hollow and
    the status row gives pdb's own words."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_COMMENT_PROG, filename="p.py",
                    wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, PDB_COMMENT_STOP_LINE, START_TIMEOUT_S)
        _go_to_line(w, PDB_COMMENT_LINE)
        w.key(CTRL_G, "b", delay=1.0)
        _assert_says_why_it_is_hollow(w, PDB_COMMENT_TEXT, "Blank or comment")


A68_RUNNING_REFUSED_PROG = (
    "print ((\"ready\", new line));\n" + A68_NO_UNIT_TEXT +
    "\nINT n := 0;\nWHILE n < 2000000000 DO n +:= 1 OD;\n"
    "print ((n, new line))\n"
)
A68_RUNNING_REFUSED_STOP_LINE = 3


def _set_the_refused_breakpoint_while_running(w, debugger):
    """With the program running, put on the line the debugger will refuse
    a breakpoint; return that line's text and the debugger's words.  The
    text is empty when the stop raises the program's window over the one
    holding the line, so there is no hollow row to look at."""
    if debugger == "gdb":
        _open_a_second_file(w, "q.c")
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=0.6)
        return "", "No source file named q.c"
    _go_to_line(w, A68_NO_UNIT_LINE)
    w.key(CTRL_G, "b", delay=0.6)
    return A68_NO_UNIT_TEXT, "cannot set breakpoint in that line"


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger", ["gdb", "a68g"])
def test_a_breakpoint_refused_while_running_says_why_at_once(
        tmp_path, debugger):
    """A breakpoint set while the program runs is sent at once and the
    debugger refuses it: the status row holds the debugger's words while
    the program goes on running, without a Pause."""
    if debugger == "gdb":
        _need("gcc", "gdb")
        (tmp_path / "q.c").write_text(NOT_IN_THE_PROGRAM_C)
        prog, name = _gdb_sleep_text(tmp_path), "p.c"
        stop_line, start_s = GDB_SLEEP_BREAK_LINE, START_TIMEOUT_S
    else:
        _need("a68g")
        prog, name = A68_RUNNING_REFUSED_PROG, "p.a68"
        stop_line, start_s = A68_RUNNING_REFUSED_STOP_LINE, START_TIMEOUT_S
    with WpeSession(str(tmp_path), prog, filename=name, wait=2.0) as w:
        _stop_then_run_on(w, stop_line, start_s)
        text, words = _set_the_refused_breakpoint_while_running(w, debugger)
        if text:
            _assert_says_why_it_is_hollow(w, text, words)
        assert _wait_for(w, lambda: words in _bottom_row(w), HOLLOW_WAIT_S), \
            "the status row should say %r:\n%s" % (words, _screen(w))
        assert "not set" in _bottom_row(w), \
            "the row should say the breakpoint is not set:\n%s" % _screen(w)
        assert _mark_line(w) is None, \
            "the program should still run, unmarked:\n%s" % _screen(w)


# @scenario SC-debug-07
def test_a_deferred_breakpoint_stays_hollow_and_says_why_under_jdb(tmp_path):
    """jdb keeps a breakpoint of a class that is not loaded for when it
    loads: the line stays hollow, with jdb's word for it on the status
    row."""
    _need("jdb", "javac")
    (tmp_path / "Q.java").write_text(NOT_IN_THE_PROGRAM_JAVA)
    case = BRK_RUN_CASES["jdb"]
    gate = program_gate.ProgramGate(tmp_path)
    prog = _gated_program(gate, case["prog"], case["lang"])
    with WpeSession(str(tmp_path), prog, filename="P.java", wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, case["break"], JDB_START_TIMEOUT_S)
        _open_a_second_file(w, "Q.java")
        _go_to_line(w, 2)
        w.key(CTRL_G, "b", delay=1.0)
        _assert_says_why_it_is_hollow(w, "int q = 1;", "Deferring")


# @scenario SC-debug-07
def test_no_hollow_breakpoint_without_a_session(tmp_path):
    """With no debugger session every breakpoint is the plain red bar, as it
    always was; during one the confirmed breakpoint is the bar too, and when
    the session ends the marks are the bar again."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), C_PROG, filename="p.c", wait=1.5) as w:
        _go_to_line(w, C_NEXT_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        _assert_solid(w, C_NEXT_LINE, "no session")
        assert _unconfirmed_lines(w) == [], \
            "no line is hollow without a session:\n%s" % _screen(w)
        _go_to_line(w, C_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE,
                         START_TIMEOUT_S), \
            "the session should stop on line %d:\n%s" \
            % (C_BREAK_LINE, _screen(w))
        _assert_solid(w, C_NEXT_LINE, "in a session, at a stop")
        w.menu(ALT.DEBUG, "q", delay=0.8)
        _assert_solid(w, C_NEXT_LINE, "after the session")
        assert _unconfirmed_lines(w) == [], \
            "no line is hollow after the session:\n%s" % _screen(w)


# ---- breakpoints applied while the program runs ----
#
# gdb, pdb and a68g read no command while the program runs: the editor stops
# the program with an interrupt, sets or clears the breakpoints and lets it run
# on, showing nothing of that stop.  jdb and the debug adapters take the change
# while the program runs.  Either way the program stops on a line marked while
# it runs, without a Pause first.

LIVE_STOP_TIMEOUT_S = 10          # the interrupt, the change, the next pass

GDB_LIVE_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  long n = 0;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  for (;;) {\n"
    "    sleep(1);\n"
    "    n++;\n"
    "  }\n"
    "}\n"
)
GDB_LIVE_PROG = program_gate.sleeping_program(
    GDB_LIVE_PROG, "the program runs freely while the editor interrupts it "
    "to set a breakpoint: the sleep is the subject")
PY_LIVE_PROG = (
    "import time\n"
    "print('ready', flush=True)\n"
    "n = 0\n"
    "while True:\n"
    "    time.sleep(1)\n"
    "    n += 1\n"
)
PY_LIVE_PROG = program_gate.sleeping_program(
    PY_LIVE_PROG, "the script runs freely while the editor interrupts it to "
    "set a breakpoint: the sleep is the subject")

# One case per backend: the program (it loops without end), the line of the
# breakpoint it first stops on, and the line of the loop's body the user marks
# while it runs.
BRK_LIVE_CASES = {
    "gdb": {"file": "p.c", "prog": GDB_LIVE_PROG, "break": 6, "body": 10,
            "need": ("gcc", "gdb"), "start_s": START_TIMEOUT_S, "env": {},
            "wait": 1.5, "gomod": False},
    "pdb": {"file": "p.py", "prog": PY_LIVE_PROG, "break": 2, "body": 6,
            "need": ("python3",), "start_s": START_TIMEOUT_S, "env": {},
            "wait": 1.5, "gomod": False},
    "a68g": {"file": "p.a68", "prog": A68_PAUSE_PROG, "break": 2, "body": 3,
             "need": ("a68g",), "start_s": START_TIMEOUT_S, "env": {},
             "wait": 2.0, "gomod": False},
    "jdb": {"file": "P.java", "prog": JDB_PAUSE_PROG, "break": 4, "body": 6,
            "need": ("jdb", "javac"), "start_s": JDB_START_TIMEOUT_S,
            "env": {}, "wait": 1.5, "gomod": False},
    "dlv": {"file": "main.go", "prog": GO_PAUSE_PROG, "break": 7, "body": 9,
            "need": ("dlv", "go"), "start_s": GOTO_TIMEOUT_S, "env": {},
            "wait": 2.0, "gomod": True},
    "lldb-dap": {"file": "main.rs", "prog": RUST_PAUSE_PROG, "break": 3,
                 "body": 5, "need": ("rustc", "lldb-dap"),
                 "start_s": RUST_START_TIMEOUT_S,
                 "env": {"XWPE_DAP_ADAPTER": "lldb"}, "wait": 2.0,
                 "gomod": False},
    "gdb-dap": {"file": "main.rs", "prog": RUST_PAUSE_PROG, "break": 3,
                "body": 5, "need": ("rustc", "gdb"),
                "start_s": RUST_START_TIMEOUT_S,
                "env": {"XWPE_DAP_ADAPTER": "gdb"}, "wait": 2.0,
                "gomod": False},
}


def _live_session(tmp_path, case):
    """The editor on @case's program, with what its debugger needs."""
    _need(*case["need"])
    if case["gomod"]:
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    return WpeSession(str(tmp_path), case["prog"], filename=case["file"],
                      wait=case["wait"], env_extra=case["env"] or None)


def _assert_stops_on(w, line, what):
    """The program stops on @line, and the stop is no Pause."""
    assert _wait_for(w, lambda: _mark_line(w) == line, LIVE_STOP_TIMEOUT_S), \
        "%s: the program should stop on line %d (mark on %s):\n%s" \
        % (what, line, _mark_line(w), _screen(w))
    assert PAUSED_LINE not in _bottom_row(w), \
        "%s: the stop is the breakpoint's, not a pause:\n%s" \
        % (what, _screen(w))


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger", sorted(BRK_LIVE_CASES))
def test_a_breakpoint_set_while_running_stops_the_program_there(tmp_path,
                                                                debugger):
    """A breakpoint set on the body of a loop the program is running stops
    the program there on the next pass: the user does not have to pause
    first, and the stop the editor made to apply it is never shown."""
    case = BRK_LIVE_CASES[debugger]
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G, "b", delay=0.6)
        assert RUNNING_REFUSAL not in _screen(w), \
            "a breakpoint is no debugger command to refuse:\n%s" % _screen(w)
        _assert_stops_on(w, case["body"], "a breakpoint set while running")
        _quit_and_see_the_session_gone(w)


# Loops that pass their body line once every LIVE_SLOW_S seconds: a line
# unmarked while the program sleeps is reached again only if the debugger
# still has the breakpoint.
LIVE_SLOW_PASSES = 3              # passes watched for a wrong stop
QUIET_AFTER_PASS_S = 1.0          # looked at after each pass, before the scale
GDB_SLOW_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int n = 0;\n"
    "  for (;;) {\n"
    "    " + program_gate.MARKER + "\n"
    "    n++;\n"
    "    printf(\"N %d\\n\", n);\n"
    "    fflush(stdout);\n"
    "  }\n"
    "}\n"
)
PY_SLOW_PROG = (
    "import os, time\n"
    "n = 0\n"
    "while True:\n"
    "    " + program_gate.MARKER + "\n"
    "    n += 1\n"
    "    print('N', n, flush=True)\n"
)
JDB_LIVE_SLOW_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int n = 0;\n"
    "        while (true) {\n"
    "            " + program_gate.MARKER + "\n"
    "            n++;\n"
    "            System.out.println(n);\n"
    "        }\n"
    "    }\n"
    "}\n"
)
GO_SLOW_PROG = (
    "package main\n"
    "\n"
    "import (\n"
    "\t\"fmt\"\n"
    "\t\"os\"; \"time\"\n"
    ")\n"
    "\n"
    "func main() {\n"
    "\tn := 0\n"
    "\tfor {\n"
    "\t\t" + program_gate.MARKER + "\n"
    "\t\tn++\n"
    "\t\tfmt.Println(n)\n"
    "\t}\n"
    "}\n"
)
RUST_SLOW_PROG = (
    "fn main() {\n"
    "    let mut n: u64 = 0;\n"
    "    loop {\n"
    "        " + program_gate.MARKER + "\n"
    "        n += 1;\n"
    "        println!(\"{}\", n);\n"
    "    }\n"
    "}\n"
)
# a68g's gate waits for the pass its own counter says: the file name is a
# string the program builds
A68_SLOW_PROG = (
    "INT n := 0;\n"
    "WHILE TRUE DO\n"
    "    " + program_gate.MARKER + "\n"
    "    n +:= 1;\n"
    "    print ((n, new line))\n"
    "OD\n"
)
A68_SLOW_PASS = '" + whole (n + 1, 0) + "'
SLOW_LANGUAGE = {"gdb": "c", "pdb": "py", "jdb": "java", "dlv": "go",
                 "lldb-dap": "rust", "gdb-dap": "rust", "a68g": "a68"}
SLOW_PASS_NAME = {"a68g": A68_SLOW_PASS}
# the program and the body line that follows its sleep, per backend
BRK_SLOW_CASES = {
    "gdb": dict(BRK_LIVE_CASES["gdb"], prog=GDB_SLOW_PROG, body=8),
    "a68g": dict(BRK_LIVE_CASES["a68g"], prog=A68_SLOW_PROG, body=4),
    "pdb": dict(BRK_LIVE_CASES["pdb"], prog=PY_SLOW_PROG, body=5),
    "jdb": dict(BRK_LIVE_CASES["jdb"], prog=JDB_LIVE_SLOW_PROG, body=6),
    "dlv": dict(BRK_LIVE_CASES["dlv"], prog=GO_SLOW_PROG, body=12),
    "lldb-dap": dict(BRK_LIVE_CASES["lldb-dap"], prog=RUST_SLOW_PROG, body=5),
    "gdb-dap": dict(BRK_LIVE_CASES["gdb-dap"], prog=RUST_SLOW_PROG, body=5),
}


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger", sorted(BRK_SLOW_CASES))
def test_a_breakpoint_removed_while_running_is_not_stopped_at(tmp_path,
                                                             debugger):
    """A breakpoint taken off the body of a loop while the program sleeps
    in it is gone from the debugger before the next pass: the program runs
    past the line pass after pass, with no stop there and no Pause first.
    Under a68g the gate is one source line of about 450 bytes, which a68g
    shows in two rows (the second starting ".1"): the stop the editor makes
    to tell a68g of the removal is still read as a stop."""
    gate = program_gate.ProgramGate(tmp_path)
    case = dict(BRK_SLOW_CASES[debugger])
    case["prog"] = gate.fill(case["prog"], SLOW_LANGUAGE[debugger],
                             SLOW_PASS_NAME.get(debugger))
    with _live_session(tmp_path, case) as w:
        gate.open(1)                     # the first pass reaches the breakpoint
        _stop_on_a_breakpoint_at(w, case["body"], case["start_s"])
        w.key(CTRL_G, "r", delay=0.3)    # into the gate; the cursor stays
        w.key(CTRL_G, "b", delay=0.6)    # on the breakpoint's line
        assert case["body"] not in \
            _breakpoint_lines(w) + _unconfirmed_lines(w), \
            "the line should be unmarked at once:\n%s" % _screen(w)
        for n in range(2, 2 + LIVE_SLOW_PASSES):
            gate.open(n)
            assert gate.passed(w, n), \
                "the program never passed gate %d:\n%s" % (n, _screen(w))
            assert _never_marked_at(w, case["body"], QUIET_AFTER_PASS_S), \
                "the program must not stop on the removed line %d after " \
                "pass %d:\n%s" % (case["body"], n, _screen(w))
        _quit_and_see_the_session_gone(w)


# The body of the loop waits at a gate once every pass: a line unmarked while
# the program waits is reached again only if the adapter still has it.
SCALA_SLOW_PROG = (
    "object P:\n"
    "  def main(args: Array[String]): Unit =\n"
    "    var n = 0\n"
    "    println(\"ready\")\n"
    "    while true do\n"
    "      " + program_gate.MARKER + "\n"
    "      n += 1\n"
    "      println(n)\n"
)
SCALA_SLOW_READY_LINE = 4
SCALA_SLOW_BODY_LINE = 7


# @scenario SC-debug-07
def test_a_breakpoint_removed_while_running_is_not_stopped_at_under_scala(
        tmp_path):
    """The same as the other adapters' row under the Scala adapter: the
    program runs past the removed line pass after pass, with no stop there."""
    _need("scala-cli")
    workdir = str(tmp_path)
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill(SCALA_SLOW_PROG, "scala")
    try:
        with WpeSession(workdir, prog, filename="p.scala", wait=2.0) as w:
            _stop_on_a_breakpoint_at(w, SCALA_SLOW_READY_LINE,
                                     SCALA_START_TIMEOUT_S)
            _go_to_line(w, SCALA_SLOW_BODY_LINE)
            w.key(CTRL_G, "b", delay=0.4)
            gate.open(1)                     # the first pass reaches the line
            w.key(CTRL_G, "r", delay=1.0)
            assert _wait_for(w, lambda: _mark_line(w) ==
                             SCALA_SLOW_BODY_LINE, STEP_TIMEOUT_S), \
                "the loop's first pass should stop on line %d:\n%s" \
                % (SCALA_SLOW_BODY_LINE, _screen(w))
            w.key(CTRL_G, "r", delay=0.3)    # into the gate; the cursor stays
            w.key(CTRL_G, "b", delay=0.6)    # on the breakpoint's line
            assert SCALA_SLOW_BODY_LINE not in \
                _breakpoint_lines(w) + _unconfirmed_lines(w), \
                "the line should be unmarked at once:\n%s" % _screen(w)
            for n in range(2, 2 + LIVE_SLOW_PASSES):
                gate.open(n)
                assert gate.passed(w, n), \
                    "the program never passed gate %d:\n%s" % (n, _screen(w))
                assert _never_marked_at(w, SCALA_SLOW_BODY_LINE,
                                        QUIET_AFTER_PASS_S), \
                    "the program must not stop on the removed line %d after " \
                    "pass %d:\n%s" % (SCALA_SLOW_BODY_LINE, n, _screen(w))
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


QUIET_SYNC_WINDOW_S = 2.5
# A breakpoint toggled with no session writes 55 bytes (its own redraw).
# The toggle and its sync together measured 110 to 156; the bound is four
# times the toggle, far below the 4500 to 9300 a full repaint writes.
QUIET_SYNC_MAX_BYTES = 4 * 55
QUIET_SYNC_GDB_PROG = (
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  long n = 0;\n"
    "  while (n == 0)\n"
    "    pause();\n"
    "  n++;\n"
    "  return (int)n;\n"
    "}\n"
)
# No clock of the program's own decides how long the window is quiet: the C
# program waits in pause(), for a signal that never comes, again where the
# debugger's interrupt ended the wait (OpenBSD), and stops inside
# libc where gdb has no source line to show; a gate line there would be a
# long source line the interrupt's stop redraws, which the byte bound below
# does not allow for.  The Python program waits on an event nobody sets, which
# an interrupt does not end (signal.pause() would return and reach the line
# the row toggles).
QUIET_SYNC_PY_PROG = (
    "import threading\n"
    "n = 0\n"
    "while True:\n"
    "    threading.Event().wait()\n"
    "    n += 1\n"
)
# the breakpoint the program first stops on, the line toggled while it runs
# (never reached in the window), and whether the sync is seen at once
QUIET_SYNC_CASES = {
    "gdb": dict(BRK_LIVE_CASES["gdb"], prog=QUIET_SYNC_GDB_PROG, break_at=4,
                need=tuple(BRK_LIVE_CASES["gdb"]["need"]) + ("fact:gdb-gets-the-interrupt",),
                toggle=7, solid=True),
    "pdb": dict(BRK_LIVE_CASES["pdb"], prog=QUIET_SYNC_PY_PROG, break_at=4,
                toggle=5, solid=False),
    "a68g": dict(BRK_LIVE_CASES["a68g"], break_at=2, toggle=4, solid=True),
    "jdb": dict(BRK_LIVE_CASES["jdb"], break_at=4, toggle=8, solid=True),
    "lldb-dap": dict(BRK_LIVE_CASES["lldb-dap"], break_at=3, toggle=7,
                     solid=True),
}


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger", sorted(QUIET_SYNC_CASES))
def test_a_breakpoint_applied_while_running_repaints_only_its_margin(
        tmp_path, debugger):
    """The change made while the program runs is told to the debugger
    without the screen flashing: what the editor writes in the seconds after
    the toggle stays near the toggle's own redraw, not a whole-screen one."""
    case = QUIET_SYNC_CASES[debugger]
    with _live_session(tmp_path, case) as w:
        _stop_on_a_breakpoint_at(w, case["break_at"], case["start_s"])
        w.key(CTRL_G, "r", delay=0.5)
        _go_to_line(w, case["toggle"])
        w._drain(0.3)
        start = len(w.raw)
        w.key(CTRL_G, "b", delay=0.0)
        w._drain(QUIET_SYNC_WINDOW_S)
        written = len(w.raw) - start
        if case["solid"]:
            assert case["toggle"] in _breakpoint_lines(w), \
                "the sync should have happened in the window:\n%s" \
                % _screen(w)
        assert written <= QUIET_SYNC_MAX_BYTES, \
            "%d bytes written for one toggle, at most %d:\n%s" \
            % (written, QUIET_SYNC_MAX_BYTES, _screen(w))
        _quit_and_see_the_session_gone(w)


GDB_LOG_NAME = "gdb-output.log"
GDB_LOG_INIT = (
    "set logging file %s\n"
    "set logging overwrite on\n"
    "set logging enabled on\n"
)
# gdb's report of a SIGINT stop: its sentence on the line interface ("Program
# ...", or "Thread 2 ..." where gdb counts threads), its stop record on the
# machine interface, which also has the sentence, inside a console record.
GDB_SIGINT_REPORT = re.compile(
    r'^(?:Program|Thread .*) received signal SIGINT'
    r'|^\*stopped,reason="signal-received",signal-name="SIGINT"', re.M)
GDB_TWO_TOGGLE_LINES = (9, 10)    # sleep(1); and n++; of GDB_LIVE_PROG


def _gdb_sigint_reports(tmp_path):
    """How many times gdb has said the program stopped on SIGINT."""
    log = tmp_path / GDB_LOG_NAME
    if not log.exists():
        return 0
    return len(GDB_SIGINT_REPORT.findall(log.read_text(errors="replace")))


# @scenario SC-debug-07
def test_two_toggles_while_running_interrupt_once(tmp_path):
    """Two breakpoints set in one breath while the program runs share one
    interrupt: gdb reports a single SIGINT stop, both lines are set, and the
    program stops on the loop."""
    _need("gcc", "gdb")
    (tmp_path / ".gdbinit").write_text(
        GDB_LOG_INIT % (tmp_path / GDB_LOG_NAME))
    first, second = GDB_TWO_TOGGLE_LINES
    with WpeSession(str(tmp_path), GDB_LIVE_PROG, filename="p.c",
                    wait=1.5) as w:
        _run_into_the_program(w, BRK_LIVE_CASES["gdb"]["break"],
                              START_TIMEOUT_S)
        _go_to_line(w, first)
        w.key(CTRL_G + "b" + DOWN + CTRL_G + "b", delay=0.6)
        assert _wait_for(w, lambda: _mark_line(w) in GDB_TWO_TOGGLE_LINES,
                         LIVE_STOP_TIMEOUT_S), \
            "the program should stop on the loop (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w._drain(PAUSE_SETTLE_S)
        assert _gdb_sigint_reports(tmp_path) == 1, \
            "two toggles should cost one interrupt, gdb reported %d:\n%s" \
            % (_gdb_sigint_reports(tmp_path), _screen(w))
        stop = _mark_line(w)
        other = second if stop == first else first
        _assert_solid(w, other, "the other toggled line")
        _quit_and_see_the_session_gone(w)


# A loop whose body holds an armed breakpoint, a few hundredths of a second
# of spinning apart: every Continue races the interrupt a toggle sends
# against the breakpoint's own stop.
GDB_RACE_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  long n = 0;\n"
    "  for (;;) {\n"
    "    n++;\n"
    "    for (volatile long k = 0; k < 20000000; k++)\n"
    "      ;\n"
    "  }\n"
    "}\n"
)
GDB_RACE_BODY_LINE = 6            # n++;
# the time between Continue and the toggle, round after round: the toggle
# lands before, near and after the breakpoint's next stop
GDB_RACE_DELAYS_S = (0.01, 0.02, 0.03, 0.05, 0.08, 0.01, 0.02, 0.04)
GDB_RACE_STILL_S = 1.5            # a stopped program does not move meanwhile
GDB_RACE_RUNS_S = 3               # no stop by then: the program runs on


def _watch_number(w, name):
    """The number the Watches window shows for @name, or None."""
    row = _watch_row(w, name) or ""
    m = re.search(r"-?\d+", row)
    return int(m.group(0)) if m else None


def _assert_stays_stopped(w, rnd):
    """The stop is the user's: nothing runs the program on behind his back,
    and the interrupt is never shown."""
    n = _watch_number(w, "n")
    w._drain(GDB_RACE_STILL_S)
    assert "^Brk Pause" not in _bottom_bar(w), \
        "round %d: nothing may run the program on:\n%s" % (rnd, _screen(w))
    assert _watch_number(w, "n") == n, \
        "round %d: the program moved on behind the user's back:\n%s" \
        % (rnd, _screen(w))
    assert "SIGINT" not in _screen(w), \
        "round %d: the interrupt is not the user's to see:\n%s" \
        % (rnd, _screen(w))


GDB_ANSWERING = "waiting for gdb to answer"    # the row's words while the editor asks gdb a stop's questions


def _stop_won(w, line):
    """Did the loop's breakpoint stop the program before the change reached it?  No stop
    within GDB_RACE_RUNS_S is "the program runs on" only when the editor is not asking gdb
    the questions of a stop: on a loaded machine the stop is read and its answers are late,
    which the bottom row says, and the row then waits for the mark."""
    if _wait_for(w, lambda: _mark_line(w) == line, GDB_RACE_RUNS_S):
        return True
    if GDB_ANSWERING not in _bottom_bar(w):
        return False
    return _wait_for(w, lambda: _mark_line(w) == line, LIVE_STOP_TIMEOUT_S)


def _race_round(w, rnd, delay):
    """Continue, and @delay later take the loop's breakpoint off: the
    interrupt the toggle sends races the breakpoint's next stop.  Return
    with the program stopped on the loop's line and its breakpoint set."""
    line = GDB_RACE_BODY_LINE
    w.key(CTRL_G + "r", delay=delay)
    w.key(CTRL_G + "b", delay=0.3)
    if _stop_won(w, line):
        _assert_stays_stopped(w, rnd)          # the breakpoint won
        assert line not in _breakpoint_lines(w) + _unconfirmed_lines(w), \
            "round %d: the line was unmarked:\n%s" % (rnd, _screen(w))
        w.key(CTRL_G, "b", delay=0.6)          # set it again, stopped; the
        return "stop"                          # next round stops on it
    assert "^Brk Pause" in _bottom_bar(w), \
        "round %d: the change won, the program runs:\n%s" % (rnd, _screen(w))
    w.key(CTRL_G, "b", delay=0.3)              # set it again, running
    assert _wait_for(w, lambda: _mark_line(w) == line, LIVE_STOP_TIMEOUT_S), \
        "round %d: the breakpoint set again should stop the program:\n%s" \
        % (rnd, _screen(w))
    _assert_stays_stopped(w, rnd)
    return "run"


GDB_RACE_FROZEN_ROUNDS = 3
# The frozen rounds hold the editor while the program is between two stops,
# so they need a pass that is long beside the turn of a busy machine: the
# race's own pass, tens of milliseconds, was over before the row saw it.
GDB_FROZEN_PROG = GDB_RACE_PROG.replace("20000000", "600000000")
assert GDB_FROZEN_PROG != GDB_RACE_PROG, "the pass was not made longer"


GDB_RACE_FROZEN_POLL_S = 0.002    # how often the row looks for the run
# The run state of a program gdb has stopped: Linux has a letter of its own for it, ps on a BSD says T.
GDB_RACE_TRACED_STOP = "t" if procinfo.has_procfs() else "T"


def _gdb_program_pid(w, tmp_path):
    """The pid of the program gdb runs: the editor's descendant whose
    executable lives in the row's folder, or None when there is none."""
    root = os.path.realpath(str(tmp_path)) + os.sep
    for pid in procinfo.descendants(w.proc.pid):
        facts = procinfo.child_facts(pid)
        if facts is not None and facts.exe and facts.exe.startswith(root):
            return pid
    return None


def _wait_for_program_state(pid, stopped, what):
    """Wait until the program @pid is stopped (@stopped) or runs (not
    @stopped), looking every GDB_RACE_FROZEN_POLL_S."""
    return gui_owner.holds_within(
        lambda: (procinfo.run_state(pid) == GDB_RACE_TRACED_STOP) == stopped,
        what, STEP_TIMEOUT_S, poll=GDB_RACE_FROZEN_POLL_S)


def _freeze_while_the_program_runs(w, pid, rnd):
    """Continue and hold the editor the moment the program runs, so the
    program's stop can only be reached, not read, while it is held."""
    assert _wait_for_program_state(pid, True, "the program stopped"), \
        "frozen round %d: the program should be stopped before Continue " \
        "(state %s)" % (rnd, procinfo.run_state(pid))
    os.write(w.master_fd, (CTRL_G + "r").encode())
    assert _wait_for_program_state(pid, False, "the program runs"), \
        "frozen round %d: Continue should run the program:\n%s" \
        % (rnd, _screen(w))
    os.kill(w.proc.pid, signal.SIGSTOP)


def _frozen_toggle_applied(w, rnd, tmp_path):
    """Continue, hold the editor still while the program reaches its
    breakpoint, type Toggle breakpoint into the held
    editor, and return once the stop is shown and the loop's breakpoint is
    off.  The toggle is applied whichever of the stop and the key is read
    first."""
    pid = _gdb_program_pid(w, tmp_path)
    assert pid is not None, "frozen round %d: no program:\n%s" \
        % (rnd, _screen(w))
    _freeze_while_the_program_runs(w, pid, rnd)
    try:
        assert _wait_for_program_state(pid, True, "the program stopped"), \
            "frozen round %d: the program should reach its breakpoint " \
            "while the editor is held (state %s)" \
            % (rnd, procinfo.run_state(pid))
        os.write(w.master_fd, (CTRL_G + "b").encode())
    finally:
        os.kill(w.proc.pid, signal.SIGCONT)
    line = GDB_RACE_BODY_LINE
    assert _wait_for(w, lambda: _mark_line(w) == line, LIVE_STOP_TIMEOUT_S), \
        "frozen round %d: the breakpoint's stop should be shown:\n%s" \
        % (rnd, _screen(w))
    assert _wait_for(w, lambda: line not in _breakpoint_lines(w) +
                     _unconfirmed_lines(w), STEP_TIMEOUT_S), \
        "frozen round %d: the line was unmarked:\n%s" % (rnd, _screen(w))
    _assert_stays_stopped(w, rnd)


def _race_round_frozen(w, rnd, tmp_path):
    """Continue, then hold the editor still while the program reaches its
    breakpoint, so gdb's stop and the toggle wait unread together.  The
    stop is the user's whichever is read first: it is shown, the removal
    is applied, the program advanced one pass and stays there."""
    _frozen_toggle_applied(w, rnd, tmp_path)
    w.key(CTRL_G, "b", delay=0.6)              # set it again, stopped


# gdb's `where` made slow, and a file made when it starts: the editor is
# answering for as long as the row needs to type into it.
GDB_WHERE_MARKER = "where-started"
GDB_SLOW_WHERE_S = 3
GDB_SLOW_WHERE_INIT = (
    "set confirm off\n"
    "define where\n"
    "shell touch %s\n"
    "shell sleep %d\n"
    "backtrace\n"
    "end\n"
)


# The question a stop asks gdb for its frames, on each interface.
GDB_FRAMES_QUESTION = {"cli": "where", "mi": "-stack-list-frames"}


# @scenario SC-debug-07
def test_a_toggle_typed_while_gdb_answers_is_applied_to_its_own_line(
        tmp_path, gdb_interface):
    """The cursor goes one line down while gdb answers the stop's
    questions and Toggle breakpoint is typed there.  The stop then moves the
    cursor back to the marked line, so the toggle is applied while the
    cursor is on another line than the one it was typed on.  It is kept and
    applied to its own line: the breakpoint is set on the line it was typed
    on and Continue stops there."""
    _need("gcc", "gdb")
    question = GDB_FRAMES_QUESTION[gdb_interface]
    line = GDB_RACE_BODY_LINE
    typed_on = line + 1               # the for line: it has code to stop on
    with WpeSession(str(tmp_path), GDB_RACE_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env(question, nth=2)) as w:
        _stop_on_a_breakpoint_at(w, line, START_TIMEOUT_S)
        assert _wait_for(w, lambda: "^Brk Pause" not in _bottom_bar(w),
                         STEP_TIMEOUT_S), _screen(w)
        os.write(w.master_fd, (CTRL_G + "r").encode())
        _gdb_stub_holds(w, tmp_path, "")
        os.write(w.master_fd, DOWN.encode())
        os.write(w.master_fd, (CTRL_G + "b").encode())
        w._drain(PAUSE_SETTLE_S)         # read by the editor before the answer
        _gdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == line, STEP_TIMEOUT_S), \
            "the stop should be shown once gdb has answered:\n%s" % _screen(w)
        assert _wait_for(w, lambda: typed_on in _breakpoint_lines(w) +
                         _unconfirmed_lines(w), STEP_TIMEOUT_S), \
            "the toggle should set a breakpoint on line %d, where it was " \
            "typed:\n%s" % (typed_on, _screen(w))
        w.key(CTRL_G, "r", delay=0.3)
        assert _wait_for(w, lambda: _mark_line(w) == typed_on,
                         LIVE_STOP_TIMEOUT_S), \
            "Continue should stop on the line the toggle was typed on:\n%s" \
            % _screen(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
def test_a_toggle_racing_a_breakpoint_stop_leaves_the_stop_to_the_user(
        tmp_path):
    """The loop's own breakpoint is taken off just after Continue, so the
    interrupt the toggle sends races the breakpoint's next stop.  When the
    stop wins it is the user's: it is shown, the removal is applied there
    and nothing runs on.  When the interrupt wins the program runs on
    without the breakpoint.  Round after round gdb's answers stay in step:
    the watch reads a number and the Stack window answers."""
    _need("gcc", "gdb")
    (tmp_path / ".gdbinit").write_text(
        GDB_LOG_INIT % (tmp_path / GDB_LOG_NAME))
    with WpeSession(str(tmp_path), GDB_RACE_PROG, filename="p.c",
                    wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, GDB_RACE_BODY_LINE, START_TIMEOUT_S)
        _add_watch(w, "n")
        _source_window_on_top(w)
        assert _wait_for(w, lambda: _watch_number(w, "n") is not None,
                         STEP_TIMEOUT_S), _screen(w)
        for rnd, delay in enumerate(GDB_RACE_DELAYS_S):
            _race_round(w, rnd, delay)
            assert _watch_number(w, "n") is not None, \
                "round %d: the watch should read a number:\n%s" \
                % (rnd, _screen(w))
        _assert_gdb_answers_the_stack(w)
    _frozen_rounds(tmp_path)


def _assert_gdb_answers_the_stack(w):
    """gdb's answers are still in step: the Stack window shows main."""
    w.key(CTRL_G, "k", delay=0.8)
    assert _wait_for(w, lambda: " Stack " in _screen(w), STEP_TIMEOUT_S), \
        "gdb should still answer the Stack window:\n%s" % _screen(w)
    assert _wait_for(w, lambda: "main" in _screen(w), STEP_TIMEOUT_S), \
        "the Stack window should show main:\n%s" % _screen(w)


def _frozen_rounds(tmp_path):
    """The rounds that hold the editor while the program reaches its stop,
    in a session of their own, on a program whose pass is long enough to be
    seen running."""
    folder = tmp_path / "frozen"
    folder.mkdir()
    (folder / ".gdbinit").write_text(GDB_LOG_INIT % (folder / GDB_LOG_NAME))
    with WpeSession(str(folder), GDB_FROZEN_PROG, filename="p.c",
                    wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, GDB_RACE_BODY_LINE, START_TIMEOUT_S)
        _add_watch(w, "n")
        _source_window_on_top(w)
        assert _wait_for(w, lambda: _watch_number(w, "n") is not None,
                         STEP_TIMEOUT_S), _screen(w)
        for rnd in range(GDB_RACE_FROZEN_ROUNDS):
            n = _watch_number(w, "n")
            _race_round_frozen(w, rnd, folder)
            assert _wait_for(w, lambda: _watch_number(w, "n") == n + 1,
                             STEP_TIMEOUT_S), \
                "frozen round %d: one pass, the watch should read %d:\n%s" \
                % (rnd, n + 1, _screen(w))
        _assert_gdb_answers_the_stack(w)


# ---- an interrupt that lost the race, forced ----
#
# Whether the interrupt a toggle sends reaches gdb before or after the
# program's own stop is a matter of microseconds, and the editor always reads
# a stop that is waiting before it reads a key, so no timing of keys reaches
# the two outcomes where the stop won.  A stand-in gdb forces them: it runs
# the real gdb behind pipes, holds back what gdb writes after one Continue
# until the editor's SIGINT arrives, and then answers as gdb does when the
# signal came after the stop (measured on gdb 18): either "Quit" on its error
# stream and one more prompt, or the SIGINT kept for the program and reported
# at its next resume, before it moved.
GDB_STAND_IN_SOURCE = r'''
import os
import re
import signal
import subprocess
import sys
import time

from stand_in_signals import StandInSignals

REAL = os.environ["XWPE_REAL_GDB"]
MODE = os.environ["XWPE_STAND_IN_MODE"]
LOG = os.environ["XWPE_STAND_IN_LOG"]
PROMPT = b"(gdb) "
QUIT = "\u274c\ufe0f Quit\n".encode()
RESUME = re.compile(r"^(c|n|s|finish|advance .*)$")
CONTINUE = "c"
SEPARATE_S = 0.2           # the extra prompt comes in a read of its own
# The resume whose stop is held: the first one, or the first that starts
# with this text.
HOLD = os.environ.get("XWPE_STAND_IN_HOLD", "")


def note(text):
    with open(LOG, "a") as fh:
        fh.write(text + "\n")


def end():
    gdb.kill()
    sys.exit(0)


signals = StandInSignals({signal.SIGINT: lambda: took_sigint(), signal.SIGTERM: end, signal.SIGHUP: end,
                          signal.SIGUSR1: lambda: quit_on_signal()})
gdb = subprocess.Popen([REAL] + sys.argv[1:], stdin=subprocess.PIPE,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
g_in, g_out, g_err = (gdb.stdin.fileno(), gdb.stdout.fileno(),
                      gdb.stderr.fileno())
state = {"resumes": 0, "holding": False, "held": b"", "late": False,
         "quit_owed": False, "held_said": False}
note("PID %d" % os.getpid())


def write_quit():
    """gdb's answer to an interrupt that found it at its prompt."""
    state["quit_owed"] = False
    os.write(2, QUIT)
    os.write(1, PROMPT)


def answer_of(cmd):
    """gdb's whole answer to a command the stand-in sends itself."""
    os.write(g_in, cmd)
    got = b""
    while not got.endswith(PROMPT):
        b = os.read(g_out, 65536)
        if not b:
            break
        got += b
    return got


def sigint_at_resume(cmd):
    """gdb's report of a SIGINT kept for the program, at this resume."""
    lead = b""
    if cmd == CONTINUE:
        lead = b"Continuing.\n"
    frame = re.sub(rb"^#0  ", b"", answer_of(b"frame\n"))
    return lead + b"\nProgram received signal SIGINT, Interrupt.\n" + frame


def took_sigint():
    note("SIGINT")
    held = state["held"]
    if not state["holding"] or not held.endswith(PROMPT):
        os.kill(gdb.pid, signal.SIGINT)
        state["holding"] = False
        os.write(1, held)
        state["held"] = b""
        return
    state["holding"] = False
    state["held"] = b""
    if MODE == "quit-same":
        os.write(2, QUIT)
        os.write(1, held + PROMPT)
    elif MODE == "quit":
        os.write(1, held)
        time.sleep(SEPARATE_S)
        os.write(2, QUIT)
        os.write(1, PROMPT)
    elif MODE in ("quit-on-signal", "quit-before-next"):
        os.write(1, held)
        state["quit_owed"] = True
    else:
        os.write(1, held)
        state["late"] = True
    note("stop won: " + MODE)


def quit_on_signal():
    """The test says when gdb's answer to the interrupt comes: after the
    stop has been read and answered, before the next command."""
    if MODE == "quit-on-signal" and state["quit_owed"]:
        write_quit()
        note("late quit written")


def is_held_resume(cmd):
    if not RESUME.match(cmd):
        return False
    if HOLD:
        return cmd.startswith(HOLD)
    return True


def from_editor(line):
    cmd = line.decode("utf-8", "replace").rstrip("\n")
    note("CMD " + cmd)
    if MODE == "quit-before-next" and state["quit_owed"]:
        write_quit()
        note("quit written before " + cmd)
    if RESUME.match(cmd) and state["late"]:
        state["late"] = False
        note("SIGINT reported at the resume")
        os.write(1, sigint_at_resume(cmd))
        return
    if is_held_resume(cmd):
        state["resumes"] += 1
        state["holding"] = state["resumes"] == 1
    os.write(g_in, line)


def note_held_at_prompt():
    if state["held"].endswith(PROMPT) and not state["held_said"]:
        state["held_said"] = True
        note("held at its prompt")


def from_gdb(data):
    if state["holding"] and not state["held"] and b"Continuing.\n" in data:
        head, tail = data.split(b"Continuing.\n", 1)
        os.write(1, head + b"Continuing.\n")
        state["held"] = tail
        note_held_at_prompt()
    elif state["holding"]:
        state["held"] += data
        note_held_at_prompt()
    else:
        os.write(1, data)


pending = b""
fds = [0, g_out, g_err]
while True:
    ready = signals.wait(fds)
    if 0 in ready:
        data = os.read(0, 65536)
        if not data:
            gdb.stdin.close()
            fds.remove(0)
        pending += data
        while b"\n" in pending:
            line, pending = pending.split(b"\n", 1)
            from_editor(line + b"\n")
    if g_err in ready:
        data = os.read(g_err, 65536)
        if data:
            os.write(2, data)
        else:
            fds.remove(g_err)
    if g_out in ready:
        data = os.read(g_out, 65536)
        if not data:
            gdb.wait()
            sys.exit(0)
        from_gdb(data)
'''.lstrip()
GDB_STAND_IN_SOURCE = program_gate.sleeping_program(
    GDB_STAND_IN_SOURCE, "the stand-in holds gdb's answer a moment on "
    "purpose: the delay is what the row proves")

# The loop's own breakpoint is on its first line; the program raises SIGINT
# by itself once, on its sixth pass.
GDB_HELD_RACE_PROG = (
    "#include <signal.h>\n"
    "int main(void)\n"
    "{\n"
    "  long n = 0;\n"
    "  for (;;) {\n"
    "    n++;\n"
    "    n += 2;\n"
    "    n += 3;\n"
    "    if (n == 36) raise(SIGINT);\n"
    "  }\n"
    "}\n"
)
HELD_LOOP_LINE = 6               # n++;  the loop's breakpoint
HELD_NEXT_LINE = 7               # n += 2;
HELD_SET_LINE = 8                # n += 3;  set while the stop is held
HELD_PASS = 6                    # what one pass adds to n
HELD_STILL_S = 1.5               # a stopped program does not move meanwhile
GDB_SIGNAL_REPORT = "received signal SIGINT"


def _gdb_stand_in(tmp_path, mode):
    """The environment that puts the stand-in gdb, in @mode, first on PATH;
    it logs the commands it is given in stand-in.log."""
    bindir = tmp_path / "bin"
    bindir.mkdir(exist_ok=True)
    stub = bindir / gdb_program()
    stub.write_text(stand_in_head() + GDB_STAND_IN_SOURCE)
    stub.chmod(0o755)
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", ""),
            "XWPE_REAL_GDB": shutil.which(gdb_program()),
            "XWPE_STAND_IN_MODE": mode,
            "XWPE_STAND_IN_LOG": str(tmp_path / "stand-in.log")}


def _stand_in_log(tmp_path):
    log = tmp_path / "stand-in.log"
    return log.read_text() if log.exists() else ""


def _assert_held_still(w, n, what):
    """The program is stopped, the stop shown as a breakpoint's, and it
    does not move: nothing was run on behind the user's back."""
    w._drain(HELD_STILL_S)
    assert "^Brk Pause" not in _bottom_bar(w), \
        "%s: nothing may run the program on:\n%s" % (what, _screen(w))
    assert _watch_number(w, "n") == n, \
        "%s: n should read %d:\n%s" % (what, n, _screen(w))
    assert GDB_SIGNAL_REPORT not in _screen(w), \
        "%s: the interrupt is not the user's to see:\n%s" % (what, _screen(w))
    assert PAUSED_LINE not in _bottom_row(w), \
        "%s: the stop is no Pause:\n%s" % (what, _screen(w))


def _the_stop_wins_the_race(w, tmp_path):
    """Stop on the loop with a watch on n, Continue (gdb's next stop is
    held), and set a breakpoint: its interrupt finds gdb stopped.  Return
    n at the stop the user is shown."""
    _stop_on_a_breakpoint_at(w, HELD_LOOP_LINE, START_TIMEOUT_S)
    _add_watch(w, "n")
    _source_window_on_top(w)
    assert _wait_for(w, lambda: _watch_number(w, "n") == 0,
                     STEP_TIMEOUT_S), _screen(w)
    w.key(CTRL_G, "r", delay=0.8)
    _go_to_line(w, HELD_SET_LINE)
    w.key(CTRL_G, "b", delay=0.6)
    assert _wait_for(w, lambda: _mark_line(w) == HELD_LOOP_LINE,
                     STEP_TIMEOUT_S), \
        "the breakpoint's stop should be shown:\n%s\n%s" \
        % (_screen(w), _stand_in_log(tmp_path))
    assert "stop won" in _stand_in_log(tmp_path), _stand_in_log(tmp_path)
    _assert_held_still(w, HELD_PASS, "the stop that won")
    _assert_solid(w, HELD_SET_LINE, "set at the stop that won")
    return HELD_PASS


def _resumes_once_from(w, tmp_path, key, line, n):
    """@key from the stop: the program stops on @line with n at @n, and
    gdb was sent one command for it, or two when the first was answered by
    a SIGINT kept from the race."""
    w.key(*key, delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) == line and
                     _watch_number(w, "n") == n, STEP_TIMEOUT_S), \
        "the program should stop on line %d with n at %d:\n%s\n%s" \
        % (line, n, _screen(w), _stand_in_log(tmp_path))
    _assert_held_still(w, n, "on line %d" % line)


def _its_own_sigint_is_shown(w, tmp_path):
    """With every breakpoint off, Continue: the SIGINT the program raises
    itself is the user's stop, not a left-over interrupt to run past."""
    for line in (HELD_LOOP_LINE, HELD_SET_LINE):
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.6)
    assert not _breakpoint_lines(w), _screen(w)
    before = _stand_in_log(tmp_path)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: GDB_SIGNAL_REPORT in _screen(w),
                     STEP_TIMEOUT_S), \
        "the program's own SIGINT should stop it:\n%s\n%s" \
        % (_screen(w), _stand_in_log(tmp_path))
    sent = _stand_in_log(tmp_path)[len(before):]
    assert sent.count("CMD c\n") == 1, \
        "that stop must not be run past:\n%s" % sent
    w.key("\r", delay=0.8)


# @scenario SC-debug-07
@pytest.mark.parametrize("mode", ["quit", "quit-same"])
def test_an_interrupt_answered_at_gdbs_prompt_is_taken_back(tmp_path, mode):
    """The program reaches its breakpoint just before the interrupt a
    toggle sends, and gdb answers that interrupt at its prompt with "Quit"
    and one more prompt, in a read of its own or with the stop.  The stop
    is the user's and nothing runs on; every later answer belongs to its
    own command (F8, Continue, the watch); and a SIGINT the program raises
    itself later is shown, not taken for that interrupt."""
    _need("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    with WpeSession(str(tmp_path), GDB_HELD_RACE_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stand_in(tmp_path, mode)) as w:
        n = _the_stop_wins_the_race(w, tmp_path)
        _resumes_once_from(w, tmp_path, (F8,), HELD_NEXT_LINE, n + 1)
        _resumes_once_from(w, tmp_path, (F8,), HELD_SET_LINE, n + 3)
        _resumes_once_from(w, tmp_path, (CTRL_G, "r"), HELD_LOOP_LINE,
                           n + HELD_PASS)
        _its_own_sigint_is_shown(w, tmp_path)


# @scenario SC-debug-07
@pytest.mark.parametrize("key", ["F8", "Continue"])
def test_an_interrupt_gdb_reports_at_the_next_resume_is_not_shown(tmp_path,
                                                                   key):
    """The program reaches its breakpoint just before the interrupt a
    toggle sends, and gdb keeps that SIGINT for the program: it reports it
    at the next F8 or Continue, before the program moved.  The user asked
    for the step or the Continue, not for that stop: the command is sent
    again and the program stops where it would have."""
    _need("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    with WpeSession(str(tmp_path), GDB_HELD_RACE_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stand_in(tmp_path, "late")) as w:
        n = _the_stop_wins_the_race(w, tmp_path)
        if key == "F8":
            _resumes_once_from(w, tmp_path, (F8,), HELD_NEXT_LINE, n + 1)
            sent = "CMD n\n"
        else:
            _resumes_once_from(w, tmp_path, (CTRL_G, "r"), HELD_SET_LINE,
                               n + 3)
            sent = "CMD c\n"
        log = _stand_in_log(tmp_path)
        assert "SIGINT reported at the resume" in log, log
        assert log.split("stop won")[1].count(sent) == 2, \
            "the command should have gone out again once:\n%s" % log


# pdb puts its own SIGINT handler back at every continue, so the script sets
# its handler while it runs, as a program that installs one late does.  The
# program waits at the gate (tests/program_gate.py): the interrupt lands in
# the gate's poll, which is a sleep, as it did in the sleep this replaces.
PY_OWN_SIGINT_PROG_FMT = (
    "import os, signal, time\n"
    "def own(sig, frame):\n"
    "    print('%s', flush=True)\n"
    "n = 0\n"
    "while True:\n"
    "    signal.signal(signal.SIGINT, own)\n"
    "    " + program_gate.MARKER + "\n"
    "    n += 1\n"
    "    m = n\n"
)
PY_OWN_SIGINT_PROG = PY_OWN_SIGINT_PROG_FMT % "own handler"
# The same script, whose handler names the exception pdb's own answer to an
# interrupt names.
PY_OWN_SIGINT_WORDS_PROG = PY_OWN_SIGINT_PROG_FMT % (
    "own handler: KeyboardInterrupt ignored")
PY_OWN_SIGINT_START_LINE = 4      # n = 0
PY_OWN_SIGINT_TOGGLE_LINE = 8     # n += 1, marked while it sleeps
PY_OWN_SIGINT_STOP_LINE = 9       # m = n, armed: the next stop
OWN_SIGINT_WORDS = "handles SIGURG itself"
OWN_SIGURG = ("signal.SIGINT", "signal.SIGURG")      # the signal the editor sends pdb


# @scenario SC-debug-07
def test_pdb_falls_back_to_the_next_stop_when_the_program_handles_sigurg(
        tmp_path):
    """A script with its own SIGURG handler is not stopped by the interrupt:
    the breakpoint set while it runs is applied at its next stop, and the
    status row says why it did not take effect at once."""
    _pdb_own_sigint_falls_back(tmp_path, PY_OWN_SIGINT_PROG.replace(*OWN_SIGURG))


# @scenario SC-debug-07
def test_pdb_own_handler_that_names_keyboardinterrupt_is_still_told(
        tmp_path):
    """The script's own SIGURG handler prints "KeyboardInterrupt", the word
    pdb's answer to an interrupt at its prompt holds.  What the script
    printed is not pdb's answer: the status row still says the script
    handles the signal itself, and the change still waits for its next stop."""
    _pdb_own_sigint_falls_back(tmp_path, PY_OWN_SIGINT_WORDS_PROG.replace(*OWN_SIGURG))


# @scenario SC-debug-07
def test_pdb_takes_a_breakpoint_at_once_when_the_program_handles_sigint(tmp_path):
    """A script with its own Ctrl-C handler: the breakpoint set while it runs
    stops it at that very pass, and its handler is not run."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(PY_OWN_SIGINT_PROG, "py"), filename="p.py",
                    wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, PY_OWN_SIGINT_START_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: gate.has_arrived(1), LIVE_STOP_TIMEOUT_S), _screen(w)
        _go_to_line(w, PY_OWN_SIGINT_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        _assert_solid(w, PY_OWN_SIGINT_TOGGLE_LINE, "while the script runs")
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_OWN_SIGINT_TOGGLE_LINE
                         and OWN_SIGINT_WORDS not in _bottom_row(w)
                         and "own handler" not in _screen(w).replace("print('own handler", ""),
                         LIVE_STOP_TIMEOUT_S), _screen(w)


def _pdb_own_sigint_falls_back(tmp_path, prog):
    """Run @prog, whose own SIGINT handler takes the interrupt a breakpoint
    change sends while it sleeps: the change is applied at its next stop and
    the status row says why."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(prog, "py"), filename="p.py",
                    wait=1.5) as w:
        _go_to_line(w, PY_OWN_SIGINT_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _stop_on_a_breakpoint_at(w, PY_OWN_SIGINT_START_LINE,
                                 START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        gate.open(1)                     # the first pass, to its breakpoint
        assert _wait_for(w, lambda: _mark_line(w) == PY_OWN_SIGINT_STOP_LINE,
                         LIVE_STOP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.3)    # into the gate
        _go_to_line(w, PY_OWN_SIGINT_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        assert _mark_line(w) is None, \
            "the program should still wait, unmarked:\n%s" % _screen(w)
        gate.open(2)                     # the next stop, where the change applies
        assert _wait_for(w, lambda: _mark_line(w) == PY_OWN_SIGINT_STOP_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "the program should stop at its next breakpoint (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        assert _wait_for(w, lambda: OWN_SIGINT_WORDS in _bottom_row(w),
                         HOLLOW_WAIT_S), \
            "the status row should say the program handles Ctrl-C:\n%s" \
            % _screen(w)
        _assert_solid(w, PY_OWN_SIGINT_TOGGLE_LINE, "at that stop")
        w.key(CTRL_G, "r", delay=0.5)
        gate.open(3)
        assert _wait_for(w, lambda: _mark_line(w) ==
                         PY_OWN_SIGINT_TOGGLE_LINE, LIVE_STOP_TIMEOUT_S), \
            "the next pass should stop on line %d (mark on %s):\n%s" \
            % (PY_OWN_SIGINT_TOGGLE_LINE, _mark_line(w), _screen(w))


XWPERC_DEFAULT_SCHEME = "[Color/Term]\net : 11 4\ndb : 0 1\n"
XWPERC_WITH_DU = "[Color/Term]\net : 11 4\ndb : 0 1\ndu : 13 4\n"
HOLLOW_DEFAULT = ("red", False, "blue")     # du = 1 on 4
HOLLOW_SEEDED = ("magenta", True, "blue")   # du = 13 on 4


def _write_xwperc(home, text):
    d = os.path.join(home, ".config", "xwpe")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "xwperc"), "w") as fh:
        fh.write(text)


def _hollow_cell(w, line):
    """(fg, bold, bg) of the first text cell of the hollow @line."""
    row = w.screen.buffer[w.row_of_source_line(line)]
    for x in range(1, w.screen.columns - 1):
        if row[x].data.strip():
            return (row[x].fg, row[x].bold, row[x].bg)
    return None


def _hollow_line_of_a_running_gdb(w, fg=UNCONFIRMED_BREAKPOINT_FG):
    """Step over gdb's program's long sleep, set a breakpoint on its tail
    line while that step runs, and return that line: hollow, in the text
    colour @fg, since a change made during a step waits for its stop."""
    case = BRK_RUN_CASES["gdb"]
    _stop_on_a_breakpoint_at(w, case["break"], case["start_s"])
    for line in range(case["break"] + 1, GDB_SLEEP_LINE + 1):
        assert _step(w, F8, line), \
            "F8 should mark line %d (mark on %s):\n%s" \
            % (line, _mark_line(w), _screen(w))
    w.key(F8, delay=0.5)                     # over sleep(600)
    _wait_for_the_pause_bar(w)
    _go_to_line(w, case["tail"])
    w.key(CTRL_G, "b", delay=0.6)
    _assert_hollow(w, case["tail"], "while the program runs", fg)
    return case["tail"]


# @scenario SC-debug-07
def test_an_xwperc_without_du_keeps_the_default_hollow_colour(tmp_path):
    """A colour file that never heard of the unconfirmed-breakpoint entry
    leaves its default: the bar's red as the text colour on the editor's
    blue."""
    _need("gcc", "gdb")
    _write_xwperc(str(tmp_path), XWPERC_DEFAULT_SCHEME)
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=1.5) as w:
        line = _hollow_line_of_a_running_gdb(w)
        assert _hollow_cell(w, line) == HOLLOW_DEFAULT, \
            "the hollow line should be red on blue, got %r:\n%s" \
            % (_hollow_cell(w, line), _screen(w))
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
def test_du_in_xwperc_recolours_the_hollow_breakpoint(tmp_path):
    """The du entry of a colour file sets the unconfirmed breakpoint's
    colours."""
    _need("gcc", "gdb")
    _write_xwperc(str(tmp_path), XWPERC_WITH_DU)
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=1.5) as w:
        line = _hollow_line_of_a_running_gdb(w, HOLLOW_SEEDED[0])
        assert _hollow_cell(w, line) == HOLLOW_SEEDED, \
            "the hollow line should follow du, got %r:\n%s" \
            % (_hollow_cell(w, line), _screen(w))
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
def test_a_breakpoint_set_while_running_turns_solid_while_it_runs_under_scala(
        tmp_path):
    """The same under the Scala adapter."""
    _need("scala-cli")
    workdir = str(tmp_path)
    try:
        with WpeSession(workdir, SCALA_PAUSE_PROG, filename="p.scala",
                        wait=2.0) as w:
            _run_into_the_program(w, SCALA_PAUSE_LINES[0],
                                  SCALA_START_TIMEOUT_S)
            _go_to_line(w, SCALA_TAIL_LINE)
            w.key(CTRL_G, "b", delay=0.6)
            _assert_solid(w, SCALA_TAIL_LINE, "while the program runs")
            w.key(*CTRL_G_I, delay=0.5)
            assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                             PAUSE_TIMEOUT_S), \
                "Ctrl-G I should stop the program:\n%s" % _screen(w)
            _assert_solid(w, SCALA_TAIL_LINE, "after the stop")
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


SCALA_TAIL_LINE = 7        # println(n), past the loop


# @scenario SC-debug-07
def test_a_breakpoint_set_while_running_stops_the_program_there_under_scala(
        tmp_path):
    """The same as the other adapters' row under the Scala adapter: a mark
    set on the loop's body while the program runs stops it there.  The
    session ends with Debug > Quit, leaving no program behind."""
    _need("scala-cli")
    workdir = str(tmp_path)
    body = SCALA_PAUSE_LINES[1][1]          # n += 1
    try:
        with WpeSession(workdir, SCALA_PAUSE_PROG, filename="p.scala",
                        wait=2.0) as w:
            _run_into_the_program(w, SCALA_PAUSE_LINES[0],
                                  SCALA_START_TIMEOUT_S)
            _go_to_line(w, body)
            w.key(CTRL_G, "b", delay=0.6)
            _assert_stops_on(w, body, "under Scala")
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


# ---- watches changed while the program runs ----
#
# The debugger reads no command while the program runs, so a watch added,
# edited or deleted then is listed at once and read at the next stop; the
# stop the editor makes to apply a breakpoint is not such a stop.

WATCH_LATER_WORDS = "(at the next stop)"
WATCH_EDITED_EXPR = "n+1"
WATCH_LIVE_SHOWN_S = 5            # the list changes at once, not at a stop
WATCH_EDIT_KEYS = (CTRL_G, "e")
WATCH_DELETE_KEYS = (CTRL_G, "d")
WATCH_REMOVE_ALL_KEYS = (CTRL_G, "a")
WATCH_ADAPTER_CASE = "lldb-dap"
# Edit and Delete on a line debugger and two adapters of different makers;
# Remove All on gdb, pdb (its own interrupt) and an adapter.
WATCH_EDIT_CASES = ("gdb", WATCH_ADAPTER_CASE, "dlv", "jdb", "a68g", "pdb",
                    "gdb-dap")
WATCH_REMOVE_ALL_CASES = ("gdb", "pdb", WATCH_ADAPTER_CASE, "jdb", "a68g",
                          "dlv", "gdb-dap")


def _watch_waits_for_the_stop(w, expr):
    """The Watches window lists @expr with the words for a value to come."""
    return _wait_for(w, lambda: _watch_is_waiting(w, expr),
                     WATCH_LIVE_SHOWN_S)


def _watch_is_waiting(w, expr):
    """A row of the screen lists @expr with the words for a value to come."""
    words = "%s: %s" % (expr, WATCH_LATER_WORDS)
    return any(words in row for row in w.display(drain=0))


def _watch_has_a_value(w, expr):
    """The Watches window (the rows below its title) shows @expr with a
    value, that is with any text but the words for a value to come."""
    pat = re.compile(r"^%s: (\S.*)$" % re.escape(expr))
    below = False
    for row in w.display(drain=0):
        if " Watches " in row:
            below = True
            continue
        m = pat.match(row[1:].rstrip(" x^av"))
        if below and m:
            return m.group(1) != WATCH_LATER_WORDS
    return False


def _pause_and_see_the_watch_filled(w, expr):
    """Pause the program; the stop reads @expr."""
    w.key(*CTRL_G_I, delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) is not None, PAUSE_TIMEOUT_S), \
        "Ctrl-G I should stop the program:\n%s" % _screen(w)
    _watches_on_top(w)
    assert _wait_for(w, lambda: _watch_has_a_value(w, expr),
                     STEP_TIMEOUT_S), \
        "the stop should fill the watch on %s:\n%s" % (expr, _screen(w))


# @scenario SC-debug-10
@pytest.mark.parametrize("debugger", sorted(BRK_LIVE_CASES))
def test_a_watch_added_while_running_shows_at_the_next_stop(tmp_path,
                                                            debugger):
    """A watch made while the program runs is not refused: it is listed at
    once, saying its value comes at the next stop, and a Pause then fills
    it."""
    case = BRK_LIVE_CASES[debugger]
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _add_watch(w, "n")
        assert RUNNING_REFUSAL not in _screen(w), \
            "a watch is no debugger command to refuse:\n%s" % _screen(w)
        assert _watch_waits_for_the_stop(w, "n"), \
            "the watch should wait for the next stop (row %r):\n%s" \
            % (_watch_row(w, "n"), _screen(w))
        _pause_and_see_the_watch_filled(w, "n")
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-10
@pytest.mark.parametrize("debugger", WATCH_EDIT_CASES)
def test_a_watch_edited_and_deleted_while_running(tmp_path, debugger):
    """The entry of a running program's watch is edited (its new text shows
    the words for a value to come) and deleted (it leaves the list), with the
    program still running."""
    case = BRK_LIVE_CASES[debugger]
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _add_watch(w, "n")
        assert _watch_waits_for_the_stop(w, "n"), _screen(w)
        w.key(*WATCH_EDIT_KEYS, delay=0.8)
        w.key(WATCH_EDITED_EXPR, delay=0.2)
        w.key("\r", delay=0.5)
        assert RUNNING_REFUSAL not in _screen(w), _screen(w)
        assert _watch_waits_for_the_stop(w, WATCH_EDITED_EXPR), \
            "the edited watch should wait for the next stop:\n%s" \
            % _screen(w)
        w.key(*WATCH_DELETE_KEYS, delay=0.5)
        assert RUNNING_REFUSAL not in _screen(w), _screen(w)
        assert _wait_for(w, lambda: not _watch_is_waiting(w, WATCH_EDITED_EXPR),
                         WATCH_LIVE_SHOWN_S), \
            "the deleted watch should leave the list:\n%s" % _screen(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-10
@pytest.mark.parametrize("debugger", WATCH_REMOVE_ALL_CASES)
def test_all_watches_removed_while_running(tmp_path, debugger):
    """Remove All watches closes the Watches window of a running program,
    and the next stop opens none."""
    case = BRK_LIVE_CASES[debugger]
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _add_watch(w, "n")
        assert _watch_waits_for_the_stop(w, "n"), _screen(w)
        w.key(*WATCH_REMOVE_ALL_KEYS, delay=0.6)
        assert RUNNING_REFUSAL not in _screen(w), _screen(w)
        assert _wait_for(w, lambda: " Watches " not in _screen(w),
                         WATCH_LIVE_SHOWN_S), \
            "Remove All should close the Watches window:\n%s" % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) is not None,
                         PAUSE_TIMEOUT_S), _screen(w)
        assert " Watches " not in _screen(w), \
            "no Watches window should come back:\n%s" % _screen(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-10
def test_watches_edited_deleted_and_removed_while_running_under_scala(
        tmp_path):
    """The Scala adapter's running program: a watch is edited (its new text
    shows the words for a value to come), deleted (it leaves the list), and
    Remove All closes the Watches window, with the program running; the next
    stop opens no Watches window."""
    _need("scala-cli")
    workdir = str(tmp_path)
    try:
        with WpeSession(workdir, SCALA_PAUSE_PROG, filename="p.scala",
                        wait=2.0) as w:
            _run_into_the_program(w, SCALA_PAUSE_LINES[0],
                                  SCALA_START_TIMEOUT_S)
            _add_watch(w, "n")
            assert _watch_waits_for_the_stop(w, "n"), _screen(w)
            w.key(*WATCH_EDIT_KEYS, delay=0.8)
            w.key(WATCH_EDITED_EXPR, delay=0.2)
            w.key("\r", delay=0.5)
            # with the refusal: we_debug.c e_d_refuse_while_running
            assert RUNNING_REFUSAL not in _screen(w), _screen(w)
            assert _watch_waits_for_the_stop(w, WATCH_EDITED_EXPR), \
                "the edited watch should wait for the next stop:\n%s" \
                % _screen(w)
            w.key(*WATCH_DELETE_KEYS, delay=0.5)
            # with the refusal: we_debug.c e_d_refuse_while_running
            assert RUNNING_REFUSAL not in _screen(w), _screen(w)
            assert _wait_for(w, lambda: not _watch_is_waiting(
                w, WATCH_EDITED_EXPR), WATCH_LIVE_SHOWN_S), \
                "the deleted watch should leave the list:\n%s" % _screen(w)
            _add_watch(w, "n")
            assert _watch_waits_for_the_stop(w, "n"), _screen(w)
            w.key(*WATCH_REMOVE_ALL_KEYS, delay=0.6)
            assert _wait_for(w, lambda: " Watches " not in _screen(w),
                             WATCH_LIVE_SHOWN_S), \
                "Remove All should close the Watches window:\n%s" \
                % _screen(w)
            w.key(*CTRL_G_I, delay=0.5)
            assert _wait_for(w, lambda: _mark_line(w) is not None,
                             PAUSE_TIMEOUT_S), _screen(w)
            # with the stop opening no Watches window: we_debug.c e_d_watch_clear_apply
            assert " Watches " not in _screen(w), \
                "no Watches window should come back:\n%s" % _screen(w)
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


# @scenario SC-debug-18
def test_debug_quit_while_the_program_runs_under_scala(tmp_path):
    """Debug > Quit ends the Scala session while the program runs: the
    program JVM the build server ran for it is gone."""
    _need("scala-cli")
    workdir = str(tmp_path)
    try:
        with WpeSession(workdir, SCALA_PAUSE_PROG, filename="p.scala",
                        wait=2.0) as w:
            _run_into_the_program(w, SCALA_PAUSE_LINES[0],
                                  SCALA_START_TIMEOUT_S)
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


# @scenario SC-debug-01
def test_f7_steps_into_a_called_function_under_scala(tmp_path):
    """F7 on a call stops inside the called function under the Scala
    adapter."""
    _need("scala-cli")
    workdir = str(tmp_path)
    try:
        with WpeSession(workdir, GOTO_SCALA, filename="p.scala",
                        wait=2.0) as w:
            _f7_into_the_callee(w, 7, "val r = v * v", SCALA_START_TIMEOUT_S)
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


# gdb answers the watch with a value, or, stopped where n is not in scope (the
# hidden stop lands inside sleep), with "No symbol"; both count.  "p n" on the
# line interface; on the machine interface a numbered record with a number for
# a value.
GDB_WATCH_ANSWER = re.compile(
    r'\(gdb\) (?:\$\d+ = |[^\n]*No symbol "n" in current context)'
    r'|^\d+\^done,value="-?\d+"$'
    r'|^\d+\^error,msg="No symbol \\"n\\" in current context', re.M)


def _gdb_watch_answers(tmp_path):
    """How many times gdb has answered the watch so far."""
    log = tmp_path / GDB_LOG_NAME
    if not log.exists():
        return 0
    return len(GDB_WATCH_ANSWER.findall(log.read_text(errors="replace")))


# @scenario SC-debug-10
def test_a_sync_stop_evaluates_no_watch(tmp_path):
    """The stop the editor makes to tell gdb a breakpoint set while the
    program runs is hidden: it reads no watch, and the window shows nothing
    new until the program stops for the user."""
    _need("gcc", "gdb")
    (tmp_path / ".gdbinit").write_text(
        GDB_LOG_INIT % (tmp_path / GDB_LOG_NAME))
    case = BRK_LIVE_CASES["gdb"]
    with WpeSession(str(tmp_path), GDB_LIVE_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, case["break"])
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == case["break"],
                         case["start_s"]), _screen(w)
        _add_watch(w, "n")
        _source_window_on_top(w)
        w.key(CTRL_G, "r", delay=0.5)
        _wait_for_the_pause_bar(w)
        w._drain(PAUSE_SETTLE_S)
        before = _gdb_watch_answers(tmp_path)
        assert before >= 1, "the watch should have been read once"
        _go_to_line(w, GDB_TWO_TOGGLE_LINES[0])
        w.key(CTRL_G, "b", delay=0.6)
        assert _wait_for(w, lambda: _mark_line(w) in GDB_TWO_TOGGLE_LINES,
                         LIVE_STOP_TIMEOUT_S), _screen(w)
        assert _gdb_sigint_reports(tmp_path) == 1, \
            "the breakpoint should have cost one interrupt:\n%s" % _screen(w)
        w._drain(PAUSE_SETTLE_S)
        assert _gdb_watch_answers(tmp_path) == before + 1, \
            "the user's stop reads the watch once, the sync stop never " \
            "(gdb answered %d times, %d before):\n%s" \
            % (_gdb_watch_answers(tmp_path), before, _screen(w))
        _quit_and_see_the_session_gone(w)


# Programs that end 8 s after their first stop, so a watch added
# while they run is still waiting when they end.
GDB_ENDING_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  long n = 0;\n"
    "  printf(\"READY\\n\");\n"
    "  fflush(stdout);\n"
    "  " + program_gate.MARKER + "\n"
    "  return 0;\n"
    "}\n"
    "\n"
)
RUST_ENDING_PROG = (
    "fn main() {\n"
    "    let n: u64 = 7;\n"
    "    println!(\"ready\");\n"
    "    " + program_gate.MARKER + "\n"
    "    println!(\"{}\", n);\n"
    "}\n"
)
# The pass the program waits for at its gate: n + 1, n being 0 and 7.
WATCH_END_CASES = {
    "gdb": dict(BRK_LIVE_CASES["gdb"], prog=GDB_ENDING_PROG, lang="c", gate_pass=1),
    WATCH_ADAPTER_CASE: dict(BRK_LIVE_CASES[WATCH_ADAPTER_CASE],
                             prog=RUST_ENDING_PROG, lang="rust", gate_pass=8),
}
PROGRAM_END_S = 20                # the debugger's end once the program is let go
WATCH_NO_SESSION_WORDS = "No symbol in current context"   # any watch, no session


def _watch_window_value(w, expr):
    """The text after "@expr: " in the Watches window (below its title, so
    not a source line that reads the same), or None."""
    pat = re.compile(r"^%s: (\S.*)$" % re.escape(expr))
    below = False
    for row in w.display(drain=0):
        if " Watches " in row:
            below = True
            continue
        m = pat.match(row[1:].rstrip(" x^av"))
        if below and m:
            return m.group(1)
    return None


# @scenario SC-debug-10
@pytest.mark.parametrize("debugger", sorted(WATCH_END_CASES))
def test_a_waiting_watch_says_no_next_stop_when_the_program_ends(tmp_path,
                                                                debugger):
    """A watch added while the program runs, which then ends, does not keep
    promising a value "at the next stop": there is none.  It shows what a
    watch shows without a session."""
    gate = program_gate.ProgramGate(tmp_path)
    case = dict(WATCH_END_CASES[debugger])
    case["prog"] = gate.fill(case["prog"], case["lang"])
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _add_watch(w, "n")
        assert _watch_waits_for_the_stop(w, "n"), _screen(w)
        gate.open(case["gate_pass"])     # now the program may end
        _source_window_on_top(w)
        assert _wait_for(w, lambda: "^Brk Pause" not in _bottom_bar(w),
                         PROGRAM_END_S), \
            "the program should have ended:\n%s" % _screen(w)
        w._drain(PAUSE_SETTLE_S)
        _watches_on_top(w)
        assert not _watch_is_waiting(w, "n"), \
            "the program ended; the watch must not wait for a stop " \
            "(row %r):\n%s" % (_watch_window_value(w, "n"), _screen(w))
        assert _watch_window_value(w, "n") == WATCH_NO_SESSION_WORDS, \
            "the watch should read %r without a session:\n%s" \
            % (WATCH_NO_SESSION_WORDS, _screen(w))


WATCH_UNDEFINED_NAME = "nosuchname"   # no variable of C_PROG is called this


# @scenario SC-debug-10
def test_a_watch_on_an_undefined_name_under_gdb_says_no_symbol(tmp_path):
    """gdb answers a print of a name the program does not have without an
    "=": the watch reads the editor's whole "No symbol in current context",
    its first letter included."""
    _need("gcc", "gdb")
    with _c_session(tmp_path) as w:
        _start_c_session(w)
        _add_watch(w, WATCH_UNDEFINED_NAME)
        assert _wait_for(
            w, lambda: _watch_window_value(w, WATCH_UNDEFINED_NAME)
            is not None, STEP_TIMEOUT_S), \
            "the Watches window should list the watch:\n%s" % _screen(w)
        assert _watch_window_value(w, WATCH_UNDEFINED_NAME) == \
            WATCH_NO_SESSION_WORDS, \
            "the watch should read %r:\n%s" \
            % (WATCH_NO_SESSION_WORDS, _screen(w))


# @scenario SC-debug-10
def test_a_watch_added_while_running_shows_at_the_next_stop_under_scala(
        tmp_path):
    """The same under the Scala adapter."""
    _need("scala-cli")
    workdir = str(tmp_path)
    try:
        with WpeSession(workdir, SCALA_PAUSE_PROG, filename="p.scala",
                        wait=2.0) as w:
            _run_into_the_program(w, SCALA_PAUSE_LINES[0],
                                  SCALA_START_TIMEOUT_S)
            _add_watch(w, "n")
            assert _watch_waits_for_the_stop(w, "n"), _screen(w)
            _pause_and_see_the_watch_filled(w, "n")
            _quit_ends_the_scala_program(w, workdir)
    finally:
        _kill_jvm_programs_in(workdir)


# @scenario SC-debug-07
def test_the_colours_dialog_samples_the_unconfirmed_breakpoint(tmp_path):
    """Options > Adjust Colors > Editor Colors shows a sample line for the
    unconfirmed breakpoint below the confirmed one's: red text on the
    editor's blue, where the confirmed sample is the solid red bar."""
    with WpeSession(str(tmp_path), C_PROG, filename="p.c", wait=1.5) as w:
        w.menu(ALT.OPTIONS, "a", delay=0.8)
        w.key("\r", delay=0.8)
        disp = w.display()
        rows = {name: y for y, line in enumerate(disp)
                for name in ("This is a Breakpoint", "An unconfirmed")
                if name in line}
        assert len(rows) == 2, \
            "the dialog should show both samples:\n%s" % "\n".join(disp)
        solid = w.screen.buffer[rows["This is a Breakpoint"]][
            disp[rows["This is a Breakpoint"]].index("This")]
        hollow = w.screen.buffer[rows["An unconfirmed"]][
            disp[rows["An unconfirmed"]].index("An unconfirmed")]
        assert solid.bg == "red", \
            "the confirmed sample should be the red bar, got %r" % solid.bg
        assert (hollow.fg, hollow.bg) == ("red", "blue"), \
            "the unconfirmed sample should be red on blue, got %r on %r" \
            % (hollow.fg, hollow.bg)


# A Java program that spins on one line and prints a tick now and then: a
# breakpoint on JDB_HOT_BODY_LINE is reached again within microseconds, and
# the ticks growing in Messages show the program was never held.
JDB_HOT_BREAK_LINE = 4            # System.out.println("ready");
JDB_HOT_BODY_LINE = 6             # n++;
JDB_HOT_TICK_EVERY = 20000000
JDB_HOT_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        long n = 0;\n"
    "        System.out.println(\"ready\");\n"
    "        while (true) {\n"
    "            n++;\n"
    "            if (n %% %dL == 0) {\n"
    "                System.out.println(\"tick \" + n);\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "}\n" % JDB_HOT_TICK_EVERY
)
JDB_HOT_CASE = dict(BRK_LIVE_CASES["jdb"], prog=JDB_HOT_PROG,
                    break_at=JDB_HOT_BREAK_LINE, body=JDB_HOT_BODY_LINE)
JDB_TICK_RE = re.compile(r"^tick (\d+)$")
JDB_GATE_INPUT_LOG = "jdb-input.log"
JDB_GATE_BIN_DIR = "gatejdb"
JDB_BATCH_WATCH_S = 4             # a stop on the line would have come by now
JDB_TICKS_WATCH_S = 3             # ticks must have grown over this time
JDB_REAL_ROUNDS = 8               # on and off again, with the real jdb
JDB_REAL_GAP_S = 0.0              # between the two writes of a round

# A jdb that runs the real one and records every line the editor sends it.
# With HOLD set it also acts the way a busy VM does: once a "stop at" for
# the hot line has gone in, jdb's report of the hit is kept back until the
# editor's "clear" has been read, so the hit always comes before the clear
# is taken.
FAKE_JDB_GATE = r'''#!%(python)s -I
import os, subprocess, sys, threading
REAL = %(real)r
LOG = %(log)r
HOLD = %(hold)r
GATE_LINE = ":%(line)d"
HIT = b"Breakpoint hit"
GATE_WAIT_S = 30
child = subprocess.Popen([REAL] + sys.argv[1:], stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         bufsize=0)
lock = threading.Lock()
held = []
state = {"armed": False, "holding": False}


def emit(data):
    os.write(1, data)


def release():
    with lock:
        state["holding"] = False
        state["armed"] = False
        data = b"".join(held)
        del held[:]
    if data:
        emit(data)


def pump():
    while True:
        data = os.read(child.stdout.fileno(), 4096)
        if not data:
            break
        with lock:
            if state["holding"]:
                held.append(data)
                continue
            at = data.find(HIT)
            if HOLD and state["armed"] and at >= 0:
                state["holding"] = True
                if at:
                    emit(data[:at])
                held.append(data[at:])
                threading.Timer(GATE_WAIT_S, release).start()
                continue
        emit(data)
    os._exit(child.wait())


threading.Thread(target=pump, daemon=True).start()
while True:
    raw = sys.stdin.buffer.readline()
    if not raw:
        break
    text = raw.decode(errors="replace")
    with open(LOG, "a") as log:
        log.write(text)
    if text.startswith("stop at ") and text.rstrip().endswith(GATE_LINE):
        state["armed"] = True
    child.stdin.write(raw)
    if text.startswith("clear "):
        release()
child.stdin.close()
os._exit(child.wait())
'''


def _gate_jdb_env(tmp_path, hold):
    """The environment of a session whose jdb is FAKE_JDB_GATE, logging
    what the editor sends to JDB_GATE_INPUT_LOG, and keeping back a hit
    until its clear when @hold."""
    bindir = tmp_path / JDB_GATE_BIN_DIR
    bindir.mkdir()
    _write_script(bindir / "jdb", FAKE_JDB_GATE % {
        "python": sys.executable, "real": shutil.which("jdb"),
        "log": str(tmp_path / JDB_GATE_INPUT_LOG), "hold": hold,
        "line": JDB_HOT_BODY_LINE})
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}


def _gate_jdb_session(tmp_path, hold):
    """The editor on JDB_HOT_PROG with the gate in front of jdb."""
    _need("jdb", "javac")
    return WpeSession(str(tmp_path), JDB_HOT_PROG, filename="P.java",
                      wait=1.5, env_extra=_gate_jdb_env(tmp_path, hold))


def _jdb_inputs(tmp_path):
    """The lines the editor has sent jdb so far."""
    log = tmp_path / JDB_GATE_INPUT_LOG
    if not log.exists():
        return []
    return log.read_text(errors="replace").splitlines()


def _last_tick(w):
    """The highest tick the program has printed that Messages shows."""
    ticks = [int(m.group(1)) for m in
             (JDB_TICK_RE.match(line) for line in _messages_lines(w)) if m]
    return max(ticks) if ticks else 0


def _assert_the_program_runs_on(w, what):
    """No stop was shown and the program's ticks keep growing."""
    before = _last_tick(w)
    assert _never_marked_at(w, JDB_HOT_BODY_LINE, JDB_TICKS_WATCH_S), \
        "%s: the program must not stop on line %d:\n%s" \
        % (what, JDB_HOT_BODY_LINE, _screen(w))
    assert PAUSED_LINE not in _bottom_row(w), \
        "%s: nothing should be shown as paused:\n%s" % (what, _screen(w))
    assert "^Brk Pause" in _bottom_bar(w), \
        "%s: the program should still run:\n%s" % (what, _screen(w))
    assert _last_tick(w) > before, \
        "%s: the program's ticks stopped at %d:\n%s" \
        % (what, before, _screen(w))


# @scenario SC-debug-07
def test_a_jdb_mark_set_and_removed_in_one_batch_sends_nothing(tmp_path):
    """Two toggles of one line typed together while the program runs reach
    jdb as their net change, which is none: it is sent no "stop at" for the
    line, so a loop passing it a million times a second cannot stop there
    before the removal follows."""
    case = JDB_HOT_CASE
    with _gate_jdb_session(tmp_path, hold=False) as w:
        _run_into_the_program(w, case["break_at"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G + "b" + CTRL_G + "b", delay=0.6)
        assert case["body"] not in \
            _breakpoint_lines(w) + _unconfirmed_lines(w), \
            "toggled twice, the line should be unmarked:\n%s" % _screen(w)
        w._drain(JDB_BATCH_WATCH_S)
        assert not [c for c in _jdb_inputs(tmp_path)
                    if c.startswith("stop at ") and
                    c.endswith(":%d" % case["body"])], \
            "jdb must not be sent the line's stop at:\n%s" \
            % "\n".join(_jdb_inputs(tmp_path))
        _assert_the_program_runs_on(w, "a mark set and removed in a batch")
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
@pytest.mark.parametrize("debugger", ["gdb", "dlv"])
def test_a_mark_set_and_removed_in_one_batch_arms_nothing_under(tmp_path,
                                                                debugger):
    """The same two toggles in one batch under gdb and an adapter: the
    program keeps running and never stops on the line."""
    case = BRK_LIVE_CASES[debugger]
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G + "b" + CTRL_G + "b", delay=0.6)
        assert case["body"] not in \
            _breakpoint_lines(w) + _unconfirmed_lines(w), \
            "toggled twice, the line should be unmarked:\n%s" % _screen(w)
        assert _never_marked_at(w, case["body"], JDB_BATCH_WATCH_S), \
            "the program must not stop on line %d:\n%s" \
            % (case["body"], _screen(w))
        assert "^Brk Pause" in _bottom_bar(w), _screen(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
def test_a_gdb_mark_set_and_removed_in_one_batch_costs_no_interrupt(tmp_path):
    """gdb is interrupted to be told of a breakpoint; two toggles that
    cancel in one batch need no interrupt, so it reports no SIGINT stop."""
    _need("gcc", "gdb")
    (tmp_path / ".gdbinit").write_text(
        GDB_LOG_INIT % (tmp_path / GDB_LOG_NAME))
    case = BRK_LIVE_CASES["gdb"]
    with WpeSession(str(tmp_path), GDB_LIVE_PROG, filename="p.c",
                    wait=1.5) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G + "b" + CTRL_G + "b", delay=0.6)
        w._drain(PAUSE_SETTLE_S)
        assert _gdb_sigint_reports(tmp_path) == 0, \
            "the toggles cancel: gdb should not be interrupted:\n%s" \
            % _screen(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
def test_a_jdb_stale_breakpoint_hit_is_not_shown(tmp_path):
    """A mark set, and removed in a later batch, while the program spins on
    its line: jdb reports the hit before it has taken the clear, and the
    hit is not shown.  No mark, no Paused, and the program goes on."""
    case = JDB_HOT_CASE
    with _gate_jdb_session(tmp_path, hold=True) as w:
        _run_into_the_program(w, case["break_at"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G + "b", CTRL_G + "b", delay=0.3)
        assert case["body"] not in \
            _breakpoint_lines(w) + _unconfirmed_lines(w), \
            "toggled twice, the line should be unmarked:\n%s" % _screen(w)
        assert [c for c in _jdb_inputs(tmp_path)
                if c.startswith("stop at ") and
                c.endswith(":%d" % case["body"])], \
            "the two batches should each have gone to jdb:\n%s" \
            % "\n".join(_jdb_inputs(tmp_path))
        _assert_the_program_runs_on(w, "a stale hit")
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-07
def test_a_jdb_stale_hit_is_not_shown_with_the_real_jdb(tmp_path):
    """The two toggles written back to back, JDB_REAL_ROUNDS times, with
    the real jdb and nothing held back: the user is never shown a stop on
    the line.  Written this close they reach the editor as one burst and
    jdb is sent nothing for the line; the hit jdb reports before it takes
    a clear is the gate row's case above.  With a pause between the two,
    jdb can stop on the line while it is still marked, and that stop is
    rightly the user's."""
    case = JDB_HOT_CASE
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_HOT_PROG, filename="P.java",
                    wait=1.5) as w:
        _run_into_the_program(w, case["break_at"], case["start_s"])
        _go_to_line(w, case["body"])
        for round_no in range(JDB_REAL_ROUNDS):
            w.key(CTRL_G + "b", delay=JDB_REAL_GAP_S)
            w.key(CTRL_G + "b", delay=0.3)
            assert _mark_line(w) != case["body"], \
                "round %d: a stop was shown on the removed line:\n%s" \
                % (round_no, _screen(w))
        _assert_the_program_runs_on(w, "on and off again")
        _quit_and_see_the_session_gone(w)


# jdb can write its answer to a "stop at" sent while the program runs into
# the middle of its report of the hit, with a prompt before the place:
#     Breakpoint hit: Set breakpoint P:6
#     main[1] "thread=main", P.main(), line=6 bci=18
# A jdb that runs the real one and always answers that way, with a pause
# after the first prompt so the editor reads the two parts apart.
JDB_INTERLEAVE_BIN_DIR = "interleavejdb"
JDB_INTERLEAVE_GAP_S = 0.5
FAKE_JDB_INTERLEAVE = r'''#!%(python)s -I
import os, subprocess, sys, threading, time
REAL = %(real)r
SET_LINE = ":%(line)d"
GAP_S = %(gap)r
HIT = b"Breakpoint hit: "
PLACE = b'"thread='
PROMPT = b"main[1] "
child = subprocess.Popen([REAL] + sys.argv[1:], stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         bufsize=0)
state = {"armed": False, "spec": b""}


def pump():
    kept = b""
    while True:
        data = os.read(child.stdout.fileno(), 4096)
        if not data:
            break
        if not state["armed"] and not kept:
            os.write(1, data)
            continue
        kept += data
        place = kept.find(PLACE)
        if kept.find(HIT) < 0 or place < 0 or not kept.endswith(PROMPT):
            continue
        state["armed"] = False
        os.write(1, b"\n" + HIT + b"Set breakpoint " + state["spec"] +
                 b"\n" + PROMPT)
        time.sleep(GAP_S)
        os.write(1, kept[place:])
        kept = b""
    os._exit(child.wait())


threading.Thread(target=pump, daemon=True).start()
while True:
    raw = sys.stdin.buffer.readline()
    if not raw:
        break
    text = raw.decode(errors="replace").rstrip()
    if text.startswith("stop at ") and text.endswith(SET_LINE):
        state["spec"] = text[len("stop at "):].encode()
        state["armed"] = True
    child.stdin.write(raw)
child.stdin.close()
os._exit(child.wait())
'''
FAKE_JDB_INTERLEAVE = program_gate.sleeping_program(
    FAKE_JDB_INTERLEAVE, "the stand-in writes the hit, waits a gap and then "
    "writes the answer inside it: the gap is what the row proves")


# @scenario SC-debug-07
def test_a_jdb_hit_with_the_set_answer_inside_is_marked(tmp_path):
    """A breakpoint set while the program runs, whose hit jdb reports with
    the answer to the "stop at" and a prompt written inside it: the stop is
    read to its place and its line is marked, not taken as a stop on no
    line that leaves the program held with nothing shown."""
    case = BRK_LIVE_CASES["jdb"]
    _need(*case["need"])
    bindir = tmp_path / JDB_INTERLEAVE_BIN_DIR
    bindir.mkdir()
    _write_script(bindir / "jdb", FAKE_JDB_INTERLEAVE % {
        "python": sys.executable, "real": shutil.which("jdb"),
        "line": case["body"], "gap": JDB_INTERLEAVE_GAP_S})
    env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    with WpeSession(str(tmp_path), case["prog"], filename=case["file"],
                    wait=case["wait"], env_extra=env) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G, "b", delay=0.6)
        _assert_stops_on(w, case["body"], "a hit with the answer inside")
        _quit_and_see_the_session_gone(w)


# ---- gdb's answers at a stop, read while the editor keeps its keys ----
#
# tests/stubs/gdb stands in front of the real gdb and holds back one command
# (XWPE_STUB_STALL) until the editor sends another or the test writes to its
# release pipe.  It never waits on a clock, so these rows hold the debugger
# exactly as long as they need to, and the log says when the hold began.

STUBS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stubs")
GDB_STUB_LOG = "gdb-stub.log"
GDB_STUB_RELEASE = "gdb-stub.release"
GDB_ANSWER_TIMEOUT_S = 2          # the deadline row's XWPE_DEBUG_ANSWER_TIMEOUT
WAITING_FOR_GDB = "waiting for gdb"
WAITING_FOR_WHERE = "waiting for gdb to answer `where`"
GDB_DID_NOT_ANSWER = "gdb did not answer `where`"
GDB_STALL_WAIT_S = 20
NOTHING_MORE_S = 3                # a deferred key would have acted by then

# A global, so a watch on it has one value whichever frame gdb is in when a
# `where` is given up on.
GDB_GLOBAL_PROG = (
    "#include <stdio.h>\n"
    "int g = 42;\n"
    "int main(void)\n"
    "{\n"
    "  printf(\"READY\\n\");\n"
    "  return g;\n"
    "}\n"
)
GDB_GLOBAL_BREAK_LINE = 5         # printf("READY\n")

# Four steps in a row, so two typed-ahead F8s have lines to land on.
GDB_STEPS_PROG = (
    "int main(void)\n"
    "{\n"
    "  int x = 1;\n"
    "  x = x + 1;\n"
    "  x = x + 1;\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
GDB_STEPS_BREAK_LINE = 3
GDB_STEPS_AFTER_TWO = 6           # two more F8s from line 4


def _gdb_stub_env(stall, nth=1, extra=None):
    """PATH with the holding gdb first, holding the @nth command that starts
    with @stall.

    The stub stands in front of a real gdb and passes every other command to
    it, so a host with no usable gdb (missing, broken, or switched off by the
    job) skips the row by the tool declaration, naming gdb, instead of
    starting an editor whose debugger ends with "gdb ended unexpectedly"."""
    _need("gdb")
    env = {"PATH": gdb_stub_path(STUBS_DIR) + ":" + os.environ.get("PATH", ""),
           "XWPE_STUB_REAL_GDB": shutil.which(gdb_program()) or "",
           "XWPE_STUB_STALL": stall,
           "XWPE_STUB_STALL_NTH": str(nth)}
    if extra:
        env.update(extra)
    return env


def _gdb_stub_log(tmp_path):
    try:
        with open(str(tmp_path / GDB_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


def _gdb_stub_holds(w, tmp_path, stall):
    """Wait until the stub says it holds the command that starts with
    @stall: the editor is then waiting for gdb's answer."""
    assert _wait_for(w, lambda: ("STALL " + stall) in _gdb_stub_log(tmp_path),
                     GDB_STALL_WAIT_S), \
        "the editor should have sent %r (stub log:\n%s):\n%s" \
        % (stall, _gdb_stub_log(tmp_path), _screen(w))


def _gdb_stub_release(tmp_path):
    """Let the held command go to gdb."""
    with open(str(tmp_path / GDB_STUB_RELEASE), "w") as fh:
        fh.write("go\n")


def _where_held_at_the_first_stop(w, tmp_path):
    """Breakpoint and Ctrl-G R: at the stop gdb is asked `where` for the
    frame to mark, and the stub holds it."""
    _go_to_line(w, GDB_GLOBAL_BREAK_LINE)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    _gdb_stub_holds(w, tmp_path, "where")


# @scenario SC-debug-49
def test_gdb_keys_reach_the_editor_while_it_answers(tmp_path):
    """While gdb has not answered `where` at a stop, Ctrl-G K reaches the
    editor and is refused with the waiting line, which names what gdb is
    answering; no Stack window opens and its letter is not typed into the
    file.  Once gdb answers, the stop is marked as usual."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env("where")) as w:
        _where_held_at_the_first_stop(w, tmp_path)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(w, WAITING_FOR_WHERE, STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for gdb's answer, not ask it:\n%s" \
            % _screen(w)
        w.save(lands=False)         # the Watches window is read-only: no write
        assert wait_until(w, lambda: READ_ONLY_NOTICE_WORDS in _screen(w),
                          tmo=STEP_TIMEOUT_S,
                          what="the read-only notice the save opened"), \
            _screen(w)
        assert w.text() == GDB_GLOBAL_PROG, \
            "a key typed while gdb answered landed in the file:\n%s" \
            % _screen(w)
        _gdb_stub_release(tmp_path)
        stop_waits_behind_notice(w, READ_ONLY_NOTICE_WORDS,
                                 GDB_GLOBAL_BREAK_LINE, STEP_TIMEOUT_S)
        assert _mark_line(w) == GDB_GLOBAL_BREAK_LINE, \
            "once gdb answers the stop should be marked (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


# @scenario SC-debug-49
def test_the_waiting_line_leaves_the_row_when_he_ends_the_session(tmp_path):
    """gdb has not answered `where` and he ends the session: the row names
    the keys again, not a debugger that is gone."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env("where")) as w:
        _where_held_at_the_first_stop(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_GDB, STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "q", delay=0.5)
        assert _wait_for(w, lambda: "F2 Save" in _bottom_bar(w), STEP_TIMEOUT_S), \
            "the row should name the keys once the session is over:\n%s" % _screen(w)


# ---- a breakpoint below a line the user adds moves in the debugger too ----
#
# At a stop the user presses Enter at the start of a line above one of his
# breakpoints: the mark moves down with its code, and the debugger is told,
# so the program stops on the line the margin shows, not on the old one.
# GDB_STEPS_PROG: stopped on line 3, a breakpoint on line 6, Enter on line 4
# moves it to line 7.  tests/stubs/gdb with nothing to hold only passes the
# commands on and logs them, so the row reads what gdb was told.

MOVE_STOP_LINE = GDB_STEPS_BREAK_LINE
MOVE_BRK_LINE = 6
MOVE_ENTER_LINE = 4
MOVE_NEW_LINE = MOVE_BRK_LINE + 1
GDB_LOGGING_STUB = ""             # XWPE_STUB_STALL that holds nothing
# "b /folder/p.c:7" on gdb's line interface, -break-insert "/folder/p.c:7" on
# its machine interface.
BREAK_CHANGE_RE = re.compile(
    r'^CMD (b|d|delete|clear|\d*-break-(insert|delete))\b', re.M)


def _stub_log_from(tmp_path, start):
    """What the stub logged after the first @start characters."""
    return _gdb_stub_log(tmp_path)[start:]


def _enter_above_the_breakpoint(w, line, brk_line, new_line):
    """Enter at the start of @line: the margin then marks @new_line, not
    @brk_line."""
    _go_to_line(w, line)
    w.key("\r", delay=0.6)
    assert _wait_for(w, lambda: new_line in _breakpoint_lines(w)
                     + _unconfirmed_lines(w), STEP_TIMEOUT_S), \
        "the breakpoint should move down to line %d with its code:\n%s" \
        % (new_line, _screen(w))
    assert brk_line not in _breakpoint_lines(w) + _unconfirmed_lines(w), \
        "line %d should have no breakpoint left:\n%s" % (brk_line, _screen(w))


def _two_breakpoints_and_run(w, stop_line, brk_line):
    """Breakpoints on @stop_line and @brk_line, then Ctrl-G R."""
    _go_to_line(w, brk_line)
    w.key(CTRL_G, "b", delay=0.4)
    _go_to_line(w, stop_line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)


def _stopped_on_the_first(w, stop_line, brk_line, start_s):
    """Breakpoints on @stop_line and @brk_line; the session stops on the
    first."""
    _two_breakpoints_and_run(w, stop_line, brk_line)
    assert _wait_for(w, lambda: _mark_line(w) == stop_line, start_s), \
        "Ctrl-G R should stop on line %d:\n%s" % (stop_line, _screen(w))


def _continue_stops_on(w, line, timeout):
    """Ctrl-G R from a stop: the program stops on @line."""
    w.key(CTRL_G, "r", delay=0.5)
    assert _wait_for(w, lambda: _mark_line(w) == line, timeout), \
        "Ctrl-G R should stop on the moved breakpoint, line %d (mark on " \
        "%s):\n%s" % (line, _mark_line(w), _screen(w))


# @scenario SC-buffer-04
def test_enter_above_a_breakpoint_at_a_stop_moves_it_in_gdb(tmp_path):
    """Stopped under gdb, Enter above a breakpoint moves it down with its
    line.  The running program has that line where it was built, so gdb is
    told nothing new, and the next Ctrl-G R stops on the line the user sees
    the mark on.  It used to stop on the old line of the screen."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_STEPS_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env(GDB_LOGGING_STUB)) as w:
        _stopped_on_the_first(w, MOVE_STOP_LINE, MOVE_BRK_LINE,
                              START_TIMEOUT_S)
        before = len(_gdb_stub_log(tmp_path))
        _enter_above_the_breakpoint(w, MOVE_ENTER_LINE, MOVE_BRK_LINE,
                                    MOVE_NEW_LINE)
        _continue_stops_on(w, MOVE_NEW_LINE, STEP_TIMEOUT_S)
        told = _stub_log_from(tmp_path, before)
        assert not BREAK_CHANGE_RE.search(told), \
            "the program's breakpoint has not moved (told:\n%s)" % told


# @scenario SC-buffer-04
def test_a_breakpoint_moved_while_gdb_answers_is_told_after_the_answer(
        tmp_path):
    """Enter above a breakpoint while gdb has not answered `where` at a stop:
    the line moves at once and nothing is sent to gdb, neither out of turn nor
    after its answer, since the program's line has not moved.  Ctrl-G R stops
    on the line the user sees the mark on."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_STEPS_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env("where")) as w:
        _two_breakpoints_and_run(w, MOVE_STOP_LINE, MOVE_BRK_LINE)
        _gdb_stub_holds(w, tmp_path, "where")
        w.key(ALT_1, delay=0.5)       # the run left Messages on top
        _enter_above_the_breakpoint(w, MOVE_ENTER_LINE, MOVE_BRK_LINE,
                                    MOVE_NEW_LINE)
        assert "RELEASE" not in _gdb_stub_log(tmp_path), \
            "nothing should reach gdb while it answers `where`:\n%s" \
            % _gdb_stub_log(tmp_path)
        _gdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == MOVE_STOP_LINE,
                         STEP_TIMEOUT_S), \
            "once gdb answers the stop should be marked:\n%s" % _screen(w)
        _continue_stops_on(w, MOVE_NEW_LINE, STEP_TIMEOUT_S)
        log = _gdb_stub_log(tmp_path)
        released = log.find("RELEASE by the test")
        assert released >= 0 and not BREAK_CHANGE_RE.search(log[released:]), \
            "the program's breakpoint has not moved:\n%s" % log


# The same under a debugger that names a breakpoint by its line (pdb) and
# under a debug adapter, given a file's breakpoints as a whole (dlv): stopped
# on "stop", a breakpoint on "brk", Enter at the start of "enter" moves it
# one line down.
PY_MOVE_PROG = (
    "x = 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "print(x)\n"
)
MOVE_CASES = {
    "pdb": {"file": "p.py", "prog": PY_MOVE_PROG, "stop": 2, "enter": 3,
            "brk": 5, "need": ("python3",), "start_s": START_TIMEOUT_S,
            "wait": 1.5, "gomod": False},
    "dlv": {"file": "main.go", "prog": GOTO_GO, "stop": 11, "enter": 12,
            "brk": 13, "need": ("dlv", "go"), "start_s": GOTO_TIMEOUT_S,
            "wait": 2.0, "gomod": True},
}


# @scenario SC-buffer-04
@pytest.mark.parametrize("debugger", sorted(MOVE_CASES))
def test_enter_above_a_breakpoint_at_a_stop_moves_it_under_each_debugger(
        tmp_path, debugger):
    """As under gdb: pdb is told to clear the old line and break on the new
    one, the adapter is given the file's moved list, and Ctrl-G R stops on
    the new line, not the old one."""
    case = MOVE_CASES[debugger]
    _need(*case["need"])
    if case["gomod"]:
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), case["prog"], filename=case["file"],
                    wait=case["wait"]) as w:
        _stopped_on_the_first(w, case["stop"], case["brk"], case["start_s"])
        _enter_above_the_breakpoint(w, case["enter"], case["brk"],
                                    case["brk"] + 1)
        _continue_stops_on(w, case["brk"] + 1, case["start_s"])


# ---- a debugger that stops reading its input: the editor keeps its keys ----
#
# tests/stubs/gdb (XWPE_STUB_FILL_ON_SIGNAL=1) and tests/stubs/full-pipe's
# lldb-dap fill their own input pipe on SIGUSR1 and read nothing more until
# their release pipe is written.  The row fills the pipe at a stop, so the
# next command the user gives finds it full, as behind a debugger stopped by
# the user or an adapter that is wedged.

GDB_STUB_PID = "gdb-stub.pid"
FULL_PIPE_STUBS_DIR = os.path.join(STUBS_DIR, "full-pipe")
DAP_STUB_LOG = "dap-stub.log"
DAP_STUB_RELEASE = "dap-stub.release"
DAP_STUB_PID = "dap-stub.pid"
NOT_READING = "is not reading its input"
STALL_SAYS_QUIT = "Debug > Quit ends it"
DEBUG_MENU_ITEM = "Run/Continue"
MENU_OPENS_S = 5
STALL_SAID_S = 15                 # the writer's 5 s bound plus the loop's slack
FULL_WAIT_S = 10
RELEASE_LINE = b"go\n"


def _stub_pid(tmp_path, name):
    try:
        with open(str(tmp_path / name)) as fh:
            return int(fh.read().strip() or 0)
    except (OSError, ValueError):
        return 0


def _stub_log(tmp_path, name):
    try:
        with open(str(tmp_path / name)) as fh:
            return fh.read()
    except OSError:
        return ""


def _fill_the_stubs_pipe(w, tmp_path, pid_name, log_name):
    """Have the stub fill its input pipe and stop reading; wait until it
    says so."""
    pid = _stub_pid(tmp_path, pid_name)
    assert pid > 0, "the stub did not write its pid"
    procinfo.end_pid(pid, why="the stub's full pipe", sig=signal.SIGUSR1)
    assert _wait_for(w, lambda: "FULL " in _stub_log(tmp_path, log_name),
                     FULL_WAIT_S), \
        "the stub should have filled its pipe:\n%s" \
        % _stub_log(tmp_path, log_name)


def _release_the_stub(tmp_path, release_name):
    """Let the stub read again; nothing when it is gone (a fifo nobody
    reads would block the open)."""
    try:
        fd = os.open(str(tmp_path / release_name),
                     os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return
    try:
        os.write(fd, RELEASE_LINE)
    finally:
        os.close(fd)


def _need_a_pipe_the_stub_can_fill():
    """The stubs fill their own input by opening /proc/self/fd/0 for
    writing, which only Linux allows on a pipe's read end."""
    if not sys.platform.startswith("linux"):
        pytest.skip("the full-pipe stubs reopen their stdin through "
                    "/proc/self/fd/0, Linux only")


def _gdb_full_pipe_env():
    return _gdb_stub_env("", extra={"XWPE_STUB_FILL_ON_SIGNAL": "1"})


def _gdb_full_pipe_at_a_stop(w, tmp_path):
    """Stop at the breakpoint, then have gdb stop reading with its pipe
    full."""
    _go_to_line(w, GDB_STEPS_BREAK_LINE)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == GDB_STEPS_BREAK_LINE,
                     START_TIMEOUT_S), \
        "the stop should be marked (mark on %s):\n%s" \
        % (_mark_line(w), _screen(w))
    _fill_the_stubs_pipe(w, tmp_path, GDB_STUB_PID, GDB_STUB_LOG)


def _the_debug_menu_opens(w):
    """Alt-D opens the Debug menu and Esc closes it: the editor is taking
    keys, not sitting inside a write to the debugger."""
    w.key(ALT.DEBUG, delay=0.6)
    opened = _wait_for(w, lambda: DEBUG_MENU_ITEM in _screen(w), MENU_OPENS_S)
    w.key(ESC, delay=0.5)
    return opened


def _commands_after_the_release(tmp_path):
    """The commands the stub passed on to gdb once it read again."""
    log = _gdb_stub_log(tmp_path)
    after = log.split("RELEASE by the test", 1)
    if len(after) < 2:
        return []
    return [line[len("CMD "):] for line in after[1].splitlines()
            if line.startswith("CMD ")]


# @scenario SC-debug-77
def test_typing_goes_on_when_gdb_stops_reading(tmp_path):
    """gdb stops reading with its input pipe full, and the user presses F8:
    the editor does not wait inside the write.  The status row says gdb is
    not reading its input and that Debug > Quit ends the session, and Quit
    does end it, with nothing of the session left."""
    _need("gcc", "gdb")
    _need_a_pipe_the_stub_can_fill()
    try:
        with WpeSession(str(tmp_path), GDB_STEPS_PROG, filename="p.c",
                        wait=1.5, env_extra=_gdb_full_pipe_env()) as w:
            _gdb_full_pipe_at_a_stop(w, tmp_path)
            w.key(F8, delay=0.3)
            assert _the_debug_menu_opens(w), \
                "the editor should take keys while gdb does not read:\n%s" \
                % _screen(w)
            assert _status_row_says(w, "gdb " + NOT_READING, STALL_SAID_S), \
                "the status row should say gdb is not reading:\n%s" \
                % _screen(w)
            assert STALL_SAYS_QUIT in _bottom_bar(w), _screen(w)
            _quit_and_see_the_session_gone(w)
    finally:
        _release_the_stub(tmp_path, GDB_STUB_RELEASE)


# @scenario SC-debug-59
def test_a_command_typed_while_the_pipe_is_full_is_sent_whole_when_the_child_reads_again(
        tmp_path):
    """F8 while gdb's input pipe is full waits on the editor's queue; once
    gdb reads again the step reaches it whole and in order, the next line
    is marked, and the status row takes the stall line back."""
    _need("gcc", "gdb")
    _need_a_pipe_the_stub_can_fill()
    try:
        with WpeSession(str(tmp_path), GDB_STEPS_PROG, filename="p.c",
                        wait=1.5, env_extra=_gdb_full_pipe_env()) as w:
            _gdb_full_pipe_at_a_stop(w, tmp_path)
            w.key(F8, delay=0.3)
            assert _status_row_says(w, "gdb " + NOT_READING, STALL_SAID_S), \
                "the status row should say gdb is not reading:\n%s" \
                % _screen(w)
            _release_the_stub(tmp_path, GDB_STUB_RELEASE)
            assert _wait_for(w, lambda: _mark_line(w) == GDB_STEPS_BREAK_LINE + 1,
                             STEP_TIMEOUT_S), \
                "the step should land once gdb reads (mark on %s, stub " \
                "log:\n%s):\n%s" % (_mark_line(w), _gdb_stub_log(tmp_path),
                                    _screen(w))
            sent = _commands_after_the_release(tmp_path)
            assert sent[:1] == ["n"], \
                "gdb should read the step first and whole: %r" % sent
            assert NOT_READING not in _bottom_bar(w), \
                "the stall line should be gone once gdb reads:\n%s" \
                % _screen(w)
    finally:
        _release_the_stub(tmp_path, GDB_STUB_RELEASE)


def _dap_full_pipe_env():
    return {"PATH": FULL_PIPE_STUBS_DIR + ":" + os.environ.get("PATH", ""),
            "XWPE_STUB_REAL_ADAPTER": shutil.which("lldb-dap") or "",
            "XWPE_DAP_ADAPTER": "lldb"}


# @scenario SC-debug-77
def test_typing_goes_on_when_the_debug_adapter_stops_reading(tmp_path):
    """lldb-dap stops reading with its input pipe full, and the user
    presses F8: the editor goes on, the status row names the adapter as not
    reading its input, and once it reads again the `next` reaches it whole
    and the step lands on the next line."""
    _need("rustc", "lldb-dap")
    _need_a_pipe_the_stub_can_fill()
    try:
        with WpeSession(str(tmp_path), RUST_PROG, filename="main.rs",
                        wait=2.0, env_extra=_dap_full_pipe_env()) as w:
            _move_down(w, RUST_ONCE_LINE - 1)
            w.key(CTRL_G, "b", delay=0.8)
            w.key(CTRL_G, "r", delay=1.0)
            assert _wait_for(w, lambda: _mark_line(w) == RUST_ONCE_LINE,
                             RUST_START_TIMEOUT_S), _screen(w)
            _fill_the_stubs_pipe(w, tmp_path, DAP_STUB_PID, DAP_STUB_LOG)
            w.key(F8, delay=0.3)
            assert _the_debug_menu_opens(w), \
                "the editor should take keys while the adapter does not " \
                "read:\n%s" % _screen(w)
            assert _status_row_says(w, "lldb-dap " + NOT_READING,
                                    STALL_SAID_S), \
                "the status row should say the adapter is not reading:\n%s" \
                % _screen(w)
            _release_the_stub(tmp_path, DAP_STUB_RELEASE)
            assert _wait_for(w, lambda: _mark_line(w) == RUST_ONCE_LINE + 1,
                             RUST_START_TIMEOUT_S), \
                "the step should land once the adapter reads (mark on %s, " \
                "stub log:\n%s):\n%s" % (_mark_line(w),
                                         _stub_log(tmp_path, DAP_STUB_LOG),
                                         _screen(w))
            after = _stub_log(tmp_path, DAP_STUB_LOG).split(
                "RELEASE by the test", 1)[-1]
            assert "REQ next" in after.splitlines()[:3], \
                "the adapter should read the step first: %r" % after
    finally:
        _release_the_stub(tmp_path, DAP_STUB_RELEASE)


ANSWER_ENDS = {
    "esc": {"key": ESC, "env": None, "says": GDB_DID_NOT_ANSWER},
    "ctrl_c": {"key": CTRL_C, "env": None, "says": GDB_DID_NOT_ANSWER},
    "deadline": {"key": None,
                 "env": gui_owner.product_env("XWPE_DEBUG_ANSWER_TIMEOUT",
                                              GDB_ANSWER_TIMEOUT_S),
                 "says": GDB_DID_NOT_ANSWER + " within"},
}


# @scenario SC-debug-50
@pytest.mark.parametrize("how", sorted(ANSWER_ENDS))
def test_gdb_stalled_answer_ends_with_a_message_and_quit_works(tmp_path, how):
    """A gdb that does not answer `where` at a stop: the waiting line comes,
    Esc, Ctrl-C or the deadline ends the wait with a line naming the
    command, and Debug > Quit then ends the session with nothing left."""
    case = ANSWER_ENDS[how]
    _need("gcc", "gdb")
    env = _gdb_stub_env("where", extra=case["env"])
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    wait=1.5, env_extra=env) as w:
        _where_held_at_the_first_stop(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_GDB, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        if case["key"]:
            w.key(case["key"], delay=0.5)
        assert _status_row_says(w, case["says"], STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (case["says"], _screen(w))
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-50
def test_gdb_answer_after_a_cancel_is_not_taken_for_the_next(tmp_path):
    """gdb answers `where` only after the user gave up on it: that late
    answer is dropped, and the next command, a watch on a global, shows its
    own value, not a row of the stack."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env("where")) as w:
        _where_held_at_the_first_stop(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_GDB, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, GDB_DID_NOT_ANSWER, STEP_TIMEOUT_S), \
            "Esc should end the wait:\n%s" % _screen(w)
        _add_watch(w, "g")
        assert _wait_for(w, lambda: _watch_row(w, "g") is not None,
                         STEP_TIMEOUT_S), \
            "the watch should get an answer:\n%s" % _screen(w)
        assert _watch_row(w, "g").startswith("42"), \
            "the watch took another command's answer (%r):\n%s" \
            % (_watch_row(w, "g"), _screen(w))


# @scenario SC-debug-49
def test_gdb_f8_f8_typed_during_the_watches_steps_twice(tmp_path):
    """Two F8s typed while gdb has not answered a watch at a stop are kept,
    in order: once the answer comes the program steps twice, and nothing
    lands in the file."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_STEPS_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env("p x", nth=2)) as w:
        _go_to_line(w, GDB_STEPS_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_STEPS_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        _add_watch(w, "x")
        assert _wait_for(w, lambda: _watch_row(w, "x") is not None,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(F8, delay=0.3)
        _gdb_stub_holds(w, tmp_path, "p x")
        w.key(F8, delay=0.2)
        w.key(F8, delay=0.2)
        _gdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_STEPS_AFTER_TWO,
                         STEP_TIMEOUT_S), \
            "the two F8s typed during the watch should step twice (mark " \
            "on %s):\n%s" % (_mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == GDB_STEPS_AFTER_TWO, \
            "only the two F8s typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == GDB_STEPS_PROG, \
            "a key typed while gdb answered landed in the file:\n%s" \
            % _screen(w)


GDB_LOOP_SLEEP_LINE = 9           # sleep(3), in GDB_LOOP_PROG's loop
GDB_LOOP_BREAK_LINE = 6           # printf("READY\n")


# @scenario SC-debug-49
def test_gdb_f8_during_a_sync_interrupt_is_refused_as_running(tmp_path):
    """A breakpoint set while the program runs stops it for a moment to tell
    gdb.  F8 pressed while gdb has not answered is refused as while the
    program runs, and not kept: after the program reaches the breakpoint
    the mark stays on it."""
    _need("gcc", "gdb")
    stall = "b %s/p.c:%d" % (tmp_path, GDB_LOOP_SLEEP_LINE)
    with WpeSession(str(tmp_path), GDB_LOOP_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env(stall)) as w:
        _stop_then_run_on(w, GDB_LOOP_BREAK_LINE, START_TIMEOUT_S)
        _go_to_line(w, GDB_LOOP_SLEEP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _gdb_stub_holds(w, tmp_path, stall)
        w.key(F8, delay=0.3)
        assert _status_row_says(w, RUNNING_REFUSAL, STEP_TIMEOUT_S), \
            "F8 should be refused as while the program runs:\n%s" % _screen(w)
        _gdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_LOOP_SLEEP_LINE,
                         PAUSE_TIMEOUT_S), \
            "the program should stop on the new breakpoint (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == GDB_LOOP_SLEEP_LINE, \
            "the refused F8 must not step later (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


GDB_LOOP_PASSES_S = 7             # two turns of GDB_LOOP_PROG's sleep(3)
GDB_LOOP_SECOND_ID = 2            # gdb's number for the second breakpoint


# @scenario SC-debug-49
def test_gdb_breakpoint_set_again_while_gdb_removes_it_stays(tmp_path):
    """A breakpoint taken off while the program runs, and set again on the
    same line before gdb has answered its removal: the editor goes on, the
    line is drawn solid, and the session ends cleanly."""
    _need("gcc", "gdb")
    remove = "d 1"
    with WpeSession(str(tmp_path), GDB_LOOP_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env(remove)) as w:
        _stop_then_run_on(w, GDB_LOOP_BREAK_LINE, START_TIMEOUT_S)
        _go_to_line(w, GDB_LOOP_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _gdb_stub_holds(w, tmp_path, remove)
        w.key(CTRL_G, "b", delay=0.4)
        _gdb_stub_release(tmp_path)
        _assert_solid(w, GDB_LOOP_BREAK_LINE, "set again during its removal")
        w._drain(NOTHING_MORE_S)
        assert w.proc.poll() is None, \
            "the editor should go on after gdb answered the removal:\n%s" \
            % _screen(w)
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-49
def test_gdb_breakpoint_taken_off_while_gdb_sets_it_does_not_stop(tmp_path):
    """A breakpoint set while the program runs, and taken off again before
    gdb has answered it: gdb is told to remove the one it made.  The program
    may reach the line once before gdb hears of it, as with any breakpoint
    taken off while the program runs; after that it never stops there."""
    _need("gcc", "gdb")
    add = "b %s/p.c:%d" % (tmp_path, GDB_LOOP_SLEEP_LINE)
    remove = "CMD d %d" % GDB_LOOP_SECOND_ID
    with WpeSession(str(tmp_path), GDB_LOOP_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env(add)) as w:
        _stop_then_run_on(w, GDB_LOOP_BREAK_LINE, START_TIMEOUT_S)
        _go_to_line(w, GDB_LOOP_SLEEP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _gdb_stub_holds(w, tmp_path, add)
        w.key(CTRL_G, "b", delay=0.4)
        _gdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: remove in _gdb_stub_log(tmp_path),
                         GDB_LOOP_PASSES_S), \
            "gdb should be told to remove the breakpoint it set (stub " \
            "log:\n%s):\n%s" % (_gdb_stub_log(tmp_path), _screen(w))
        if _mark_line(w) == GDB_LOOP_SLEEP_LINE:
            w.key(CTRL_G, "r", delay=0.5)
        w._drain(GDB_LOOP_PASSES_S)
        assert _mark_line(w) != GDB_LOOP_SLEEP_LINE, \
            "the program stopped again on a line the margin no longer " \
            "marks (stub log:\n%s):\n%s" % (_gdb_stub_log(tmp_path),
                                            _screen(w))
        _quit_and_see_the_session_gone(w)


# ---- gdb's start and resume, read while the editor keeps its keys ----
#
# The settings gdb is given after its banner, the breakpoints and the run
# command are asked on the fd loop too, so the stub can hold the first of
# them while the user types.

GDB_SET_UP_FIRST = "set confirm off"     # the first command after the banner
WAITING_FOR_SET_UP = "waiting for gdb to answer `set confirm off`"
GDB_DID_NOT_ANSWER_SET_UP = "gdb did not answer `set confirm off`"
GDB_STEPS_NEXT_LINE = GDB_STEPS_BREAK_LINE + 1


def _start_held_at_its_first_command(w, tmp_path, line):
    """Breakpoint on @line and Ctrl-G R: gdb starts and answers its banner,
    and the stub holds the first command the start sends it."""
    _go_to_line(w, line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    _gdb_stub_holds(w, tmp_path, GDB_SET_UP_FIRST)


# @scenario SC-debug-49
def test_gdb_keys_typed_during_the_start_are_kept_or_refused(tmp_path):
    """While gdb has not answered the first command of the start, F8 is kept
    and steps once the start has stopped on the breakpoint, and Ctrl-G K is
    kept behind it: the waiting line names it, gdb is not asked for the stack
    meanwhile, its letter is not typed into the file, and the Stack window
    opens once the step's stop is drawn."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_STEPS_PROG, filename="p.c", wait=1.5,
                    env_extra=_gdb_stub_env(GDB_SET_UP_FIRST)) as w:
        _start_held_at_its_first_command(w, tmp_path, GDB_STEPS_BREAK_LINE)
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(w, _waiting_head(WAITING_FOR_SET_UP),
                                STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for gdb's answer, not ask it:\n%s" \
            % _screen(w)
        _gdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_STEPS_NEXT_LINE,
                         START_TIMEOUT_S), \
            "the F8 typed during the start should step once the start " \
            "stopped (mark on %s):\n%s" % (_mark_line(w), _screen(w))
        _the_kept_stack_opens(w)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == GDB_STEPS_NEXT_LINE, \
            "only the F8 typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == GDB_STEPS_PROG, \
            "a key typed while gdb started landed in the file:\n%s" \
            % _screen(w)


START_CANCELS = {"esc": ESC, "ctrl_c": CTRL_C}


# @scenario SC-debug-50
@pytest.mark.parametrize("how", sorted(START_CANCELS))
def test_gdb_ctrl_c_during_the_start_cancels_and_quit_works(tmp_path, how):
    """A gdb that does not answer the first command of the start: Esc or
    Ctrl-C ends the wait with a line naming the command, never a box, and
    Debug > Quit then ends the session with nothing left."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env(GDB_SET_UP_FIRST)) as w:
        _start_held_at_its_first_command(w, tmp_path, GDB_GLOBAL_BREAK_LINE)
        assert _status_row_says(w, WAITING_FOR_SET_UP, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        w.key(START_CANCELS[how], delay=0.5)
        assert _status_row_says(w, GDB_DID_NOT_ANSWER_SET_UP,
                                STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" \
            % (GDB_DID_NOT_ANSWER_SET_UP, _screen(w))
        _quit_and_see_the_session_gone(w)


# The editor's command that makes gdb echo a marker after every answer it
# owes, as the stand-in logs it.
SETTLE_SENT = "CMD echo xwpe-interrupts-settled"


def _stand_in_pid(tmp_path):
    """The stand-in gdb of the session, the last to log itself: one before it answers which folders are trusted."""
    pids = re.findall(r"^PID (\d+)$", _stand_in_log(tmp_path), re.M)
    assert pids, "the stand-in should log its PID:\n%s" % _stand_in_log(tmp_path)
    return int(pids[-1])


def _stand_in_owes_its_quit(w, tmp_path):
    """Tell the stand-in to write the answer it owes to the interrupt that
    met the stop: "Quit" and one more prompt, read by nobody yet."""
    procinfo.end_pid(_stand_in_pid(tmp_path), why="the stand-in gdb's late quit",
                     sig=signal.SIGUSR1)
    assert _wait_for(w, lambda: "late quit written" in
                     _stand_in_log(tmp_path), STEP_TIMEOUT_S), \
        _stand_in_log(tmp_path)


# @scenario SC-debug-07
def test_gdb_continue_after_an_owed_interrupt_does_not_stop_falsely(tmp_path):
    """The interrupt a toggle sent met gdb at its prompt, and gdb's answer
    to it came only after the stop had been read and answered.  Continue
    takes that prompt back first: the program runs on to the next
    breakpoint, and the extra prompt is never taken for a stop.  (Read as
    the stop, it was hidden only because the stop's own `where` put the mark
    right again, so the order of the commands is what this row checks.)"""
    _need("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    with WpeSession(str(tmp_path), GDB_HELD_RACE_PROG, filename="p.c",
                    wait=1.5,
                    env_extra=_gdb_stand_in(tmp_path, "quit-on-signal")) as w:
        n = _the_stop_wins_the_race(w, tmp_path)
        _stand_in_owes_its_quit(w, tmp_path)
        _resumes_once_from(w, tmp_path, (CTRL_G, "r"), HELD_SET_LINE, n + 3)
        log = _stand_in_log(tmp_path).split("late quit written")[1]
        assert log.count("CMD c\n") == 1, \
            "Continue should go out once:\n%s" % log
        assert SETTLE_SENT in log and \
            log.index(SETTLE_SENT) < log.index("CMD c\n"), \
            "Continue must go out only once gdb's extra prompt was taken " \
            "back; sent first, that prompt is read as its stop:\n%s" % log


# A program held in a library call, open() on a FIFO, until the test opens
# the other end: Pause stops it there without any timing.
GDB_FIFO_NAME = "go.fifo"
GDB_FIFO_PROG = (
    "#include <fcntl.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  char c = 0;\n"
    "  int fd = open(\"%s\", O_RDONLY);\n"
    "  read(fd, &c, 1);\n"
    "  return c;\n"
    "}\n"
)
GDB_FIFO_OPEN_LINE = 6
GDB_FIFO_READ_LINE = 7
GDB_FIFO_OPEN_WAIT_S = 5
# The stand-in's log line when gdb's answer to the interrupt went out just
# before the editor's settle echo, the command that takes it back.
QUIT_BEFORE_THE_SETTLE = "quit written before echo"


def _fifo_let_open_return(w, path, returned=lambda: False):
    """Open the FIFO's writing end, so the program's open() returns.

    @returned says that it has returned already: on FreeBSD an open() ends
    with EINTR once gdb has stopped the program in it and lets it go on."""
    fds = []

    def opened():
        if returned():
            return True
        try:
            fds.append(os.open(path, os.O_WRONLY | os.O_NONBLOCK))
        except OSError:
            return False
        return True
    assert _wait_for(w, opened, GDB_FIFO_OPEN_WAIT_S), \
        "the program should be in open() on %s:\n%s" % (path, _screen(w))
    if not fds:
        return
    try:
        os.write(fds[0], b"x")
    except BrokenPipeError:
        # A script that closes the FIFO without reading it (PDB_FIFO_PROG)
        # may have done so already: its open() returned all the same.
        pass
    os.close(fds[0])


# @scenario SC-debug-45
def test_gdb_finish_after_pause_with_an_owed_interrupt_steps_once(tmp_path):
    """F8 after a Pause in a library call runs out of it with finish, then
    steps.  A second Pause meets the finish's stop, and gdb answers that
    interrupt with one more prompt before the next command it reads: the
    prompt is taken back before the step goes out, and the step stops on
    the next line of the user's code.  (Sent first, the step had that
    prompt read as its stop, and only the stop's own `where` put the mark
    right again.)"""
    _need("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    fifo = str(tmp_path / GDB_FIFO_NAME)
    os.mkfifo(fifo)
    env = _gdb_stand_in(tmp_path, "quit-before-next")
    env["XWPE_STAND_IN_HOLD"] = "finish"
    # by its bare name, since the program runs in that folder: a long line would fold and shift the marked row
    with WpeSession(str(tmp_path), GDB_FIFO_PROG % GDB_FIFO_NAME, filename="p.c",
                    wait=1.5, env_extra=env) as w:
        _stop_on_a_breakpoint_at(w, GDB_FIFO_OPEN_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: "^Brk Pause" in _bottom_bar(w),
                         STEP_TIMEOUT_S), _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        _assert_paused_at(w, GDB_FIFO_OPEN_LINE, "Ctrl-G I in open()")
        w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: "CMD finish" in _stand_in_log(tmp_path),
                         STEP_TIMEOUT_S), _stand_in_log(tmp_path)
        _fifo_let_open_return(w, fifo, returned=lambda: "held at its prompt"
                              in _stand_in_log(tmp_path))
        assert _wait_for(w, lambda: "held at its prompt" in
                         _stand_in_log(tmp_path), STEP_TIMEOUT_S), \
            _stand_in_log(tmp_path)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_FIFO_READ_LINE,
                         STEP_TIMEOUT_S), \
            "the step after finish should stop on line %d (mark on %s):" \
            "\n%s\n%s" % (GDB_FIFO_READ_LINE, _mark_line(w), _screen(w),
                          _stand_in_log(tmp_path))
        log = _stand_in_log(tmp_path).split("stop won")[1]
        assert log.count("CMD n\n") == 1, \
            "the step should go out once:\n%s" % log
        assert QUIT_BEFORE_THE_SETTLE in log and \
            log.index(QUIT_BEFORE_THE_SETTLE) < log.index("CMD n\n"), \
            "the step must go out only once gdb's answer to the interrupt " \
            "was taken back; sent first, that answer's prompt is read as " \
            "the step's stop:\n%s" % log


# A line passed three times, so a breakpoint gdb still has there after its
# mark is taken off stops the program again.
GDB_PASSES_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int i, s = 0;\n"
    "  for (i = 0; i < 3; i++) {\n"
    "    s += i;\n"
    "  }\n"
    "  printf(\"S %d\\n\", s);\n"
    "  return 0;\n"
    "}\n"
)
GDB_PASSES_LINE = 6
# the file by its last name: its folder would push the head off the row
GDB_DID_NOT_ANSWER_SET = ("gdb did not answer `b p.c:%d`: Debug > Quit"
                          % GDB_PASSES_LINE)


# @scenario SC-debug-50
def test_gdb_breakpoint_given_up_at_the_start_is_not_set_twice(tmp_path):
    """gdb's answer to a breakpoint of the start is given up on, so the
    editor never reads the number gdb gave it.  The next Ctrl-G R sets gdb
    up again and the program stops there; once the mark is taken off, the
    program runs to its end and never stops on that line again."""
    _need("gcc", "gdb")
    set_it = "b %s/p.c:%d" % (tmp_path, GDB_PASSES_LINE)
    with WpeSession(str(tmp_path), GDB_PASSES_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_stub_env(set_it)) as w:
        _go_to_line(w, GDB_PASSES_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _gdb_stub_holds(w, tmp_path, set_it)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, GDB_DID_NOT_ANSWER_SET, STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" \
            % (GDB_DID_NOT_ANSWER_SET, _screen(w))
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_PASSES_LINE,
                         START_TIMEOUT_S), \
            "the start set up again should stop on line %d:\n%s\n%s" \
            % (GDB_PASSES_LINE, _screen(w), _gdb_stub_log(tmp_path))
        _go_to_line(w, GDB_PASSES_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "^Brk Pause" not in _bottom_bar(w),
                         STEP_TIMEOUT_S), \
            "the bottom bar still offers Pause:\n%s" % _screen(w)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) != GDB_PASSES_LINE, \
            "with its mark off, the line must not stop the program again " \
            "(stub log:\n%s):\n%s" % (_gdb_stub_log(tmp_path), _screen(w))
        _quit_and_see_the_session_gone(w)


# ---- gdb's error stream and its prompt, waiting for the editor together
#
# gdb writes a refusal on its error stream and only then its prompt on its
# output.  An editor busy drawing when both come reads them in the same
# wake, the prompt possibly first.  The stub keeps the editor stopped while
# gdb answers (XWPE_STUB_BUSY_EDITOR), so these rows see exactly that, on
# every run and without a clock.

GDB_BUSY_LOG = "BUSY "


def _gdb_busy_env(prefix):
    """PATH with the gdb stub first, keeping the editor stopped while gdb
    answers every command that starts with @prefix."""
    return _gdb_stub_env("", extra={"XWPE_STUB_BUSY_EDITOR": prefix})


def _gdb_stub_kept_the_editor_busy(tmp_path, prefix):
    return (GDB_BUSY_LOG + prefix) in _gdb_stub_log(tmp_path)


# @scenario SC-debug-07
def test_gdb_refusal_read_with_its_prompt_says_why_while_running(tmp_path):
    """A breakpoint set while the program runs, in a file the program does
    not contain: gdb's refusal and its prompt reach the editor together.
    The status row holds gdb's words, not "gave no breakpoint number", and
    the program goes on running."""
    _need("gcc", "gdb")
    (tmp_path / "q.c").write_text(NOT_IN_THE_PROGRAM_C)
    with WpeSession(str(tmp_path), _gdb_sleep_text(tmp_path), filename="p.c",
                    wait=2.0,
                    env_extra=_gdb_busy_env("b q.c")) as w:
        _stop_then_run_on(w, GDB_SLEEP_BREAK_LINE, START_TIMEOUT_S)
        _text, words = _set_the_refused_breakpoint_while_running(w, "gdb")
        assert _wait_for(w, lambda: words in _bottom_row(w), HOLLOW_WAIT_S), \
            "the status row should say %r (stub log:\n%s):\n%s" \
            % (words, _gdb_stub_log(tmp_path), _screen(w))
        assert _gdb_stub_kept_the_editor_busy(tmp_path, "b q.c"), \
            "the stub should have answered with the editor busy:\n%s" \
            % _gdb_stub_log(tmp_path)
        assert "not set" in _bottom_row(w), \
            "the row should say the breakpoint is not set:\n%s" % _screen(w)
        assert _mark_line(w) is None, \
            "the program should still run, unmarked:\n%s" % _screen(w)


# @scenario SC-debug-10
def test_gdb_watch_after_an_unknown_name_shows_its_own_value(tmp_path):
    """Two watches, the first on a name the program does not have: gdb
    refuses it on its error stream just before its prompt.  The refusal
    stays with the first watch, which reads "No symbol in current context",
    and the second shows its own value."""
    _need("gcc", "gdb")
    unknown = "p " + WATCH_UNDEFINED_NAME
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    wait=1.5, env_extra=_gdb_busy_env(unknown)) as w:
        _go_to_line(w, GDB_GLOBAL_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == GDB_GLOBAL_BREAK_LINE,
                         START_TIMEOUT_S), _screen(w)
        _add_watch(w, WATCH_UNDEFINED_NAME)
        assert _wait_for(
            w, lambda: _watch_window_value(w, WATCH_UNDEFINED_NAME)
            is not None, STEP_TIMEOUT_S), _screen(w)
        _add_watch(w, "g")
        assert _wait_for(w, lambda: _watch_row(w, "g") is not None,
                         STEP_TIMEOUT_S), \
            "the watch on g should get an answer:\n%s" % _screen(w)
        assert _gdb_stub_kept_the_editor_busy(tmp_path, unknown), \
            "the stub should have answered with the editor busy:\n%s" \
            % _gdb_stub_log(tmp_path)
        assert _watch_row(w, "g").startswith("42"), \
            "g took the refusal of the watch before it (%r):\n%s" \
            % (_watch_row(w, "g"), _screen(w))
        assert (_watch_row(w, WATCH_UNDEFINED_NAME) or "").startswith(
            WATCH_NO_SESSION_WORDS), \
            "the unknown name should keep its refusal:\n%s" % _screen(w)


# ---- pdb's answers, start and resumes, read while the editor keeps its keys
#
# tests/stubs/pdb/python3 stands in front of the real python3 when it runs
# pdb, and holds back one command (XWPE_STUB_STALL) until the editor sends
# another or the test writes to its release pipe, as the gdb stub does.

PDB_STUB_DIR = os.path.join(STUBS_DIR, "pdb")
PDB_STUB_LOG = "pdb-stub.log"
PDB_STUB_RELEASE = "pdb-stub.release"
PDB_ANSWER_TIMEOUT_S = 2          # the deadline row's XWPE_DEBUG_ANSWER_TIMEOUT
WAITING_FOR_PDB = "waiting for pdb"
PDB_WATCH = "g"
PDB_WATCH_ASKED = "p g"           # pdb's command for that watch
WAITING_FOR_PDB_WATCH = "waiting for pdb to answer `p g`"
PDB_DID_NOT_ANSWER_WATCH = "pdb did not answer `p g`"
PDB_BREAK_ASKED = "b "            # pdb's command that sets a breakpoint
# pdb is given a breakpoint by its full path, so on 80 columns the status
# row keeps only the end of these lines: the file, the line, and the rest.
PDB_DID_NOT_ANSWER_BREAK = "p.py:%d`: Debug > Quit ends the session"
PDB_LATE_WATCH = "g * 2"          # its value is not g's
PDB_LATE_VALUE = "84"

# A global for the watch, and four steps in a row, so two typed-ahead F8s
# have lines to land on.
PDB_STEPS_PROG = (
    "g = 42\n"
    "x = 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "print(x, g)\n"
)
PDB_STEPS_BREAK_LINE = 2
PDB_STEPS_NEXT_LINE = 3
PDB_STEPS_AFTER_TWO = 5           # two more F8s from line 3
PDB_TOGGLE_LINE = 4               # set at the stop, its answer held


def _pdb_stub_env(stall, nth=1, extra=None):
    """PATH with the holding python3 first, holding the @nth command pdb is
    sent that starts with @stall."""
    env = {"PATH": PDB_STUB_DIR + ":" + os.environ.get("PATH", ""),
           "XWPE_STUB_REAL_PYTHON": shutil.which("python3") or "",
           "XWPE_STUB_STALL": stall,
           "XWPE_STUB_STALL_NTH": str(nth)}
    if extra:
        env.update(extra)
    return env


def _pdb_stub_log(tmp_path):
    try:
        with open(str(tmp_path / PDB_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


def _pdb_stub_holds(w, tmp_path, stall):
    """Wait until the stub says it holds the command that starts with
    @stall: the editor is then waiting for pdb's answer."""
    assert _wait_for(w, lambda: ("STALL " + stall) in _pdb_stub_log(tmp_path),
                     GDB_STALL_WAIT_S), \
        "the editor should have sent %r (stub log:\n%s):\n%s" \
        % (stall, _pdb_stub_log(tmp_path), _screen(w))


def _pdb_stub_release(tmp_path):
    """Let the held command go to pdb."""
    with open(str(tmp_path / PDB_STUB_RELEASE), "w") as fh:
        fh.write("go\n")


def _pdb_watch_held_at_a_step(w, tmp_path):
    """Stop on the breakpoint, watch g, then F8: at the step's stop pdb is
    asked `p g` again, and the stub holds that second one."""
    _stop_on(w, PDB_STEPS_BREAK_LINE)
    _add_watch(w, PDB_WATCH)
    assert _wait_for(w, lambda: _watch_value(w, PDB_WATCH) == 42,
                     STEP_TIMEOUT_S), _screen(w)
    w.key(F8, delay=0.3)
    _pdb_stub_holds(w, tmp_path, PDB_WATCH_ASKED)


# @scenario SC-debug-49
def test_pdb_keys_reach_the_editor_while_it_answers(tmp_path):
    """While pdb has not answered a breakpoint set at a stop, Ctrl-G K
    reaches the editor and is kept behind the waiting line, which names the
    kept key; no Stack window opens meanwhile and its letter is not typed
    into the file.  Once pdb answers, the new breakpoint is drawn solid."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5, env_extra=_pdb_stub_env(PDB_BREAK_ASKED,
                                                      nth=2)) as w:
        _stop_on(w, PDB_STEPS_BREAK_LINE)
        _go_to_line(w, PDB_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _pdb_stub_holds(w, tmp_path, PDB_BREAK_ASKED)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(
            w, _waiting_head("waiting for pdb to answer `"),
            STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for pdb's answer, not ask it:\n%s" \
            % _screen(w)
        w.save()
        assert w.text() == PDB_STEPS_PROG, \
            "a key typed while pdb answered landed in the file:\n%s" \
            % _screen(w)
        _pdb_stub_release(tmp_path)
        _assert_solid(w, PDB_TOGGLE_LINE, "set while pdb was held")


# A pdb that looks at the file's time before every command; Python has the look since 3.13.
PDB_LOOKS_AT_THE_FILE = hasattr(pdb.Pdb, "_validate_file_mtime")



def _pdb_checks_the_file_before_every_command(tmp_path):
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(
        "import pdb\n"
        "real = pdb.Pdb.onecmd\n"
        "def onecmd(self, line):\n"
        "    getattr(self, '_validate_file_mtime', lambda: None)()\n"
        "    return real(self, line)\n"
        "pdb.Pdb.onecmd = onecmd\n")
    return {"PYTHONPATH": str(tmp_path / "patch")}


# A file saved at a stop makes pdb warn in front of its next answer: the warning is not that answer.
# @scenario SC-debug-49
@pytest.mark.skipif(not PDB_LOOKS_AT_THE_FILE, reason="this Python's pdb does not warn of a file saved since")
def test_pdb_answers_after_a_save_at_a_stop_are_not_refusals(tmp_path):
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py", wait=1.5,
                    env_extra=_pdb_checks_the_file_before_every_command(tmp_path)) as w:
        _stop_on(w, PDB_STEPS_BREAK_LINE)
        _go_to_line(w, PDB_TOGGLE_LINE)
        w.save()
        w.key(CTRL_G, "b", delay=0.4)
        _assert_solid(w, PDB_TOGGLE_LINE, "set after a save")
        assert _wait_for(w, lambda: "WARNING: file" in " ".join(_messages_lines(w)),
                         GOTO_TIMEOUT_S), _wait_failed(w, "Messages should pass pdb's warning on")
        w.save()
        _add_watch(w, PDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, PDB_WATCH) == 42, GOTO_TIMEOUT_S), \
            _wait_failed(w, "the watch should show g's value")


# @scenario SC-debug-49
def test_pdb_remove_all_typed_while_it_answers_is_applied(tmp_path):
    """Ctrl-G M typed while pdb has not answered a watch at a step's stop is
    not refused: the margin loses its breakpoint at the key, and once pdb has
    answered the next Run goes on past the line it had on 4."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5,
                    env_extra=_pdb_stub_env(PDB_WATCH_ASKED, nth=2)) as w:
        _stop_on(w, PDB_STEPS_BREAK_LINE)
        _go_to_line(w, PDB_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _add_watch(w, PDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, PDB_WATCH) == 42,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(F8, delay=0.3)
        _pdb_stub_holds(w, tmp_path, PDB_WATCH_ASKED)
        w.key(CTRL_G, "m", delay=0.5)
        assert PDB_TOGGLE_LINE not in (_breakpoint_lines(w) +
                                       _unconfirmed_lines(w)), \
            "Remove all was typed and the margin still marks line %d:\n%s" \
            % (PDB_TOGGLE_LINE, _screen(w))
        _pdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_STEPS_NEXT_LINE,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=0.3)
        assert not _wait_for(w, lambda: _mark_line(w) == PDB_TOGGLE_LINE,
                             GDB_RACE_RUNS_S), \
            "Remove all was typed and the program stopped on its line %d " \
            "again (status row: %r):\n%s" \
            % (PDB_TOGGLE_LINE, _bottom_bar(w), _screen(w))


# @scenario SC-debug-49
def test_pdb_delete_watch_typed_while_it_answers_is_applied(tmp_path):
    """Del on the watch `g` typed while pdb has not answered the watch at a
    step's stop is kept, not refused: once pdb has answered, the stop is
    marked and the Watches window no longer lists the watch."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5,
                    env_extra=_pdb_stub_env(PDB_WATCH_ASKED, nth=2)) as w:
        _pdb_watch_held_at_a_step(w, tmp_path)
        w.key(RAW_DELETE, delay=0.5)
        assert _watch_row(w, PDB_WATCH) is not None, \
            "the watch stays listed until pdb has answered:\n%s" % _screen(w)
        _pdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_STEPS_NEXT_LINE,
                         STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: _watch_row(w, PDB_WATCH) is None,
                         STEP_TIMEOUT_S), \
            "Del was typed on the watch and the Watches window still shows " \
            "it:\n%s" % _screen(w)


PDB_ANSWER_ENDS = {
    "esc": {"key": ESC, "env": None, "says": PDB_DID_NOT_ANSWER_WATCH},
    "ctrl_c": {"key": CTRL_C, "env": None, "says": PDB_DID_NOT_ANSWER_WATCH},
    "deadline": {"key": None,
                 "env": gui_owner.product_env("XWPE_DEBUG_ANSWER_TIMEOUT",
                                              PDB_ANSWER_TIMEOUT_S),
                 "says": PDB_DID_NOT_ANSWER_WATCH + " within"},
}


# @scenario SC-debug-50
@pytest.mark.parametrize("how", sorted(PDB_ANSWER_ENDS))
def test_pdb_stalled_answer_ends_with_a_message_and_quit_works(tmp_path, how):
    """A pdb that does not answer a watch at a stop: the waiting line comes,
    Esc, Ctrl-C or the deadline ends the wait with a line naming the
    command, and Debug > Quit then ends the session with nothing left."""
    case = PDB_ANSWER_ENDS[how]
    _need("python3")
    env = _pdb_stub_env(PDB_WATCH_ASKED, nth=2, extra=case["env"])
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5, env_extra=env) as w:
        _pdb_watch_held_at_a_step(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_PDB, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        if case["key"]:
            w.key(case["key"], delay=0.5)
        assert _status_row_says(w, case["says"], STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (case["says"], _screen(w))
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-50
def test_pdb_answer_after_a_cancel_is_not_taken_for_the_next(tmp_path):
    """pdb answers the watch only after the user gave up on it: that late
    answer is dropped, and the next command, a watch on g * 2, shows its
    own value, not g's."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5,
                    env_extra=_pdb_stub_env(PDB_WATCH_ASKED, nth=2)) as w:
        _pdb_watch_held_at_a_step(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_PDB, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, PDB_DID_NOT_ANSWER_WATCH, STEP_TIMEOUT_S), \
            "Esc should end the wait:\n%s" % _screen(w)
        _add_watch(w, PDB_LATE_WATCH)
        assert _wait_for(w, lambda: _watch_row(w, PDB_LATE_WATCH) is not None,
                         STEP_TIMEOUT_S), \
            "the watch should get an answer:\n%s" % _screen(w)
        assert _watch_row(w, PDB_LATE_WATCH).startswith(PDB_LATE_VALUE), \
            "the watch took another command's answer (%r):\n%s" \
            % (_watch_row(w, PDB_LATE_WATCH), _screen(w))


# @scenario SC-debug-49
def test_pdb_f8_f8_typed_during_the_watches_steps_twice(tmp_path):
    """Two F8s typed while pdb has not answered a watch at a stop are kept,
    in order: once the answer comes the program steps twice, and nothing
    lands in the file."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5,
                    env_extra=_pdb_stub_env(PDB_WATCH_ASKED, nth=2)) as w:
        _pdb_watch_held_at_a_step(w, tmp_path)
        w.key(F8, delay=0.2)
        w.key(F8, delay=0.2)
        _pdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_STEPS_AFTER_TWO,
                         STEP_TIMEOUT_S), \
            "the two F8s typed during the watch should step twice (mark " \
            "on %s):\n%s" % (_mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == PDB_STEPS_AFTER_TWO, \
            "only the two F8s typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == PDB_STEPS_PROG, \
            "a key typed while pdb answered landed in the file:\n%s" \
            % _screen(w)


# @scenario SC-debug-49
def test_pdb_keys_typed_during_the_start_are_kept_or_refused(tmp_path):
    """While pdb has not answered the first breakpoint of the start, F8 is
    kept and steps once the start has stopped on the breakpoint, and Ctrl-G
    K is refused with the waiting line, its letter not typed into the
    file."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_STEPS_PROG, filename="p.py",
                    wait=1.5, env_extra=_pdb_stub_env(PDB_BREAK_ASKED)) as w:
        _move_down(w, PDB_STEPS_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _pdb_stub_holds(w, tmp_path, PDB_BREAK_ASKED)
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(
            w, _waiting_head("waiting for pdb to answer `" + PDB_BREAK_ASKED),
            STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for pdb's answer, not ask it:\n%s" \
            % _screen(w)
        _pdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_STEPS_NEXT_LINE,
                         START_TIMEOUT_S), \
            "the F8 typed during the start should step once the start " \
            "stopped (mark on %s):\n%s" % (_mark_line(w), _screen(w))
        _the_kept_stack_opens(w)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == PDB_STEPS_NEXT_LINE, \
            "only the F8 typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == PDB_STEPS_PROG, \
            "a key typed while pdb started landed in the file:\n%s" \
            % _screen(w)


# A line passed three times, so a breakpoint pdb still has there after its
# mark is taken off stops the program again.
PDB_PASSES_PROG = (
    "s = 0\n"
    "for i in range(3):\n"
    "    s += i\n"
    "print('S', s)\n"
)
PDB_PASSES_LINE = 3


def _pdb_held_break(tmp_path):
    """The breakpoint command the stub held, as the editor sent it."""
    m = re.search(r"^STALL (b .*)$", _pdb_stub_log(tmp_path), re.M)
    assert m, "the stub should have held a breakpoint:\n%s" \
        % _pdb_stub_log(tmp_path)
    return m.group(1)


# @scenario SC-debug-50
def test_pdb_breakpoint_given_up_is_not_set_twice(tmp_path):
    """pdb's answer to a breakpoint of the start is given up on, though pdb
    sets it.  The next Ctrl-G R sets pdb up again and clears that line
    before setting it once more, so pdb never holds the line twice; once
    the mark is taken off, the program runs to its end without stopping
    there again."""
    _need("python3")
    with WpeSession(str(tmp_path), PDB_PASSES_PROG, filename="p.py",
                    wait=1.5, env_extra=_pdb_stub_env(PDB_BREAK_ASKED)) as w:
        _move_down(w, PDB_PASSES_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _pdb_stub_holds(w, tmp_path, PDB_BREAK_ASKED)
        w.key(ESC, delay=0.5)
        given_up = PDB_DID_NOT_ANSWER_BREAK % PDB_PASSES_LINE
        assert _status_row_says(w, given_up, STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (given_up, _screen(w))
        held = _pdb_held_break(tmp_path)
        clear = "CMD clear " + held[len(PDB_BREAK_ASKED):] + "\n"
        again = "CMD " + held + "\n"
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_PASSES_LINE,
                         START_TIMEOUT_S), \
            "the start set up again should stop on line %d:\n%s\n%s" \
            % (PDB_PASSES_LINE, _screen(w), _pdb_stub_log(tmp_path))
        log = _pdb_stub_log(tmp_path).split("RELEASE", 1)[1]
        assert clear in log and again in log and \
            log.index(clear) < log.index(again), \
            "the line pdb set unanswered should be cleared before it is " \
            "set again:\n%s" % log
        _go_to_line(w, PDB_PASSES_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        w.key(CTRL_G, "r", delay=1.0)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) != PDB_PASSES_LINE, \
            "with its mark off, the line must not stop the program again " \
            "(stub log:\n%s):\n%s" % (_pdb_stub_log(tmp_path), _screen(w))
        _quit_and_see_the_session_gone(w)


# A script held in open() on a FIFO until the test opens the other end.  A
# breakpoint toggled meanwhile sends pdb an interrupt, which the stand-in
# holds until the script has stopped on a breakpoint by itself: the
# interrupt then meets pdb at its prompt, as when that stop wins the race.
PDB_FIFO_PROG = (
    "g = 42\n"
    "fd = open('%s')\n"
    "fd.close()\n"
    "x = g * 3\n"
    "print('END', x)\n" % GDB_FIFO_NAME
)
PDB_FIFO_OPEN_LINE = 2
PDB_FIFO_STOP_LINE = 4            # the script's own stop, after the open
PDB_FIFO_TOGGLE_LINE = 5          # set while the script waits in open()
PDB_FIFO_WATCH_VALUE = 42
PDB_INTERRUPT_HELD = "SIGINT held"


# @scenario SC-debug-07
def test_pdb_interrupt_that_meets_its_prompt_is_taken_back(tmp_path):
    """The interrupt a breakpoint change sent reaches pdb only after the
    script stopped by itself, and pdb answers it with one more prompt.  That
    prompt is taken back before the stop's own commands: a watch shows its
    own value, the change is applied, and the status row does not claim the
    script handles Ctrl-C itself, which would hold every later change until
    a stop."""
    _need("python3")
    fifo = str(tmp_path / GDB_FIFO_NAME)
    os.mkfifo(fifo)
    env = _pdb_stub_env("", extra={"XWPE_STUB_HOLD_SIGINT": "1"})
    with WpeSession(str(tmp_path), PDB_FIFO_PROG, filename="p.py",
                    wait=1.5, env_extra=env) as w:
        _go_to_line(w, PDB_FIFO_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _stop_on_a_breakpoint_at(w, PDB_FIFO_OPEN_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        _go_to_line(w, PDB_FIFO_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        assert _wait_for(w, lambda: PDB_INTERRUPT_HELD in
                         _pdb_stub_log(tmp_path), STEP_TIMEOUT_S), \
            "the change should interrupt pdb (stub log:\n%s):\n%s" \
            % (_pdb_stub_log(tmp_path), _screen(w))
        _fifo_let_open_return(w, fifo)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FIFO_STOP_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "the script should stop on line %d (mark on %s):\n%s" \
            % (PDB_FIFO_STOP_LINE, _mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert OWN_SIGINT_WORDS not in _bottom_row(w), \
            "an interrupt pdb answered at its prompt is not the script's " \
            "own handler (stub log:\n%s):\n%s" \
            % (_pdb_stub_log(tmp_path), _screen(w))
        _add_watch(w, PDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, PDB_WATCH) ==
                         PDB_FIFO_WATCH_VALUE, STEP_TIMEOUT_S), \
            "the watch should show its own answer, not one a command " \
            "late:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FIFO_TOGGLE_LINE,
                         STEP_TIMEOUT_S), \
            "the breakpoint set while the script waited should stop it " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))


# The editor asks again when pdb is slow to answer, and the second signal comes
# while pdb writes its words about the first.
PDB_SECOND_SIGNAL = ("import os, pdb, signal\n"
                     "real = pdb.Pdb.message\n"
                     "def message(self, text, *a, **k):\n"
                     "    if '--KeyboardInterrupt--' in str(text) and not os.path.exists('second'):\n"
                     "        open('second', 'w').close()\n"
                     "        signal.raise_signal(signal.SIGURG)\n"
                     "    return real(self, text, *a, **k)\n"
                     "pdb.Pdb.message = message\n")


# @scenario SC-debug-07
@pytest.mark.parametrize("asked", ["pause", "breakpoint"])
def test_a_second_interrupt_at_pdbs_prompt_leaves_the_script_stopped(tmp_path, asked):
    """The script stops by itself as Pause is pressed, or as a breakpoint is
    set, and two signals meet pdb's prompt: the script stays on its line,
    nothing false is said, no traceback shows, and F8 goes to the next line."""
    _need("python3")
    fifo = str(tmp_path / GDB_FIFO_NAME)
    os.mkfifo(fifo)
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(PDB_SECOND_SIGNAL)
    env = _pdb_stub_env("", extra={"XWPE_STUB_HOLD_SIGINT": "1",
                                   "PYTHONPATH": str(tmp_path / "patch")})
    with WpeSession(str(tmp_path), PDB_FIFO_PROG, filename="p.py",
                    wait=1.5, env_extra=env) as w:
        _go_to_line(w, PDB_FIFO_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _stop_on_a_breakpoint_at(w, PDB_FIFO_OPEN_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        _go_to_line(w, PDB_FIFO_TOGGLE_LINE)
        w.key(CTRL_G, "i" if asked == "pause" else "b", delay=0.4)
        assert _wait_for(w, lambda: PDB_INTERRUPT_HELD in _pdb_stub_log(tmp_path),
                         STEP_TIMEOUT_S), _screen(w)
        _fifo_let_open_return(w, fifo)
        assert _wait_for(w, lambda: (tmp_path / "second").exists()
                         and _mark_line(w) == PDB_FIFO_STOP_LINE, LIVE_STOP_TIMEOUT_S), _screen(w)
        w._drain(NOTHING_MORE_S)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FIFO_STOP_LINE, STEP_TIMEOUT_S), _screen(w)
        assert OWN_SIGINT_WORDS not in _bottom_row(w), _screen(w)
        # The words would stay in Messages: they are looked for once the row has settled.
        assert _wait_for(w, lambda: "KeyboardInterrupt" not in _screen(w), STEP_TIMEOUT_S), _screen(w)
        w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FIFO_TOGGLE_LINE, STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-07
def test_pdb_interrupt_that_takes_the_settle_command_is_taken_back(tmp_path):
    """The interrupt a breakpoint change sent reaches pdb only once it has
    read the editor's first command after the script stopped by itself, so
    pdb drops that command and answers "--KeyboardInterrupt--" with one
    prompt instead, as a pdb scheduled late on a loaded machine does.  The
    editor does not wait for the lost answer: the stop is finished, the
    status row does not claim the script handles Ctrl-C itself, a watch
    shows its own value and the change is applied."""
    _need("python3")
    fifo = str(tmp_path / GDB_FIFO_NAME)
    os.mkfifo(fifo)
    env = _pdb_stub_env("", extra={"XWPE_STUB_HOLD_SIGINT": "1",
                                   "XWPE_STUB_SIGINT_TAKES_CMD": "1"})
    with WpeSession(str(tmp_path), PDB_FIFO_PROG, filename="p.py",
                    wait=1.5, env_extra=env) as w:
        _go_to_line(w, PDB_FIFO_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _stop_on_a_breakpoint_at(w, PDB_FIFO_OPEN_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        _go_to_line(w, PDB_FIFO_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        assert _wait_for(w, lambda: PDB_INTERRUPT_HELD in
                         _pdb_stub_log(tmp_path), STEP_TIMEOUT_S), \
            "the change should interrupt pdb (stub log:\n%s):\n%s" \
            % (_pdb_stub_log(tmp_path), _screen(w))
        _fifo_let_open_return(w, fifo)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FIFO_STOP_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "the script should stop on line %d (mark on %s):\n%s" \
            % (PDB_FIFO_STOP_LINE, _mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert WAITING_FOR_PDB not in _bottom_row(w), \
            "the editor should not wait for the command pdb dropped " \
            "(stub log:\n%s):\n%s" % (_pdb_stub_log(tmp_path), _screen(w))
        assert OWN_SIGINT_WORDS not in _bottom_row(w), \
            "an interrupt pdb answered at its prompt is not the script's " \
            "own handler (stub log:\n%s):\n%s" \
            % (_pdb_stub_log(tmp_path), _screen(w))
        _add_watch(w, PDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, PDB_WATCH) ==
                         PDB_FIFO_WATCH_VALUE, STEP_TIMEOUT_S), \
            "the watch should show its own answer, not one a command " \
            "late:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FIFO_TOGGLE_LINE,
                         STEP_TIMEOUT_S), \
            "the breakpoint set while the script waited should stop it " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))


# The settle command's second round, the first having been taken by the
# interrupt: the stand-in holds it, so its echo is still owed when the user
# gives up on it.
PDB_SECOND_SETTLE = "p 'xwpe-interrupts-settled-2'"
PDB_SECOND_SETTLE_GIVEN_UP = "not answer `%s`" % PDB_SECOND_SETTLE
PDB_HELD_LET_GO = "RELEASE by the next command"


# @scenario SC-debug-50
def test_pdb_esc_during_a_second_settle_round_keeps_answers_in_step(
        tmp_path):
    """The interrupt a breakpoint change sent takes pdb's first settle
    command, and the user gives up on the second while its echo is still
    owed.  The editor's own resync then waits for the echo it asked for,
    not the owed one, which holds the same words: the next command, a watch
    on g * 2, shows its own value, not the resync echo's."""
    _need("python3")
    fifo = str(tmp_path / GDB_FIFO_NAME)
    os.mkfifo(fifo)
    env = _pdb_stub_env(PDB_SECOND_SETTLE,
                        extra={"XWPE_STUB_HOLD_SIGINT": "1",
                               "XWPE_STUB_SIGINT_TAKES_CMD": "1"})
    with WpeSession(str(tmp_path), PDB_FIFO_PROG, filename="p.py",
                    wait=1.5, env_extra=env) as w:
        _go_to_line(w, PDB_FIFO_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _stop_on_a_breakpoint_at(w, PDB_FIFO_OPEN_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "r", delay=0.5)
        _go_to_line(w, PDB_FIFO_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        assert _wait_for(w, lambda: PDB_INTERRUPT_HELD in
                         _pdb_stub_log(tmp_path), STEP_TIMEOUT_S), \
            "the change should interrupt pdb (stub log:\n%s):\n%s" \
            % (_pdb_stub_log(tmp_path), _screen(w))
        _fifo_let_open_return(w, fifo)
        _pdb_stub_holds(w, tmp_path, PDB_SECOND_SETTLE)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, PDB_SECOND_SETTLE_GIVEN_UP,
                                STEP_TIMEOUT_S), \
            "Esc should end the wait for the second settle command:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: PDB_HELD_LET_GO in
                         _pdb_stub_log(tmp_path), STEP_TIMEOUT_S), \
            "the resync should reach pdb behind the held command (stub " \
            "log:\n%s):\n%s" % (_pdb_stub_log(tmp_path), _screen(w))
        _add_watch(w, PDB_LATE_WATCH)
        assert _wait_for(w, lambda: _watch_row(w, PDB_LATE_WATCH) is not None,
                         STEP_TIMEOUT_S), \
            "the watch should get an answer (stub log:\n%s):\n%s" \
            % (_pdb_stub_log(tmp_path), _screen(w))
        assert _watch_row(w, PDB_LATE_WATCH).startswith(PDB_LATE_VALUE), \
            "the watch took another command's answer (%r, stub log:\n%s):" \
            "\n%s" % (_watch_row(w, PDB_LATE_WATCH),
                      _pdb_stub_log(tmp_path), _screen(w))


# pdb's "clear file:line" takes every breakpoint off the line, so Go to
# cursor's own breakpoint and one of the user's on the same line must not
# take each other away.  The script waits at a gate (tests/program_gate.py)
# on its way to the cursor's line, with room to toggle the user's breakpoint
# while it runs; the row lets each pass go when it has done so.
PY_CURSOR_LOOP_PROG = (
    "import os, time\n"
    "n = 0\n"
    "while n < 3:\n"
    "    " + program_gate.MARKER + "\n"
    "    n += 1\n"
    "print('END', n)\n"
)
PY_CURSOR_START_LINE = 2
PY_CURSOR_LINE = 5


# @scenario SC-debug-06
def test_pdb_go_to_cursor_leaves_the_users_breakpoint_on_its_line(tmp_path):
    """Go to cursor runs to a line on which the user sets a breakpoint of
    his own while the program runs.  At the stop Go to cursor's breakpoint
    goes, the user's stays: the next pass stops on that line again."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(PY_CURSOR_LOOP_PROG, "py"),
                    filename="p.py", wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, PY_CURSOR_START_LINE, START_TIMEOUT_S)
        _go_to_line(w, PY_CURSOR_LINE)
        w.key(F4, delay=0.8)
        assert gate.arrived(w, 1), \
            "the program should be held at its first pass:\n%s" % _screen(w)
        w.key(CTRL_G, "b", delay=0.8)
        assert PY_CURSOR_LINE in _breakpoint_lines(w), _screen(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_CURSOR_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "Go to cursor should stop on line %d (mark on %s):\n%s" \
            % (PY_CURSOR_LINE, _mark_line(w), _screen(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) is None, STEP_TIMEOUT_S), \
            "Ctrl-G R should run on:\n%s" % _screen(w)
        gate.open(2)
        assert _wait_for(w, lambda: _mark_line(w) == PY_CURSOR_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "the user's breakpoint on line %d should stop the next pass " \
            "(mark on %s):\n%s" % (PY_CURSOR_LINE, _mark_line(w), _screen(w))


# @scenario SC-debug-06
def test_pdb_users_breakpoint_off_keeps_go_to_cursors_on_its_line(tmp_path):
    """While Go to cursor runs, the user sets a breakpoint on the cursor's
    line and takes it off again: Go to cursor still stops there."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(PY_CURSOR_LOOP_PROG, "py"),
                    filename="p.py", wait=1.5) as w:
        _stop_on_a_breakpoint_at(w, PY_CURSOR_START_LINE, START_TIMEOUT_S)
        _go_to_line(w, PY_CURSOR_LINE)
        w.key(F4, delay=0.8)
        assert gate.arrived(w, 1), \
            "the program should be held at its first pass:\n%s" % _screen(w)
        w.key(CTRL_G, "b", delay=0.8)
        w.key(CTRL_G, "b", delay=0.8)
        assert PY_CURSOR_LINE not in _breakpoint_lines(w), _screen(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == PY_CURSOR_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "Go to cursor should still stop on line %d (mark on %s):\n%s" \
            % (PY_CURSOR_LINE, _mark_line(w), _screen(w))


PDB_SYNC_TOGGLE_LINE = 4          # x = 1, after PY_STAY_PROG's stay line
PDB_FRAMES_ASKED = "where"        # pdb's command for its stack
PDB_FINISH_BODY_LINE = 2          # r = v * v, in GOTO_PY's sq
PDB_FINISH_THEN_F8_LINE = 7       # the caller's line 6, then one F8


# @scenario SC-debug-49
def test_pdb_pause_during_a_sync_shows_the_pause(tmp_path):
    """A breakpoint set while the script waits at its stay line stops it for
    a moment to tell pdb; Pause pressed while pdb has not answered keeps the
    script stopped and shows it paused on its own line."""
    _need("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), _gated_program(gate, PY_STAY_PROG, "py"),
                    filename="p.py", wait=1.5,
                    env_extra=_pdb_stub_env(PDB_BREAK_ASKED, nth=2)) as w:
        _stop_then_run_on(w, PY_STAY_BREAK_LINE, START_TIMEOUT_S,
                          in_messages=False)
        _go_to_line(w, PDB_SYNC_TOGGLE_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        _pdb_stub_holds(w, tmp_path, PDB_BREAK_ASKED)
        w.key(*CTRL_G_I, delay=0.5)
        _pdb_stub_release(tmp_path)
        _assert_paused_at(w, PY_STAY_LINE, "Ctrl-G I while pdb answered")


# @scenario SC-debug-49
def test_pdb_finish_while_pdb_answers_keeps_the_keys(tmp_path):
    """While pdb has not listed its stack for Finish, F8 and Ctrl-G K are
    kept behind the waiting line: Finish marks the caller, the kept F8 then
    steps once, the kept K opens the Stack window, and nothing lands in the
    file."""
    _need("python3")
    with WpeSession(str(tmp_path), GOTO_PY, filename="p.py", wait=1.5,
                    env_extra=_pdb_stub_env(PDB_FRAMES_ASKED)) as w:
        _stop_in_the_function(w, PDB_FINISH_BODY_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "f", delay=0.5)
        _pdb_stub_holds(w, tmp_path, PDB_FRAMES_ASKED)
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(w, WAITING_FOR_PDB, STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        _pdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == PDB_FINISH_THEN_F8_LINE,
                         GOTO_TIMEOUT_S), \
            "Finish and then the kept F8 should mark line %d (mark on " \
            "%s):\n%s" % (PDB_FINISH_THEN_F8_LINE, _mark_line(w), _screen(w))
        _the_kept_stack_opens(w)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == PDB_FINISH_THEN_F8_LINE, \
            "only the F8 typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == GOTO_PY, \
            "a key typed while pdb answered landed in the file:\n%s" \
            % _screen(w)


# ---- jdb's answers, start and resumes, read while the editor keeps its keys
#
# tests/stubs/jdb/jdb stands in front of the real jdb and holds back one
# command (XWPE_STUB_STALL) until the editor sends another or the test
# writes to its release pipe, as the gdb and pdb stubs do.  It can also play
# back the first stop jdb reported while the editor waits for another
# answer, the order jdb writes in when the program reaches a breakpoint as
# a Pause or a command is on its way.

JDB_STUB_DIR = os.path.join(STUBS_DIR, "jdb")
JDB_STUB_LOG = "jdb-stub.log"
JDB_STUB_RELEASE = "jdb-stub.release"
JDB_ANSWER_TIMEOUT_S = 2          # the deadline row's XWPE_DEBUG_ANSWER_TIMEOUT
JDB_WATCH = "x"
JDB_WATCH_ASKED = "print x"       # jdb's command for that watch
WAITING_FOR_JDB_WATCH = "waiting for jdb to answer `print x`"
JDB_DID_NOT_ANSWER_WATCH = "jdb did not answer `print x`"
JDB_BREAK_ASKED = "stop at "      # jdb's command that sets a breakpoint
WAITING_FOR_JDB_START_BREAK = "waiting for jdb to answer `stop at P:%d`"
JDB_DID_NOT_ANSWER_BREAK = "jdb did not answer `stop at P:%d`"
JDB_LATE_WATCH = "x * 2"          # its value is not x's
JDB_LATE_VALUE = "4"

# Four statements in a row on a local, so a watch has a value at each stop
# and two typed-ahead F8s have lines to land on.
JDB_STEPS_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "        x = x + 1;\n"
    "        x = x + 1;\n"
    "        x = x + 1;\n"
    "        System.out.println(\"X \" + x);\n"
    "    }\n"
    "}\n"
)
JDB_STEPS_BREAK_LINE = 4          # x = x + 1;  x is 1
JDB_STEPS_NEXT_LINE = 5           # x is 2
JDB_STEPS_AFTER_TWO = 7           # two more F8s from line 5
JDB_STEPS_X_AT_NEXT = 2


def _jdb_stub_env(stall, nth=1, extra=None):
    """PATH with the holding jdb first, holding the @nth command that starts
    with @stall."""
    env = {"PATH": JDB_STUB_DIR + ":" + os.environ.get("PATH", ""),
           "XWPE_STUB_REAL_JDB": shutil.which("jdb") or "",
           "XWPE_STUB_STALL": stall,
           "XWPE_STUB_STALL_NTH": str(nth)}
    if extra:
        env.update(extra)
    return env


def _jdb_stub_log(tmp_path):
    try:
        with open(str(tmp_path / JDB_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


def _jdb_stub_holds(w, tmp_path, stall):
    """Wait until the stub says it holds the command that starts with
    @stall: the editor is then waiting for jdb's answer."""
    assert _wait_for(w, lambda: ("STALL " + stall) in _jdb_stub_log(tmp_path),
                     JDB_START_TIMEOUT_S), \
        "the editor should have sent %r (stub log:\n%s):\n%s" \
        % (stall, _jdb_stub_log(tmp_path), _screen(w))


def _jdb_stub_release(tmp_path):
    """Let the held command go to jdb."""
    with open(str(tmp_path / JDB_STUB_RELEASE), "w") as fh:
        fh.write("go\n")


def _stop_java_on(w, line):
    """Breakpoint on @line of P.java, Ctrl-G R, and wait for the marked stop
    there (javac and the VM's start included)."""
    _move_down(w, line - 1)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == line, JDB_START_TIMEOUT_S), \
        "Ctrl-G R should stop, marked, on line %d (mark on %s):\n%s" \
        % (line, _mark_line(w), _screen(w))


def _jdb_watch_held_at_a_step(w, tmp_path):
    """Stop on the breakpoint, watch x, then F8: at the step's stop jdb is
    asked `print x` again, and the stub holds that second one."""
    _stop_java_on(w, JDB_STEPS_BREAK_LINE)
    _add_watch(w, JDB_WATCH)
    assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) == 1,
                     STEP_TIMEOUT_S), _screen(w)
    w.key(F8, delay=0.3)
    _jdb_stub_holds(w, tmp_path, JDB_WATCH_ASKED)


# @scenario SC-debug-49
def test_jdb_keys_reach_the_editor_while_it_answers(tmp_path):
    """While jdb has not answered a watch at a step's stop, Ctrl-G K
    reaches the editor and is refused with the waiting line, which names
    the command; no Stack window opens and its letter is not typed into the
    file.  Once jdb answers, the stop is marked."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5,
                    env_extra=_jdb_stub_env(JDB_WATCH_ASKED, nth=2)) as w:
        _jdb_watch_held_at_a_step(w, tmp_path)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(w, WAITING_FOR_JDB_WATCH, STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for jdb's answer, not ask it:\n%s" \
            % _screen(w)
        w.save(lands=False)         # the Watches window is read-only: no write
        assert wait_until(w, lambda: READ_ONLY_NOTICE_WORDS in _screen(w),
                          tmo=STEP_TIMEOUT_S,
                          what="the read-only notice the save opened"), \
            _screen(w)
        assert w.text() == JDB_STEPS_PROG, \
            "a key typed while jdb answered landed in the file:\n%s" \
            % _screen(w)
        _jdb_stub_release(tmp_path)
        stop_waits_behind_notice(w, READ_ONLY_NOTICE_WORDS,
                                 JDB_STEPS_NEXT_LINE, STEP_TIMEOUT_S)
        assert _mark_line(w) == JDB_STEPS_NEXT_LINE, \
            "once jdb answers the stop should be marked (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


JDB_ANSWER_ENDS = {
    "esc": {"key": ESC, "env": None, "says": JDB_DID_NOT_ANSWER_WATCH},
    "ctrl_c": {"key": CTRL_C, "env": None, "says": JDB_DID_NOT_ANSWER_WATCH},
    "deadline": {"key": None,
                 "env": gui_owner.product_env("XWPE_DEBUG_ANSWER_TIMEOUT",
                                              JDB_ANSWER_TIMEOUT_S),
                 "says": JDB_DID_NOT_ANSWER_WATCH + " within"},
}


# @scenario SC-debug-50
@pytest.mark.parametrize("how", sorted(JDB_ANSWER_ENDS))
def test_jdb_stalled_answer_ends_with_a_message_and_quit_works(tmp_path, how):
    """A jdb that does not answer a watch at a stop: the waiting line comes,
    Esc, Ctrl-C or the deadline ends the wait with a line naming the
    command, and Debug > Quit then ends the session with nothing left."""
    case = JDB_ANSWER_ENDS[how]
    _need("jdb", "javac")
    env = _jdb_stub_env(JDB_WATCH_ASKED, nth=2, extra=case["env"])
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        _jdb_watch_held_at_a_step(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_JDB_WATCH, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        if case["key"]:
            w.key(case["key"], delay=0.5)
        assert _status_row_says(w, case["says"], STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (case["says"], _screen(w))
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-50
def test_jdb_answer_after_a_cancel_is_not_taken_for_the_next(tmp_path):
    """jdb answers the watch only after the user gave up on it: that late
    answer is dropped, and the next command, a watch on x * 2, shows its
    own value, not x's."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5,
                    env_extra=_jdb_stub_env(JDB_WATCH_ASKED, nth=2)) as w:
        _jdb_watch_held_at_a_step(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_JDB_WATCH, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, JDB_DID_NOT_ANSWER_WATCH, STEP_TIMEOUT_S), \
            "Esc should end the wait:\n%s" % _screen(w)
        _add_watch(w, JDB_LATE_WATCH)
        assert _wait_for(w, lambda: _watch_row(w, JDB_LATE_WATCH) is not None,
                         STEP_TIMEOUT_S), \
            "the watch should get an answer:\n%s" % _screen(w)
        assert _watch_row(w, JDB_LATE_WATCH).startswith(JDB_LATE_VALUE), \
            "the watch took another command's answer (%r):\n%s" \
            % (_watch_row(w, JDB_LATE_WATCH), _screen(w))


# @scenario SC-debug-49
def test_jdb_f8_f8_typed_during_the_watches_steps_twice(tmp_path):
    """Two F8s typed while jdb has not answered a watch at a stop are kept,
    in order: once the answer comes the program steps twice, and nothing
    lands in the file."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5,
                    env_extra=_jdb_stub_env(JDB_WATCH_ASKED, nth=2)) as w:
        _jdb_watch_held_at_a_step(w, tmp_path)
        w.key(F8, delay=0.2)
        w.key(F8, delay=0.2)
        _jdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_STEPS_AFTER_TWO,
                         STEP_TIMEOUT_S), \
            "the two F8s typed during the watch should step twice (mark " \
            "on %s):\n%s" % (_mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == JDB_STEPS_AFTER_TWO, \
            "only the two F8s typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == JDB_STEPS_PROG, \
            "a key typed while jdb answered landed in the file:\n%s" \
            % _screen(w)


# @scenario SC-debug-49
def test_jdb_keys_typed_during_the_start_are_kept_or_refused(tmp_path):
    """While jdb has not answered the first breakpoint of the start, F8 is
    kept and steps once the start has stopped on the breakpoint, and Ctrl-G
    K is refused with the waiting line, its letter not typed into the
    file."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5, env_extra=_jdb_stub_env(JDB_BREAK_ASKED)) as w:
        _move_down(w, JDB_STEPS_BREAK_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _jdb_stub_holds(w, tmp_path, JDB_BREAK_ASKED)
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "k", delay=0.5)
        waiting = WAITING_FOR_JDB_START_BREAK % JDB_STEPS_BREAK_LINE
        assert _status_row_says(w, _waiting_head(waiting), STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for jdb's answer, not ask it:\n%s" \
            % _screen(w)
        _jdb_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_STEPS_NEXT_LINE,
                         JDB_START_TIMEOUT_S), \
            "the F8 typed during the start should step once the start " \
            "stopped (mark on %s):\n%s" % (_mark_line(w), _screen(w))
        _the_kept_stack_opens(w)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == JDB_STEPS_NEXT_LINE, \
            "only the F8 typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == JDB_STEPS_PROG, \
            "a key typed while jdb started landed in the file:\n%s" \
            % _screen(w)


# A line passed three times, so a breakpoint jdb still has there after its
# mark is taken off stops the program again.  jdb takes "stop at" for a line
# it already has as a second breakpoint, and "clear" takes out one of them.
JDB_PASSES_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int s = 0;\n"
    "        for (int i = 0; i < 3; i++) {\n"
    "            s += i;\n"
    "        }\n"
    "        System.out.println(\"S \" + s);\n"
    "    }\n"
    "}\n"
)
JDB_PASSES_LINE = 5


# @scenario SC-debug-50
def test_jdb_breakpoint_given_up_is_not_set_twice(tmp_path):
    """jdb's answer to a breakpoint of the start is given up on, though jdb
    sets it.  The next Ctrl-G R sets jdb up again and clears that line
    before setting it once more, so jdb never holds the line twice; once
    the mark is taken off, the program runs to its end without stopping
    there again."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_PASSES_PROG, filename="P.java",
                    wait=1.5, env_extra=_jdb_stub_env(JDB_BREAK_ASKED)) as w:
        _move_down(w, JDB_PASSES_LINE - 1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _jdb_stub_holds(w, tmp_path, JDB_BREAK_ASKED)
        w.key(ESC, delay=0.5)
        given_up = JDB_DID_NOT_ANSWER_BREAK % JDB_PASSES_LINE
        assert _status_row_says(w, given_up, STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (given_up, _screen(w))
        clear = "CMD clear P:%d\n" % JDB_PASSES_LINE
        again = "CMD stop at P:%d\n" % JDB_PASSES_LINE
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_PASSES_LINE,
                         JDB_START_TIMEOUT_S), \
            "the start set up again should stop on line %d:\n%s\n%s" \
            % (JDB_PASSES_LINE, _screen(w), _jdb_stub_log(tmp_path))
        log = _jdb_stub_log(tmp_path).split("RELEASE", 1)[1]
        assert clear in log and again in log and \
            log.index(clear) < log.index(again), \
            "the line jdb set unanswered should be cleared before it is " \
            "set again:\n%s" % log
        _go_to_line(w, JDB_PASSES_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        w.key(CTRL_G, "r", delay=1.0)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) != JDB_PASSES_LINE, \
            "with its mark off, the line must not stop the program again " \
            "(stub log:\n%s):\n%s" % (_jdb_stub_log(tmp_path), _screen(w))
        _quit_and_see_the_session_gone(w)


# A program that waits at a gate (tests/program_gate.py) on its way to a
# breakpoint: Pause pressed meanwhile sends jdb "suspend", which the stand-in
# holds until the row lets the program go and it has stopped on the
# breakpoint by itself, so the suspend meets jdb at that stop, as when the
# breakpoint wins the race against a Pause.
JDB_PAUSE_RACE_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int x = 7;\n"
    + program_gate.MARKER + "\n"
    "        x = x + 1;\n"
    "        System.out.println(\"X \" + x);\n"
    "    }\n"
    "}\n"
)
JDB_PAUSE_RACE_FIRST_LINE = 4     # the gate line;  x is 7
JDB_PAUSE_RACE_STOP_LINE = 5      # x = x + 1;  reached after the sleep
JDB_PAUSE_RACE_X = 7
JDB_SUSPEND_ASKED = "suspend"     # jdb's command for Pause


# @scenario SC-debug-07
def test_jdb_pause_that_meets_a_stop_is_taken_back(tmp_path):
    """Pause's "suspend" reaches jdb only after the program stopped on a
    breakpoint by itself, and jdb answers it at that stop with a line and
    one more prompt.  That answer is taken back before the stop's own
    commands: the watch shows its own value, not jdb's words on the
    suspend."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(JDB_PAUSE_RACE_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5,
                    env_extra=_jdb_stub_env(JDB_SUSPEND_ASKED)) as w:
        _stop_java_on(w, JDB_PAUSE_RACE_FIRST_LINE)
        _add_watch(w, JDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) ==
                         JDB_PAUSE_RACE_X, STEP_TIMEOUT_S), _screen(w)
        _source_window_on_top(w)
        _go_to_line(w, JDB_PAUSE_RACE_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        w.key(*CTRL_G_I, delay=0.3)
        _jdb_stub_holds(w, tmp_path, JDB_SUSPEND_ASKED)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_PAUSE_RACE_STOP_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "the program should stop on line %d (mark on %s):\n%s" \
            % (JDB_PAUSE_RACE_STOP_LINE, _mark_line(w), _screen(w))
        assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) ==
                         JDB_PAUSE_RACE_X, STEP_TIMEOUT_S), \
            "the watch should show its own answer, not jdb's answer to the " \
            "suspend (%r):\n%s" % (_watch_row(w, JDB_WATCH), _screen(w))


# How the stop jdb reports while a watch is answered arrives: before the
# answer, or right behind its prompt in the same read.
JDB_EVENT_HOWS = ["behind", "during"]


# @scenario SC-debug-49
@pytest.mark.parametrize("how", JDB_EVENT_HOWS)
def test_jdb_breakpoint_hit_during_an_answer_is_marked(tmp_path, how):
    """While jdb answers a watch at a step's stop it reports a breakpoint
    hit (here the stand-in plays back the first one, on line 4).  The watch
    shows its own value, not jdb's words on the stop, and the hit is kept
    and shown as the stop it is: the mark ends on its line."""
    _need("jdb", "javac")
    env = _jdb_stub_env("", extra={"XWPE_STUB_EVENT_ON": JDB_WATCH_ASKED,
                                   "XWPE_STUB_EVENT_NTH": "2",
                                   "XWPE_STUB_EVENT_HOW": how})
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        _stop_java_on(w, JDB_STEPS_BREAK_LINE)
        _add_watch(w, JDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) == 1,
                         STEP_TIMEOUT_S), _screen(w)
        w.key(F8, delay=0.3)
        assert _wait_for(w, lambda: ("EVENT " + how) in
                         _jdb_stub_log(tmp_path), STEP_TIMEOUT_S), \
            "the stand-in should play the stop back (stub log:\n%s):\n%s" \
            % (_jdb_stub_log(tmp_path), _screen(w))
        assert _wait_for(w, lambda: _mark_line(w) == JDB_STEPS_BREAK_LINE,
                         STEP_TIMEOUT_S), \
            "the breakpoint hit jdb reported during the answer should be " \
            "marked on line %d (mark on %s):\n%s" \
            % (JDB_STEPS_BREAK_LINE, _mark_line(w), _screen(w))
        assert _watch_value(w, JDB_WATCH) == JDB_STEPS_X_AT_NEXT, \
            "the watch took jdb's words on the stop for its value (%r):\n%s" \
            % (_watch_row(w, JDB_WATCH), _screen(w))


# A String whose lines start the way jdb's prompts do.  jdb's print writes
# a String as it is, line ends included, so those lines come in the middle
# of the answer.
JDB_PROMPT_TEXT_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        String s = \"one\\n> two\\nmain[1] three\";\n"
    "        int x = 3;\n"
    "        x = x + 1;\n"
    "        x = x + 1;\n"
    "        System.out.println(s + x);\n"
    "    }\n"
    "}\n"
)
JDB_PROMPT_TEXT_WATCH = "s"
JDB_PROMPT_TEXT_BREAK_LINE = 5    # x = x + 1;  x is 3
JDB_PROMPT_TEXT_NEXT_LINE = 6     # x is 4
JDB_PROMPT_TEXT_X = 3


# @scenario SC-debug-07
def test_jdb_string_watch_with_prompt_like_lines_keeps_the_next_watch(
        tmp_path):
    """A watch on a String whose lines start like jdb's prompt ("> two",
    "main[1] three") ends where jdb's answer ends: the watch on x after it
    shows x's value, at this stop and at the next."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_PROMPT_TEXT_PROG, filename="P.java",
                    wait=1.5) as w:
        _stop_java_on(w, JDB_PROMPT_TEXT_BREAK_LINE)
        _add_watch(w, JDB_PROMPT_TEXT_WATCH)
        assert _wait_for(w, lambda: _watch_row(w, JDB_PROMPT_TEXT_WATCH)
                         is not None, STEP_TIMEOUT_S), _screen(w)
        _add_watch(w, JDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) ==
                         JDB_PROMPT_TEXT_X, STEP_TIMEOUT_S), \
            "the watch on x took part of the String's answer (%r):\n%s" \
            % (_watch_row(w, JDB_WATCH), _screen(w))
        _source_window_on_top(w)
        w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_PROMPT_TEXT_NEXT_LINE
                         and _watch_value(w, JDB_WATCH) ==
                         JDB_PROMPT_TEXT_X + 1, STEP_TIMEOUT_S), \
            "at the next stop x should be %d (mark on %s, x %r):\n%s" \
            % (JDB_PROMPT_TEXT_X + 1, _mark_line(w),
               _watch_row(w, JDB_WATCH), _screen(w))


# A second thread passes line 8 every tenth of a second.  A watch that
# calls a method lets every thread run while jdb runs the method, so that
# thread reaches its breakpoint while jdb answers the watch, and jdb then
# never finishes the call: the real race of an event during an answer.
JDB_SECOND_THREAD_PROG = (
    "public class P {\n"
    "    static int tick = 0;\n"
    "    static int slow() throws Exception {\n"
    "        Thread.sleep(1500); return 42; }\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        Thread t = new Thread(() -> {\n"
    "            while (true) {\n"
    "                tick++;\n"
    "                try { Thread.sleep(100); } catch (Exception e) { }\n"
    "            }\n"
    "        });\n"
    "        t.setDaemon(true);\n"
    "        t.start();\n"
    "        int x = 3;\n"
    "        " + program_gate.MARKER + "\n"
    "        System.out.println(\"X \" + x);\n"
    "    }\n"
    "}\n"
)
JDB_SECOND_THREAD_PROG = program_gate.sleeping_program(
    JDB_SECOND_THREAD_PROG, "a second thread ticks on its own while the main "
    "thread stops: the sleep is the subject")
JDB_SECOND_THREAD_STOP_LINE = 15  # main stops here first
JDB_SECOND_THREAD_LINE = 8         # the other thread's breakpoint
JDB_SLOW_WATCH = "P.slow()"
WAITING_FOR_JDB_SLOW = "waiting for jdb to answer `print P.slow()`"
JDB_STILL_ANSWERING = "jdb is still answering"


# @scenario SC-debug-50
def test_jdb_breakpoint_hit_while_a_watch_hangs_is_shown_after_esc(tmp_path):
    """With the real jdb: another thread reaches a breakpoint while jdb runs
    a watch's method call, and jdb never finishes the call.  Esc gives up on
    the watch; the stop jdb reported is then marked, and a debugger key is
    taken, not refused as "still answering"."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill(JDB_SECOND_THREAD_PROG, "java", fixed_pass=1)
    with WpeSession(str(tmp_path), prog, filename="P.java", wait=1.5) as w:
        _stop_java_on(w, JDB_SECOND_THREAD_STOP_LINE)
        _source_window_on_top(w)
        _go_to_line(w, JDB_SECOND_THREAD_LINE)
        w.key(CTRL_G, "b", delay=1.0)
        _add_watch(w, JDB_SLOW_WATCH)
        if _status_row_says(w, WAITING_FOR_JDB_SLOW, STEP_TIMEOUT_S):
            w.key(ESC, delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_SECOND_THREAD_LINE,
                         STEP_TIMEOUT_S), \
            "the breakpoint the other thread reached should be marked " \
            "(mark on %s):\n%s" % (_mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        _source_window_on_top(w)
        w.key(CTRL_G, "k", delay=1.0)
        assert JDB_STILL_ANSWERING not in _bottom_bar(w), \
            "after the stop is shown a debugger key should be taken:\n%s" \
            % _screen(w)
        gate.open(1)                     # main may end once the row is done
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-50
def test_jdb_stop_after_esc_takes_the_answer_to_its_own_print(tmp_path):
    """The watch's "print x" at a step's stop is never answered (the
    stand-in drops it, as jdb drops a call that never returns), and a
    breakpoint hit comes meanwhile.  After Esc the stop asks "print x"
    again and jdb answers it: that answer is the watch's, though it reads
    like the late one still owed, so the watch shows x and a debugger key
    is taken."""
    _need("jdb", "javac")
    env = _jdb_stub_env(JDB_WATCH_ASKED, nth=2,
                        extra={"XWPE_STUB_STALL_NEVER": "1",
                               "XWPE_STUB_EVENT_ON": JDB_WATCH_ASKED,
                               "XWPE_STUB_EVENT_NTH": "2"})
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        _stop_java_on(w, JDB_STEPS_BREAK_LINE)
        _add_watch(w, JDB_WATCH)
        assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) == 1,
                         STEP_TIMEOUT_S), _screen(w)
        _source_window_on_top(w)
        w.key(F8, delay=0.3)
        _jdb_stub_holds(w, tmp_path, JDB_WATCH_ASKED)
        assert _status_row_says(w, WAITING_FOR_JDB_WATCH, STEP_TIMEOUT_S), \
            _screen(w)
        w.key(ESC, delay=0.5)
        assert _wait_for(w, lambda: _watch_value(w, JDB_WATCH) ==
                         JDB_STEPS_X_AT_NEXT, STEP_TIMEOUT_S), \
            "the watch should show jdb's answer to the print asked again " \
            "(%r, stub log:\n%s):\n%s" \
            % (_watch_row(w, JDB_WATCH), _jdb_stub_log(tmp_path), _screen(w))
        assert _mark_line(w) == JDB_STEPS_BREAK_LINE, _screen(w)
        w._drain(NOTHING_MORE_S)
        _source_window_on_top(w)
        w.key(CTRL_G, "k", delay=1.0)
        assert JDB_STILL_ANSWERING not in _bottom_bar(w), \
            "after the stop is shown a debugger key should be taken:\n%s" \
            % _screen(w)


JDB_UNKNOWN_WATCH = "nosuch"      # a name P.main does not have
JDB_UNKNOWN_ASKED = "print nosuch"
JDB_UNKNOWN_VALUE = "No symbol in current context"   # jdb: "ParseException: Name unknown: nosuch" and a null


# @scenario SC-debug-50
def test_jdb_stop_after_esc_takes_a_refused_print_whole(tmp_path):
    """As above, but jdb refuses the print asked again: its answer is the
    parser's complaint and then " nosuch = null".  Both lines are that
    answer's, so the watch says the name has no symbol (gdb's words, not
    jdb's null), the stop is marked and a debugger key is taken."""
    _need("jdb", "javac")
    env = _jdb_stub_env(JDB_UNKNOWN_ASKED, nth=2,
                        extra={"XWPE_STUB_STALL_NEVER": "1",
                               "XWPE_STUB_EVENT_ON": JDB_UNKNOWN_ASKED,
                               "XWPE_STUB_EVENT_NTH": "2"})
    with WpeSession(str(tmp_path), JDB_STEPS_PROG, filename="P.java",
                    wait=1.5, env_extra=env) as w:
        _stop_java_on(w, JDB_STEPS_BREAK_LINE)
        _add_watch(w, JDB_UNKNOWN_WATCH)
        assert _wait_for(w, lambda: _watch_row(w, JDB_UNKNOWN_WATCH) ==
                         JDB_UNKNOWN_VALUE, STEP_TIMEOUT_S), _screen(w)
        _source_window_on_top(w)
        w.key(F8, delay=0.3)
        _jdb_stub_holds(w, tmp_path, JDB_UNKNOWN_ASKED)
        w.key(ESC, delay=0.5)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_STEPS_BREAK_LINE,
                         STEP_TIMEOUT_S), _screen(w)
        w._drain(NOTHING_MORE_S)
        _source_window_on_top(w)
        w.key(CTRL_G, "k", delay=1.0)
        assert JDB_STILL_ANSWERING not in _bottom_bar(w), \
            "the value line of jdb's refusal was taken for the late " \
            "answer, so its prompt was never seen (stub log:\n%s):\n%s" \
            % (_jdb_stub_log(tmp_path), _screen(w))
        assert _watch_row(w, JDB_UNKNOWN_WATCH) == JDB_UNKNOWN_VALUE, \
            _screen(w)


# @scenario SC-debug-07
def test_jdb_continue_after_a_pause_that_met_a_stop_runs_on(tmp_path):
    """Pause's "suspend" reaches jdb after the program stopped on a
    breakpoint by itself, so it holds the program a second time.  Continue
    then lets the program run to its end, instead of leaving it held while
    the editor says it runs."""
    _need("jdb", "javac")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path),
                    gate.fill(JDB_PAUSE_RACE_PROG, "java", fixed_pass=1),
                    filename="P.java", wait=1.5,
                    env_extra=_jdb_stub_env(JDB_SUSPEND_ASKED)) as w:
        _stop_java_on(w, JDB_PAUSE_RACE_FIRST_LINE)
        _source_window_on_top(w)
        _go_to_line(w, JDB_PAUSE_RACE_STOP_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        w.key(*CTRL_G_I, delay=0.3)
        _jdb_stub_holds(w, tmp_path, JDB_SUSPEND_ASKED)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == JDB_PAUSE_RACE_STOP_LINE,
                         LIVE_STOP_TIMEOUT_S), \
            "the program should stop on line %d (mark on %s):\n%s" \
            % (JDB_PAUSE_RACE_STOP_LINE, _mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        w.key(CTRL_G, "r", delay=0.5)
        assert _wait_for(w, lambda: "X %d" % (JDB_PAUSE_RACE_X + 1)
                         in _screen(w), LIVE_STOP_TIMEOUT_S), \
            "Continue should let the program run to its end (stub log:\n" \
            "%s):\n%s" % (_jdb_stub_log(tmp_path), _screen(w))


# ---- a68g's answers, start and resumes, read while the editor keeps its keys
#
# tests/stubs/a68g/a68g stands in front of the real a68g and holds back one
# monitor command (XWPE_STUB_STALL) until the editor sends another line or
# the test writes to its release pipe, as the gdb, pdb and jdb stubs do.

A68G_STUB_DIR = os.path.join(STUBS_DIR, "a68g")
A68G_STUB_LOG = "a68g-stub.log"
A68G_STUB_RELEASE = "a68g-stub.release"
A68G_ANSWER_TIMEOUT_S = 2         # the deadline row's XWPE_DEBUG_ANSWER_TIMEOUT
A68G_WATCH = "x"
A68G_WATCH_ASKED = "evaluate x"   # a68g's command for that watch
WAITING_FOR_A68G_WATCH = "waiting for a68g to answer `evaluate x`"
A68G_DID_NOT_ANSWER_WATCH = "a68g did not answer `evaluate x`"
A68G_BREAK_ASKED = "breakpoint "  # a68g's command that sets a breakpoint
WAITING_FOR_A68G_START_BREAK = "waiting for a68g to answer `breakpoint %d`"
A68G_DID_NOT_ANSWER_BREAK = "a68g did not answer `breakpoint %d`"
A68G_CLEAR_ALL = "breakpoint clear breakpoints"
A68G_LATE_WATCH = "x * 2"         # its value is not x's
A68G_LATE_VALUE = 4
# a68g writes a value as "(INT) +2", after "(REF INT) refers to frame(N)"
# for a variable.
A68G_INT_VALUE = re.compile(r"\(INT\)\s*([+-]?\d+)")

# Four assignments in a row to x, so a watch has a value at each stop and
# two typed-ahead F8s have lines to land on.
A68G_STEPS_PROG = (
    "INT x := 1;\n"
    "x := x + 1;\n"
    "x := x + 1;\n"
    "x := x + 1;\n"
    "x := x + 1;\n"
    "print ((x, new line))\n"
)
A68G_STEPS_BREAK_LINE = 2         # x is 1
A68G_STEPS_NEXT_LINE = 3          # x is 2
A68G_STEPS_AFTER_TWO = 5          # two more F8s from line 3
A68G_STEPS_X_AT_BREAK = 1


def _a68g_stub_env(stall, nth=1, extra=None):
    """PATH with the holding a68g first, holding the @nth command that
    starts with @stall."""
    env = {"PATH": A68G_STUB_DIR + ":" + os.environ.get("PATH", ""),
           "XWPE_STUB_REAL_A68G": shutil.which("a68g") or "",
           "XWPE_STUB_STALL": stall,
           "XWPE_STUB_STALL_NTH": str(nth)}
    if extra:
        env.update(extra)
    return env


def _a68g_stub_log(tmp_path):
    try:
        with open(str(tmp_path / A68G_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


def _a68g_stub_holds(w, tmp_path, stall):
    """Wait until the stub says it holds the command that starts with
    @stall: the editor is then waiting for a68g's answer."""
    assert _wait_for(w, lambda: ("STALL " + stall) in _a68g_stub_log(tmp_path),
                     START_TIMEOUT_S), \
        "the editor should have sent %r (stub log:\n%s):\n%s" \
        % (stall, _a68g_stub_log(tmp_path), _screen(w))


def _a68g_stub_release(tmp_path):
    """Let the held command go to a68g."""
    with open(str(tmp_path / A68G_STUB_RELEASE), "w") as fh:
        fh.write("go\n")


def _a68g_watch_value(w, name):
    """The number a68g gave watch @name, or None while it shows none."""
    row = _watch_row(w, name)
    if row is None:
        return None
    found = A68G_INT_VALUE.findall(row)
    if not found:
        return None
    return int(found[-1])


def _a68g_watch_held_at_a_step(w, tmp_path):
    """Stop on the breakpoint, watch x, then F8: at the step's stop a68g is
    asked `evaluate x` again, and the stub holds that second one."""
    _stop_in_the_function(w, A68G_STEPS_BREAK_LINE, START_TIMEOUT_S)
    _add_watch(w, A68G_WATCH)
    assert _wait_for(w, lambda: _a68g_watch_value(w, A68G_WATCH) ==
                     A68G_STEPS_X_AT_BREAK, STEP_TIMEOUT_S), _screen(w)
    w.key(F8, delay=0.3)
    _a68g_stub_holds(w, tmp_path, A68G_WATCH_ASKED)


# @scenario SC-debug-49
def test_a68g_keys_reach_the_editor_while_it_answers(tmp_path):
    """While a68g has not answered a watch at a step's stop, Ctrl-G K
    reaches the editor and is kept behind the waiting line, which names the
    kept key; no Stack window opens meanwhile and its letter is not typed
    into the file.  Once a68g answers, the stop is marked."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_STEPS_PROG, filename="p.a68",
                    wait=1.5,
                    env_extra=_a68g_stub_env(A68G_WATCH_ASKED, nth=2)) as w:
        _a68g_watch_held_at_a_step(w, tmp_path)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(w, _waiting_head(WAITING_FOR_A68G_WATCH),
                                STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for a68g's answer, not ask it:\n%s" \
            % _screen(w)
        w.save(lands=False)         # the Watches window is read-only: no write
        assert wait_until(w, lambda: READ_ONLY_NOTICE_WORDS in _screen(w),
                          tmo=STEP_TIMEOUT_S,
                          what="the read-only notice the save opened"), \
            _screen(w)
        assert w.text() == A68G_STEPS_PROG, \
            "a key typed while a68g answered landed in the file:\n%s" \
            % _screen(w)
        _a68g_stub_release(tmp_path)
        stop_waits_behind_notice(w, READ_ONLY_NOTICE_WORDS,
                                 A68G_STEPS_NEXT_LINE, STEP_TIMEOUT_S)
        assert _mark_line(w) == A68G_STEPS_NEXT_LINE, \
            "once a68g answers the stop should be marked (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


A68G_ANSWER_ENDS = {
    "esc": {"key": ESC, "env": None, "says": A68G_DID_NOT_ANSWER_WATCH},
    "ctrl_c": {"key": CTRL_C, "env": None, "says": A68G_DID_NOT_ANSWER_WATCH},
    "deadline": {"key": None,
                 "env": gui_owner.product_env("XWPE_DEBUG_ANSWER_TIMEOUT",
                                              A68G_ANSWER_TIMEOUT_S),
                 "says": A68G_DID_NOT_ANSWER_WATCH + " within"},
}


# @scenario SC-debug-50
@pytest.mark.parametrize("how", sorted(A68G_ANSWER_ENDS))
def test_a68g_stalled_answer_ends_with_a_message_and_quit_works(tmp_path, how):
    """An a68g that does not answer a watch at a stop: the waiting line
    comes, Esc, Ctrl-C or the deadline ends the wait with a line naming the
    command, and Debug > Quit then ends the session with nothing left."""
    case = A68G_ANSWER_ENDS[how]
    _need("a68g")
    env = _a68g_stub_env(A68G_WATCH_ASKED, nth=2, extra=case["env"])
    with WpeSession(str(tmp_path), A68G_STEPS_PROG, filename="p.a68",
                    wait=1.5, env_extra=env) as w:
        _a68g_watch_held_at_a_step(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_A68G_WATCH, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        if case["key"]:
            w.key(case["key"], delay=0.5)
        assert _status_row_says(w, case["says"], STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (case["says"], _screen(w))
        _quit_and_see_the_session_gone(w)


# @scenario SC-debug-50
def test_a68g_answer_after_a_cancel_is_not_taken_for_the_next(tmp_path):
    """a68g answers the watch only after the user gave up on it: that late
    answer is dropped, and the next command, a watch on x * 2, shows its
    own value, not x's."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_STEPS_PROG, filename="p.a68",
                    wait=1.5,
                    env_extra=_a68g_stub_env(A68G_WATCH_ASKED, nth=2)) as w:
        _a68g_watch_held_at_a_step(w, tmp_path)
        assert _status_row_says(w, WAITING_FOR_A68G_WATCH, STEP_TIMEOUT_S), \
            "the waiting line should come:\n%s" % _screen(w)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, A68G_DID_NOT_ANSWER_WATCH,
                                STEP_TIMEOUT_S), \
            "Esc should end the wait:\n%s" % _screen(w)
        _add_watch(w, A68G_LATE_WATCH)
        assert _wait_for(w, lambda: _a68g_watch_value(w, A68G_LATE_WATCH)
                         is not None, STEP_TIMEOUT_S), \
            "the watch should get an answer:\n%s" % _screen(w)
        assert _a68g_watch_value(w, A68G_LATE_WATCH) == A68G_LATE_VALUE, \
            "the watch took another command's answer (%r):\n%s" \
            % (_watch_row(w, A68G_LATE_WATCH), _screen(w))


# @scenario SC-debug-49
def test_a68g_f8_f8_typed_during_the_watches_steps_twice(tmp_path):
    """Two F8s typed while a68g has not answered a watch at a stop are
    kept, in order: once the answer comes the program steps twice, and
    nothing lands in the file."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_STEPS_PROG, filename="p.a68",
                    wait=1.5,
                    env_extra=_a68g_stub_env(A68G_WATCH_ASKED, nth=2)) as w:
        _a68g_watch_held_at_a_step(w, tmp_path)
        w.key(F8, delay=0.2)
        w.key(F8, delay=0.2)
        _a68g_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == A68G_STEPS_AFTER_TWO,
                         STEP_TIMEOUT_S), \
            "the two F8s typed during the watch should step twice (mark " \
            "on %s):\n%s" % (_mark_line(w), _screen(w))
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == A68G_STEPS_AFTER_TWO, \
            "only the two F8s typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == A68G_STEPS_PROG, \
            "a key typed while a68g answered landed in the file:\n%s" \
            % _screen(w)


# @scenario SC-debug-49
def test_a68g_keys_typed_during_the_start_are_kept_or_refused(tmp_path):
    """While a68g has not answered the first breakpoint of the start, F8 is
    kept and steps once the start has stopped on the breakpoint, and Ctrl-G
    K is refused with the waiting line, its letter not typed into the
    file."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_STEPS_PROG, filename="p.a68",
                    wait=1.5, env_extra=_a68g_stub_env(A68G_BREAK_ASKED)) as w:
        _go_to_line(w, A68G_STEPS_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _a68g_stub_holds(w, tmp_path, A68G_BREAK_ASKED)
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "k", delay=0.5)
        waiting = WAITING_FOR_A68G_START_BREAK % A68G_STEPS_BREAK_LINE
        assert _status_row_says(w, _waiting_head(waiting), STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, KEPT_STACK_TAIL, STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Show stack:\n%s" \
            % _screen(w)
        # with the kept key on the waiting line: we_debug.c e_d_waiting_compose
        assert " Stack " not in _screen(w), \
            "Ctrl-G K must wait for a68g's answer, not ask it:\n%s" \
            % _screen(w)
        _a68g_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == A68G_STEPS_NEXT_LINE,
                         START_TIMEOUT_S), \
            "the F8 typed during the start should step once the start " \
            "stopped (mark on %s):\n%s" % (_mark_line(w), _screen(w))
        _the_kept_stack_opens(w)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) == A68G_STEPS_NEXT_LINE, \
            "only the F8 typed should step (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        w.save()
        assert w.text() == A68G_STEPS_PROG, \
            "a key typed while a68g started landed in the file:\n%s" \
            % _screen(w)


# Narrow enough that not even the shortest cut of the command fits beside the
# kept keys, in the first second as in the tenth.
WAITING_LINE_NARROW_COLS = 74


# @scenario SC-debug-49
def test_the_waiting_line_leaves_the_command_out_before_it_loses_its_first_words(tmp_path):
    """With two keys kept and no room for the command, the row still begins
    with who is waited for, and says how to leave and which keys wait."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_STEPS_PROG, filename="p.a68", wait=1.5,
                    cols=WAITING_LINE_NARROW_COLS,
                    env_extra=_a68g_stub_env(A68G_BREAK_ASKED)) as w:
        _go_to_line(w, A68G_STEPS_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _a68g_stub_holds(w, tmp_path, A68G_BREAK_ASKED)
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "k", delay=0.5)
        assert _status_row_says(w, KEPT_STACK_TAIL + " (+1)", STEP_TIMEOUT_S), \
            "the waiting line should end with the kept keys:\n%s" % _screen(w)
        row = _bottom_bar(w)
        assert row.lstrip().startswith("waiting for a68g ") and "(Esc cancels)" in row, \
            "the waiting line lost its first words: %r" % row
        _a68g_stub_release(tmp_path)
        assert _wait_for(w, lambda: _mark_line(w) == A68G_STEPS_NEXT_LINE,
                         START_TIMEOUT_S), \
            "the kept F8 should step (mark on %s):\n%s" % (_mark_line(w), _screen(w))


# A line passed three times, so a breakpoint a68g still has there after its
# mark is taken off stops the program again.  a68g takes off its
# breakpoints only all at once ("breakpoint clear breakpoints").
A68G_PASSES_PROG = (
    "INT s := 0;\n"
    "FOR i TO 3 DO\n"
    "   s +:= i\n"
    "OD;\n"
    "print ((s, new line))\n"
)
A68G_PASSES_LINE = 3


# @scenario SC-debug-50
def test_a68g_breakpoint_given_up_is_not_set_twice(tmp_path):
    """a68g's answer to a breakpoint of the start is given up on, though
    a68g sets it.  The next Ctrl-G R sets a68g up again and clears its
    breakpoints before setting the line once more; once the mark is taken
    off, the program runs to its end without stopping there again."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_PASSES_PROG, filename="p.a68",
                    wait=1.5, env_extra=_a68g_stub_env(A68G_BREAK_ASKED)) as w:
        _go_to_line(w, A68G_PASSES_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        _a68g_stub_holds(w, tmp_path, A68G_BREAK_ASKED)
        w.key(ESC, delay=0.5)
        given_up = A68G_DID_NOT_ANSWER_BREAK % A68G_PASSES_LINE
        assert _status_row_says(w, given_up, STEP_TIMEOUT_S), \
            "the wait should end with %r:\n%s" % (given_up, _screen(w))
        clear = "CMD %s\n" % A68G_CLEAR_ALL
        again = "CMD breakpoint %d\n" % A68G_PASSES_LINE
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == A68G_PASSES_LINE,
                         START_TIMEOUT_S), \
            "the start set up again should stop on line %d:\n%s\n%s" \
            % (A68G_PASSES_LINE, _screen(w), _a68g_stub_log(tmp_path))
        log = _a68g_stub_log(tmp_path).split("RELEASE", 1)[1]
        assert clear in log and again in log and \
            log.index(clear) < log.index(again), \
            "a68g's breakpoints should be cleared before the line is set " \
            "again:\n%s" % log
        _go_to_line(w, A68G_PASSES_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        w.key(CTRL_G, "r", delay=1.0)
        w._drain(NOTHING_MORE_S)
        assert _mark_line(w) != A68G_PASSES_LINE, \
            "with its mark off, the line must not stop the program again " \
            "(stub log:\n%s):\n%s" % (_a68g_stub_log(tmp_path), _screen(w))
        _quit_and_see_the_session_gone(w)


A68G_CALLS_ASKED = "calls 64"     # a68g's command for its whole stack
WAITING_FOR_A68G_CALLS = "waiting for a68g to answer `calls "
A68G_SQ_LINE = 3                  # INT r = v * v;  inside sq


# @scenario SC-debug-49
def test_a68g_stack_enter_while_it_answers_is_kept_and_followed(tmp_path):
    """Stopped in sq with the Stack window listing its frames, Ctrl-G K asks
    a68g's stack again and a68g does not answer.  Enter on a row of the
    Stack window is kept with the waiting line and asks a68g nothing, and
    the mark stays on the stop meanwhile.  Once a68g answers, the Stack
    window lists the frames again, the kept Enter follows the frame it was
    typed on (here the main program, which has no source and says so) and
    Debug > Quit ends the session."""
    _need("a68g")
    with WpeSession(str(tmp_path), GOTO_A68, filename="p.a68", wait=1.5,
                    cols=STACK_COLS,
                    env_extra=_a68g_stub_env(A68G_CALLS_ASKED, nth=2)) as w:
        _stop_in_the_function(w, A68G_SQ_LINE, START_TIMEOUT_S)
        w.key(CTRL_G, "k", delay=0.5)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 2,
                         STEP_TIMEOUT_S), \
            "Ctrl-G K should list two frames:\n%s" % _screen(w)
        w.key(CTRL_G, "k", delay=0.5)
        _a68g_stub_holds(w, tmp_path, A68G_CALLS_ASKED)
        asked = _a68g_stub_log(tmp_path)
        w.key(DOWN, delay=0.3)
        w.key("\r", delay=0.5)
        assert _status_row_says(w, _waiting_head(WAITING_FOR_A68G_CALLS),
                                STEP_TIMEOUT_S), \
            "the waiting line should be on the status row:\n%s" \
            % _screen(w)
        assert _status_row_says(w, "kept: Follow frame", STEP_TIMEOUT_S), \
            "the waiting line should end with the kept Enter:\n%s" \
            % _screen(w)
        assert _a68g_stub_log(tmp_path) == asked, \
            "Enter while a68g answers must ask it nothing:\n%s" \
            % _a68g_stub_log(tmp_path)
        assert _mark_line(w) == A68G_SQ_LINE, \
            "the mark should stay on the stop (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        _a68g_stub_release(tmp_path)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 2,
                         STEP_TIMEOUT_S), \
            "once a68g answers the Stack window should list the frames:\n%s" \
            % _screen(w)
        # The row Enter was typed on is "(main program)", which has no
        # source: following it is answered with that box, which shows the
        # kept Enter was applied to the row it was typed on.
        assert _wait_for(w, lambda: "No Source-Code" in _screen(w),
                         STEP_TIMEOUT_S), \
            "the kept Enter should follow the row it was typed on:\n%s" \
            % _screen(w)
        w.key("\r", delay=0.4)
        _quit_and_see_the_session_gone(w)


# A loop that passes the user's breakpoint and then the cursor's line three
# times, so a Go to cursor breakpoint a68g still has stops a later pass.
A68G_CURSOR_LOOP_PROG = (
    "INT x := 0;\n"
    "FOR i TO 3 DO\n"
    "   x +:= i;\n"
    "   x +:= 1;\n"
    "   x +:= 2\n"
    "OD;\n"
    "print ((x, new line))\n"
)
A68G_CURSOR_LOOP_BREAK = 3        # the user's breakpoint, taken off later
A68G_CURSOR_LOOP_TARGET = 5       # the cursor's line for Go to cursor
A68G_EDITING_KEYS = "F4 Search"   # the source's bar once the session ended


def _a68g_session_over(w):
    """The session ended with the Watches over Messages: the status row says
    the program ended, or, after a key, names the editing keys again."""
    bar = _bottom_bar(w)
    return "Program exited" in bar or A68G_EDITING_KEYS in bar


# @scenario SC-debug-50
def test_a68g_go_to_cursor_breakpoint_of_a_given_up_stop_is_cleared(tmp_path):
    """Go to cursor stops on its line, but a68g does not answer the watch
    there and the user gives up on it.  Go to cursor's own breakpoint must
    not outlive that stop: with the user's breakpoint taken off, Ctrl-G R
    runs the loop to its end and never stops on the cursor's line again."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68G_CURSOR_LOOP_PROG, filename="p.a68",
                    wait=1.5,
                    env_extra=_a68g_stub_env(A68G_WATCH_ASKED, nth=2)) as w:
        _stop_in_the_function(w, A68G_CURSOR_LOOP_BREAK, START_TIMEOUT_S)
        _add_watch(w, A68G_WATCH)
        assert _wait_for(w, lambda: _a68g_watch_value(w, A68G_WATCH)
                         is not None, STEP_TIMEOUT_S), _screen(w)
        _source_window_on_top(w)
        _go_to_line(w, A68G_CURSOR_LOOP_TARGET)
        w.key(F4, delay=0.5)
        _a68g_stub_holds(w, tmp_path, A68G_WATCH_ASKED)
        w.key(ESC, delay=0.5)
        assert _status_row_says(w, A68G_DID_NOT_ANSWER_WATCH,
                                STEP_TIMEOUT_S), \
            "Esc should end the wait:\n%s" % _screen(w)
        w._drain(NOTHING_MORE_S)
        _source_window_on_top(w)
        _go_to_line(w, A68G_CURSOR_LOOP_BREAK)
        w.key(CTRL_G, "b", delay=0.5)
        assert _breakpoint_lines(w) == [], \
            "the user's breakpoint should be off:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert _runs_to_the_end_past(w, A68G_CURSOR_LOOP_TARGET,
                                     lambda: _a68g_session_over(w),
                                     START_TIMEOUT_S), \
            "Go to cursor's breakpoint outlived the stop given up on (mark " \
            "on %s, stub log:\n%s):\n%s" \
            % (_mark_line(w), _a68g_stub_log(tmp_path), _screen(w))


# ---- gdb over its machine interface ----

# What gdb says of the SIGINT that stopped a program, in any of its words.
SIGINT_WORDS = "SIGINT"


# @scenario SC-debug-64
def test_gdb_own_sigint_stop_is_not_reported(tmp_path, gdb_interface):
    """A breakpoint set while the program runs makes the editor stop it with
    SIGINT, tell gdb, and let it run on.  That stop is the editor's own: no
    signal is reported, nothing is marked, and the program runs on until it
    reaches the new breakpoint.  Under MI the stop is told apart by the
    record's reason and signal name, never by gdb's words."""
    case = BRK_LIVE_CASES["gdb"]
    with _live_session(tmp_path, case) as w:
        _run_into_the_program(w, case["break"], case["start_s"])
        _go_to_line(w, case["body"])
        w.key(CTRL_G, "b", delay=0.6)
        _assert_stops_on(w, case["body"], "a breakpoint set while running")
        assert SIGINT_WORDS not in _screen(w), \
            "the editor's own interrupt must not be reported:\n%s" \
            % _screen(w)
        _quit_and_see_the_session_gone(w)


# Prints the locale words its environment gives it.
LOCALE_C_PROG = (
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "int main(void)\n"
    "{\n"
    "  const char *m = getenv(\"LC_MESSAGES\");\n"
    "  const char *a = getenv(\"LC_ALL\");\n"
    "  printf(\"LCM=%s LCA=%s\\n\", m ? m : \"-\", a ? a : \"-\");\n"
    "  return 0;\n"
    "}\n"
)
LOCALE_USERS_MESSAGES = "fr_FR.UTF-8"
LOCALE_USERS_ALL = "en_US.UTF-8"   # what the test editor runs under anyway
LOCALE_SEEN = "LCM=%s LCA=%s" % (LOCALE_USERS_MESSAGES, LOCALE_USERS_ALL)


# @scenario SC-debug-65
def test_program_locale_is_the_users_under_gdb(tmp_path, gdb_interface):
    """The program run under gdb sees the user's locale, as in a shell: the
    editor never sets LC_MESSAGES or LC_ALL for gdb, which would hand them
    on to the program.  A guard: no code sets them today, so this row has
    never been seen red; it fails the day something does."""
    _need("gcc", "gdb")
    env = {"LC_MESSAGES": LOCALE_USERS_MESSAGES, "LC_ALL": LOCALE_USERS_ALL}
    with WpeSession(str(tmp_path), LOCALE_C_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)       # stops at the program's start
        assert _wait_for(w, lambda: _mark_line(w) is not None,
                         START_TIMEOUT_S), \
            "the session should stop at the start:\n%s" % _screen(w)
        w.key(CTRL_G, "r", delay=1.0)       # runs to the end
        assert _wait_for(w, lambda: _messages_hold(w, LOCALE_SEEN),
                         START_TIMEOUT_S), \
            "the program should print the user's locale, %r:\n%s" \
            % (LOCALE_SEEN, _screen(w))


# A program whose output looks like gdb's records and prompt, printed
# before it reaches a breakpoint.
RECORD_LOOKALIKE_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    "  printf(\"(gdb)\\n*stopped,reason=\\\"exited\\\",exit-code=\\\"01\\\"\\n\");\n"
    "  printf(\"1^done,value=\\\"99\\\"\\n(gdb)\\n\");\n"
    "  fflush(stdout);\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
RECORD_LOOKALIKE_BREAK = 8        # x = x + 1;
RECORD_LOOKALIKE_WATCH = "x"
RECORD_LOOKALIKE_VALUE = "x: 7"


ZOOM_KEY = "\033[15~"            # F5, Window > Zoom
FILE_START_KEY = "\033[5;5~"     # Ctrl-PgUp, the start of the text
MESSAGES_ZOOM_TURN_S = 0.8


def _messages_whole(w):
    """Every line Messages holds, not the six rows its window shows: zoom
    Messages to the whole desktop, read its rows, zoom it back and return to
    the source window.  At a stop the window shows the foot of the output
    below blank margin rows, so a line printed earlier can sit above the
    view while it is in Messages' text."""
    w.key(ALT_2, delay=MESSAGES_ZOOM_TURN_S)
    w.key(ZOOM_KEY, delay=MESSAGES_ZOOM_TURN_S)
    w.key(FILE_START_KEY, delay=MESSAGES_ZOOM_TURN_S)
    lines = _messages_lines(w)
    w.key(ZOOM_KEY, delay=MESSAGES_ZOOM_TURN_S)
    w.key(ALT_1, delay=MESSAGES_ZOOM_TURN_S)
    return lines


# @scenario SC-debug-66
def test_gdb_program_output_like_a_record_does_not_end_an_answer(
        tmp_path, gdb_interface):
    """The program prints lines that read as gdb's prompt, a stop record and
    a watch's answer.  They are the program's output: they reach Messages,
    the run stops on the breakpoint, and the watch shows the program's own
    value, not the printed one.  Under MI the program writes to its own
    terminal, never onto gdb's output."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), RECORD_LOOKALIKE_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, RECORD_LOOKALIKE_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == RECORD_LOOKALIKE_BREAK,
                         START_TIMEOUT_S), \
            _wait_failed(w, "the run should stop, marked, on line %d "
                         "(mark on %s)" % (RECORD_LOOKALIKE_BREAK,
                                            _mark_line(w)))
        # with the stop: we_debug.c e_d_drain_pty_to_messages
        assert _messages_hold(w, "*stopped,reason"), \
            "the program's look-alike lines belong in Messages:\n%s" \
            % _screen(w)
        _add_watch(w, RECORD_LOOKALIKE_WATCH)
        assert _wait_for(w, lambda: RECORD_LOOKALIKE_VALUE in _screen(w),
                         STEP_TIMEOUT_S), \
            "the watch should show the program's own value %r:\n%s" \
            % (RECORD_LOOKALIKE_VALUE, _screen(w))


# The look-alike program with a gate of the row's own (tests/program_gate.py)
# before the first printf and one between the two, so the row decides when
# each part is printed: which of the two reads of the terminal takes which
# line no longer depends on the clock or on the load of the host.  The first
# gate is what lets the row close Messages before the program prints, so the
# split happens with no Messages window open, as a user who closed it sees it.
RECORD_LOOKALIKE_SPLIT_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    + program_gate.MARKER + "\n"
    "  printf(\"(gdb)\\n*stopped,reason=\\\"exited\\\",exit-code=\\\"01\\\"\\n\");\n"
    "  fflush(stdout);\n"
    + program_gate.MARKER + "\n"
    "  printf(\"1^done,value=\\\"99\\\"\\n(gdb)\\n\");\n"
    "  fflush(stdout);\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
RECORD_LOOKALIKE_SPLIT_BREAK = 12     # x = x + 1;
# The row of the first printf, which the terminal holds while the program
# waits, and the four rows the program prints.
RECORD_LOOKALIKE_FIRST_ROW = '*stopped,reason="exited",exit-code="01"'
RECORD_LOOKALIKE_ROWS = ["(gdb)", RECORD_LOOKALIKE_FIRST_ROW,
                         '1^done,value="99"', "(gdb)"]


# @scenario SC-debug-66
def test_gdb_program_output_held_between_two_reads_reaches_messages(
        tmp_path, gdb_interface):
    """The program waits, prints two lines, waits again, prints two more and
    stops on the breakpoint, with Messages closed from before its first line.
    The editor takes the first two out of the terminal while the program runs
    and the rest at the stop, so at the stop Messages holds all four of the
    program's look-alike rows in the order it printed them, and not only the
    two the stop's own read took."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_markers(RECORD_LOOKALIKE_SPLIT_PROG, "c")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _go_to_line(w, RECORD_LOOKALIKE_SPLIT_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert gate.arrived(w, 1), \
            "the program should wait before it prints anything:\n%s" \
            % _screen(w)
        _close_messages_if_open(w)
        gate.open(1)
        assert gate.arrived(w, 2), \
            "the program should print its first two lines and wait between " \
            "them:\n%s" % _screen(w)
        # with the program held at its gate: tests/wpe_driver.py wait_until
        assert " Messages " not in _screen(w), \
            "the premise of the split: the program's first two lines were read " \
            "with no Messages window open, and reading them opened none:\n%s" \
            % _screen(w)
        w.key(ALT_F5, delay=0.2)
        assert _wait_for(w, lambda: USER_SCREEN_PROMPT in _screen(w),
                         USER_SCREEN_OPEN_S), \
            "Alt-F5 should open the User Screen while the program waits at " \
            "the gate:\n%s" % _screen(w)
        assert _wait_for(w, lambda: RECORD_LOOKALIKE_FIRST_ROW in _screen(w),
                         USER_SCREEN_OPEN_S), \
            "the editor should have taken the first part out of the terminal " \
            "before the row lets the program go on:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: USER_SCREEN_PROMPT not in _screen(w),
                         USER_SCREEN_OPEN_S), \
            "a key should return to the editor:\n%s" % _screen(w)
        gate.open(2)
        assert _wait_for(w,
                         lambda: _mark_line(w) == RECORD_LOOKALIKE_SPLIT_BREAK,
                         START_TIMEOUT_S), \
            "the run should stop, marked, on line %d (mark on %s):\n%s" \
            % (RECORD_LOOKALIKE_SPLIT_BREAK, _mark_line(w), _screen(w))
        _assert_program_rows(w, RECORD_LOOKALIKE_ROWS)


# A program that prints in two parts, held between them (tests/program_gate.py):
# the editor's loop reads the first part while the program runs, and the stop
# takes the rest.  The row decides when the second part is printed, so the
# split does not depend on the clock or on the load.
SPLIT_OUTPUT_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    "  printf(\"@@FIRST@@\"); fflush(stdout);\n"
    + program_gate.MARKER + "\n"
    "  printf(\"@@SECOND@@\"); fflush(stdout);\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
SPLIT_OUTPUT_BREAK = 9            # x = x + 1;
SPLIT_OUTPUT_START = "Starting program"
# (first part, second part, the rows Messages holds for them).
SPLIT_OUTPUT_CASES = {
    "inside-a-line": ("AAA", "BBB\\nCCC\\n", ["AAABBB", "CCC"]),
    "between-lines": ("AAA\\n", "BBB\\nCCC\\n", ["AAA", "BBB", "CCC"]),
    # The first read ends inside a line that follows a line break: the row
    # of the first part is the editor's own to continue, not to close.
    "after-a-break": ("AAA\\nBB", "B\\nCCC\\n", ["AAA", "BBB", "CCC"]),
    # A carriage return ends no line: the terminal's own "\r\n" can be cut
    # between the two bytes, and a lone one (a progress line) is dropped.
    "cr-at-edge": ("AAA\\r", "\\nBBB\\n", ["AAA", "BBB"]),
    "lone-cr": ("AAA\\nX50%\\r", "60%\\nCCC\\n", ["AAA", "X50%60%", "CCC"]),
}


def _output_rows_after_start(lines):
    """The rows of Messages after the debugger's "Starting program" line,
    which a long path to p.e continues on the next rows, without the empty
    row that ends the text: the program's own output."""
    at = [i for i, line in enumerate(lines)
          if line.startswith(SPLIT_OUTPUT_START)]
    rows = lines
    if at:
        end = at[-1] + 1
        while end < len(lines) and not "".join(lines[at[-1]:end]).endswith("/p.e"):
            end += 1
        rows = lines[end:]
    while rows and rows[-1] == "":
        rows = rows[:-1]
    return rows


# @scenario SC-debug-66
@pytest.mark.parametrize("case", sorted(SPLIT_OUTPUT_CASES))
def test_gdb_program_output_read_in_two_parts_keeps_its_lines_whole(
        tmp_path, gdb_interface, case):
    """The program prints a first part, waits at the row's gate, then prints
    the rest and reaches the breakpoint.  The editor reads the first part
    while the program runs and the rest at the stop.  Messages holds the
    program's lines as it printed them: a line split between the two reads
    is one line, and no empty row the program never printed lies between
    them."""
    _need("gcc", "gdb")
    first, second, expected = SPLIT_OUTPUT_CASES[case]
    gate = program_gate.ProgramGate(tmp_path)
    prog = SPLIT_OUTPUT_PROG.replace("@@FIRST@@", first.replace("%", "%%")) \
                            .replace("@@SECOND@@", second.replace("%", "%%"))
    prog = gate.fill_with(prog, gate.line("c", fixed_pass=1))
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _go_to_line(w, SPLIT_OUTPUT_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert gate.arrived(w, 1), \
            "the program should be held at the gate:\n%s" % _screen(w)
        needle = first.replace("\\r", "").split("\\n")[-1] or "AAA"
        assert _wait_for(w, lambda: _messages_hold(w, needle),
                         STEP_TIMEOUT_S), \
            "the editor should have read the first part:\n%s" % _screen(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == SPLIT_OUTPUT_BREAK,
                         START_TIMEOUT_S), \
            "the run should stop, marked, on line %d (mark on %s):\n%s" \
            % (SPLIT_OUTPUT_BREAK, _mark_line(w), _screen(w))
        rows = _output_rows_after_start(_messages_whole(w))
        assert rows == expected, \
            "Messages should hold the program's rows %r, not %r" \
            % (expected, rows)


# A line the program starts before a stop and ends after it.
ACROSS_STOP_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    "  printf(\"AAA\\nBB\"); fflush(stdout);\n"
    "  x = x + 1;\n"
    "  printf(\"B\\nCCC\\n\"); fflush(stdout);\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
ACROSS_STOP_BREAK = 6             # x = x + 1; after the half line
ACROSS_STOP_PRINT = 7             # the line that ends it
ACROSS_STOP_SECOND_BREAK = 8      # x = x + 1; after the line is ended


# @scenario SC-debug-66
def test_gdb_program_line_started_before_a_stop_ends_on_its_own_row(
        tmp_path, gdb_interface):
    """The program prints "AAA\\nBB", the run stops, a step runs and a second
    step runs the print of "B\\nCCC\\n".  The editor reads the end of the line
    after two steps, and Messages holds the program's lines as it printed
    them, not the half line closed by the step."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), ACROSS_STOP_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, ACROSS_STOP_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == ACROSS_STOP_BREAK,
                         START_TIMEOUT_S), _screen(w)
        assert _step(w, F8, ACROSS_STOP_PRINT), _screen(w)
        assert _step(w, F8, ACROSS_STOP_PRINT + 1), _screen(w)
        rows = _output_rows_after_start(_messages_whole(w))
        assert rows == ["AAA", "BBB", "CCC"], \
            "Messages should hold the program's rows, not %r" % (rows,)


# @scenario SC-debug-66
def test_gdb_program_line_started_before_a_stop_ends_after_a_continue(
        tmp_path, gdb_interface):
    """The program prints "AAA\\nBB", the run stops on a breakpoint, goes on
    to a second breakpoint and prints "B\\nCCC\\n" on the way.  The run that
    begins again at Continue does not cut the line the program left open:
    Messages holds its three lines."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), ACROSS_STOP_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, ACROSS_STOP_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        _go_to_line(w, ACROSS_STOP_SECOND_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == ACROSS_STOP_BREAK,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w,
                         lambda: _mark_line(w) == ACROSS_STOP_SECOND_BREAK,
                         START_TIMEOUT_S), _screen(w)
        rows = _output_rows_after_start(_messages_whole(w))
        assert rows == ["AAA", "BBB", "CCC"], \
            "Messages should hold the program's rows, not %r" % (rows,)


# A program that prints half a line and ends with a code.
HALF_LINE_EXIT_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  printf(\"AAA\\nBB\"); fflush(stdout);\n"
    "  return x;\n"
    "}\n"
)
HALF_LINE_EXIT_BREAK = 6          # return x;
HALF_LINE_EXIT_ROWS = ["AAA", "BB", "Program exited with code 3",
                       "End of Debugging"]


# @scenario SC-debug-66
def test_gdb_program_exit_line_comes_below_its_unfinished_row(
        tmp_path, gdb_interface):
    """The program prints "AAA\\nBB" and the run stops before it returns 3.
    At Continue the program ends: "Program exited with code 3" and the end of
    the session come below the program's last row, not above it."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), HALF_LINE_EXIT_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, HALF_LINE_EXIT_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == HALF_LINE_EXIT_BREAK,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _messages_hold(w, "End of Debugging"),
                         START_TIMEOUT_S), _screen(w)
        rows = _output_rows_after_start(_messages_whole(w))
        assert rows == HALF_LINE_EXIT_ROWS, \
            "Messages should read %r, not %r" % (HALF_LINE_EXIT_ROWS, rows)


# A program that prints half a line, stops at a breakpoint and then waits at a
# gate that the row decides when to open.
CURSOR_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    "  printf(\"AAA\\nBB\"); fflush(stdout);\n"
    "  x = x + 1;\n"
    + program_gate.MARKER + "\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
CURSOR_BREAK = 7                  # x = x + 1; after the half line


# @scenario SC-debug-66
def test_gdb_cursor_sits_after_the_program_row_while_it_runs_on(
        tmp_path, gdb_interface):
    """The program printed "AAA\\nBB" and is stopped; at Continue it runs on
    and waits.  Where the user's typed input is echoed, the cursor, is at the
    end of the program's row "BB" in Messages, not on the row below it."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(CURSOR_PROG, gate.line("c", fixed_pass=1))
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _go_to_line(w, CURSOR_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == CURSOR_BREAK,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert gate.arrived(w, 1), \
            "the program should be held at the gate:\n%s" % _screen(w)
        row = w.display(drain=0)[w.screen.cursor.y]
        assert "BB" in row, \
            "the cursor should be on the program's row BB:\n%s" % _screen(w)
        end = row.index("BB") + len("BB")
        assert w.screen.cursor.x == end, \
            "the cursor should sit right after BB (column %d), not at %d:\n%s" \
            % (end, w.screen.cursor.x, _screen(w))


def _rows_hold_in_order(lines, expected):
    """True when @expected are rows of @lines, one right after the other."""
    n = len(expected)
    return any(lines[i:i + n] == expected for i in range(len(lines) - n + 1))


def _assert_program_rows(w, expected):
    """Messages, read whole, holds @expected as consecutive rows: the
    program's lines as it printed them, with nothing between."""
    lines = _messages_whole(w)
    assert _rows_hold_in_order(lines, expected), \
        "Messages should hold the rows %r one after the other, not:\n%s" \
        % (expected, "\n".join(lines))


# A Java program that prints a line in two parts, with a step between.
JDB_ACROSS_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) throws Exception {\n"
    "        int x = 7;\n"
    "        System.out.print(\"AAA\\nBB\"); System.out.flush();\n"
    "        x = x + 1;\n"
    "        System.out.print(\"B\\nCCC\\n\"); System.out.flush();\n"
    "        x = x + 1;\n"
    "    }\n"
    "}\n"
)
JDB_ACROSS_BREAK = 5              # x = x + 1; after the half line
JDB_ACROSS_PRINT = 6              # the line that ends it
JDB_ACROSS_AFTER = 7              # x = x + 1; after the line is ended
JDB_ACROSS_ROWS = ["AAA", "BBB", "CCC"]


# @scenario SC-debug-66
def test_jdb_program_line_started_before_a_step_ends_on_its_own_row(tmp_path):
    """The Java program prints "AAA\\nBB", the run stops, a step runs and a
    second step runs the print of "B\\nCCC\\n".  Messages holds the program's
    lines as it printed them, not the half line closed by the step."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_ACROSS_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_session_on(w, JDB_ACROSS_BREAK)
        assert _step(w, F8, JDB_ACROSS_PRINT), _screen(w)
        assert _step(w, F8, JDB_ACROSS_AFTER), _screen(w)
        _assert_program_rows(w, JDB_ACROSS_ROWS)


# @scenario SC-debug-66
def test_jdb_program_line_is_kept_whole_around_a_debugger_notice(tmp_path):
    """The Java program prints "AAA\\nBB" and the run stops.  Finish function
    in main says on its own row that there is no caller; the notice lands
    above the program's half row, and the two steps that follow end it:
    Messages holds the notice between AAA and BBB, CCC."""
    _need("jdb", "javac")
    with WpeSession(str(tmp_path), JDB_ACROSS_PROG, filename="P.java",
                    wait=1.5) as w:
        _start_jdb_session_on(w, JDB_ACROSS_BREAK)
        w.key(CTRL_G, "f", delay=0.5)
        assert _wait_for(w, lambda: FINISH_OUTERMOST_LINE in
                         _messages_lines(w), STEP_TIMEOUT_S), \
            "Finish function should say there is no caller:\n%s" % _screen(w)
        assert _step(w, F8, JDB_ACROSS_PRINT), _screen(w)
        assert _step(w, F8, JDB_ACROSS_AFTER), _screen(w)
        _assert_program_rows(w, ["AAA", FINISH_OUTERMOST_LINE, "BBB", "CCC"])


# A C program that prints while the debugger has it stopped: a child it
# forked prints, held at gates (tests/program_gate.py) that the row opens.
# The child ends what it printed after each gate arrives, so the row knows
# the text is in the terminal.  The debugger lets the child go on its own.
CHILD_PRINT_PROG = (
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    "@@BEFORE@@\n"
    "  if (fork() == 0)\n"
    "  {\n"
    + program_gate.MARKER + "\n"
    "    printf(\"@@FIRST@@\"); fflush(stdout);\n"
    + program_gate.MARKER + "\n"
    "    printf(\"@@SECOND@@\"); fflush(stdout);\n"
    + program_gate.MARKER + "\n"
    "    _exit(0);\n"
    "  }\n"
    "  x = x + 1;\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
CHILD_PRINT_BREAK = 17            # x = x + 1; after the fork
CHILD_PRINT_AFTER = 18            # the next line


def _child_print_session(tmp_path, before, first, second):
    """The gate and the program text of a row whose forked child prints
    @first and then @second, and the parent prints @before first."""
    gate = program_gate.ProgramGate(tmp_path)
    prog = CHILD_PRINT_PROG.replace("@@BEFORE@@", before) \
                           .replace("@@FIRST@@", first) \
                           .replace("@@SECOND@@", second)
    return gate, gate.fill_markers(prog, "c")


def _stopped_after_the_fork(w):
    """Break after the fork, run, and wait for the stop."""
    _go_to_line(w, CHILD_PRINT_BREAK)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == CHILD_PRINT_BREAK,
                     START_TIMEOUT_S), \
        "the run should stop on line %d (mark on %s):\n%s" \
        % (CHILD_PRINT_BREAK, _mark_line(w), _screen(w))


def _child_printed(w, gate, n):
    """Let the child through gate @n and wait until what it prints after it
    is in the terminal (it is held at the next gate then)."""
    gate.open(n)
    assert gate.arrived(w, n + 1), \
        "the child should print and wait at gate %d:\n%s" % (n + 1, _screen(w))


# @scenario SC-debug-66
def test_gdb_text_printed_while_stopped_reaches_messages_at_alt_f5(
        tmp_path, gdb_interface):
    """A child of the program prints "AAA\\nBB" while the run is stopped: the
    editor does not read the terminal then.  Alt-F5 takes it, and what it
    takes is in Messages too, not only on the User Screen; the rest the child
    prints after a step goes on the same row."""
    _need("gcc", "gdb")
    gate, prog = _child_print_session(tmp_path, "  x = 7;", "AAA\\nBB",
                                      "B\\nCCC\\n")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stopped_after_the_fork(w)
        _child_printed(w, gate, 1)
        w.key(ALT_F5, delay=1.0)
        assert _wait_for(w, lambda: "AAA" in _screen(w), STEP_TIMEOUT_S), \
            "Alt-F5 should show what the child printed:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        _assert_program_rows(w, ["AAA", "BB"])
        _child_printed(w, gate, 2)
        assert _step(w, F8, CHILD_PRINT_AFTER), _screen(w)
        _assert_program_rows(w, ["AAA", "BBB", "CCC"])


# @scenario SC-debug-66
def test_gdb_half_line_read_at_a_picked_frame_is_not_lost_at_the_next_step(
        tmp_path, gdb_interface):
    """The program printed "AAA", and a child prints "BB" while the run is
    stopped.  Picking the frame in the Stack window reads the terminal; the
    half line "BB" stays in Messages through the step that follows, and the
    child's "B\\nCCC\\n" ends it: AAA, BBB, CCC."""
    _need("gcc", "gdb")
    gate, prog = _child_print_session(
        tmp_path, "  printf(\"AAA\\n\"); fflush(stdout);", "BB",
        "B\\nCCC\\n")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stopped_after_the_fork(w)
        _child_printed(w, gate, 1)
        w.key(CTRL_G, "k", delay=0.5)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 1, STEP_TIMEOUT_S), \
            "Ctrl-G K should list the frames:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert _step(w, F8, CHILD_PRINT_AFTER), _screen(w)
        _child_printed(w, gate, 2)
        w.key(F8, delay=0.3)        # line 19 is below the source window's rows
        assert _wait_for(w, lambda: _messages_hold(w, "CCC"), STEP_TIMEOUT_S), \
            "the step should stop and show the child's last row:\n%s" \
            % _screen(w)
        _assert_program_rows(w, ["AAA", "BBB", "CCC"])


# A C program that prints "AAA\nBB" while the user has closed Messages, and
# the rest after two steps.
CLOSED_MESSAGES_PROG = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 7;\n"
    + program_gate.MARKER + "\n"
    "  printf(\"AAA\\nBB\"); fflush(stdout);\n"
    "  x = x + 1;\n"
    "  printf(\"B\\nCCC\\n\"); fflush(stdout);\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
CLOSED_MESSAGES_BREAK = 8         # x = x + 1; after the half line
CLOSED_MESSAGES_PRINT = 9
CLOSED_MESSAGES_AFTER = 10


# @scenario SC-debug-66
def test_gdb_stop_opens_the_messages_the_user_closed_when_the_program_printed(
        tmp_path, gdb_interface):
    """Messages is closed while the program runs and prints "AAA\\nBB"; the
    stop opens it and it holds the program's rows, and what the program
    prints after a step goes on the same row."""
    _need("gcc", "gdb")
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill(CLOSED_MESSAGES_PROG, "c", fixed_pass=1)
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _go_to_line(w, CLOSED_MESSAGES_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert gate.arrived(w, 1), \
            "the program should be held at the gate:\n%s" % _screen(w)
        w.key(ALT_2, delay=0.3)          # Messages on top
        w.key(CTRL_W, delay=0.3)
        assert _wait_for(w, lambda: " Messages " not in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-W should have closed Messages:\n%s" % _screen(w)
        gate.open(1)
        assert _wait_for(w, lambda: _mark_line(w) == CLOSED_MESSAGES_BREAK,
                         START_TIMEOUT_S), \
            "the run should stop on line %d (mark on %s):\n%s" \
            % (CLOSED_MESSAGES_BREAK, _mark_line(w), _screen(w))
        assert _wait_for(w, lambda: " Messages " in _screen(w),
                         STEP_TIMEOUT_S), \
            "the stop should open the Messages the program printed in:\n%s" \
            % _screen(w)
        _assert_program_rows(w, ["AAA", "BB"])
        assert _step(w, F8, CLOSED_MESSAGES_PRINT), _screen(w)
        assert _step(w, F8, CLOSED_MESSAGES_AFTER), _screen(w)
        _assert_program_rows(w, ["AAA", "BBB", "CCC"])


OLD_GDB_STUB_DIR = os.path.join(STUBS_DIR, "old-gdb")
OLD_GDB_BANNER = "GNU gdb 7.5"
OLD_GDB_SAYS = "older than 7.6"


# @scenario SC-debug-67
def test_mi_selector_falls_back_to_the_line_interface_for_an_old_gdb(
        tmp_path):
    """XWPE_GDB_INTERFACE=mi with a gdb older than the MI floor: the status
    row says the session uses gdb's line interface and why, and the session
    the user started goes on with it, stopped on the breakpoint."""
    _need("gcc", "gdb")
    env = {"PATH": gdb_stub_path(OLD_GDB_STUB_DIR) + ":" + os.environ.get("PATH", ""),
           "XWPE_STUB_REAL_GDB": shutil.which(gdb_program()) or "",
           "XWPE_STUB_GDB_BANNER": OLD_GDB_BANNER,
           GDB_INTERFACE_ENV: "mi"}
    with WpeSession(str(tmp_path), C_PROG, filename="p.c", wait=1.5,
                    env_extra=env) as w:
        _go_to_line(w, C_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == C_BREAK_LINE,
                         START_TIMEOUT_S), \
            "the session should go on and stop on line %d (mark on %s):\n%s" \
            % (C_BREAK_LINE, _mark_line(w), _screen(w))
        assert _wait_for(w, lambda: OLD_GDB_SAYS in _bottom_row(w), STEP_TIMEOUT_S), \
            "the status row should say why gdb keeps its line interface:\n%s" \
            % _screen(w)


# A recursion 300 calls deep, stopped at its bottom: far more frames than
# one record of gdb's machine interface is read with.
DEEP_STACK_CALLS = 300
DEEP_STACK_PROG = (
    "#include <stdio.h>\n"
    "int down(int k, int depth)\n"
    "{\n"
    "  if (k >= depth)\n"
    "    return k;\n"
    "  return down(k + 1, depth) + 0;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  printf(\"%%d\\n\", down(0, %d));\n"
    "  return 0;\n"
    "}\n" % DEEP_STACK_CALLS
)
DEEP_STACK_BREAK = 5              # return k;
DEEP_STACK_CALLER_ROW = "#1  0x"  # a caller's row names its address, as bt


# @scenario SC-debug-68
def test_gdb_stop_deep_in_a_recursion_is_marked(tmp_path, gdb_interface):
    """The program stops 300 calls deep: the stop is marked on its line, and
    the Stack window lists the innermost calls in the form of gdb's "bt", a
    caller's row with its address, and each file by its last name."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=STACK_COLS, wait=1.5) as w:
        _go_to_line(w, DEEP_STACK_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == DEEP_STACK_BREAK,
                         START_TIMEOUT_S), \
            "the stop should be marked on line %d (mark on %s):\n%s" \
            % (DEEP_STACK_BREAK, _mark_line(w), _screen(w))
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: DEEP_STACK_CALLER_ROW in _screen(w),
                         STEP_TIMEOUT_S), \
            "the Stack window should list the callers as bt does:\n%s" \
            % _screen(w)


# ---- an answer of gdb longer than gdb has ever written ----
#
# tests/stubs/gdb-long-record stands in front of the real gdb over its
# machine interface and lengthens the result record of one command to the
# size a row asks for, by a field the editor never reads, so what the editor
# makes of it is what it would make of a real answer that long.  The first
# frames request is the one the stop's mark waits for.

LONG_RECORD_STUB_DIR = os.path.join(STUBS_DIR, "gdb-long-record")
LONG_RECORD_LOG = "gdb-long-stub.log"
LONG_FRAMES_CMD = "-stack-list-frames"
LONG_RECORD_SIZES = (40000, 1000000)   # past the old reader's 32 KiB; near the bound
LONG_RECORD_SAID = "LONG %d"


def _long_record_env(cmd, nbytes, key="", nth=1, stop_bytes=0,
                     elsewhere=False):
    """The environment of an editor whose gdb answers the @nth @cmd with a
    record of @nbytes bytes (lengthening the field @key), and its stops with
    a record of @stop_bytes, over gdb's machine interface.  @elsewhere puts
    every stop in a file that is not there."""
    env = {"PATH": gdb_stub_path(LONG_RECORD_STUB_DIR) + ":" + os.environ.get("PATH", ""),
           "XWPE_STUB_REAL_GDB": shutil.which(gdb_program()) or "",
           "XWPE_STUB_LONG_CMD": cmd,
           "XWPE_STUB_LONG_BYTES": str(nbytes),
           "XWPE_STUB_LONG_NTH": str(nth),
           "XWPE_STUB_LONG_STOP_BYTES": str(stop_bytes),
           GDB_INTERFACE_ENV: "mi"}
    if key:
        env["XWPE_STUB_LONG_KEY"] = key
    if elsewhere:
        env["XWPE_STUB_STOP_ELSEWHERE"] = "1"
    return env


def _long_record_made(tmp_path):
    """The longest answer the stand-in made, in bytes (0 for none): a real
    answer that is already longer than the size asked is left as it is."""
    sizes = [int(line.split()[1])
             for line in _long_record_log(tmp_path).splitlines()
             if line.startswith("LONG ") and line.split()[1:2]]
    return max(sizes) if sizes else 0


def _long_record_log(tmp_path):
    try:
        with open(str(tmp_path / LONG_RECORD_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-68
@pytest.mark.parametrize("nbytes", LONG_RECORD_SIZES)
def test_a_stop_is_marked_when_gdb_answers_the_frames_in_a_long_record(
        tmp_path, nbytes):
    """gdb's answer to the first frames request is 40 000 bytes, then a
    megabyte: the stop is marked on its line and the session goes on, as
    for an answer of any smaller size."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=STACK_COLS, wait=1.5,
                    env_extra=_long_record_env(LONG_FRAMES_CMD, nbytes)) as w:
        _go_to_line(w, DEEP_STACK_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == DEEP_STACK_BREAK,
                         START_TIMEOUT_S), \
            "the stop should be marked on line %d (mark on %s; stub log:\n%s):\n%s" \
            % (DEEP_STACK_BREAK, _mark_line(w), _long_record_log(tmp_path),
               _screen(w))
        assert _long_record_made(tmp_path) >= nbytes, \
            "the stub should have made the answer %d bytes long:\n%s" \
            % (nbytes, _long_record_log(tmp_path))
        assert "Program exited" not in _screen(w), \
            "an answer that long is no end of the program:\n%s" % _screen(w)


# An answer of 2 MiB is past what the editor reads.  What the user gets is
# the stop marked from the stop's own record, the answer's size on the status
# row, and the session going on; for a stop or a result that long, the
# session ends with the same words.
PAST_BOUND = 2097152
PAST_BOUND_SAID = "2097152"
LONG_ROWS_COLS = 160
NARROW_ROWS_COLS = 50
WATCH_ROW_SAID = "<value of 2097152 bytes"
GDB_VALUE_PROG_BREAK = GDB_GLOBAL_BREAK_LINE


def _stop_at(w, line):
    """Breakpoint on @line, Ctrl-G R: the stop is marked on it."""
    _go_to_line(w, line)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _mark_line(w) == line, START_TIMEOUT_S), \
        "the stop should be marked on line %d (mark on %s):\n%s" \
        % (line, _mark_line(w), _screen(w))


# @scenario SC-debug-68
def test_a_stop_is_marked_when_gdb_answers_the_frames_past_the_bound(tmp_path):
    """gdb's answer to the first frames request is 2 MiB: the stop is marked
    from its own record, the status row says how long the answer was, no box
    says the program exited, and a step goes on."""
    _need("gcc", "gdb")
    env = _long_record_env(LONG_FRAMES_CMD, PAST_BOUND)
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=LONG_ROWS_COLS, wait=1.5, env_extra=env) as w:
        _stop_at(w, DEEP_STACK_BREAK)
        assert _status_row_says(w, PAST_BOUND_SAID, STEP_TIMEOUT_S), \
            "the status row should name the answer's size:\n%s" % _screen(w)
        assert "Program exited" not in _screen(w), _screen(w)
        w.key(F8, delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) not in (None, DEEP_STACK_BREAK),
                         STEP_TIMEOUT_S), \
            "a step should move the mark (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))


# @scenario SC-debug-68
def test_a_stop_record_past_the_bound_ends_the_session_with_its_size(tmp_path):
    """The record that reports the stop is 2 MiB: the editor cannot know
    where the program is, so the session ends, and the status row says how
    long the record was."""
    _need("gcc", "gdb")
    env = _long_record_env("", 0, stop_bytes=PAST_BOUND)
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=LONG_ROWS_COLS, wait=1.5, env_extra=env) as w:
        _go_to_line(w, DEEP_STACK_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _status_row_says(w, PAST_BOUND_SAID, START_TIMEOUT_S), \
            "the status row should name the record's size:\n%s" % _screen(w)
        assert _wait_for(w, lambda: not _children(w, "gdb"), STEP_TIMEOUT_S), \
            "the session should have ended, no gdb left:\n%s" % _screen(w)


# @scenario SC-debug-68
@pytest.mark.parametrize("cols", (LONG_ROWS_COLS, NARROW_ROWS_COLS))
def test_a_watch_value_past_the_bound_keeps_the_session_and_says_so(
        tmp_path, cols):
    """The value of a watch comes in 2 MiB: the Watches row says how long it
    was, size first, at a wide window and at a narrow one, and the stop
    stays marked."""
    _need("gcc", "gdb")
    env = _long_record_env("-data-evaluate-expression", PAST_BOUND,
                           key="value")
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    cols=cols, wait=1.5, env_extra=env) as w:
        _stop_at(w, GDB_VALUE_PROG_BREAK)
        _add_watch(w, "g")
        assert _wait_for(w, lambda: WATCH_ROW_SAID in _screen(w),
                         STEP_TIMEOUT_S), \
            "the Watches row should say the value is too long:\n%s" \
            % _screen(w)
        assert _mark_line(w) == GDB_VALUE_PROG_BREAK, _screen(w)


# @scenario SC-debug-68
def test_a_breakpoint_answer_past_the_bound_keeps_the_session(tmp_path):
    """gdb's answer to the breakpoint is 2 MiB: the status row says how long
    it was, the breakpoint stays, with no number, and the program stops on
    it; the session goes on."""
    _need("gcc", "gdb")
    env = _long_record_env("-break-insert", PAST_BOUND, key="disp")
    said = []
    with WpeSession(str(tmp_path), GDB_GLOBAL_PROG, filename="p.c",
                    cols=LONG_ROWS_COLS, wait=1.5, env_extra=env) as w:
        _go_to_line(w, GDB_VALUE_PROG_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)

        def done():
            if PAST_BOUND_SAID in _bottom_bar(w):
                said.append(1)
            return _mark_line(w) == GDB_VALUE_PROG_BREAK
        assert _wait_for(w, done, START_TIMEOUT_S), \
            "the program should stop on the breakpoint (mark on %s):\n%s" \
            % (_mark_line(w), _screen(w))
        assert said, "the status row should have named the answer's size:\n%s" \
            % _screen(w)
        assert "Program exited" not in _screen(w), _screen(w)
        assert _long_record_made(tmp_path) >= PAST_BOUND


# @scenario SC-debug-68
def test_the_stack_window_says_so_when_its_frames_are_past_the_bound(tmp_path):
    """The Stack window is opened after a stop and gdb's frames come in
    2 MiB: the window holds one row that says how long the answer was, the
    stop stays marked, and no box says the program exited."""
    _need("gcc", "gdb")
    env = _long_record_env(LONG_FRAMES_CMD, PAST_BOUND, nth=2)
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=LONG_ROWS_COLS, wait=1.5, env_extra=env) as w:
        _stop_at(w, DEEP_STACK_BREAK)
        w.key(CTRL_G, "k", delay=0.8)
        assert _wait_for(w, lambda: PAST_BOUND_SAID in _screen(w),
                         STEP_TIMEOUT_S), \
            "the Stack window should say the answer was too long:\n%s" \
            % _screen(w)
        assert _wait_for(w, lambda: _mark_line(w) == DEEP_STACK_BREAK, STEP_TIMEOUT_S), _screen(w)
        assert "Program exited" not in _screen(w), _screen(w)


# @scenario SC-debug-68
def test_a_stop_whose_file_is_not_here_and_frames_past_the_bound_is_said(
        tmp_path):
    """Frames in 2 MiB at a stop whose source file is not here: the user
    reads the answer's size on the status row, and the stop is no "no stack"
    box.  (A stop in code with no source here is run on, as before, so the
    program ends of its own accord.)"""
    _need("gcc", "gdb")
    env = _long_record_env(LONG_FRAMES_CMD, PAST_BOUND, elsewhere=True)
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=LONG_ROWS_COLS, wait=1.5, env_extra=env) as w:
        _go_to_line(w, DEEP_STACK_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _status_row_says(w, PAST_BOUND_SAID, START_TIMEOUT_S), \
            "the status row should name the answer's size:\n%s" % _screen(w)
        assert not [row for row in w.display(drain=0)
                    if "Program exited" in row and "with code" not in row], \
            "frames that were not read are no end of the program:\n%s" \
            % _screen(w)


# @scenario SC-debug-68
@pytest.mark.parametrize("covered", [False, True], ids=["messages-in-sight", "messages-covered"])
def test_the_end_of_the_program_leaves_a_line_that_waits_on_the_status_row(tmp_path, covered):
    """The size of an answer gdb gave is said on the status row and nowhere
    else, and the program ends at once after it: the line stays until a key,
    also with the zoomed source over Messages, where the end is on that row
    too when nothing waits there."""
    _need("gcc", "gdb")
    env = _long_record_env(LONG_FRAMES_CMD, PAST_BOUND, elsewhere=True)
    with WpeSession(str(tmp_path), DEEP_STACK_PROG, filename="p.c",
                    cols=LONG_ROWS_COLS, wait=1.5, env_extra=env) as w:
        _go_to_line(w, DEEP_STACK_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        if covered:
            w.key(ZOOM_KEY, delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _status_row_says(w, PAST_BOUND_SAID, START_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: not _children(w, "gdb"), START_TIMEOUT_S), \
            "the session should be over:\n%s" % _screen(w)
        assert _wait_for(w, lambda: (" Messages " not in _screen(w)) == covered, STEP_TIMEOUT_S), _screen(w)
        assert _status_row_says(w, PAST_BOUND_SAID, STEP_TIMEOUT_S), \
            "the end took the row from a line nobody had read:\n%s" % _screen(w)
        assert any("Program exited with code 0" in row for row in _messages_whole(w)), \
            "the end is in Messages:\n%s" % _screen(w)


def _close_messages(w):
    """Messages on top, then closed."""
    w.key(ALT_2, delay=0.3)
    w.key(CTRL_W, delay=0.3)
    assert _wait_for(w, lambda: " Messages " not in _screen(w),
                     STEP_TIMEOUT_S), \
        "Ctrl-W should have closed Messages:\n%s" % _screen(w)


# @scenario SC-debug-66
def test_gdb_a_frame_picked_with_messages_closed_does_not_open_it(
        tmp_path, gdb_interface):
    """A child of the program prints "AAA\\nBB" while the run is stopped and
    Messages is closed.  Picking a frame in the Stack window is the user's
    own jump: Messages stays closed.  The next step is a stop, and it opens
    Messages with the text in it."""
    _need("gcc", "gdb")
    gate, prog = _child_print_session(tmp_path, "  x = 7;", "AAA\\nBB",
                                      "B\\nCCC\\n")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stopped_after_the_fork(w)
        _close_messages(w)
        _child_printed(w, gate, 1)
        w.key(CTRL_G, "k", delay=0.5)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 1, STEP_TIMEOUT_S), \
            "Ctrl-G K should list the frames:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        assert " Messages " not in _screen(w), \
            "a frame picked by the user should not open Messages:\n%s" \
            % _screen(w)
        assert _step(w, F8, CHILD_PRINT_AFTER), _screen(w)
        assert _wait_for(w, lambda: " Messages " in _screen(w),
                         STEP_TIMEOUT_S), \
            "the stop should open the Messages the child printed in:\n%s" \
            % _screen(w)
        assert _messages_hold(w, "AAA") and _messages_hold(w, "BB"), \
            "Messages should hold what the child printed:\n%s" % _screen(w)


# @scenario SC-debug-66
def test_gdb_a_stop_does_not_open_the_messages_the_user_has_seen(
        tmp_path, gdb_interface):
    """The child prints "AAA\\nBB" while Messages is closed and a frame is
    picked.  The user opens Messages, reads it and closes it again.  The next
    step prints nothing new, so its stop leaves Messages closed."""
    _need("gcc", "gdb")
    gate, prog = _child_print_session(tmp_path, "  x = 7;", "AAA\\nBB",
                                      "B\\nCCC\\n")
    with WpeSession(str(tmp_path), prog, filename="p.c", wait=1.5) as w:
        _stopped_after_the_fork(w)
        _close_messages(w)
        _child_printed(w, gate, 1)
        w.key(CTRL_G, "k", delay=0.5)
        assert _wait_for(w, lambda: len(_stack_frames(w)) >= 1, STEP_TIMEOUT_S), \
            "Ctrl-G K should list the frames:\n%s" % _screen(w)
        w.key("\r", delay=0.8)
        w.key(CTRL_G, "p", delay=0.8)    # the user opens Messages
        assert _messages_hold(w, "BB"), \
            "Messages should open and hold the child's text:\n%s" % _screen(w)
        w.key(CTRL_W, delay=0.3)         # Messages is on top: close it
        assert _wait_for(w, lambda: " Messages " not in _screen(w),
                         STEP_TIMEOUT_S), \
            "Ctrl-W should have closed Messages:\n%s" % _screen(w)
        assert _step(w, F8, CHILD_PRINT_AFTER), _screen(w)
        assert " Messages " not in _screen(w), \
            "a stop with nothing new should not open Messages:\n%s" \
            % _screen(w)


# What a debug adapter's program prints in two parts with a stop between, as
# source text in the language of the adapter, and the lines of its three
# breakpoints: one before anything is printed (a stdio adapter forwards the
# program's text only once the program runs on from its first stop), one
# after the first part and one after the second.
DAP_SPLIT_PROGRAMS = {
    "go": ("package main\n\nimport \"fmt\"\n\nfunc main() {\n"
           "\tx := 1\n"
           "\tfmt.Print(\"@@FIRST@@\")\n"
           "\tx++\n"
           "\tfmt.Print(\"@@SECOND@@\")\n"
           "\tx++\n"
           "\t_ = x\n"
           "}\n", (6, 8, 10)),
    "rust": ("use std::io::Write;\n"
             "fn main() {\n"
             "    let mut x = 1;\n"
             "    print!(\"@@FIRST@@\");\n"
             "    std::io::stdout().flush().unwrap();\n"
             "    x += 1;\n"
             "    print!(\"@@SECOND@@\");\n"
             "    std::io::stdout().flush().unwrap();\n"
             "    x += 1;\n"
             "    std::hint::black_box(x);\n"
             "}\n", (3, 6, 9)),
}
# (first part, second part, the rows Messages holds for them).
DAP_SPLIT_CASES = {
    "line-across-a-continue": ("AAA\\nBB", "B\\nCCC\\n", ["AAA", "BBB", "CCC"]),
    "empty-line-kept": ("A\\n\\n", "B\\n", ["A", "", "B"]),
}


# The pairs that cannot split a line: gdb's adapter hands the program's text
# on in whole lines, so a line left open at a stop never reaches the editor
# in two pieces and the case would pass whatever the door did with a piece.
# Its empty-line case still runs.
DAP_NO_OPEN_LINE = {("gdb-dap", "line-across-a-continue")}
DAP_SPLIT_PAIRS = [(adapter, case) for adapter in DAP_ADAPTERS
                   for case in sorted(DAP_SPLIT_CASES)
                   if (adapter, case) not in DAP_NO_OPEN_LINE]


# @scenario SC-debug-66
@pytest.mark.parametrize("adapter,case", DAP_SPLIT_PAIRS)
def test_a_dap_program_line_started_before_a_stop_ends_on_its_own_row(
        tmp_path, adapter, case):
    """The program prints a first part and the run stops on a breakpoint;
    Continue runs on to a third one, printing the rest on the way.  Messages
    holds the program's rows as it printed them: a line left open at the
    stop goes on in its own row, and an empty line the program printed is an
    empty row."""
    spec = DAP_CASES[adapter]
    _need(*spec["need"])
    first, second, expected = DAP_SPLIT_CASES[case]
    text, stops = DAP_SPLIT_PROGRAMS[spec["lang"]]
    if spec["lang"] == "go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    prog = text.replace("@@FIRST@@", first).replace("@@SECOND@@", second)
    with WpeSession(str(tmp_path), prog, filename=spec["file"], wait=2.0,
                    env_extra=dict(spec["env"]) or None) as w:
        for line in stops:
            _go_to_line(w, line)
            w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == stops[0],
                         spec["start_s"]), _screen(w)
        for line in stops[1:]:
            w.key(CTRL_G, "r", delay=1.0)
            assert _wait_for(w, lambda: _mark_line(w) == line,
                             DAP_FAR_RUN_S), _screen(w)
        _assert_program_rows(w, expected)


# An Algol 68 program that prints one line longer than the monitor's answer
# buffer, which the editor reads in pieces, then stops on the next line.
A68_LONG_LINE_LENGTH = 9000
A68_LONG_LINE_PROG = (
    "INT y := 0;\n"
    "STRING s := \"\";\n"
    "TO %d DO s +:= \"x\" OD;\n"
    "print ((s, new line));\n"
    "y := 1;\n"
    "print ((y, new line))\n" % A68_LONG_LINE_LENGTH
)
A68_LONG_LINE_STOP = 5            # y := 1;
A68_LONG_LINE_COLS = 140          # wider than a row of Messages
A68_LONG_LINE_ROWS = 100          # tall enough for every row of the line


# @scenario SC-debug-05
def test_a68g_line_read_in_pieces_is_one_line_in_messages(tmp_path):
    """A line of 9000 characters comes to the editor in more than one read.
    Messages holds all of it, in rows as wide as the window allows and no
    other: no piece ends a row of its own, no character is lost."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68_LONG_LINE_PROG, filename="p.a68",
                    cols=A68_LONG_LINE_COLS, rows=A68_LONG_LINE_ROWS,
                    wait=1.5) as w:
        _go_to_line(w, A68_LONG_LINE_STOP)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == A68_LONG_LINE_STOP,
                         A68_LONG_RUN_S), _screen(w)
        rows = []

        def the_end_has_come():
            rows[:] = [r for r in _messages_whole(w) if r and set(r) == {"x"}]
            return len("".join(rows)) >= A68_LONG_LINE_LENGTH

        # One look can come before the line's last pieces are in Messages.
        _wait_for(w, the_end_has_come, STEP_TIMEOUT_S)
        width = len(rows[0]) if rows else 0
        assert width and "".join(rows) == "x" * A68_LONG_LINE_LENGTH, \
            "Messages should hold all %d characters, held %d" \
            % (A68_LONG_LINE_LENGTH, len("".join(rows)))
        assert len(rows) == -(-A68_LONG_LINE_LENGTH // width), \
            "the line should fill rows of %d, in %d rows, not %d" \
            % (width, -(-A68_LONG_LINE_LENGTH // width), len(rows))


# An Algol 68 program that prints, then loops in statements a68g can be
# interrupted in; the row sets a breakpoint on the line after the loop while
# the program runs.
A68_SYNC_PROG = (
    "INT y := 0;\n"
    "y := 1;\n"
    "print ((\"AAA\", new line));\n"
    "INT n := 0;\n"
    "WHILE n < 2000000000 DO n +:= 1 OD;\n"
    "y := 2;\n"
    "print ((y, new line))\n"
)
A68_SYNC_FIRST_LINE = 2      # y := 1;  the first stop
A68_SYNC_BREAK_LINE = 6      # y := 2;  set while the program loops


def _close_messages_if_open(w):
    """Messages closed, whether it was open or not."""
    if " Messages " in _screen(w):
        _close_messages(w)


# @scenario SC-debug-66
def test_a68g_a_breakpoint_set_while_it_runs_opens_no_closed_messages(tmp_path):
    """The program printed "AAA" while Messages was closed and now loops.  A
    breakpoint set on a later line stops a68g for a moment to tell it (the
    marks turn solid) and runs on: the user sees no stop, so Messages stays
    closed.  The stop the user asks for (Pause) opens it, with the text."""
    _need("a68g")
    with WpeSession(str(tmp_path), A68_SYNC_PROG,
                    filename="p.a68", wait=2.0) as w:
        _go_to_line(w, A68_SYNC_FIRST_LINE)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == A68_SYNC_FIRST_LINE,
                         START_TIMEOUT_S), _screen(w)
        _close_messages_if_open(w)
        w.key(CTRL_G, "r", delay=0.5)
        _wait_for_the_pause_bar(w)
        w._drain(PAUSE_SETTLE_S)         # the program has printed and loops
        _go_to_line(w, A68_SYNC_BREAK_LINE)
        w.key(CTRL_G, "b", delay=0.6)
        assert _wait_for(w, lambda: A68_SYNC_BREAK_LINE in _breakpoint_lines(w)
                         or " Messages " in _screen(w), A68_LONG_RUN_S), \
            "the stop that tells a68g should turn line %d solid (hollow %s, " \
            "solid %s):\n%s" % (A68_SYNC_BREAK_LINE, _unconfirmed_lines(w),
                                _breakpoint_lines(w), _screen(w))
        assert " Messages " not in _screen(w), \
            "a stop the user never sees should not open Messages:\n%s" \
            % _screen(w)
        assert A68_SYNC_BREAK_LINE in _breakpoint_lines(w), \
            "the breakpoint should be told to a68g (the stop was reached):\n%s" \
            % _screen(w)
        w.key(*CTRL_G_I, delay=0.5)
        assert _wait_for(w, lambda: PAUSED_LINE in _bottom_row(w),
                         PAUSE_TIMEOUT_S), \
            "Ctrl-G I should stop the program:\n%s" % _screen(w)
        assert _messages_hold(w, "AAA"), \
            "the stop the user asked for should open Messages with the " \
            "text:\n%s" % _screen(w)


# A program that ends its last line and returns a code.
LINE_END_EXIT_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  printf(\"AAA\\n\"); fflush(stdout);\n"
    "  return x;\n"
    "}\n"
)
LINE_END_EXIT_BREAK = 6           # return x;


# @scenario SC-debug-66
def test_gdb_exit_line_comes_right_under_the_programs_last_line(
        tmp_path, gdb_interface):
    """The program prints "AAA" with its line end and returns 3.  Messages
    holds "AAA" and under it "Program exited with code 3": no empty row
    between them, which in the small Messages window pushes the program's
    last line out of view."""
    _need("gcc", "gdb")
    with WpeSession(str(tmp_path), LINE_END_EXIT_PROG, filename="p.c",
                    wait=1.5) as w:
        _go_to_line(w, LINE_END_EXIT_BREAK)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) == LINE_END_EXIT_BREAK,
                         START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _messages_hold(w, "End of Debugging"),
                         START_TIMEOUT_S), _screen(w)
        assert _rows_hold_in_order(
            _messages_whole(w), ["AAA", "Program exited with code 3"]), \
            "the exit line should follow the program's last line:\n%s" \
            % "\n".join(_messages_whole(w))


# ---- breakpoints in two source files, set before the start ----------------
#
# One Go package of two files.  main.go breaks at its first print; util.go
# breaks inside helper().  The adapter replaces a file's whole list per
# request, so each file's lines must go out under that file's own name.

TWO_GO_MAIN = (
    "package main\n"
    "\n"
    "import \"fmt\"\n"
    "\n"
    "func main() {\n"
    "\tfmt.Println(\"start\")\n"
    "\thelper()\n"
    "\tfmt.Println(\"end\")\n"
    "}\n"
)
TWO_GO_UTIL = (
    "package main\n"
    "\n"
    "import \"fmt\"\n"
    "\n"
    "func helper() {\n"
    "\ta := 1\n"
    "\tb := a + 1\n"
    "\tfmt.Println(\"in helper\", a, b)\n"
    "}\n"
)
TWO_GO_MAIN_LINE = 6        # fmt.Println("start") in main.go
TWO_GO_END_LINE = 8         # fmt.Println("end") in main.go, after the call
TWO_GO_UTIL_LINE = 8        #fmt.Println("in helper", a, b) in util.go
TWO_GO_UTIL_EARLY = 7       # b := a + 1 in util.go
TWO_GO_UTIL_TEXT = "in helper"
TWO_GO_EARLY_TEXT = "b := a + 1"


def _two_go_session(tmp_path):
    """The two-file package under dlv; main.go is the window on top."""
    _need("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    (tmp_path / "util.go").write_text(TWO_GO_UTIL)
    return WpeSession(str(tmp_path), TWO_GO_MAIN, filename="main.go",
                      wait=2.0)


def _open_source_file(w, name):
    """F3, the file's name, Enter: the file is the window on top."""
    w.key(F3, delay=1.2)
    w.key(name, delay=0.6)
    w.key("\r", delay=1.2)


def _open_source_in_folder(w, folder, name):
    """F3, the folder's name and Enter (the dialog goes into it), then the
    file's name and Enter: the file is the window on top."""
    w.key(F3, delay=1.2)
    w.key(folder + "/", delay=0.6)
    w.key("\r", delay=1.0)
    w.key(name, delay=0.6)
    w.key("\r", delay=1.2)


def _toggle_breakpoint_at(w, line):
    """Ctrl-G B on @line of the window on top."""
    _go_to_line(w, line)
    w.key(CTRL_G, "b", delay=0.5)


def _stopped_in_text(w, text):
    return text in (_marked_text(w) or "")


def _start_with_a_breakpoint_in_each_file(w):
    """A breakpoint in main.go, then util.go opened with one of its own,
    then Ctrl-G R: the stop is in main.go."""
    _toggle_breakpoint_at(w, TWO_GO_MAIN_LINE)
    _open_source_file(w, "util.go")
    _toggle_breakpoint_at(w, TWO_GO_UTIL_LINE)
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: _stopped_in_text(w, "\"start\""),
                     START_TIMEOUT_S), \
        "Ctrl-G R should stop at main.go's breakpoint (mark on %r):\n%s" \
        % (_marked_text(w), _screen(w))


# @scenario SC-debug-05
def test_a_breakpoint_in_a_second_file_stops_there_under_dlv(tmp_path):
    """Breakpoints in main.go (after the call) and util.go (inside it) before
    Run: the run stops in util.go first and, continued, in main.go.  Every
    line went to the adapter under main.go's name, so util.go's breakpoint
    never armed and the run stopped in main.go first."""
    with _two_go_session(tmp_path) as w:
        _toggle_breakpoint_at(w, TWO_GO_END_LINE)
        _open_source_file(w, "util.go")
        _toggle_breakpoint_at(w, TWO_GO_UTIL_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, TWO_GO_UTIL_TEXT),
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop at util.go's breakpoint first (mark on " \
            "%r):\n%s" % (_marked_text(w), _screen(w))
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "\"end\""),
                         START_TIMEOUT_S), \
            "Continue should stop at main.go's breakpoint (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))


# @scenario SC-debug-05
def test_a_breakpoint_removed_in_a_second_file_while_stopped_is_gone(tmp_path):
    """Stopped in main.go with util.go's breakpoint armed, the user takes it
    off (util.go's window) and continues: the program runs to its end."""
    with _two_go_session(tmp_path) as w:
        _start_with_a_breakpoint_in_each_file(w)
        _open_source_file(w, "util.go")      # the stop raised main.go
        _toggle_breakpoint_at(w, TWO_GO_UTIL_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is None, START_TIMEOUT_S), \
            "Continue should run on, with no stop (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))
        assert not _stopped_in_text(w, TWO_GO_UTIL_TEXT), \
            "the removed breakpoint stopped the program:\n%s" % _screen(w)


# @scenario SC-debug-05
def test_a_breakpoint_added_in_a_second_file_while_stopped_is_armed(tmp_path):
    """Stopped in main.go, the user adds a line in util.go ahead of the one
    already there: Continue stops on the new one first, then on the old."""
    with _two_go_session(tmp_path) as w:
        _start_with_a_breakpoint_in_each_file(w)
        _open_source_file(w, "util.go")      # the stop raised main.go
        _toggle_breakpoint_at(w, TWO_GO_UTIL_EARLY)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, TWO_GO_EARLY_TEXT),
                         START_TIMEOUT_S), \
            "Continue should stop on the added line (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, TWO_GO_UTIL_TEXT),
                         START_TIMEOUT_S), \
            "Continue should then stop on the first line (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))


# @scenario SC-debug-05
def test_a_second_file_with_no_breakpoint_left_sends_none_under_dlv(tmp_path):
    """A breakpoint set and taken off in util.go before Run leaves that file
    none: the run stops at main.go's and, continued, runs to its end."""
    with _two_go_session(tmp_path) as w:
        _toggle_breakpoint_at(w, TWO_GO_MAIN_LINE)
        _open_source_file(w, "util.go")
        _toggle_breakpoint_at(w, TWO_GO_UTIL_LINE)
        _toggle_breakpoint_at(w, TWO_GO_UTIL_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "\"start\""),
                         START_TIMEOUT_S), \
            "Ctrl-G R should stop at main.go's breakpoint (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is None, START_TIMEOUT_S), \
            "Continue should run on, with no stop (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))


# A script that imports modules from folders of its own.  "a/util.py" and "b/util.py" are
# named alike: a breakpoint belongs to the file it was set in.
PY_FOLDERS_MAIN = ("from a import util as first\n"
                   "from b import util as second\n"
                   "first.work()\n"
                   "second.work()\n"
                   "print('done')\n")
PY_FOLDERS_MODULE = ("def work():\n"
                     "    mine = %r\n"
                     "    return mine\n")
PY_FOLDERS_BREAK = 3


def _python_folders_session(tmp_path):
    require("python3")
    for folder in ("a", "b"):
        (tmp_path / folder).mkdir()
        (tmp_path / folder / "util.py").write_text(PY_FOLDERS_MODULE % ("in " + folder))
    return WpeSession(str(tmp_path), PY_FOLDERS_MAIN, filename="p.py", wait=1.5)


def _close_to_the_script(w, script_text="first.work()"):
    """Close the module's window and the File Manager it was opened from."""
    w.key(CTRL_W, delay=1.0)
    if "File-Manager" in _screen(w):
        w.key(ESC, delay=1.0)
    assert _wait_for(w, lambda: "File-Manager" not in _screen(w)
                     and script_text in _screen(w), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("command", ["run", "step"])
def test_pdb_stops_at_a_breakpoint_in_a_subfolder_whose_window_is_closed(tmp_path, command):
    """A breakpoint in b/util.py, its window closed before the session starts:
    Run, or F8 over the call, stops on it, in b/util.py and not in the module
    of the same name in a/, which is run first."""
    with _python_folders_session(tmp_path) as w:
        _open_source_in_folder(w, "b", "util.py")
        _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
        _close_to_the_script(w)
        if command == "run":
            w.key(CTRL_G, "r", delay=1.0)
        else:
            w.key(F8, delay=1.0)
            for line in (1, 2, 3):
                assert _wait_for(w, lambda: _mark_line(w) == line, START_TIMEOUT_S), _screen(w)
                w.key(F8, delay=0.5)
            assert _wait_for(w, lambda: _mark_line(w) == 4, STEP_TIMEOUT_S), _screen(w)
            w.key(F8, delay=0.5)
        assert _wait_for(w, lambda: _stopped_in_text(w, "return mine"),
                         START_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: "mine = 'in b'" in _screen(w), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
def test_pdb_stops_at_breakpoints_in_a_folder_with_a_comma_in_its_name(tmp_path):
    """pdb reads a comma as the end of a place.  In "one, two" the script's own
    breakpoint and a module's both stop, and one taken off in the session does
    not stop again."""
    folder = tmp_path / "one, two"
    folder.mkdir()
    require("python3")
    (folder / "util.py").write_text(PY_FOLDERS_MODULE % "in util")
    source = "import util\nfor i in range(3):\n    x = util.work()\nprint('after', x)\n"
    with WpeSession(str(folder), source, filename="p.py", wait=1.5) as w:
        _open_source_file(w, "util.py")
        _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
        _close_to_the_script(w, "util.work()")
        _toggle_breakpoint_at(w, 3)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "util.work()"), START_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "b", delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "return mine"), STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "b", delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "after in util" in _screen(w), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
def test_pdb_does_not_stop_in_another_file_of_the_same_name(tmp_path):
    """In a folder with a comma in its name the script puts lib/ in front of
    its own folder, so pdb takes lib/util.py for the util.py he marked.  He is
    told, Go to cursor leaves the program stopped, and Run goes to the end."""
    folder = tmp_path / "one, two"
    (folder / "lib").mkdir(parents=True)
    require("python3")
    (folder / "util.py").write_text(PY_FOLDERS_MODULE % "in util")
    (folder / "lib" / "util.py").write_text(PY_FOLDERS_MODULE % "in lib")
    source = "import sys\nsys.path.insert(0, 'lib')\nx = 1\nimport util\nprint('after', util.work())\n"
    with WpeSession(str(folder), source, filename="p.py", wait=1.5) as w:
        _toggle_breakpoint_at(w, 3)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "x = 1"), START_TIMEOUT_S), _screen(w)
        _open_source_file(w, "util.py")
        _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
        assert _wait_for(w, lambda: "not set: pdb takes lib/util.py for it" in _screen(w), STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "u", delay=0.8)
        assert _wait_for(w, lambda: w.display()[-1].strip() == "pdb takes lib/util.py for it", STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "after in lib" in _screen(w), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("his_own", [False, True], ids=["none-of-his", "one-of-his"])
def test_what_pdb_set_in_the_wrong_file_is_cleared_alone(tmp_path, his_own):
    """pdb set the breakpoint of util.py in lib/util.py.  The program does not
    stop there for it, and does for a breakpoint he set there himself."""
    folder = tmp_path / "one, two"
    (folder / "lib").mkdir(parents=True)
    require("python3")
    (folder / "util.py").write_text(PY_FOLDERS_MODULE % "in util")
    (folder / "lib" / "util.py").write_text(PY_FOLDERS_MODULE % "in lib")
    source = "import sys\nsys.path.insert(0, 'lib')\nx = 1\nimport util\nprint('after', util.work())\n"
    with WpeSession(str(folder), source, filename="p.py", wait=1.5) as w:
        if his_own:
            _open_source_in_folder(w, "lib", "util.py")
            _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
            _close_to_the_script(w, "import util")
        _toggle_breakpoint_at(w, 3)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "x = 1"), START_TIMEOUT_S), _screen(w)
        if his_own:
            _open_source_in_folder(w, "..", "util.py")     # the File Manager is still in lib/
        else:
            _open_source_file(w, "util.py")
        assert _wait_for(w, lambda: "'in util'" in _screen(w), STEP_TIMEOUT_S), _screen(w)
        _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
        assert _wait_for(w, lambda: "not set: pdb takes lib/util.py for it" in _screen(w), STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        if his_own:
            assert _wait_for(w, lambda: _stopped_in_text(w, "return mine") and "'in lib'" in _screen(w),
                             STEP_TIMEOUT_S), _screen(w)
        else:
            assert _wait_for(w, lambda: "after in lib" in _screen(w), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
def test_a_breakpoint_marks_only_the_file_of_the_folder_it_was_set_in(tmp_path):
    """Two files named util.py in two folders: the mark set in b/util.py does
    not show in a/util.py, and a toggle in a/util.py leaves b's in place."""
    with _python_folders_session(tmp_path) as w:
        _open_source_in_folder(w, "b", "util.py")
        _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
        assert len(w.breakpoint_lines()) == 1, _screen(w)
        _close_to_the_script(w)
        _open_source_in_folder(w, "../a", "util.py")     # the File Manager is still in b/
        assert _wait_for(w, lambda: "mine = 'in a'" in _screen(w), STEP_TIMEOUT_S), _screen(w)
        assert w.breakpoint_lines(drain=0.5) == [], _screen(w)


# Two files named alike in two folders, both compiled into one program: the debugger's
# name for one of them must not name the other.
C_FOLDERS_MAIN = ("#include <stdio.h>\n"
                  "#include \"a/util.c\"\n"
                  "#include \"b/util.c\"\n"
                  "int main(void)\n"
                  "{\n"
                  "    int sum = first() + second();\n"
                  "    printf(\"%d\\n\", sum);\n"
                  "    return 0;\n"
                  "}\n")
C_FOLDERS_HEADER = ("static int %s(void)\n"
                    "{\n"
                    "    return %d;\n"
                    "}\n")


# @scenario SC-debug-05
def test_gdb_stops_at_a_breakpoint_in_a_subfolder_whose_window_is_closed(tmp_path):
    """A breakpoint in b/util.c, its window closed before the session starts:
    the program stops there, and not at the same line of a/util.c, which runs
    first."""
    _need("gcc", "gdb")
    for folder, function, value in (("a", "first", 1), ("b", "second", 2)):
        (tmp_path / folder).mkdir()
        (tmp_path / folder / "util.c").write_text(C_FOLDERS_HEADER % (function, value))
    with WpeSession(str(tmp_path), C_FOLDERS_MAIN, filename="p.c", wait=1.5) as w:
        _open_source_in_folder(w, "b", "util.c")
        _toggle_breakpoint_at(w, PY_FOLDERS_BREAK)
        _close_to_the_script(w, "int main")
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _stopped_in_text(w, "return 2"),
                         START_TIMEOUT_S), _screen(w)


# @scenario SC-debug-09
def test_a_project_keeps_the_folder_of_a_breakpoint(tmp_path):
    """The project file names a breakpoint in a subfolder by its path from the
    project's folder, and after a restart it is in that file and no other."""
    _need("gcc")
    (tmp_path / "p.c").write_text(C_PROG)
    (tmp_path / "p.prj").write_text(PRJ_TEXT)
    for folder in ("a", "b"):
        (tmp_path / folder).mkdir()
        (tmp_path / folder / "util.c").write_text(C_PROG)
    with WpeSession(str(tmp_path), PRJ_TEXT, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        _open_source_in_folder(w, "b", "util.c")
        _toggle_breakpoint_at(w, C_BREAK_LINE)
        w.key("\033x", delay=1.0)    # Alt-X: the quit asks about the unwritten project list
        assert _wait_for(w, lambda: "project list has unsaved" in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        w.key("s", delay=0.4)
        w.ended_within(STEP_TIMEOUT_S, "the quit to end the editor")
    saved = (tmp_path / "p.prj").read_text()
    assert "BREAKPOINTS=\tb/util.c:%d" % C_BREAK_LINE in saved, saved
    with WpeSession(str(tmp_path), saved, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        _open_source_in_folder(w, "a", "util.c")
        assert w.breakpoint_lines(drain=0.5) == [], _screen(w)
        w.key(CTRL_W, delay=1.0)
        _open_source_in_folder(w, "../b", "util.c")
        assert _wait_for(w, lambda: len(_breakpoint_lines(w)) == 1,
                         STEP_TIMEOUT_S), _screen(w)


# A static inline function in a header, called twice: a stop in it, and a second call
# that must not stop once the breakpoint is off.
HEADER_TEXT = ("static inline int twice(int v)\n"
               "{\n"
               "    int r = v * 2;\n"
               "    return r;\n"
               "}\n")
HEADER_BREAK_LINE = 3               # int r = v * 2;
HEADER_BREAK_TEXT = "int r = v * 2"
HEADER_NEXT_TEXT = "return r;"
HEADER_MAIN = ("#include <stdio.h>\n"
               "#include \"%s\"\n"
               "int main(void)\n"
               "{\n"
               "    int a = twice(3);\n"
               "    int b = twice(4);\n"
               "    printf(\"%%d\\n\", a + b);\n"
               "    return 0;\n"
               "}\n")
HEADER_MAIN_LINE = 5                # int a = twice(3);
HEADER_PRJ = PRJ_TEXT + "CMPFLAGS=\t-g\n"
HEADER_PLACES = ["", "sub"]
HEADER_PLACE_IDS = ["beside", "subfolder"]
NOT_A_C_FILE = "Not a C - File"


def _header_session(tmp_path, folder, name="twice.h", text=HEADER_TEXT,
                    program=HEADER_MAIN, source="p.c"):
    """The editor on a program that includes the header @folder/@name."""
    _need("gcc", "gdb")
    (tmp_path / folder).mkdir(exist_ok=True)
    (tmp_path / folder / name).write_text(text)
    path = folder + "/" + name if folder else name
    return WpeSession(str(tmp_path), program % path, filename=source, wait=1.5)


def _open_header(w, folder, name="twice.h"):
    if folder:
        _open_source_in_folder(w, folder, name)
    else:
        _open_source_file(w, name)


def _await_stop_in(w, text, timeout=START_TIMEOUT_S):
    assert _wait_for(w, lambda: _stopped_in_text(w, text), timeout), \
        "the program should stop on %r (mark on %r):\n%s" \
        % (text, _marked_text(w), _screen(w))


# @scenario SC-debug-05
@pytest.mark.parametrize("folder", HEADER_PLACES, ids=HEADER_PLACE_IDS)
def test_gdb_stops_at_a_breakpoint_set_in_a_header(tmp_path, folder, gdb_interface):
    """A breakpoint set in a header before the start, the header's window then
    closed: the program stops on it and the header comes to the front."""
    with _header_session(tmp_path, folder) as w:
        _open_header(w, folder)
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        assert len(w.breakpoint_lines()) == 1, _screen(w)
        _close_to_the_script(w, "int main")
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, HEADER_BREAK_TEXT)


# @scenario SC-debug-05
@pytest.mark.parametrize("folder", HEADER_PLACES, ids=HEADER_PLACE_IDS)
def test_gdb_takes_a_header_breakpoint_on_and_off_while_stopped(
        tmp_path, folder, gdb_interface):
    """Stopped in p.c, a breakpoint set in the header stops there; taken off at
    that stop, the second call runs past it to the program's end."""
    with _header_session(tmp_path, folder) as w:
        _toggle_breakpoint_at(w, HEADER_MAIN_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, "twice(3)")
        _open_header(w, folder)
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, HEADER_BREAK_TEXT, STEP_TIMEOUT_S)
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        assert _wait_for(w, lambda: w.breakpoint_lines() == [], STEP_TIMEOUT_S), _screen(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: _mark_line(w) is None, START_TIMEOUT_S), \
            "Continue should run on, with no stop (mark on %r):\n%s" \
            % (_marked_text(w), _screen(w))


# @scenario SC-debug-05
@pytest.mark.parametrize("when", ["before", "stopped"])
@pytest.mark.parametrize("folder", HEADER_PLACES, ids=HEADER_PLACE_IDS)
def test_gdb_runs_to_the_cursor_in_a_header(tmp_path, folder, when, gdb_interface):
    """Go to cursor on a header's line, as the first command or at a stop in
    p.c, stops on that line of the header."""
    with _header_session(tmp_path, folder) as w:
        if when == "stopped":
            _toggle_breakpoint_at(w, HEADER_MAIN_LINE)
            w.key(CTRL_G, "r", delay=1.0)
            _await_stop_in(w, "twice(3)")
        _open_header(w, folder)
        _go_to_line(w, HEADER_BREAK_LINE)
        w.key(CTRL_G, "u", delay=1.0)
        _await_stop_in(w, HEADER_BREAK_TEXT)


# A function template can only live in a header.
TEMPLATE_TEXT = ("template <typename T>\n"
                 "T thrice(T v)\n"
                 "{\n"
                 "    T r = v * 3;\n"
                 "    return r;\n"
                 "}\n")
TEMPLATE_BREAK_LINE = 4             # T r = v * 3;
TEMPLATE_MAIN = ("#include <cstdio>\n"
                 "#include \"%s\"\n"
                 "int main()\n"
                 "{\n"
                 "    printf(\"%%d\\n\", thrice(5));\n"
                 "    return 0;\n"
                 "}\n")


# @scenario SC-debug-05
def test_gdb_stops_at_a_breakpoint_set_in_a_cpp_template(tmp_path, gdb_interface):
    """A breakpoint in a template of a .hpp stops where it is instantiated."""
    require("g++")
    with _header_session(tmp_path, "sub", "thrice.hpp", TEMPLATE_TEXT,
                         TEMPLATE_MAIN, "p.cpp") as w:
        _open_header(w, "sub", "thrice.hpp")
        _toggle_breakpoint_at(w, TEMPLATE_BREAK_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, "T r = v * 3")


# @scenario SC-debug-05
def test_gdb_quit_from_a_stop_in_a_header_stays_in_the_header(tmp_path, gdb_interface):
    """Debug > Quit at a stop in a header leaves the user in the header, not in
    the source that was under it."""
    with _header_session(tmp_path, "") as w:
        _open_header(w, "")
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, HEADER_BREAK_TEXT)
        w.menu(ALT.DEBUG, "q", delay=0.5)
        assert _wait_for(w, lambda: "End of Debugging" in _screen(w)
                         and _mark_line(w) is None
                         and HEADER_BREAK_TEXT in _screen(w)
                         and "int main" not in _screen(w), STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-09
@pytest.mark.parametrize("folder", HEADER_PLACES, ids=HEADER_PLACE_IDS)
def test_gdb_keeps_a_header_breakpoint_in_the_project(tmp_path, folder, gdb_interface):
    """A header's breakpoint is written to the project file, is back in the
    margin after a restart, and stops the program."""
    _need("gcc", "gdb")
    path = folder + "/twice.h" if folder else "twice.h"
    (tmp_path / "p.c").write_text(HEADER_MAIN % path)
    (tmp_path / "p.prj").write_text(HEADER_PRJ)
    (tmp_path / folder).mkdir(exist_ok=True)
    (tmp_path / folder / "twice.h").write_text(HEADER_TEXT)
    with WpeSession(str(tmp_path), HEADER_PRJ, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        _open_header(w, folder)
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        w.key("\033x", delay=1.0)    # Alt-X: the quit asks about the unwritten project list
        assert _wait_for(w, lambda: "project list has unsaved" in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        w.key("s", delay=0.4)
        w.ended_within(STEP_TIMEOUT_S, "the quit to end the editor")
    saved = (tmp_path / "p.prj").read_text()
    assert "BREAKPOINTS=\t%s:%d" % (path, HEADER_BREAK_LINE) in saved, saved
    with WpeSession(str(tmp_path), saved, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        _open_header(w, folder)
        assert _wait_for(w, lambda: len(_breakpoint_lines(w)) == 1,
                         STEP_TIMEOUT_S), _screen(w)
        _close_to_the_script(w, "int main")
        w.key(CTRL_G, "r", delay=1.0)
        _run_the_projects_program(w)
        _await_stop_in(w, HEADER_BREAK_TEXT)


def _run_the_projects_program(w):
    """A project's program is asked about before its build and, once built,
    again: Alt-R (Run it) to each.  The second box, which opens on its own,
    says in its row how it is answered."""
    assert _wait_for(w, lambda: "Command from p.prj" in _screen(w),
                     START_TIMEOUT_S), _screen(w)
    w.key("\033r", delay=1.0)
    assert _wait_for(w, lambda: "Alt-R runs it" in _screen(w), START_TIMEOUT_S), _screen(w)
    w.key("\033r", delay=1.0)


# @scenario SC-debug-05
@pytest.mark.parametrize("ending", [".h", ".hh", ".hpp", ".hxx", ".H", ".inc",
                                    ".ipp", ".tpp"])
def test_every_header_of_the_c_family_takes_a_breakpoint(tmp_path, ending):
    """Each ending a C or C++ header goes by is marked in the margin."""
    with WpeSession(str(tmp_path), HEADER_TEXT, filename="twice" + ending,
                    wait=1.5) as w:
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        assert _wait_for(w, lambda: len(_breakpoint_lines(w)) == 1,
                         STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
def test_a_text_file_takes_no_breakpoint(tmp_path):
    """A file that is neither source nor header is still refused."""
    with WpeSession(str(tmp_path), HEADER_TEXT, filename="notes.txt",
                    wait=1.5) as w:
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        assert _wait_for(w, lambda: NOT_A_C_FILE in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        assert w.breakpoint_lines(drain=0.5) == [], _screen(w)


# @scenario SC-debug-05
def test_a_scala_file_takes_a_breakpoint(tmp_path):
    """A source a debug adapter debugs has a compiler entry, so it takes a
    breakpoint like any other source."""
    with WpeSession(str(tmp_path), HEADER_TEXT, filename="t.scala",
                    wait=1.5) as w:
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        assert _wait_for(w, lambda: len(_breakpoint_lines(w)) == 1,
                         STEP_TIMEOUT_S), _screen(w)


@pytest.mark.parametrize("language, filename", [
    ("Scala", "t.scala"), ("Rust", "t.rs"), ("Go", "t.go")])
def test_a_debug_adapters_file_takes_a_breakpoint_without_its_compiler(
        tmp_path, language, filename):
    """Options > Compiler > Remove Compiler takes the language's build entry
    away; its source still takes a breakpoint, as its debug adapter does not
    need one."""
    with WpeSession(str(tmp_path), HEADER_TEXT, filename=filename,
                    wait=1.5) as w:
        w.key(ALT.OPTIONS, delay=0.4)
        w.key("c", delay=0.6)
        w.key("r", delay=0.8)
        w.key(language, delay=0.4)
        w.key("\r", delay=0.8)
        assert _wait_for(w, lambda: "Remove Compiler" not in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        assert _wait_for(w, lambda: len(_breakpoint_lines(w)) == 1,
                         STEP_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("folder", HEADER_PLACES, ids=HEADER_PLACE_IDS)
def test_gdb_says_a_projects_removed_header_is_gone(tmp_path, folder, gdb_interface):
    """A project compiles by relative names, so gdb names a header by one; a
    header of the user's removed during the session is still said, not
    stepped out of like a library's."""
    _need("gcc", "gdb")
    (tmp_path / folder).mkdir(exist_ok=True)
    (tmp_path / folder / "twice.h").write_text(HEADER_TEXT)
    named = folder + "/twice.h" if folder else "twice.h"
    (tmp_path / "p.c").write_text(HEADER_MAIN % named)
    project = HEADER_PRJ + "BREAKPOINTS=\tp.c:%d\n" % HEADER_MAIN_LINE
    (tmp_path / "p.prj").write_text(project)
    with WpeSession(str(tmp_path), project, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        w.key(CTRL_G, "r", delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: "twice(3)" in (_marked_text(w) or ""))
        (tmp_path / folder / "twice.h").unlink()
        w.key(F7, delay=1.0)
        _says_the_header_is_gone(w)


# A header that holds main, and that the program takes from the disk before it.
MAIN_HEADER_TEXT = ("#include <unistd.h>\n"
                    "__attribute__((constructor)) static void early(void) { unlink(\"%s\"); }\n"
                    "int main(void)\n"
                    "{\n"
                    "    return 0;\n"
                    "}\n")
MAIN_HEADER_LINE = 5


# @scenario SC-debug-05
@pytest.mark.parametrize("folder", HEADER_PLACES, ids=HEADER_PLACE_IDS)
def test_gdb_stands_at_a_first_stop_in_a_projects_removed_header(tmp_path, folder, gdb_interface):
    """gdb names the header without the folder above, and nothing of his was
    shown before: it is said, not run past to main like a library's."""
    _need("gcc", "gdb")
    (tmp_path / folder).mkdir(exist_ok=True)
    named = folder + "/twice.h" if folder else "twice.h"
    (tmp_path / folder / "twice.h").write_text(MAIN_HEADER_TEXT % named)
    (tmp_path / "p.c").write_text("#include \"%s\"\n" % named)
    (tmp_path / "p.prj").write_text(HEADER_PRJ)
    gone = "twice.h:%d, which is not" % MAIN_HEADER_LINE
    with WpeSession(str(tmp_path), HEADER_PRJ, filename="p.prj") as w:
        _open_the_project(w)
        w.key(F8, delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: gone in _screen(w) or "exited with code" in _screen(w))
        assert _wait_for(w, lambda: gone in _screen(w), STEP_TIMEOUT_S), _screen(w)


def _listed_windows(w, name):
    """How many windows the Window list names @name."""
    w.key(ALT_0, delay=0.8)
    assert _wait_for(w, lambda: WINDOW_LIST_TITLE in _screen(w)
                     and "Show" in _screen(w), STEP_TIMEOUT_S), _screen(w)
    listed = len(re.findall(r"x {3}%s {2,}" % re.escape(name), _screen(w)))
    w.key(ESC, delay=1.0)
    return listed


def _answer_the_projects_asks_until(w, reached):
    """Alt-R (Run it) to every box the project's session asks, until
    @reached."""
    asked = "Command from p.prj"
    for _ in range(5):
        assert _wait_for(w, lambda: reached() or asked in _screen(w),
                         START_TIMEOUT_S), _screen(w)
        if reached():
            return
        w.key("\033r", delay=1.0)
        _wait_for(w, lambda: reached() or asked not in _screen(w), STEP_TIMEOUT_S)
    assert reached(), _screen(w)


def _project_session(tmp_path, folder, source):
    """The editor in @folder on a project that names its source @source and
    holds a breakpoint in C_PROG's main."""
    _need("gcc", "gdb")
    project = PRJ_TEXT.replace("p.c", source) + "CMPFLAGS=\t-g\n"
    (tmp_path / folder).mkdir(exist_ok=True)
    (tmp_path / folder / "p.prj").write_text(project)
    return WpeSession(str(tmp_path / folder), project, filename="p.prj", wait=1.5)


# @scenario SC-debug-05
@pytest.mark.parametrize("folder, source, home", [
    ("build", "../src/p.c", "src"), ("", "./p.c", "")],
    ids=["from-build", "dot"])
def test_gdb_stops_in_the_window_of_a_project_file_named_with_dots(
        tmp_path, folder, source, home, gdb_interface):
    """A project names its source with . or .. in it: the stop is marked in
    the window opened from the project, and no second window of the file
    opens."""
    (tmp_path / "src").mkdir()
    (tmp_path / home / "p.c").write_text(C_PROG)
    with _project_session(tmp_path, folder, source) as w:
        _open_the_project(w)
        _toggle_breakpoint_at(w, C_BREAK_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: "int x = 3" in (_marked_text(w) or ""))
        assert _listed_windows(w, "p.c") == 1, _screen(w)


# @scenario SC-debug-05
def test_gdb_picks_the_right_one_of_two_files_of_one_name(tmp_path, gdb_interface):
    """src/p.c and other/p.c are open, the project's named with ..: the stop
    is marked in src's window and no third window opens."""
    for folder, text in (("src", C_PROG), ("other", "int other;\n")):
        (tmp_path / folder).mkdir()
        (tmp_path / folder / "p.c").write_text(text)
    with _project_session(tmp_path, "build", "../src/p.c") as w:
        _open_the_project(w)
        _toggle_breakpoint_at(w, C_BREAK_LINE)
        _open_source_in_folder(w, "../other", "p.c")
        w.key(CTRL_G, "r", delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: "int x = 3" in (_marked_text(w) or ""))
        assert _listed_windows(w, "p.c") == 2, _screen(w)


# @scenario SC-debug-05
def test_gdb_stops_in_the_open_header_included_by_a_dotted_name(tmp_path, gdb_interface):
    """A header included as "../inc/twice.h" and open: the stop is marked in
    its window, not in a second one."""
    _need("gcc", "gdb")
    for folder in ("src", "inc"):
        (tmp_path / folder).mkdir()
    (tmp_path / "inc" / "twice.h").write_text(HEADER_TEXT)
    with WpeSession(str(tmp_path / "src"), HEADER_MAIN % "../inc/twice.h",
                    filename="p.c", wait=1.5) as w:
        _open_source_in_folder(w, "../inc", "twice.h")
        _toggle_breakpoint_at(w, HEADER_BREAK_LINE)
        w.key(CTRL_G, "r", delay=1.0)
        _await_stop_in(w, HEADER_BREAK_TEXT)
        assert _listed_windows(w, "twice.h") == 1, _screen(w)


# @scenario SC-debug-05
def test_gdb_says_a_source_is_gone_in_a_folder_reached_through_a_link(tmp_path):
    """A project opened through a link, its program naming the sources by the
    real path, and a header removed during the session: stepping into it says
    the file cannot be found.  Only MI names the header by a full path here."""
    _need("gcc", "gdb")
    (tmp_path / "real").mkdir()
    (tmp_path / "link").symlink_to(tmp_path / "real")
    (tmp_path / "real" / "twice.h").write_text(HEADER_TEXT)
    (tmp_path / "real" / "p.c").write_text(HEADER_MAIN % "twice.h")
    project = HEADER_PRJ + "BREAKPOINTS=\tp.c:%d\n" % HEADER_MAIN_LINE
    (tmp_path / "real" / "p.prj").write_text(project)
    with WpeSession(str(tmp_path / "real"), project,
                    filename=str(tmp_path / "link" / "p.prj"), wait=1.5,
                    env_extra={GDB_INTERFACE_ENV: "mi"}) as w:
        _open_the_project(w)
        w.key(CTRL_G, "r", delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: "twice(3)" in (_marked_text(w) or ""))
        (tmp_path / "real" / "twice.h").unlink()
        w.key(F7, delay=1.0)
        _says_the_header_is_gone(w)


LIBRARY_SOURCE = "int helper(int v)\n{\n    return v + 1;\n}\n"
LIBRARY_CALLER = ("int helper(int v);\n"
                  "int main(void)\n"
                  "{\n"
                  "    int a = helper(3);\n"
                  "    return a - 4;\n"
                  "}\n")


# @scenario SC-debug-05
def test_gdb_steps_back_out_of_a_library_that_names_a_source_not_here(
        tmp_path, gdb_interface):
    """A library built elsewhere names its source without a folder and the
    source is not here: F7 into it comes back to the user's line, with no
    word of a missing file."""
    _need("gcc", "gdb")
    (tmp_path / "lib").mkdir()
    (tmp_path / "lib" / "helper.c").write_text(LIBRARY_SOURCE)
    gui_owner.run_tool(["gcc", "-g", "-c", "helper.c"], FRAME_LIBRARY_BUILD_S,
                       cwd=str(tmp_path / "lib"), check=True)
    (tmp_path / "lib" / "helper.c").unlink()
    (tmp_path / "proj").mkdir()
    (tmp_path / "proj" / "p.c").write_text(LIBRARY_CALLER)
    project = (PRJ_TEXT + "CMPFLAGS=\t-g\nLDFLAGS=\t../lib/helper.o\n"
               "BREAKPOINTS=\tp.c:4\n")
    (tmp_path / "proj" / "p.prj").write_text(project)
    with WpeSession(str(tmp_path / "proj"), project, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        w.key(CTRL_G, "r", delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: "helper(3)" in (_marked_text(w) or ""))
        w.key(F7, delay=1.0)
        assert _wait_for(w, lambda: "return a - 4" in (_marked_text(w) or "")
                         or "helper(3)" in (_marked_text(w) or ""), STEP_TIMEOUT_S), _screen(w)
        assert _wait_for(w, lambda: "Can't find file" not in _screen(w),
                         STEP_TIMEOUT_S), _screen(w)


# ---- a breakpoint and a namesake of its file ----

LINKED_MAIN = ('#include <stdio.h>\nvoid work(void);\nint main(void)\n{\n'
               '  work();\n  puts("done");\n  return 0;\n}\n')
LINKED_TWIN = ('#include <stdio.h>\nvoid work(void)\n{\n  int mine = 1;\n'
               '  printf("in %s %%d\\n", mine);\n}\n')


# @scenario SC-debug-05
def test_gdb_go_to_cursor_passes_a_namesake_linked_in_from_a_subfolder(
        tmp_path, gdb_interface):
    """The program links a/b.o, which gdb knows as "b.c" alone; Go to cursor
    in the b.c beside main.c, which is not in the program, says why it does
    not run and does not stop in a/b.c."""
    _need("gcc", "gdb")
    (tmp_path / "a").mkdir()
    (tmp_path / "a" / "b.c").write_text(LINKED_TWIN % "a")
    gui_owner.run_tool(["gcc", "-g", "-c", "b.c"], FRAME_LIBRARY_BUILD_S,
                       cwd=str(tmp_path / "a"), check=True)
    (tmp_path / "b.c").write_text(LINKED_TWIN % "the top one")
    (tmp_path / "p.c").write_text(LINKED_MAIN)
    project = (PRJ_TEXT + "CMPFLAGS=\t-g\nLDFLAGS=\ta/b.o\n"
               "BREAKPOINTS=\tp.c:5\n")
    (tmp_path / "p.prj").write_text(project)
    with WpeSession(str(tmp_path), project, filename="p.prj", wait=1.5) as w:
        _open_the_project(w)
        w.key(CTRL_G, "r", delay=1.0)
        _answer_the_projects_asks_until(
            w, lambda: "work();" in (_marked_text(w) or ""))
        _open_source_file(w, "b.c")
        _go_to_line(w, 4)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: "Not run:" in _screen(w)
                         or "int mine = 1;" in (_marked_text(w) or ""),
                         START_TIMEOUT_S), _screen(w)
        assert "Not run:" in _screen(w), _screen(w)

TWIN_WORK = ('static void work(void)\n{\n  int mine = 1;\n'
             '  printf("in %s %%d\\n", mine);\n}\n')
TWIN_MAIN = ('#include <stdio.h>\n#include "%s"\nint main(void)\n{\n'
             '  work();\n  puts("done");\n  return 0;\n}\n')
TWIN_LINE = 3


def _twin_tree(tmp_path, folder):
    """@folder/b.c is part of the program, b.c beside main.c is not."""
    (tmp_path / folder).mkdir(parents=True)
    (tmp_path / folder / "b.c").write_text(TWIN_WORK % "a")
    (tmp_path / "b.c").write_text(TWIN_WORK % "the top one")


def _run_to_the_end_or_a_stop(w):
    w.key(CTRL_G, "r", delay=1.0)
    assert _wait_for(w, lambda: "Program exited" in _screen(w)
                     or "int mine = 1;" in (_marked_text(w) or ""),
                     START_TIMEOUT_S), _screen(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("folder", ["a", "a/x"])
def test_gdb_never_takes_a_breakpoint_to_a_namesake_in_a_subfolder(tmp_path,
                                                                   folder):
    """The program holds @folder/b.c; a breakpoint in b.c beside main.c, which
    is not part of it, does not stop the program there, at the second Run
    neither, and the editor says gdb knows no such file."""
    require("gdb")
    require("gcc")
    _twin_tree(tmp_path, folder)
    with WpeSession(str(tmp_path), TWIN_MAIN % (folder + "/b.c"),
                    filename="main.c", wait=1.5) as w:
        _open_source_file(w, "b.c")
        _toggle_breakpoint_at(w, TWIN_LINE)
        _close_to_the_script(w, "work();")
        for _ in range(2):
            _run_to_the_end_or_a_stop(w)
            # the status row keeps the end of gdb's words: the marked file
            refused = str(tmp_path)[-12:] + "/b.c."
            assert _wait_for(w, lambda: "Program exited" in _screen(w)
                             and refused in _screen(w),
                             STEP_TIMEOUT_S), _screen(w)
            w.key(ESC, delay=1.0)


# @scenario SC-debug-05
def test_gdb_stops_in_a_marked_link_to_the_programs_own_file(tmp_path):
    """b.c beside main.c is a link to the program's a/b.c: it is that file,
    so its breakpoint stops the program."""
    require("gdb")
    require("gcc")
    (tmp_path / "a").mkdir()
    (tmp_path / "a" / "b.c").write_text(TWIN_WORK % "a")
    (tmp_path / "b.c").symlink_to("a/b.c")
    with WpeSession(str(tmp_path), TWIN_MAIN % "a/b.c", filename="main.c",
                    wait=1.5) as w:
        _open_source_file(w, "b.c")
        _toggle_breakpoint_at(w, TWIN_LINE)
        _close_to_the_script(w, "work();")
        _run_to_the_end_or_a_stop(w)
        assert "int mine = 1;" in (_marked_text(w) or ""), _screen(w)


# @scenario SC-debug-05
@pytest.mark.parametrize("folder", ["a", "a/x"])
def test_gdb_go_to_cursor_does_not_run_into_a_namesake(tmp_path, folder):
    """Go to cursor in b.c, which is not part of the program, says why it does
    not run and does not stop in @folder/b.c."""
    require("gdb")
    require("gcc")
    _twin_tree(tmp_path, folder)
    with WpeSession(str(tmp_path), TWIN_MAIN % (folder + "/b.c"),
                    filename="main.c", wait=1.5) as w:
        _toggle_breakpoint_at(w, 5)         # work(); in main.c
        w.key(CTRL_G, "r", delay=1.0)
        assert _wait_for(w, lambda: "work();" in (_marked_text(w) or ""),
                         START_TIMEOUT_S), _screen(w)
        _open_source_file(w, "b.c")
        _go_to_line(w, TWIN_LINE)
        w.key(CTRL_G, "u", delay=1.0)
        assert _wait_for(w, lambda: "Not run:" in _screen(w)
                         or "int mine = 1;" in (_marked_text(w) or ""),
                         START_TIMEOUT_S), _screen(w)
        assert "Not run:" in _screen(w), _screen(w)
