"""Esc stops Beautify, and the text is as it was (terminal).

Beautify lays its rows out on the copy of the text a long work owns, so a stop
gives the copy up whole: the text, its marks and its Undo are as before and the
line says so.  The editor holds a fifo (XWPE_UI_HOLD="work Beautify=<fifo>") at
the work's first look and at its last, as tests/test_work_look.py does for
Undo.  tests/test_beautify_golden.py holds what Beautify makes when nobody
stops it.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_beautify.py
"""
import os
import re

import gui_owner
import pytest
from wpe_driver import WpeSession, release_fifo_hold, wait_trace

CTRL_O = "\x0f"
ENTER = "\r"
ESC = "\033"
SEED = "".join("int f%d(){\nint a=%d;\nreturn a;\n}\n" % (i, i) for i in range(80))
HELD = "hold work Beautify"
END_STOPPED = "work end Beautify stopped=1"
END_WHOLE = "work end Beautify stopped=0"
SAID = "Beautify stopped: the text is unchanged"


def _session(tmp_path, seed=SEED):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Beautify=%s" % fifo}
    return fifo, trace, WpeSession(str(tmp_path), seed, filename="t.c", env_extra=env)


# The text of tests/test_beautify_golden.py's "plain" row and what Beautify makes of it.
PLAIN = "int main(){\nint a=1;\nif(a){\nreturn 0;\n}\nreturn 1;\n}\n"
BEAUTIFIED = 'int main(){\n\t     int a=1;\n\t     if(a){\n\t\t     return 0;\n\t\t  }\n\t     return 1;\n\t  }\n'
DOWN = "\033[B"
CTRL_G = "\x07"
CTRL_K = "\x0b"
CTRL_U = "\x15"
CTRL_R = "\x12"
MARKED_ROW = 1                      # 0-based: the row of the breakpoint and of the bookmark
NO_MORE_UNDO = "No more Undo"
NO_MORE_REDO = "No more Redo"


def _mark_row(s):
    """A breakpoint and bookmark 1 on row 1, a block of that row, the cursor back on row 0."""
    s.key(DOWN)
    s.key(CTRL_G, "b", delay=0.5)                   # the breakpoint
    s.key(CTRL_K, "1", delay=0.4)                   # the bookmark
    s.key(CTRL_K, "b", delay=0.3)                   # the block: from here
    s.key(DOWN)
    s.key(CTRL_K, "k", delay=0.3)                   # to the start of the next row
    s.key("\033[A", "\033[A")                       # the cursor on row 0


def _hold_both(s, fifo, trace, esc):
    """Run Beautify held at its first and last look; @esc types an Esc at the first."""
    s.key(CTRL_O, "b", delay=0.8)
    s.key(ENTER, delay=0.3)
    assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
    if esc:
        s.key(ESC)
    release_fifo_hold(fifo)
    assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
    s.key("")
    release_fifo_hold(fifo)
    assert wait_trace(s, trace, END_STOPPED if esc else END_WHOLE), gui_owner.trace_text(trace)


def test_a_stopped_beautify_leaves_the_breakpoint_the_bookmark_and_the_undo_lists(tmp_path):
    fifo, trace, session = _session(tmp_path, PLAIN)
    with session as s:
        _mark_row(s)
        _hold_both(s, fifo, trace, esc=True)
        assert s.breakpoint_lines() == [MARKED_ROW + 1], "the breakpoint is where it was"
        s.key("\x0f", "1", delay=0.4)               # Ctrl-O 1: to the bookmark
        s.key("Q")
        assert s.saved_text() == PLAIN.replace("int a=1;", "Qint a=1;"), "the bookmark is where it was"
        s.key(CTRL_U)
        s.key(CTRL_U, delay=0.6)
        s.key(CTRL_R, delay=0.6)
        assert s.saved_text(lands=False) == PLAIN.replace("int a=1;", "Qint a=1;"), \
            "Undo and Redo of the Q only: nothing of Beautify is in the lists"


def test_a_whole_beautify_leaves_the_breakpoint_the_cursor_and_the_block_and_undoes_and_redoes(tmp_path):
    fifo, trace, session = _session(tmp_path, PLAIN)
    with session as s:
        _mark_row(s)
        _hold_both(s, fifo, trace, esc=False)
        assert s.breakpoint_lines() == [MARKED_ROW + 1], "the breakpoint is where it was"
        s.key("Q")                                  # typed where the cursor is: still row 0
        assert s.saved_text() == "Q" + BEAUTIFIED, "the cursor is where it was"
        s.key(CTRL_U, delay=0.6)                    # the Q
        s.key(CTRL_K, "y", delay=0.6)               # the block is still marked: delete it
        assert s.saved_text().count("\n") == BEAUTIFIED.count("\n") - 1, "the block is still marked"
        s.key(CTRL_U, delay=0.6)                    # the delete
        s.key(CTRL_U, delay=0.8)                    # Beautify: one step
        assert s.saved_text() == PLAIN, "one Ctrl-U gives the text back"
        s.key(CTRL_R, delay=0.8)
        assert s.saved_text() == BEAUTIFIED, "and one Ctrl-R makes it again"


# A line that wraps: the text is laid out on a copy with each line on one row.
WRAPPED = SEED + "int g(int a) { if (a) { a = 1; } " + "a = a + 1; " * 30 + "return a; }\n"


# The same with 80,000 lines above it, which take the copy a while to be filled and laid out.
LONG_WRAPPED = SEED * 250 + WRAPPED


@pytest.mark.parametrize("seed", [SEED, WRAPPED, LONG_WRAPPED], ids=["no-wrap", "a-line-wraps", "a-long-text"])
def test_esc_stops_beautify_and_the_text_is_as_it_was(tmp_path, seed):
    fifo, trace, session = _session(tmp_path, seed)
    with session as s:
        s.key(CTRL_O, "b", delay=0.8)
        s.key(ENTER, delay=0.3)
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key(ESC)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED), gui_owner.trace_text(trace)
        assert SAID in "\n".join(s.display()), "\n".join(s.display())
        assert s.saved_text(lands=False) == seed, "the text is as it was"


def test_the_block_is_as_marked_after_undo_and_redo_of_a_beautify(tmp_path):
    """The block ends inside a row that Beautify indents: after Undo and Redo it still ends
    where the user marked it, and deleting it takes only what was marked."""
    fifo, trace, session = _session(tmp_path, PLAIN)
    with session as s:
        s.key(DOWN)
        s.key(CTRL_K, "b", delay=0.3)                 # the block starts at row 1, column 0
        s.key(DOWN, "\033[C", "\033[C", "\033[C")    # and ends at row 2, column 3
        s.key(CTRL_K, "k", delay=0.3)
        s.key("\033[A", "\033[A")                     # the cursor back on row 0
        _hold_both(s, fifo, trace, esc=False)
        s.key(CTRL_U, delay=0.8)                      # Undo: the plain text
        s.key(CTRL_R, delay=0.8)                      # Redo: Beautify again
        s.key(CTRL_K, "y", delay=0.6)                 # delete the block
        rows = BEAUTIFIED.split("\n")
        want = "\n".join([rows[0], rows[2][3:]] + rows[3:])
        assert s.saved_text() == want, "the block ends where the user marked it"


EXTRA_CLOSE = "int f()\n{\nint a;\n}\n}\nint g()\n{\nreturn 0;\n}\n"
EXTRA_CLOSE_DONE = 'int f()\n{\n   int a;\n}\n}\nint g()\n{\nreturn 0;\n}\n'


def test_the_early_return_of_a_close_too_many_leaves_the_cursor_where_it_was(tmp_path):
    """A } too many ends the layout early; what was laid out is the answer, and the cursor
    and the block are the user's still."""
    fifo, trace, session = _session(tmp_path, EXTRA_CLOSE)
    with session as s:
        s.key(DOWN, DOWN, DOWN)                       # the cursor on row 3
        _hold_both(s, fifo, trace, esc=False)
        s.key("Q")
        want = EXTRA_CLOSE_DONE.split("\n")
        want[3] = "Q" + want[3]
        assert s.saved_text() == "\n".join(want), "the text, and the cursor where it was"


def test_a_beautify_nobody_stops_asks_at_each_row(tmp_path):
    fifo, trace, session = _session(tmp_path)
    with session as s:
        s.key(CTRL_O, "b", delay=0.8)
        s.key(ENTER, delay=0.3)
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        asks = int(re.search(END_WHOLE + r" asks=(\d+)", gui_owner.trace_text(trace)).group(1))
        assert asks >= SEED.count("\n"), "an ask for each row of the text: %d asks" % asks
