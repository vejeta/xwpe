"""Esc stops the opening of a file, and no window opens (terminal).

The file named on the command line is read through a work that holds the key
loop.  A stop leaves no window and no half read text: the editor starts with
no file and the bottom row says which file was not opened.  The editor holds a
fifo (XWPE_UI_HOLD="work Open=<fifo>") at the work's first look and at its
last, as tests/test_work_look.py does for Undo.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_open.py
"""
import os
import re

import gui_owner
from wpe_driver import WpeSession, release_fifo_hold, wait_screen, wait_trace

ESC = "\033"
LINES = 300
SEED = "".join("int line%d(void) { return 0; }\n" % i for i in range(LINES))
FIRST = "int line0("
HELD = "hold work Open"
END_STOPPED = "work end Open stopped=1"
END_WHOLE = "work end Open stopped=0"
SAID = "Open stopped: t.c was not opened"


def held_open(tmp_path):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Open=%s" % fifo}
    return fifo, trace, env


def test_esc_stops_the_opening_and_no_window_opens(tmp_path):
    fifo, trace, env = held_open(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=env, wait=0.3) as s:
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key(ESC)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED), gui_owner.trace_text(trace)
        assert wait_screen(s, SAID), "\n".join(s.display())
        assert FIRST not in "\n".join(s.display()), "no half read text is shown"


def test_an_open_nobody_stops_shows_the_file(tmp_path):
    fifo, trace, env = held_open(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=env, wait=0.3) as s:
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        assert wait_screen(s, FIRST), "\n".join(s.display())
        asks = int(re.search(END_WHOLE + r" asks=(\d+)", gui_owner.trace_text(trace)).group(1))
        assert asks >= LINES, "the read asked at each of its %d lines: %d asks" % (LINES, asks)
