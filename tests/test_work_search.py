"""Esc stops a Grep or a Find File over a big tree, and the list shows what was found (terminal).

File > Grep and File > Find read a folder, and its subfolders, file by file.  The
search is one work of the editor's cancel owner: it asks for Esc between two
names of a folder, two files and every 256 lines of a file.  Stopped, the list
opens with the files found so far, its title says "(stopped)" for as long as it
is shown, the row says the list is not whole, and the keys typed meanwhile are
dropped, never replayed into a list the user had not seen.

The editor holds a fifo (XWPE_UI_HOLD="work Grep=<fifo>") at the work's first
look and at the next, as tests/test_work_filemanager.py does for a copy.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_work_search.py
"""
import os

import pytest

import gui_owner
from wpe_driver import ALT, WpeSession, release_fifo_hold, wait_trace, wait_until

ESC = "\033"
ENTER = "\r"
BOX_GONE_S = 5.0                 # before XWPE_TEST_WAIT_SCALE
NEEDLE = "needle"
FILES = ("a.c", "b.c", "c.c")


def _held(tmp_path, name):
    fifo = str(tmp_path.parent / (tmp_path.name + ".work"))
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    os.mkfifo(fifo)
    return fifo, trace, {"XWPE_UI_TRACE": trace, "XWPE_UI_HOLD": "work %s=%s" % (name, fifo)}


def _tree(wd):
    for name in FILES:
        with open(os.path.join(wd, name), "w") as fh:
            fh.write("a line with the %s in it\n" % NEEDLE)


def _screen(s):
    return "\n".join(s.display())


def _start_grep(s):
    s.key(ALT.FILE, "g", delay=1.2)
    s.key(NEEDLE, delay=0.8)
    s.key(ENTER, delay=0.2)


def _start_find(s):
    """File > Find: the dialog asks for the file mask; its default is taken."""
    s.key(ALT.FILE, "f", delay=1.2)
    s.key(ENTER, delay=0.2)


START = {"Grep": _start_grep, "Find": _start_find}


def _stop_held_work(s, fifo, trace, name):
    """Esc at the first look of the work, then let the editor go on to its end."""
    assert wait_trace(s, trace, "hold work %s" % name), gui_owner.trace_text(trace)
    s.key(ESC)
    release_fifo_hold(fifo)
    assert wait_trace(s, trace, "hold work %s" % name, count=2), gui_owner.trace_text(trace)
    s.key("")                                   # the Esc ages past the decoder's deadline
    release_fifo_hold(fifo)
    assert wait_trace(s, trace, "work end %s stopped=1" % name), gui_owner.trace_text(trace)


@pytest.mark.parametrize("name", ["Grep", "Find"])
def test_a_search_stopped_lists_what_it_had_and_says_so(tmp_path, name):
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, name)
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c", env_extra=env) as s:
        START[name](s)
        _stop_held_work(s, fifo, trace, name)
        wait_until(s, lambda: "%s (stopped)" % name in _screen(s), BOX_GONE_S,
                   what="the list titled stopped")
        screen = _screen(s)
        assert "Stopped:" in screen, screen
        assert "a.c" not in screen and "b.c" not in screen, \
            "the stop came at the first look, before any file was read:\n" + screen
        assert s.alive()


def test_a_grep_not_stopped_lists_every_file_and_is_not_titled_stopped(tmp_path):
    wd = str(tmp_path)
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c") as s:
        _start_grep(s)
        wait_until(s, lambda: "a.c" in _screen(s) and "c.c" in _screen(s), BOX_GONE_S,
                   what="the three files listed")
        assert "stopped" not in _screen(s), _screen(s)
