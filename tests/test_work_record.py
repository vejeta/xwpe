"""Esc stops the Undo of a step of thousands of records, in the middle of it (terminal).

One Change All over many lines makes a step of one record per changed line (a
line is rewritten once, however many hits it has).  Undo asks
before each record it prepares, so a stop lands in the middle of the step, and
the step is put back whole: the text is the replaced text still, and the same
key afterwards undoes the whole step.  The editor holds a fifo
(XWPE_UI_HOLD="work Undo=<fifo>") at the first look and at the next, so the Esc
is typed at the first and told at the second by the decoder's own deadline.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_record.py
"""
import os

import gui_owner
from wpe_driver import ALT, WpeSession, release_fifo_hold, wait_trace

HITS = 3000
SEED = ("a b\n" * HITS) + "end\n"
REPLACED = SEED.replace("a", "ZZ")
CTRL_U = "\x15"
ESC = "\033"
ENTER = "\r"
HELD = "hold work Undo"


def test_a_stop_in_the_middle_of_a_long_step_puts_the_step_back_whole(tmp_path):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Undo=%s" % fifo}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.menu(ALT.SEARCH, "r")
        s.key("a")
        s.key("\033n")
        s.key("ZZ")
        s.key("\033p")                              # no prompt per replacement
        s.key("\033a")                              # Change All
        assert wait_trace(s, trace, "work end Change All"), gui_owner.trace_text(trace)
        s.key(ENTER)                                # the "Replaced" note
        assert s.saved_text() == REPLACED
        s.key(CTRL_U)
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key(ESC)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Undo stopped=1"), gui_owner.trace_text(trace)
        line = [l for l in gui_owner.trace_text(trace).splitlines() if "work end Undo" in l][0]
        asks = int(line.split("asks=")[1].split()[0])
        assert 0 < asks < HITS, "stopped in the middle of the step, not before it or after it: " + line
        assert s.saved_text(lands=False) == REPLACED, "the step is put back whole"
        s.key(CTRL_U)                               # the same key, nothing typed: the whole step
        assert wait_trace(s, trace, HELD, count=3), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=4), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Undo stopped=0"), gui_owner.trace_text(trace)
        assert s.saved_text() == SEED, "one Ctrl-U gives back every replacement"
        whole = [l for l in gui_owner.trace_text(trace).splitlines() if "work end Undo stopped=0" in l][0]
        assert int(whole.split("asks=")[1].split()[0]) >= HITS, "an ask before each of its records: " + whole
