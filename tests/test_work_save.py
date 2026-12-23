"""A Save is a long work that is never cut (terminal).

An Esc typed while a text goes into its file does not stop the Save: stopping
would leave half a file.  The Save only says it is working, and the keys typed
meanwhile (the Esc among them) are kept in order for the editor, not dropped as
those before a stop are.  The editor holds a fifo (XWPE_UI_HOLD="work Save=<fifo>")
at the first row the write asks about.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_save.py
"""
import os
import re

import gui_owner
from wpe_driver import WpeSession, release_fifo_hold, wait_trace, wait_screen

ESC = "\033"
F2 = "\033OQ"
LINES = 300
SEED = "".join("int line%d(void) { return 0; }\n" % i for i in range(LINES))
TYPED = "Z"
HELD = "hold work Save"
END = "work end Save stopped=0"
KEY_WORDS = "Esc stops it"


def test_esc_does_not_cut_a_save_and_the_keys_typed_meanwhile_arrive(tmp_path):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Save=%s" % fifo}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(TYPED)
        s.key(F2)
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key("abc")
        s.key(ESC)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, END), gui_owner.trace_text(trace)
        assert "whole=1" in gui_owner.trace_text(trace), "a Save is a work that is never cut"
        asks = int(re.search(END + r" asks=(\d+)", gui_owner.trace_text(trace)).group(1))
        assert asks >= LINES, "the write asked at each of its %d rows: %d asks" % (LINES, asks)
        assert KEY_WORDS not in "\n".join(s.display()), "a Save promises no Esc"
        assert os.path.getsize(tmp_path / "t.c") == len(TYPED + SEED), "the file is whole"
        assert wait_screen(s, "abc"), "the keys typed meanwhile arrived"
