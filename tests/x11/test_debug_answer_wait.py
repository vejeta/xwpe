"""The keys reach the editor while gdb, pdb, jdb, a68g or dbx answers at a
stop (X11).

tests/stubs/gdb stands in front of the real gdb and holds back its `where`
until the test writes to its release pipe, so the editor waits for gdb's
answer at the first stop exactly as long as the test needs.  Meanwhile the
display's own event loop must hand every key to the editor: Ctrl-G K is
kept instead of being read behind the editor's back, typed text goes
into the file and File > Save writes it, all before gdb has answered.  The
terminal rows of the same scenario are in tests/test_debugger_integration.py.

The Wayland twin (tests/wayland/test_debug_answer_wait.py) runs the same
body.
"""
import os
import shutil
import sys

import pytest
import gui_owner
from host_tools import gdb_program, gdb_stub_path, needs

from conftest import changed_pixels, wait_for

HERE = os.path.dirname(os.path.abspath(__file__))
STUBS_DIR = os.path.join(HERE, "..", "stubs")
STUB_LOG = "gdb-stub.log"
STUB_RELEASE = "gdb-stub.release"
HOLD_TIMEOUT_S = 40
STOP_TIMEOUT_S = 20
POLL_S = 0.3
STOP_GREEN = (0, 255, 0)        # the stop line's bar
# A stop bar fills its line's cells, some 2000 pixels at the fixture's font.
# The same green is also the colour of "#include" text and of letters on the
# window's status row, about 75 pixels with no stop at all, so the bar is
# counted only well above that.
MIN_BAR_PIXELS = 400
TYPED = "MARK"
BREAK_LINE = 5
# The first column of BREAK_LINE in the source window, at the fixture's
# pinned font size: a click there brings the source back on top (the run
# put Messages there, for the program's input) and puts the cursor there.
BREAK_LINE_X = 12
BREAK_LINE_Y = 110

PROG = (
    "#include <stdio.h>\n"
    "int g = 42;\n"
    "int main(void)\n"
    "{\n"
    "  printf(\"READY\\n\");\n"
    "  return g;\n"
    "}\n"
)
PROG_WITH_TYPED = PROG.replace("  printf", TYPED + "  printf", 1)

# The stand-in holds back gdb's line-interface commands (`where`, `set
# confirm off`), so its rows drive gdb over the line interface whatever
# XWPE_GDB_INTERFACE the run was given.
STUB_ENV = {
    "XWPE_GDB_INTERFACE": "cli",
    "PATH": gdb_stub_path(os.path.abspath(STUBS_DIR)) + ":" + os.environ.get("PATH", ""),
    "XWPE_STUB_REAL_GDB": shutil.which(gdb_program()) or "",
    "XWPE_STUB_STALL": "where",
    "XWPE_STUB_STALL_NTH": "1",
    "XWPE_TEST_SOURCE": PROG,
}


def _wait(predicate, what, timeout, state_fn=None):
    """Wait on the owner for @predicate; a wait that runs out fails and
    names @what (and what @state_fn says was there instead)."""
    return wait_for(predicate, what, timeout, poll=POLL_S, state_fn=state_fn)


def _stub_log(home):
    try:
        with open(os.path.join(home, STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


def _count(img, rgb):
    colours = img.getcolors(maxcolors=img.width * img.height) or []
    return sum(count for count, px in colours if px == rgb)


def _go_to_line(xwpe, line):
    xwpe.menu("s", "g", delay=0.6)
    xwpe.type(str(line), delay=0.4)
    xwpe.key("Return", delay=0.6)


# @scenario SC-debug-49
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [STUB_ENV], indirect=True)
def test_gdb_keys_reach_the_editor_while_it_answers(xwpe):
    """gdb holds back its answer to `where` at the first stop.  Ctrl-G K,
    text and File > Save typed meanwhile all reach the editor: the file on
    disk gets the text and no "k", before gdb answers.  Once it answers the
    stop's green bar is drawn."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: "STALL where" in _stub_log(home),
          "the editor to ask gdb `where` at the stop", HOLD_TIMEOUT_S,
          state_fn=lambda: _stub_log(home))
    xwpe.click(BREAK_LINE_X, BREAK_LINE_Y, delay=0.6)
    xwpe.key("ctrl+g", "k", delay=0.6)
    xwpe.type(TYPED, delay=0.4)
    xwpe.save()
    _wait(lambda: xwpe.saved_text() == PROG_WITH_TYPED,
          "keys typed while gdb answers to reach the editor, and Ctrl-G K "
          "to type nothing", STOP_TIMEOUT_S,
          state_fn=lambda: "file on disk: %r" % xwpe.saved_text())
    with open(os.path.join(home, STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "the stop to be drawn as the green bar once gdb answers",
          STOP_TIMEOUT_S)


TOGGLE_LINE = 6               # return g;
# The margin of TOGGLE_LINE in the source window, at the fixture's pinned
# font size, one line below BREAK_LINE_Y.  The waiting line and the cursor
# change pixels elsewhere while gdb is held; only the mark changes these.
MARGIN_BOX = (0, BREAK_LINE_Y + 5, 40, BREAK_LINE_Y + 40)
MARK_MIN_PIXELS = 20


def _margin_of_the_toggled_line(img):
    """The part of @img where TOGGLE_LINE's breakpoint mark is drawn."""
    return img.crop(MARGIN_BOX)
BREAK_SET_SENT = "/t.c:%d\n" % TOGGLE_LINE        # behind "CMD b" and the file's whole folder


def _release_gdb(home):
    with open(os.path.join(home, STUB_RELEASE), "w") as fh:
        fh.write("go\n")


def _deletes_sent(home):
    """The breakpoint deletions gdb was sent, from the stand-in's log."""
    return [row for row in _stub_log(home).splitlines()
            if row.startswith("CMD d ") or row.startswith("CMD delete")]


def _stop_held_on_where(xwpe, home):
    """A breakpoint on BREAK_LINE, Run, and the source on top while the
    stand-in holds gdb's `where`: the editor is waiting for gdb's answer."""
    _go_to_line(xwpe, BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: "STALL where" in _stub_log(home),
          "the editor to ask gdb `where` at the stop", HOLD_TIMEOUT_S,
          state_fn=lambda: _stub_log(home))
    xwpe.click(BREAK_LINE_X, BREAK_LINE_Y, delay=0.6)


# @scenario SC-debug-49
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [STUB_ENV], indirect=True)
def test_gdb_toggle_typed_while_it_answers_marks_its_line_at_the_key(xwpe):
    """Ctrl-G B typed while gdb has not answered marks its line at the key,
    not once gdb is ready, and gdb is told of it after its answer."""
    home = os.path.dirname(xwpe.srcfile)
    _stop_held_on_where(xwpe, home)
    _go_to_line(xwpe, TOGGLE_LINE)
    before = xwpe.screenshot()
    xwpe.key("ctrl+g", "b", delay=0.6)
    _wait(lambda: changed_pixels(_margin_of_the_toggled_line(before),
                                 _margin_of_the_toggled_line(
                                     xwpe.screenshot())) >= MARK_MIN_PIXELS,
          "the toggled line to be marked while gdb has not answered",
          STOP_TIMEOUT_S)
    assert BREAK_SET_SENT not in _stub_log(home), \
        "gdb is held, it cannot have been told yet:\n%s" % _stub_log(home)
    _release_gdb(home)
    _wait(lambda: BREAK_SET_SENT in _stub_log(home),
          "gdb to be told of the breakpoint once it has answered",
          STOP_TIMEOUT_S, state_fn=lambda: _stub_log(home))


# @scenario SC-debug-49
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [STUB_ENV], indirect=True)
def test_gdb_remove_all_typed_while_it_answers_is_told_after_the_answer(xwpe):
    """Ctrl-G M typed while gdb has not answered is not refused: once gdb
    answers it is told to delete the breakpoint, so the next Run goes on
    past the line."""
    home = os.path.dirname(xwpe.srcfile)
    _stop_held_on_where(xwpe, home)
    xwpe.key("ctrl+g", "m", delay=0.6)
    assert not _deletes_sent(home), \
        "gdb is held, it cannot have been told yet:\n%s" % _stub_log(home)
    _release_gdb(home)
    _wait(lambda: _deletes_sent(home),
          "gdb to be told to delete the breakpoint once it has answered",
          STOP_TIMEOUT_S, state_fn=lambda: _stub_log(home))
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "the stop to be drawn as the green bar once gdb answers",
          STOP_TIMEOUT_S)


NOT_APPLIED = "not applied: Step over, Step over"


# @scenario SC-debug-49
@needs("gdb", "gcc")
@pytest.mark.parametrize(
    "xwpe", [dict(STUB_ENV, XWPE_TEST_UI_TRACE=True)], indirect=True)
def test_gdb_esc_names_the_kept_steps_it_drops(xwpe):
    """Step, Step typed while gdb has not answered, then Esc gives the wait
    up: the editor says which two keys were not applied, and the next Step
    typed after the answer steps once, not three times."""
    home = os.path.dirname(xwpe.srcfile)
    _stop_held_on_where(xwpe, home)
    xwpe.key("F8", delay=0.4)
    xwpe.key("F8", delay=0.4)
    xwpe.key("Escape", delay=0.6)
    _wait(lambda: NOT_APPLIED in gui_owner.trace_text(xwpe.ui_trace),
          "the editor to name the two Steps Esc dropped", STOP_TIMEOUT_S,
          state_fn=lambda: gui_owner.trace_text(xwpe.ui_trace))
    _release_gdb(home)
    xwpe.key("F8", delay=0.6)
    _wait(lambda: STEP_SENT in _stub_log(home),
          "the Step typed after the answer to be sent", STOP_TIMEOUT_S,
          state_fn=lambda: _stub_log(home))
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "the stop of that Step to be drawn", STOP_TIMEOUT_S)
    assert _stub_log(home).count(STEP_SENT) == 1, \
        "the dropped Steps ran after all:\n%s" % _stub_log(home)


# Four steps in a row: F8 kept during the start has a line to land on.
STEPS_PROG = (
    "int main(void)\n"
    "{\n"
    "  int x = 1;\n"
    "  x = x + 1;\n"
    "  return x;\n"
    "}\n"
)
STEPS_BREAK_LINE = 3
SET_UP_FIRST = "set confirm off"     # the first command after gdb's banner
STEP_SENT = "CMD n\n"
STACK_ASKED = "CMD bt\n"
START_STUB_ENV = dict(STUB_ENV, XWPE_STUB_STALL=SET_UP_FIRST,
                      XWPE_TEST_SOURCE=STEPS_PROG)


# @scenario SC-debug-49
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [START_STUB_ENV], indirect=True)
def test_gdb_keys_typed_during_the_start_are_kept_or_refused(xwpe):
    """gdb holds back its answer to the first command of the start.  F8
    typed meanwhile reaches the editor and is kept: once the start has
    stopped on the breakpoint it steps.  Ctrl-G K is kept too: gdb is not
    asked for the stack until the start has answered, and then it is."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, STEPS_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: ("STALL " + SET_UP_FIRST) in _stub_log(home),
          "the start to ask gdb %r" % SET_UP_FIRST, HOLD_TIMEOUT_S,
          state_fn=lambda: _stub_log(home))
    xwpe.key("F8", delay=0.6)
    xwpe.key("ctrl+g", "k", delay=0.6)
    assert STACK_ASKED not in _stub_log(home), \
        "Ctrl-G K during the start should be kept, not asked:\n%s" \
        % _stub_log(home)
    with open(os.path.join(home, STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    _wait(lambda: STEP_SENT in _stub_log(home),
          "the F8 typed during the start to step after the first stop",
          STOP_TIMEOUT_S, state_fn=lambda: _stub_log(home))
    _wait(lambda: STACK_ASKED in _stub_log(home),
          "the kept Ctrl-G K to ask gdb for the stack once the start "
          "has answered", STOP_TIMEOUT_S, state_fn=lambda: _stub_log(home))


# Two calls deep, so the Stack window lists two frames and Enter on the
# second one follows it to the caller's line.
FRAMES_PROG = (
    "int leaf(int v)\n"
    "{\n"
    "  return v * v;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  return leaf(3);\n"
    "}\n"
)
FRAMES_BREAK_LINE = 3                 # return v * v;  in leaf
FRAMES_STACK_COMMAND = "bt"           # gdb's command for the stack
FRAMES_SECOND_STACK = "2"             # the first Show stack's passes, held
FRAMES_TRACE = "ui.trace"
CURSOR_ROW = "cursor-row "
HINTS_ROW = "-"                       # the source window is on top again
FRAMES_STUB_ENV = dict(STUB_ENV, XWPE_STUB_STALL=FRAMES_STACK_COMMAND,
                       XWPE_STUB_STALL_NTH=FRAMES_SECOND_STACK,
                       XWPE_TEST_SOURCE=FRAMES_PROG,
                       XWPE_UI_TRACE=FRAMES_TRACE)


def _traced_rows(home):
    """The texts after "cursor-row " the editor traced, in order."""
    try:
        with open(os.path.join(home, FRAMES_TRACE)) as fh:
            return [line.rstrip("\n")[len(CURSOR_ROW):] for line in fh
                    if line.startswith(CURSOR_ROW)]
    except OSError:
        return []


# @scenario SC-debug-49
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [FRAMES_STUB_ENV], indirect=True)
def test_gdb_enter_on_a_frame_typed_while_it_answers_follows_the_frame(xwpe):
    """The Stack window lists two frames and gdb holds back its answer to the
    stack asked again.  Enter on the caller's frame, typed meanwhile, is
    kept: the Stack window stays on top while gdb is held (the bottom row
    still names the frame's path) and, once gdb answers, the frame is
    followed and the source window is on top again."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, FRAMES_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "the stop drawn as the green bar", STOP_TIMEOUT_S)
    xwpe.key("ctrl+g", "k", delay=0.8)
    xwpe.key("Down", delay=0.6)
    xwpe.key("ctrl+g", "k", delay=0.6)
    _wait(lambda: ("STALL " + FRAMES_STACK_COMMAND) in _stub_log(home),
          "the second Show stack to ask gdb for the stack", HOLD_TIMEOUT_S,
          state_fn=lambda: _stub_log(home))
    rows = len(_traced_rows(home))
    xwpe.key("Return", delay=0.8)
    assert len(_traced_rows(home)) == rows, \
        "Enter while gdb answers must not follow the frame yet: %s" \
        % _traced_rows(home)
    with open(os.path.join(home, STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    _wait(lambda: _traced_rows(home)[-1:] == [HINTS_ROW],
          "the kept Enter to follow the frame and bring the source window "
          "on top", STOP_TIMEOUT_S, state_fn=lambda: _traced_rows(home))


# pdb: tests/stubs/pdb/python3 stands in front of the real python3 when it
# runs pdb, holding one command as the gdb stub does.  The held command is
# the answer to a breakpoint set at a stop, so the source window, where the
# stop put the cursor, is the one the keys go to.
PDB_STUB_LOG = "pdb-stub.log"
PDB_STUB_RELEASE = "pdb-stub.release"
PDB_PROG = (
    "g = 42\n"
    "x = 1\n"
    "x = x + 1\n"
    "x = x + 1\n"
    "print(x, g)\n"
)
PDB_BREAK_LINE = 2
PDB_TOGGLE_LINE = 4
PDB_BREAK_ASKED = "b "                  # pdb's command that sets a breakpoint
PDB_STEP_SENT = "CMD n\n"
PDB_STACK_ASKED = "CMD where\n"
PDB_PROG_WITH_TYPED = "".join(
    TYPED + row if n == PDB_TOGGLE_LINE else row
    for n, row in enumerate(PDB_PROG.splitlines(True), 1))
PDB_STUB_ENV = {
    "PATH": os.path.abspath(os.path.join(STUBS_DIR, "pdb")) + ":"
            + os.environ.get("PATH", ""),
    "XWPE_STUB_REAL_PYTHON": shutil.which("python3") or "",
    "XWPE_STUB_STALL": PDB_BREAK_ASKED,
    "XWPE_STUB_STALL_NTH": "2",          # the first is the start's
    "XWPE_TEST_SOURCE": PDB_PROG,
    "XWPE_TEST_FILE": "p.py",
}


def _pdb_stub_log(home):
    try:
        with open(os.path.join(home, PDB_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-49
@needs("python3")
@pytest.mark.parametrize("xwpe", [PDB_STUB_ENV], indirect=True)
def test_pdb_keys_reach_the_editor_while_it_answers(xwpe):
    """pdb holds back its answer to a breakpoint set at a stop.  Ctrl-G K,
    text and File > Save typed meanwhile all reach the editor: the file on
    disk gets the text and no "k", before pdb answers, and pdb is never
    asked for the stack.  Once it answers, F8 steps.  (gdb's row holds
    the stop's own question; pdb's stop needs none for its mark, so the
    held answer is the one to a breakpoint set at the stop.)"""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, PDB_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "Ctrl-G R to stop on the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _pdb_stub_log(home))
    _go_to_line(xwpe, PDB_TOGGLE_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    _wait(lambda: ("STALL " + PDB_BREAK_ASKED) in _pdb_stub_log(home),
          "the editor to ask pdb to set the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _pdb_stub_log(home))
    xwpe.key("ctrl+g", "k", delay=0.6)
    xwpe.type(TYPED, delay=0.4)
    xwpe.save()
    _wait(lambda: xwpe.saved_text() == PDB_PROG_WITH_TYPED,
          "keys typed while pdb answers to reach the editor, and Ctrl-G K "
          "to type nothing", STOP_TIMEOUT_S,
          state_fn=lambda: "file on disk: %r" % xwpe.saved_text())
    assert PDB_STACK_ASKED not in _pdb_stub_log(home), \
        "Ctrl-G K while pdb answers should be kept, not asked:\n%s" \
        % _pdb_stub_log(home)
    with open(os.path.join(home, PDB_STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    xwpe.key("F8", delay=0.6)
    _wait(lambda: PDB_STEP_SENT in _pdb_stub_log(home),
          "F8 to step once pdb answers", STOP_TIMEOUT_S,
          state_fn=lambda: _pdb_stub_log(home))


# jdb: tests/stubs/jdb/jdb stands in front of the real jdb, holding one
# command as the gdb and pdb stubs do.  As for pdb, the held command is the
# answer to a breakpoint set at a stop, so the source window is the one the
# keys go to.
JDB_STUB_LOG = "jdb-stub.log"
JDB_STUB_RELEASE = "jdb-stub.release"
JDB_START_TIMEOUT_S = 45                # javac and the VM's start
JDB_PROG = (
    "public class P {\n"
    "    public static void main(String[] a) {\n"
    "        int x = 1;\n"
    "        x = x + 1;\n"
    "        x = x + 1;\n"
    "        System.out.println(\"X \" + x);\n"
    "    }\n"
    "}\n"
)
JDB_BREAK_LINE = 4
JDB_TOGGLE_LINE = 5
JDB_BREAK_ASKED = "stop at "            # jdb's command that sets a breakpoint
JDB_STEP_SENT = "CMD next\n"
JDB_STACK_ASKED = "CMD where\n"
JDB_PROG_WITH_TYPED = "".join(
    TYPED + row if n == JDB_TOGGLE_LINE else row
    for n, row in enumerate(JDB_PROG.splitlines(True), 1))
JDB_STUB_ENV = {
    "PATH": os.path.abspath(os.path.join(STUBS_DIR, "jdb")) + ":"
            + os.environ.get("PATH", ""),
    "XWPE_STUB_REAL_JDB": shutil.which("jdb") or "",
    "XWPE_STUB_STALL": JDB_BREAK_ASKED,
    "XWPE_STUB_STALL_NTH": "2",          # the first is the start's
    "XWPE_TEST_SOURCE": JDB_PROG,
    "XWPE_TEST_FILE": "P.java",
}


def _jdb_stub_log(home):
    try:
        with open(os.path.join(home, JDB_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-49
@needs("jdb", "javac")
@pytest.mark.parametrize("xwpe", [JDB_STUB_ENV], indirect=True)
def test_jdb_keys_reach_the_editor_while_it_answers(xwpe):
    """jdb holds back its answer to a breakpoint set at a stop.  Ctrl-G K,
    text and File > Save typed meanwhile all reach the editor: the file on
    disk gets the text and no "k", before jdb answers, and jdb is never
    asked for the stack.  Once it answers, F8 steps."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, JDB_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "Ctrl-G R to stop on the breakpoint", JDB_START_TIMEOUT_S,
          state_fn=lambda: _jdb_stub_log(home))
    _go_to_line(xwpe, JDB_TOGGLE_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    _wait(lambda: ("STALL " + JDB_BREAK_ASKED) in _jdb_stub_log(home),
          "the editor to ask jdb to set the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _jdb_stub_log(home))
    xwpe.key("ctrl+g", "k", delay=0.6)
    xwpe.type(TYPED, delay=0.4)
    xwpe.save()
    _wait(lambda: xwpe.saved_text() == JDB_PROG_WITH_TYPED,
          "keys typed while jdb answers to reach the editor, and Ctrl-G K "
          "to type nothing", STOP_TIMEOUT_S,
          state_fn=lambda: "file on disk: %r" % xwpe.saved_text())
    assert JDB_STACK_ASKED not in _jdb_stub_log(home), \
        "Ctrl-G K while jdb answers should be kept, not asked:\n%s" \
        % _jdb_stub_log(home)
    with open(os.path.join(home, JDB_STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    xwpe.key("F8", delay=0.6)
    _wait(lambda: JDB_STEP_SENT in _jdb_stub_log(home),
          "F8 to step once jdb answers", STOP_TIMEOUT_S,
          state_fn=lambda: _jdb_stub_log(home))


# a68g: tests/stubs/a68g/a68g stands in front of the real a68g, holding one
# command as the other stubs do.  As for pdb and jdb, the held command is
# the answer to a breakpoint set at a stop, so the source window is the one
# the keys go to.
A68G_STUB_LOG = "a68g-stub.log"
A68G_STUB_RELEASE = "a68g-stub.release"
A68G_PROG = (
    "INT g := 42;\n"
    "INT x := 1;\n"
    "x := x + 1;\n"
    "x := x + 1;\n"
    "print ((x, g))\n"
)
A68G_BREAK_LINE = 2
A68G_TOGGLE_LINE = 4
A68G_BREAK_ASKED = "breakpoint "        # a68g's command that sets a breakpoint
A68G_STEP_SENT = "CMD next\n"
A68G_STACK_ASKED = "CMD calls 64"      # the Stack window's; "calls 1" is the editor's own question at a stop
A68G_PROG_WITH_TYPED = "".join(
    TYPED + row if n == A68G_TOGGLE_LINE else row
    for n, row in enumerate(A68G_PROG.splitlines(True), 1))
A68G_STUB_ENV = {
    "PATH": os.path.abspath(os.path.join(STUBS_DIR, "a68g")) + ":"
            + os.environ.get("PATH", ""),
    "XWPE_STUB_REAL_A68G": shutil.which("a68g") or "",
    "XWPE_STUB_STALL": A68G_BREAK_ASKED,
    "XWPE_STUB_STALL_NTH": "2",          # the first is the start's
    "XWPE_TEST_SOURCE": A68G_PROG,
    "XWPE_TEST_FILE": "p.a68",
}


def _a68g_stub_log(home):
    try:
        with open(os.path.join(home, A68G_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-49
@needs("a68g")
@pytest.mark.parametrize("xwpe", [A68G_STUB_ENV], indirect=True)
def test_a68g_keys_reach_the_editor_while_it_answers(xwpe):
    """a68g holds back its answer to a breakpoint set at a stop.  Ctrl-G K,
    text and File > Save typed meanwhile all reach the editor: the file on
    disk gets the text and no "k", before a68g answers, and a68g is never
    asked for the stack.  Once it answers, F8 steps."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, A68G_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "Ctrl-G R to stop on the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _a68g_stub_log(home))
    _go_to_line(xwpe, A68G_TOGGLE_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    _wait(lambda: ("STALL " + A68G_BREAK_ASKED) in _a68g_stub_log(home),
          "the editor to ask a68g to set the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _a68g_stub_log(home))
    xwpe.key("ctrl+g", "k", delay=0.6)
    xwpe.type(TYPED, delay=0.4)
    xwpe.save()
    _wait(lambda: xwpe.saved_text() == A68G_PROG_WITH_TYPED,
          "keys typed while a68g answers to reach the editor, and Ctrl-G K "
          "to type nothing", STOP_TIMEOUT_S,
          state_fn=lambda: "file on disk: %r" % xwpe.saved_text())
    assert A68G_STACK_ASKED not in _a68g_stub_log(home), \
        "Ctrl-G K while a68g answers should be kept, not asked:\n%s" \
        % _a68g_stub_log(home)
    with open(os.path.join(home, A68G_STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    xwpe.key("F8", delay=0.6)
    _wait(lambda: A68G_STEP_SENT in _a68g_stub_log(home),
          "F8 to step once a68g answers", STOP_TIMEOUT_S,
          state_fn=lambda: _a68g_stub_log(home))


# dbx: tests/stubs/legacy/legacy-debugger stands in for it (dbx is a
# debugger of commercial UNIX, absent here), copied under the name dbx and
# chosen through the options file.  As for pdb, jdb and a68g, the held
# command is the answer to a breakpoint set at a stop.
DBX_STUB = os.path.join(STUBS_DIR, "legacy", "legacy-debugger")
DBX_STUB_LOG = "dbx-stub.log"
DBX_STUB_RELEASE = "dbx-stub.release"
DBX_DEBUGGER_TYPE = 2                   # the options file's number for dbx
DBX_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int x = 3;\n"
    "  int y = x * x;\n"
    "  printf(\"%d\\n\", y);\n"
    "  return 0;\n"
    "}\n"
)
DBX_BREAK_LINE = 4
DBX_TOGGLE_LINE = 6
DBX_BREAK_ASKED = "stop at "            # dbx's command that sets a breakpoint
DBX_STEP_SENT = "CMD next\n"
DBX_STACK_ASKED = "CMD where\n"
DBX_PROG_WITH_TYPED = "".join(
    TYPED + row if n == DBX_TOGGLE_LINE else row
    for n, row in enumerate(DBX_PROG.splitlines(True), 1))
DBX_STUB_ENV = {
    "XWPE_STUB_STALL": DBX_BREAK_ASKED,
    "XWPE_STUB_STALL_NTH": "2",          # the first is the start's
    "XWPE_STUB_SOURCE": "p.c",
    "XWPE_TEST_SOURCE": DBX_PROG,
    "XWPE_TEST_FILE": "p.c",
}


@pytest.fixture
def dbx_stub(tmp_path, monkeypatch):
    """The stand-in dbx on PATH and dbx chosen in the options file, both in
    the home the editor is started with (asked for before the editor)."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    with open(DBX_STUB) as fh:
        body = fh.read().split("\n", 1)[1]
    stub = bindir / "dbx"
    stub.write_text("#!%s\n%s" % (sys.executable, body))
    stub.chmod(0o755)
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text(
        "[Programming]\nDebugger : %d\n" % DBX_DEBUGGER_TYPE)
    monkeypatch.setenv("PATH", str(bindir) + ":" + os.environ.get("PATH", ""))
    return bindir


def _dbx_stub_log(home):
    try:
        with open(os.path.join(home, DBX_STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-49
@needs("gcc")
@pytest.mark.parametrize("xwpe", [DBX_STUB_ENV], indirect=True)
def test_dbx_keys_reach_the_editor_while_it_answers(dbx_stub, xwpe):
    """dbx holds back its answer to a breakpoint set at a stop.  Ctrl-G K,
    text and File > Save typed meanwhile all reach the editor: the file on
    disk gets the text and no "k", before dbx answers, and dbx is never
    asked for the stack.  Once it answers, F8 steps."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, DBX_BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "Ctrl-G R to stop on the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _dbx_stub_log(home))
    _go_to_line(xwpe, DBX_TOGGLE_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    _wait(lambda: ("STALL " + DBX_BREAK_ASKED) in _dbx_stub_log(home),
          "the editor to ask dbx to set the breakpoint", HOLD_TIMEOUT_S,
          state_fn=lambda: _dbx_stub_log(home))
    xwpe.key("ctrl+g", "k", delay=0.6)
    xwpe.type(TYPED, delay=0.4)
    xwpe.save()
    _wait(lambda: xwpe.saved_text() == DBX_PROG_WITH_TYPED,
          "keys typed while dbx answers to reach the editor, and Ctrl-G K "
          "to type nothing", STOP_TIMEOUT_S,
          state_fn=lambda: "file on disk: %r" % xwpe.saved_text())
    assert DBX_STACK_ASKED not in _dbx_stub_log(home), \
        "Ctrl-G K while dbx answers should be kept, not asked:\n%s" \
        % _dbx_stub_log(home)
    with open(os.path.join(home, DBX_STUB_RELEASE), "w") as fh:
        fh.write("go\n")
    xwpe.key("F8", delay=0.6)
    _wait(lambda: DBX_STEP_SENT in _dbx_stub_log(home),
          "F8 to step once dbx answers", STOP_TIMEOUT_S,
          state_fn=lambda: _dbx_stub_log(home))
