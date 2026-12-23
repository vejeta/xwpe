"""Esc and Ctrl-C stop a File Manager copy, and it leaves only what it made whole (terminal).

A copy of one big file is stopped between two blocks: the destination is not
there, no half file or temporary file is left, the source is as it was, and the
line says what was done and what not.  A folder copy is stopped by Ctrl-C at its
first entry, and the keys typed meanwhile are dropped, never replayed into the
list: a letter typed during the copy does nothing afterwards.  The editor holds
a fifo (XWPE_UI_HOLD="work Copy=<fifo>") at the work's first look and at the
next, as tests/test_work_look.py does for Undo.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_filemanager.py
"""
import os
import re

import gui_owner
from test_file_manager_copy import (ALT_O, BIG, CR, DEFAULT, _open_files_panel, _open_tree_panel,
                                    _op_to, _seed, _squash, _typed)
from wpe_driver import WpeSession, release_fifo_hold, wait_trace

COPY_BLOCK = 16384               # the bytes the copy owner moves between two asks
ESC = "\033"
CTRL_C = "\x03"
HELD = "hold work Copy"


def _held(tmp_path):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    return fifo, trace, {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work Copy=%s" % fifo}


def test_a_copy_stopped_inside_a_big_file_leaves_no_file_of_its_own(tmp_path):
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path)
    _seed(wd, DEFAULT, {"src.txt": BIG})
    with WpeSession(wd, "int main;\n", env_extra=env) as s:
        before = sorted(os.listdir(wd))
        _open_files_panel(s)
        _typed(s, "src.txt")
        _op_to(s, ALT_O, "out.txt")
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key(ESC)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        s.key("")                                   # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Copy stopped=1"), gui_owner.trace_text(trace)
        assert "Stopped:" in _squash(s) or "Stopped:" in "\n".join(s.display()), "\n".join(s.display())
        assert sorted(os.listdir(wd)) == before, "no destination and no temporary file is left"
        with open(os.path.join(wd, "src.txt")) as fh:
            assert fh.read() == BIG, "the source is as it was"


def test_keys_typed_ahead_of_a_short_copy_are_handed_back(tmp_path):
    """Two copies typed without a pause: the first takes no time, so nothing is
    dropped, and the second is made as well."""
    wd = str(tmp_path)
    _seed(wd, DEFAULT, {"src.txt": "SOURCE\n"})
    with WpeSession(wd, "int main;\n") as s:
        _open_files_panel(s)
        _typed(s, "src.txt")
        s.burst(ALT_O, "one.txt", CR, ALT_O, "two.txt", CR, delay=1.5)
        assert os.path.exists(os.path.join(wd, "one.txt")), "the first copy"
        assert os.path.exists(os.path.join(wd, "two.txt")), "the second copy, typed ahead"
        assert "werenotused" not in _squash(s), "nothing was dropped, so nothing is said"


def test_the_line_of_dropped_keys_goes_when_the_file_manager_reads_a_key(tmp_path):
    """The File Manager's loop is not the text window's: a key it is given must take the line
    that a copy kept on the row away, or the line stays for ever and hides the next row."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path)
    _seed(wd, DEFAULT, {"src.txt": BIG})
    with WpeSession(wd, "int main;\n", env_extra=env) as s:
        _open_files_panel(s)
        _typed(s, "src.txt")
        _op_to(s, ALT_O, "out.txt")
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key("", delay=0.6)                        # the work is older than its quiet time
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        s.key("xy")                                 # typed while the row is shown
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Copy stopped=0"), gui_owner.trace_text(trace)
        assert "2 keys not used." in "\n".join(s.display()), "\n".join(s.display())
        s.key("\033[B")                             # a key the File Manager is given to act on
        assert "keys not used" not in "\n".join(s.display()), "the line stays: " + "\n".join(s.display())


def test_a_copy_of_a_big_file_asks_between_its_blocks(tmp_path):
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path)
    _seed(wd, DEFAULT, {"src.txt": BIG})
    with WpeSession(wd, "int main;\n", env_extra=env) as s:
        _open_files_panel(s)
        _typed(s, "src.txt")
        _op_to(s, ALT_O, "out.txt")
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Copy stopped=0"), gui_owner.trace_text(trace)
        asks = int(re.search(r"work end Copy stopped=0 asks=(\d+)", gui_owner.trace_text(trace)).group(1))
        assert asks >= len(BIG) // COPY_BLOCK, "an ask before each block of the file: %d asks" % asks
        with open(os.path.join(wd, "out.txt")) as fh:
            assert fh.read() == BIG, "the copy is whole"


def test_ctrl_c_stops_a_folder_copy_and_the_keys_typed_meanwhile_do_nothing(tmp_path):
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path)
    os.makedirs(os.path.join(wd, "tree"))
    for name in ("a.txt", "b.txt", "c.txt"):
        with open(os.path.join(wd, "tree", name), "w") as fh:
            fh.write(name + "\n")
    _seed(wd, DEFAULT)
    with WpeSession(wd, "int main;\n", env_extra=env) as s:
        _open_tree_panel(s)                         # a folder is chosen in the DirTree
        _typed(s, "tree")
        _op_to(s, ALT_O, "copy")
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key("x")
        s.key(CTRL_C)
        s.key("y")
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Copy stopped=1"), gui_owner.trace_text(trace)
        text = gui_owner.trace_text(trace)
        assert "work end Copy keys dropped=1" in text, "the letter typed after the stop is dropped: " + text
        assert "Stopped:" in "\n".join(s.display()), "\n".join(s.display())
        squashed = _squash(s)
        assert "of3entrieswerecopied" in squashed, "the count of a folder:\n" + "\n".join(s.display())
        assert os.path.isdir(os.path.join(wd, "copy")), "what the stop left of the copy is a folder"
        assert "2keysnotused" in squashed, "the dropped keys are told, once:\n" + "\n".join(s.display())
