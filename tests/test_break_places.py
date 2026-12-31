"""Breakpoints in files whose place is not what it was: a folder that stopped
answering under each debugger, and a link that leads to another file now."""

import os
import shlex

import pytest

import wpe_driver
from host_tools import needs
from test_child_ends import _open_file
from test_dead_mount import (ALT_WINDOW, ALT_X, CTRL_G, CTRL_W, END_DEADLINE_S,
                             _editor_over_dead_mount, _ended_with, _hang_up,
                             _screen, dead_mount)
from wpe_driver import CURRENT_LINE_BG, WpeSession, wait_until

ALT_Q = "\033q"         # the language server's keys
START_S = 60            # build and debugger start

C_MAIN = "#include <stdio.h>\nint main(void)\n{\n    int first = 1;\n    first++;\n    return first - 2;\n}\n"
RUST_MAIN = "fn main() {\n    let mut first = 1;\n    first += 1;\n    println!(\"{}\", first);\n}\n"
JAVA_MAIN = ("public class Main {\n    public static void main(String[] args) {\n"
             "        int first = 1;\n        first++;\n        System.out.println(first);\n    }\n}\n")

# the program, its text, the row it stops on, that row's words, the next row's, a file of another folder and its text
PROGRAMS = {
    "gdb": ("main.c", C_MAIN, 4, "int first = 1;", "first++;", "far.c", "int far_one(void) { return 1; }"),
    "lldb-dap": ("main.rs", RUST_MAIN, 2, "let mut first", "first += 1", "far.rs", "pub fn far_one() { }"),
    "jdb": ("Main.java", JAVA_MAIN, 3, "int first = 1;", "first++;", "Far.java", "public class Far { int one = 1; }"),
}
TOOLS = {"gdb": ("gcc", "gdb"), "lldb-dap": ("rustc", "lldb-dap"), "jdb": ("javac", "jdb")}
DIES = ("before-the-start", "at-a-stop")


def _marked(w, words):
    return any(words in w.display(drain=0)[row] for row in w.rows_with_bg(CURRENT_LINE_BG))


def _stop_at(w, words, seconds=START_S):
    there = lambda: _marked(w, words)
    assert wait_until(w, there, seconds, what="the stop at %s" % words) or there(), _screen(w)


def _editor_over_file(tmp_path, monkeypatch, name, text):
    """The editor over a mount that can die, with the file @name written into it first."""
    inner = tmp_path / "wpe"
    inner.write_text("#!/bin/sh\necho %s > %s\nexec %s \"$@\"\n" % tuple(
        shlex.quote(word) for word in (text, str(tmp_path / name), os.path.abspath(wpe_driver.WPE_BIN))))
    inner.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(inner))
    return _editor_over_dead_mount(tmp_path, monkeypatch, life=120)


@dead_mount
@pytest.mark.parametrize("dies", DIES)
@pytest.mark.parametrize("name", [pytest.param(name, marks=needs(*TOOLS[name])) for name in sorted(PROGRAMS)])
def test_a_silent_folder_leaves_the_debugger_at_work(tmp_path, monkeypatch, name, dies):
    """The far file's window stays open: start, step, end and a second start, by when the folder answers again."""
    program, text, line, here, after, far, far_text = PROGRAMS[name]
    program, far = "src/" + program, "mnt/" + far       # javac itself hangs on a dead folder below its own
    (tmp_path / "src").mkdir()
    flag = _editor_over_file(tmp_path, monkeypatch, far, far_text)
    env = {"XWPE_TEST_TOOLS": "unshare " + " ".join(TOOLS[name]), "XWPE_DAP_ADAPTER": "lldb"}
    with WpeSession(str(tmp_path), text, filename=program, args=(far,), env_extra=env, cols=160, rows=40) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        assert w.breakpoint_lines(), _screen(w)
        w.key(ALT_WINDOW % 2, delay=0.5)
        for _ in range(line - 1):
            w.key("\x1bOB", delay=0.1)
        w.key(CTRL_G, "b", delay=0.5)
        if dies == "before-the-start":
            flag.touch()
        w.key(CTRL_G, "r", delay=0.5)
        _stop_at(w, here)
        said = "Breakpoint not set: " in _screen(w)     # Messages wraps the reason where the path ends
        assert said == (dies == "before-the-start"), _screen(w)
        flag.touch()
        w.key(CTRL_G, "s", delay=0.5)
        _stop_at(w, after, END_DEADLINE_S)
        w.key(CTRL_G, "q", delay=1.0)
        flag.unlink()
        w.key(ALT_WINDOW % 3, delay=0.5)
        w.key(CTRL_G, "r", delay=0.5)
        _stop_at(w, here)
        w.key(CTRL_G, "q", delay=1.0)
        w.key(ALT_X)
        assert _ended_with(w) == 0, _screen(w)


def test_a_breakpoint_follows_a_link_turned_to_another_file(tmp_path):
    """No program is debugged: the window of the link's new file has the mark, the old file's has none."""
    for name in ("old.py", "new.py"):
        (tmp_path / name).write_text("one = 1\ntwo = 2\n")
    now = tmp_path / "now.py"
    now.symlink_to("old.py")
    with WpeSession(str(tmp_path), "x = 1\n", filename="main.py", args=("now.py",), cols=100) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        _open_file(w, "old.py")
        assert "old.py" in _screen(w), _screen(w)
        assert w.breakpoint_lines(), "the same file by its other name:\n" + _screen(w)
        w.key(CTRL_W, delay=0.5)
        now.unlink()
        now.symlink_to("new.py")
        _open_file(w, "new.py")
        assert "new.py" in _screen(w), _screen(w)
        assert w.breakpoint_lines(), "the file the link leads to now:\n" + _screen(w)


# where a breakpoint is set after the rename, and that row's words
FURTHER = {"gdb": (6, "return first"), "lldb-dap": (4, "println!"), "jdb": (5, "System.out")}


@pytest.mark.parametrize("name", [pytest.param(name, marks=needs(*TOOLS[name])) for name in sorted(PROGRAMS)])
def test_a_file_renamed_on_disk_at_a_stop_still_takes_breakpoints(tmp_path, name):
    """The program was built from the old name, which the window still has: a breakpoint set now stops it."""
    filename, text, row, words, _, _, _ = PROGRAMS[name]
    further, there = FURTHER[name]
    with WpeSession(str(tmp_path), text, filename=filename, wait=1.5) as w:
        w.key(*["\x1b[B"] * (row - 1), delay=0.2)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=0.5)
        _stop_at(w, words)
        (tmp_path / filename).rename(tmp_path / ("moved_" + filename))
        w.key(*["\x1b[B"] * (further - row), delay=0.2)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=0.5)
        _stop_at(w, there)


@dead_mount
@needs("clangd")
def test_typing_beside_a_language_server_goes_on_when_the_folder_dies(tmp_path, monkeypatch):
    """The server reads the file of a folder that stops answering: each line typed after that is on the screen."""
    flag = _editor_over_file(tmp_path, monkeypatch, "mnt/far.c", "int far_one(void) { return no_such_name; }")
    env = {"XWPE_TEST_TOOLS": "unshare clangd"}
    with WpeSession(str(tmp_path), "local\n", filename="notes.txt", args=("mnt/far.c",), env_extra=env, cols=140) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(ALT_Q, "e", delay=0.5)
        assert wait_until(w, lambda: "1 error(s)" in _screen(w), START_S, what="the server's words"), _screen(w)
        w.key(ALT_WINDOW % 1, delay=0.5)
        flag.touch()
        for mark in ("// ONE", "// TWO"):
            w.key(mark, "\r", delay=0.5)
            w.key(ALT_Q, "h", delay=2.5)            # the wait after a letter, then a question about the file
            w.key("\033", delay=0.5)
            assert wait_until(w, lambda: mark in _screen(w), END_DEADLINE_S), _screen(w)
        _hang_up(w)
