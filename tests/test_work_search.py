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
F3 = "\033OR"                    # File > Open: the File Manager
CTRL_O = "\x0f"
BOX_GONE_S = 5.0                 # before XWPE_TEST_WAIT_SCALE
NEEDLE = "needle"
FILES = ("a.c", "b.c", "c.c")
LIST_ROW_PREFIX = 14             # the columns of a list row that always show: the folder's start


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
        assert wait_until(s, lambda: "%s (stopped)" % name in _screen(s), BOX_GONE_S,
                   what="the list titled stopped")
        screen = _screen(s)
        assert "Stopped:" in screen, screen
        assert "a.c" not in screen and "b.c" not in screen, \
            "the stop came at the first look, before any file was read:\n" + screen
        assert s.alive()


def test_a_file_manager_list_stopped_says_so_in_the_files_label(tmp_path):
    """F3 reads the folder as a work: Esc ends the reading, the list holds the
    names read so far, and its label says "Files (stopped):" for as long as the
    File Manager is shown."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Folder")
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c", env_extra=env) as s:
        s.key(F3)
        _stop_held_work(s, fifo, trace, "Folder")
        assert wait_until(s, lambda: "Files (stopped):" in _screen(s), BOX_GONE_S,
                          what="the Files label titled stopped")
        screen = _screen(s)
        assert "Stopped: the list holds only the names read so far." in screen, screen
        assert s.alive()


def test_a_file_manager_tree_stopped_says_so_in_the_dirtree_label(tmp_path):
    """The folders beside the list are read as a work of their own: Esc ends the
    reading, the tree keeps what was read, and its label says "DirTree
    (stopped):" for as long as the File Manager is shown."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Folders")
    _tree(wd)
    os.mkdir(os.path.join(wd, "sub"))
    with WpeSession(wd, "int main;\n", filename="t.c", env_extra=env) as s:
        s.key(F3)
        _stop_held_work(s, fifo, trace, "Folders")
        assert wait_until(s, lambda: "DirTree (stopped):" in _screen(s), BOX_GONE_S,
                          what="the DirTree label titled stopped")
        screen = _screen(s)
        assert "Files:" in screen and "Files (stopped):" not in screen, \
            "the file list was read whole:\n" + screen
        assert s.alive()


FOLDER_FIRST_LOOKS = 2           # the read of the folder asks twice before it ends whole
CLOSED_S = 20.0                  # before XWPE_TEST_WAIT_SCALE: the File Manager answers Esc


def test_a_file_manager_list_read_again_with_no_name_is_left_with_one_key(tmp_path):
    """After Attributes on a file in the list the folder is read again, and
    when that read finds no name (the files are gone, or Esc stopped it before
    the first) the list is empty: Alt-F, the key that came back to it, goes to
    the name field and Esc closes the File Manager, instead of the editor going
    round for ever and hearing no key.  Red when the editor loops: Esc does not
    close the File Manager within its own limit."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Folder")
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c", env_extra=env) as s:
        s.key(F3)
        for look in range(1, FOLDER_FIRST_LOOKS + 1):
            assert wait_trace(s, trace, "hold work Folder", count=look), gui_owner.trace_text(trace)
            release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Folder stopped=0"), gui_owner.trace_text(trace)
        assert wait_until(s, lambda: "a.c" in _screen(s), BOX_GONE_S, what="the list read whole")
        s.key("\033f")                                 # Alt-F: the file list
        s.key("\033a")                                 # Alt-A: Attributes of the file the list stands on
        for name in os.listdir(wd):                    # the files go while the question is up
            if os.path.isfile(os.path.join(wd, name)):
                os.remove(os.path.join(wd, name))
        s.key(ENTER, delay=0.4)                        # accept: it cannot change the file, and says so
        assert wait_until(s, lambda: "Cannot change the permissions" in _screen(s), BOX_GONE_S,
                          what="the notice that nothing was changed"), _screen(s)
        s.key(ENTER, delay=0.4)
        for look in range(FOLDER_FIRST_LOOKS + 1, 2 * FOLDER_FIRST_LOOKS + 1):    # the folder is read again, empty
            assert wait_trace(s, trace, "hold work Folder", count=look), gui_owner.trace_text(trace)
            release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Folder stopped=0", count=2), gui_owner.trace_text(trace)
        s.key(ESC)
        assert wait_until(s, lambda: "Files:" not in _screen(s) and "DirTree" not in _screen(s), CLOSED_S, what="the File Manager closed"), \
            "Esc did not close the File Manager:\n" + _screen(s)
        assert s.alive()


def _attributes_of_the_file(s):
    """Alt-F, Alt-A and Enter: the list's file keeps its bits and the folder is read again."""
    s.key("\033f")
    s.key("\033a")
    s.key(ENTER, delay=0.4)


def test_the_files_label_follows_each_read_of_the_list_after_attributes(tmp_path):
    """The label of the list is drawn after every read, not only when the whole
    File Manager is: a list read again and stopped says "Files (stopped):" at
    once, and the next whole read says "Files:" again with nothing left of the
    stopped words."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Folder")
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c", env_extra=env) as s:
        s.key(F3)
        for look in range(1, FOLDER_FIRST_LOOKS + 1):
            assert wait_trace(s, trace, "hold work Folder", count=look), gui_owner.trace_text(trace)
            release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Folder stopped=0"), gui_owner.trace_text(trace)
        assert wait_until(s, lambda: "a.c" in _screen(s), BOX_GONE_S, what="the list read whole")
        _attributes_of_the_file(s)
        assert wait_trace(s, trace, "hold work Folder", count=FOLDER_FIRST_LOOKS + 1), gui_owner.trace_text(trace)
        s.key(ESC)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "hold work Folder", count=FOLDER_FIRST_LOOKS + 2), gui_owner.trace_text(trace)
        s.key("")                                      # the Esc ages past the decoder's deadline
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Folder stopped=1"), gui_owner.trace_text(trace)
        assert wait_until(s, lambda: "Files (stopped):" in _screen(s), BOX_GONE_S,
                          what="the label of the list stopped by the read after Attributes"), _screen(s)
        _attributes_of_the_file(s)
        for look in range(2 * FOLDER_FIRST_LOOKS + 1, 3 * FOLDER_FIRST_LOOKS + 1):
            assert wait_trace(s, trace, "hold work Folder", count=look), gui_owner.trace_text(trace)
            release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Folder stopped=0", count=2), gui_owner.trace_text(trace)
        assert wait_until(s, lambda: "Files:" in _screen(s) and "stopped" not in _screen(s), BOX_GONE_S,
                          what="the plain label after a whole read"), _screen(s)


def test_a_file_manager_list_not_stopped_has_its_plain_label(tmp_path):
    wd = str(tmp_path)
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c") as s:
        s.key(F3)
        assert wait_until(s, lambda: "Files:" in _screen(s), BOX_GONE_S, what="the File Manager")
        assert "stopped" not in _screen(s), _screen(s)


def test_a_definition_search_stopped_opens_nothing_and_is_not_not_found(tmp_path):
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Definition")
    with WpeSession(wd, "int run(int a)\n{\n return a;\n}\n", filename="t.c", env_extra=env) as s:
        s.key(CTRL_O, delay=0.6)
        s.key("s", delay=1.2)
        s.key("nothing_like_it", delay=0.6)    # a name the file does not define: the search runs to its end
        s.key(ENTER, delay=0.2)
        _stop_held_work(s, fifo, trace, "Definition")
        assert wait_until(s, lambda: "Definition search stopped" in _screen(s), BOX_GONE_S,
                          what="the row that says the search was stopped")
        screen = _screen(s)
        assert "not found" not in screen, screen
        assert s.alive()


def test_keys_typed_while_the_row_shows_an_unstopped_search_are_counted(tmp_path):
    """No stop: the keys typed while the row shows the search are dropped and
    the row says how many, so none vanishes without a word."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Grep")
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c", env_extra=env) as s:
        _start_grep(s)
        assert wait_trace(s, trace, "hold work Grep"), gui_owner.trace_text(trace)
        s.key("t", delay=0.5)             # the hold has lasted past the quiet second of the row
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "hold work Grep", count=2), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Grep stopped=0"), gui_owner.trace_text(trace)
        assert wait_until(s, lambda: "not used." in _screen(s), BOX_GONE_S, what="the count of the keys")
        assert "Grep (stopped)" not in _screen(s), _screen(s)


def test_the_not_found_box_of_a_definition_is_not_under_the_work_row(tmp_path):
    """The work ends with the search: when "not found!" stands on the screen,
    the row "Definition, 3 s. Esc stops it" is gone."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path, "Definition")
    with WpeSession(wd, "int run(int a)\n{\n return a;\n}\n", filename="t.c", env_extra=env) as s:
        s.key(CTRL_O, delay=0.6)
        s.key("s", delay=1.2)
        s.key("nothing_like_it", delay=0.6)
        s.key(ENTER, delay=0.8)           # the hold lasts past the row's quiet second
        assert wait_trace(s, trace, "hold work Definition"), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "hold work Definition", count=2), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_until(s, lambda: "not found" in _screen(s), BOX_GONE_S, what="the not found box")
        assert "Esc stops it" not in _screen(s), _screen(s)


def test_a_grep_not_stopped_lists_every_file_and_is_not_titled_stopped(tmp_path):
    wd = str(tmp_path)
    _tree(wd)
    with WpeSession(wd, "int main;\n", filename="t.c") as s:
        _start_grep(s)
        # The list is as wide as its longest name allows, so a long folder cuts each name before
        # its file's own name: the three rows are the three files, counted by the folder they
        # start with.
        folder = wd[:LIST_ROW_PREFIX]
        assert wait_until(s, lambda: sum(folder in row for row in s.display()) >= len(FILES),
                          BOX_GONE_S, what="the three files listed"), _screen(s)
        assert "stopped" not in _screen(s), _screen(s)
