"""The start box that opened by itself, built again when the screen changes size, keeps his text.

He types for his file under the box while it is up.  The screen changes size (the box is built again, the
quiet second begins again, and under 30 columns Run it is gone): every letter typed before and after goes to the
window he saw, in the order he typed it, the line that names the file stays, and Alt-R answers only where the box
offers Run it.
"""
import os

import gui_owner
from test_lsp_menu import (BACKSPACE, HOW_WORDS, SERVER_ENDS_S, SERVER_START_HEADING, START_BOX, TEXT_WORDS,
                           _answer_start_box, _held_start_box, _the_file_reads)
from test_lsp_on_the_loop import lsp_modal_stray_guard  # noqa: F401 (autouse: every row)
from wpe_driver import SERVER_START_RUN_IT, wait_trace, wait_until


NAMES_FILE = "Your text goes to Demo.scala."
RESIZE_READ_S = 0.6      # the editor reads its new size and draws it by then


def _screen(w):
    return "\n".join(w.display())


def _resize(w, cols, rows):
    """The terminal peer of a window change: the pty's size, the screen the row reads, then the repaint."""
    gui_owner.set_pty_size(w.master_fd, cols, rows)
    w.screen.resize(rows, cols)
    w.drain(RESIZE_READ_S)


def test_text_typed_across_a_resize_reaches_the_file_in_order_and_the_line_stays(tmp_path, monkeypatch):
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        for ch in "HE":
            w.key(ch, delay=0.1)
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        assert SERVER_START_HEADING in _screen(w), w.text()
        w.key("L", delay=0.15)
        _resize(w, 60, 15)
        assert wait_until(w, lambda: NAMES_FILE in _screen(w), SERVER_ENDS_S, what="the line that names his file"), \
            w.text()                       # at 60 columns the end of the line does not fit
        w.key("L", delay=0.15)
        _resize(w, 80, 24)
        assert wait_until(w, lambda: TEXT_WORDS in _screen(w), SERVER_ENDS_S, what="the line again"), w.text()
        for ch in ("7", " ", BACKSPACE, BACKSPACE, "\u00e9"):
            w.key(ch, delay=0.15)
        _answer_start_box(w, trace)
        w.key("O", delay=0.15)
        assert _the_file_reads(w, "HELL\u00e9Oobject Demo"), w.text()
        assert w.alive()
    finally:
        w.close()


def test_under_30_columns_the_start_box_offers_no_run_and_alt_r_answers_nothing(tmp_path, monkeypatch):
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        _resize(w, 30, 24)
        _resize(w, 22, 24)
        w.key("a", delay=0.2)
        os.write(w.master_fd, SERVER_START_RUN_IT.encode())
        assert wait_until(w, lambda: gui_owner.trace_text(trace) is not None, 5, what="the key to be read")
        assert "startcmd answer lsp/metals run" not in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        _resize(w, 80, 24)
        assert wait_until(w, lambda: HOW_WORDS in _screen(w) or TEXT_WORDS in _screen(w), SERVER_ENDS_S,
                          what="the box whole again"), w.text()
        _answer_start_box(w, trace)
        assert _the_file_reads(w, "aobject Demo"), w.text()
    finally:
        w.close()
