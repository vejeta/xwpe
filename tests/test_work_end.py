"""An end asked for while a file is being opened stops the open and keeps the text (terminal).

Opening a file reads it through a work that holds the key loop (we_cancel.c).  A
SIGHUP or SIGTERM that comes during a read that takes longer than the end's five
seconds (a 48 MB file) must not wait for the read to finish: the work looks at the
end request at each of its asks, stops as it does for Esc, and the key loop then
saves the windows with unsaved text and ends.  Before, the end's deadline ended
the editor with no .ESV.

The editor holds a fifo (XWPE_UI_HOLD="work Open=<fifo>") at the work's first look
and at its last, so no clock decides which signal comes before which look.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_end.py
"""
import os
import signal

import pytest

import gui_owner
from test_signal_save import wait_for_exit
from wpe_driver import ALT, WpeSession, release_fifo_hold, wait_trace

SEED = "int main(void) { return 0; }\n"
BIG = "".join("int line%d(void) { return 0; }\n" % i for i in range(300))
TYPED = "Z"
HELD = "hold work Open"
END_WHOLE = "work end Open stopped=0"
END_STOPPED = "work end Open stopped=1"
END_S = 10
ENTER = "\r"


# @scenario SC-editor-end-118
@pytest.mark.parametrize("sig", [signal.SIGHUP, signal.SIGTERM])
def test_an_end_asked_for_during_an_open_stops_it_and_keeps_the_text(tmp_path, sig):
    (tmp_path / "b.c").write_text(BIG)
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Open=%s" % fifo}
    with WpeSession(str(tmp_path), SEED, env_extra=env, wait=0.3) as s:
        # The file named on the command line opens first: let it through.
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END_WHOLE), gui_owner.trace_text(trace)
        s.key(TYPED)
        # The second file is opened by File > Open and held at its first look; the end comes there.
        s.key(ALT.FILE, "o")
        s.key("b.c")
        s.key(ENTER, delay=0.0)
        assert wait_trace(s, trace, HELD, count=3), gui_owner.trace_text(trace)
        os.kill(s.proc.pid, sig)
        code = wait_for_exit(s, END_S)
        assert code is not None, "the editor did not end"
        assert code == -sig, code
    assert END_STOPPED in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
    with open(str(tmp_path / "t.c.ESV")) as fh:
        assert fh.read() == TYPED + SEED
