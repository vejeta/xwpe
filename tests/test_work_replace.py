"""Esc stops Search > Replace with Change All, and nothing is replaced (terminal).

Change All is made whole or not at all: a stop leaves the text, the cursor and
the Undo list as they were and the bottom row says so.  The editor holds a fifo
(XWPE_UI_HOLD="work Change All=<fifo>") at the work's first look and at its
last, as tests/test_work_look.py does for Undo; a lone Esc is told by the
decoder's own deadline, so the row types it at the first hold and lets it age
while the editor is held again at the last look.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_replace.py
"""
import contextlib
import os
import re

import gui_owner
from wpe_driver import ALT, WpeSession, release_fifo_hold, wait_trace

CTRL_U = "\x15"
ESC = "\033"
ENTER = "\r"
HITS = 300
SEED = "".join("foo %d\n" % i for i in range(HITS))
REPLACED = SEED.replace("foo", "ZZZ")
WHAT = "Change All"
HELD = "hold work " + WHAT
END_STOPPED = "work end %s stopped=1" % WHAT
END_WHOLE = "work end %s stopped=0" % WHAT
SAID = WHAT + " stopped: the text is unchanged"
NO_UNDO = "No more Undo"


@contextlib.contextmanager
def held_change_all(tmp_path, seed=SEED):
    """A session whose Change All is held at its first and last look."""
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work %s=%s" % (WHAT, fifo)}
    with WpeSession(str(tmp_path), seed, env_extra=env) as s:
        yield s, fifo, trace


def start_change_all(s, trace):
    """Fill the Replace dialog and press Change All; the editor stops at the hold."""
    s.menu(ALT.SEARCH, "r")
    s.key("foo")
    s.key("\033n")
    s.key("ZZZ")
    s.key("\033p")                                  # no prompt per replacement
    s.key("\033a")                                  # Change All
    assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)


def let_go(s, fifo, trace):
    release_fifo_hold(fifo)
    assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)


def test_esc_stops_change_all_and_nothing_is_replaced(tmp_path):
    with held_change_all(tmp_path) as (s, fifo, trace):
        start_change_all(s, trace)
        s.key(ESC)
        let_go(s, fifo, trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED), gui_owner.trace_text(trace)
        shown = "\n".join(s.display())
        assert SAID in shown, shown
        assert s.saved_text(lands=False) == SEED, "the text is as it was"
        s.key(CTRL_U)
        assert NO_UNDO in "\n".join(s.display()), "Ctrl-U has nothing new to take back"


def test_esc_stops_change_all_inside_one_long_line(tmp_path):
    """A line of many rows is rewritten once, and a stop still leaves it as it was."""
    line = "foo and " * HITS + "\n"
    with held_change_all(tmp_path, line) as (s, fifo, trace):
        start_change_all(s, trace)
        s.key(ESC)
        let_go(s, fifo, trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED), gui_owner.trace_text(trace)
        assert SAID in "\n".join(s.display())
        assert s.saved_text(lands=False).replace("\n", "") == line.strip("\n"), "the line is as it was"
        s.key(CTRL_U)
        assert NO_UNDO in "\n".join(s.display()), "Ctrl-U has nothing new to take back"


def test_a_stopped_global_change_all_leaves_the_cursor_where_it_was(tmp_path):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work %s=%s" % (WHAT, fifo)}
    seed = "abcabc\nabcabc\nabcabc\nabcabc\n"
    with WpeSession(str(tmp_path), seed, env_extra=env) as s:
        s.key("\033[B", "\033[B", "\033[C", "\033[C")       # the cursor is at row 3, column 3
        s.menu(ALT.SEARCH, "r")
        s.key("a")
        s.key("\033n")
        s.key("ZZ")
        s.key("\033p")                                      # no prompt per replacement
        s.key("\033g")                                      # Global: the scope moves the cursor to 1:1
        s.key("\033a")                                      # Change All
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key(ESC)
        let_go(s, fifo, trace)
        s.key("")
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED), gui_owner.trace_text(trace)
        s.key("Q")                                          # typed where the cursor is
        assert s.saved_text() == "abcabc\nabcabc\nabQcabc\nabcabc\n"


def test_a_change_all_nobody_stops_is_one_undo_step(tmp_path):
    with held_change_all(tmp_path) as (s, fifo, trace):
        start_change_all(s, trace)
        let_go(s, fifo, trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        asks = int(re.search(END_WHOLE + r" asks=(\d+)", gui_owner.trace_text(trace)).group(1))
        assert asks >= HITS, "the search asked after each of its %d replacements: %d asks" % (HITS, asks)
        s.key(ENTER)                                # the "Replaced" note
        s.save()
        assert s.text() == REPLACED
        s.key(CTRL_U, delay=0.8)
        s.save()
        assert s.text() == SEED, "one Ctrl-U gives back every replacement"
