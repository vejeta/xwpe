"""A loop that owns the screen without a box follows a resize (terminal rows).

What the user sees: a program run from the editor (Alt-U) shows its output in
Messages; when the window is resized while it runs, the desk is laid out for
the new size at once, Messages shows the program's last lines in the new
window, and what the user types afterwards still reaches the program.  The
screen's owner (we_paint.c) is told by the loop's own read, so the three
displays answer alike; tests/x11 and tests/wayland hold the graphical twins,
where the size used to be taken only when the program ended.

The unit rows are in tests/test_paint_loop.c (make check).
"""
import os
import re

import pytest

import program_gate
from wpe_driver import WpeSession, wait_screen

ALT_U = "\033u"
START = (80, 30)
GROWN = (100, 40)
TRACE_NAME = "ui.trace"
RESIZED_LAYOUT = re.compile(r"layout resized from 80x30 to 100x40")
RESIZED_LOOP = "loop resized the program's run"
# Prints READY, then answers one line typed to it.
ECHO_SRC = (
    "#include <stdio.h>\n"
    "int main(void){char l[80]; printf(\"READY\\n\"); fflush(stdout);\n"
    " if (fgets(l, 80, stdin)) printf(\"GOT:%s\", l); return 0;}\n")
# Prints READY, then holds at a gate the row opens: the window is resized
# meanwhile.
GATE_MARKER = "@@GATE@@"
GATE_PASS = 1
HELD_SRC = (
    "#include <stdio.h>\n#include <unistd.h>\n"
    "int main(void){printf(\"READY\\n\"); fflush(stdout);\n"
    + GATE_MARKER + "\n"
    " return 0;}\n")
NO_TERMINAL = {"XWPE_TEST_FAULT": "openpty:9"}      # every try for a terminal fails


def _trace_lines(tmp_path):
    with open(os.path.join(str(tmp_path), TRACE_NAME)) as fh:
        return fh.read().splitlines()


def _env(tmp_path, extra=None):
    env = {"XWPE_UI_TRACE": os.path.join(str(tmp_path), TRACE_NAME)}
    if extra:
        env.update(extra)
    return env


def _first(lines, matcher):
    for i, line in enumerate(lines):
        if matcher(line):
            return i
    return None


def _assert_the_loop_followed(tmp_path):
    lines = _trace_lines(tmp_path)
    grid = _first(lines, lambda l: RESIZED_LAYOUT.search(l) is not None)
    loop = _first(lines, lambda l: RESIZED_LOOP in l)
    assert grid is not None, "the desk was not laid out for the new size:\n" + "\n".join(lines)
    assert loop is not None, "the run was not told of the new size:\n" + "\n".join(lines)
    assert grid < loop, "the run was told before the desk was laid out"


# @scenario SC-box-10
def test_a_run_follows_a_resize_and_still_gets_the_users_line(tmp_path):
    """Run on a terminal: resize while the program waits for a line; the
    run's loop is told once the desk is laid out, and a line typed afterwards
    reaches the program."""
    with WpeSession(str(tmp_path), ECHO_SRC, filename="e.c", cols=START[0],
                    rows=START[1], env_extra=_env(tmp_path)) as w:
        w.key(ALT_U, delay=1.2)
        assert wait_screen(w, "READY", tmo=20), "the program did not start"
        w.resize(GROWN[0], GROWN[1])
        w.key("hello\r", delay=1.0)
        assert wait_screen(w, "GOT:hello", tmo=10), \
            "the line typed after the resize did not reach the program:\n" + \
            "\n".join(w.display())
        assert wait_screen(w, "Return-Code", tmo=10)
    _assert_the_loop_followed(tmp_path)


# @scenario SC-box-10
def test_a_run_without_a_terminal_follows_a_resize(tmp_path):
    """The same with the system refusing the program a terminal: the loop of
    the run with its output on a pipe is the owner's too."""
    gate = program_gate.ProgramGate(tmp_path)
    source = gate.fill_markers(HELD_SRC, "c")
    with WpeSession(str(tmp_path), source, filename="s.c", cols=START[0],
                    rows=START[1], env_extra=_env(tmp_path, NO_TERMINAL)) as w:
        w.key(ALT_U, delay=1.2)
        assert wait_screen(w, "READY", tmo=20), "the program did not start"
        w.resize(GROWN[0], GROWN[1])
        gate.open(GATE_PASS)
        assert wait_screen(w, "Return-Code", tmo=20)
    gate.close()
    _assert_the_loop_followed(tmp_path)


# ---- the waits while the terminal is handed to a command ------------------

RUN_CTRL_F9 = "\x1b[20;5~"
ALT_F5 = "\x1b[15;3~"
UP = "\x1b[A"
STRIKE = "Strike <Return> to continue"
USER_SCREEN_PROMPT = "press any key to return to the editor"
SCRIPT_TEXT = "echo HITMARK\n"
# The script holds at a gate before it prints, so the resize comes while it
# still runs.
SLOW_SCRIPT_TEXT = GATE_MARKER + "\necho HITMARK\n"
USER_SCREEN_SRC = ('#include <stdio.h>\n'
                   'int main(void){ printf("USERSCR%d\\n", 6 * 7); return 0; }\n')


def _shown(w):
    return "\n".join(w.display())


def _fresh_last_row(tmp_path, size, text, name):
    """The status row of a session that started at @size."""
    with WpeSession(str(tmp_path), text, filename=name, cols=size[0],
                    rows=size[1]) as w:
        return list(w.display())[-1].rstrip()


# @scenario SC-box-10
def test_a_hit_cr_wait_stays_through_a_resize_and_ends_on_return(tmp_path):
    """Ctrl-F9 on a script and a resize at the wait, no key: the command's
    output and the prompt are still on the screen (the wait did not end on
    the resize); Return then gives the editor back as a fresh session of the
    new size, with the script's text unchanged."""
    (tmp_path / "fresh").mkdir()
    fresh = _fresh_last_row(tmp_path / "fresh", GROWN, SCRIPT_TEXT, "h.sh")
    with WpeSession(str(tmp_path), SCRIPT_TEXT, filename="h.sh",
                    cols=START[0], rows=START[1]) as w:
        w.key(RUN_CTRL_F9, delay=1.5)
        assert STRIKE in _shown(w), "the wait did not appear"
        w.resize(GROWN[0], GROWN[1], delay=1.0)
        shown = _shown(w)
        assert "HITMARK" in shown and STRIKE in shown, \
            "the resize ended the wait or took the screen:\n" + shown
        w.key("\r", delay=1.5)
        after = list(w.display())
        assert after[-1].rstrip() == fresh, \
            "the status row after the wait is %r, a fresh session shows %r" % (
                after[-1].rstrip(), fresh)
        assert STRIKE not in "\n".join(after), "the wait did not end on Return"
        w.save()
        assert w.text() == SCRIPT_TEXT, "the script's text changed"


# @scenario SC-box-10
def test_a_resize_before_the_prompt_does_not_end_the_wait(tmp_path):
    """A control row: it is green on the base, on the fix and when the wait's
    resize handling is removed, because the resize made while the command
    runs is laid out only after the wait has been left.  It pins what the
    user sees: the window is resized while the command still runs, before
    the prompt is up; the output and the prompt are there, Return is still
    the wait's, and the editor comes back with its status row on the last
    row of the new size."""
    (tmp_path / "fresh").mkdir()
    fresh = _fresh_last_row(tmp_path / "fresh", GROWN, SCRIPT_TEXT, "h.sh")
    gate = program_gate.ProgramGate(tmp_path)
    text = gate.fill_markers(SLOW_SCRIPT_TEXT, "sh")
    with WpeSession(str(tmp_path), text, filename="h.sh",
                    cols=START[0], rows=START[1]) as w:
        w.key(RUN_CTRL_F9, delay=0.5)
        assert gate.arrived(w, GATE_PASS), "the script never reached its gate"
        w.resize(GROWN[0], GROWN[1], delay=0.5)
        gate.open(GATE_PASS)
        assert wait_screen(w, STRIKE, tmo=20), \
            "the prompt never appeared:\n" + _shown(w)
        shown = _shown(w)
        assert "HITMARK" in shown, "the command's output is gone:\n" + shown
        w.key("\r", delay=1.5)
        after = list(w.display())
        assert STRIKE not in "\n".join(after), "Return did not end the wait"
        assert after[-1].rstrip() == fresh, \
            "the status row after the wait is %r, a fresh session shows %r" % (
                after[-1].rstrip(), fresh)
        w.save()
        assert w.text() == text, "the script's text changed"
    gate.close()


# @scenario SC-box-10
def test_the_user_screen_stays_through_a_resize_and_takes_a_cursor_key_whole(
        tmp_path):
    """Alt-F5 after a Run, a resize with the prompt up, no key: the prompt
    is still shown.  Up then leaves it, and the whole key is taken: the editor
    is back with the status row on the last row and no stray '[A' in the
    text."""
    with WpeSession(str(tmp_path), USER_SCREEN_SRC, filename="t.c", wait=1.5,
                    cols=START[0], rows=START[1]) as w:
        w.key(RUN_CTRL_F9, delay=1.0)
        assert wait_screen(w, "USERSCR42", tmo=20), "Run showed no output"
        w.key("\x1b", delay=0.5)
        w.key(ALT_F5, delay=1.5)
        assert USER_SCREEN_PROMPT in _shown(w), "the User Screen did not appear"
        w.resize(GROWN[0], GROWN[1], delay=1.0)
        assert USER_SCREEN_PROMPT in _shown(w), \
            "the resize ended the User Screen:\n" + _shown(w)
        w.key(UP, delay=1.5)
        after = list(w.display())
        assert USER_SCREEN_PROMPT not in "\n".join(after), \
            "Up did not leave the User Screen"
        assert "F1" in after[-1], \
            "the status row is not on the last row:\n" + "\n".join(after)
        w.save()
        assert w.text() == USER_SCREEN_SRC, \
            "the key left its tail in the text: %r" % w.text()
