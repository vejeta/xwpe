"""Esc stops a long Undo, and the text is as it was (terminal).

A work that holds the key loop looks at the keys itself (we_cancel.c, work
begin, stop, finish and end).  Undo is its first user.  The editor holds a
fifo (XWPE_UI_HOLD="work Undo=<fifo>") at the work's first look and at its
last, so no clock decides what is typed before which look.  A lone Esc is
told from the first byte of a key by the decoder's own deadline, so the row
types it at the first hold and lets it age while the editor is held again at
the last look.

  stop:     Esc typed at the first hold stops the Undo; the text is whole.
  ahead:    Ctrl-U and Esc typed together: the Esc is type-ahead, the Undo is
            made whole.
  drops:    keys typed before the Esc are dropped and counted, the key typed
            after the stop arrives.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_look.py
"""
import contextlib
import os
import signal

import gui_owner
from wpe_driver import WpeSession, release_fifo_hold, wait_trace

CTRL_U = "\x15"
ESC = "\033"
SEED = "int main(void) { return 0; }\n"
TYPED = "Z"
HELD = "hold work Undo"
STOPPED = "work stopped Undo"
END_STOPPED = "work end Undo stopped=1"
END_WHOLE = "work end Undo stopped=0"
SAID = "Undo stopped: the text is unchanged"


@contextlib.contextmanager
def held_undo(tmp_path):
    """A session whose Undo is held at its first and last look; yields
    (session, fifo, trace)."""
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Undo=%s" % fifo}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        yield s, fifo, trace


def at_first_hold(s, trace):
    assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)


def let_go(s, fifo, trace):
    """Release the first hold and wait until the editor is held at the last look."""
    release_fifo_hold(fifo)
    assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)


def test_esc_stops_undo_and_the_text_is_as_before(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        s.key(ESC)
        let_go(s, fifo, trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED), gui_owner.trace_text(trace)
        assert STOPPED in gui_owner.trace_text(trace)
        assert SAID in "\n".join(s.display()), "\n".join(s.display())
        s.save()
        assert s.text() == TYPED + SEED, "the text is as before the Undo"
        s.key(CTRL_U)                               # the same key, nothing typed: whole
        assert wait_trace(s, trace, HELD, count=3), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=4), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        s.save()
        assert s.text() == SEED


def test_an_esc_typed_with_ctrl_u_is_type_ahead(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.burst(CTRL_U, ESC)                        # Esc is the last byte of one write
        at_first_hold(s, trace)
        let_go(s, fifo, trace)
        s.key("")
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        assert STOPPED not in gui_owner.trace_text(trace)
        s.save()
        assert s.text() == SEED, "the Undo is made whole"


def test_keys_typed_before_the_esc_are_dropped_and_counted(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        s.key("abc")
        s.key(ESC)
        let_go(s, fifo, trace)
        s.key("")
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_STOPPED + " asks="), gui_owner.trace_text(trace)
        assert "dropped=3" in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        assert "Undo stopped: the text is unchanged. 3 keys not used." in "\n".join(s.display()), \
            "the dropped keys are told, once:\n" + "\n".join(s.display())
        s.key("d")                                  # typed after the stop: it arrives
        s.save()
        text = s.text()
        assert "abc" not in text
        assert text.startswith(TYPED + "d"), text


def test_an_arrow_key_split_between_two_looks_is_not_an_esc(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        s.key(ESC + "[")                            # the first bytes of Up
        let_go(s, fifo, trace)
        s.key("")                                   # the half key is older than its deadline
        s.key("A")                                  # the last byte comes after it
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        assert STOPPED not in gui_owner.trace_text(trace)
        s.save()
        assert s.text() == SEED, "Undo whole, and no letter A typed"


def test_an_undo_refused_for_memory_says_why_after_the_work_ends(tmp_path):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Undo=%s" % fifo,
           "XWPE_TEST_FAULT": "undo:1"}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        s.key("", delay=QUIET_S)                    # the work is older than its quiet time: its row is said
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Undo"), gui_owner.trace_text(trace)
        shown = "\n".join(s.display())
        assert "emory" in shown, "the reason the Undo was refused is not drawn over:\n" + shown


QUIET_S = 0.5                                      # more than the work's quiet 300 ms
ROW_WORDS = "Undo, "
ROW_KEY = "Esc stops it"
RESIZED = "layout resized"
NEW_SIZE = (100, 30)


def test_the_row_names_a_work_that_runs_long_and_goes_when_it_ends(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        s.key("", delay=QUIET_S)                    # the work is older than its quiet time
        let_go(s, fifo, trace)
        shown = "\n".join(s.display())
        assert ROW_WORDS in shown and ROW_KEY in shown, shown
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        assert ROW_KEY not in "\n".join(s.display()), "the key hints are back"


def test_a_new_size_is_laid_out_after_the_work_not_in_it(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        s.resize(*NEW_SIZE)
        let_go(s, fifo, trace)
        assert RESIZED not in gui_owner.trace_text(trace), "laid out inside the work"
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        s.key("")                                   # the next key read lays the desk out
        s.key(ESC)
        assert gui_owner.trace_text(trace).count(RESIZED) == 1, gui_owner.trace_text(trace)


def test_the_end_request_stops_the_work_and_the_unsaved_text_is_written(tmp_path):
    with held_undo(tmp_path) as (s, fifo, trace):
        s.key(TYPED)
        s.key(CTRL_U)
        at_first_hold(s, trace)
        os.kill(s.proc.pid, signal.SIGTERM)         # the hold wakes on it, the fifo is never written
        s.ended_within(20)
        assert END_STOPPED in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        rescue = (tmp_path / "t.c.ESV").read_text()
        assert rescue == TYPED + SEED, "the Undo did not run to its end"
