"""Where the system throws away a program's unread text when the program ends, gdb holds the program at _exit
until the editor has read its terminal.  The user sees nothing of that stop.  Linux keeps the text, so the rows
ask for the hold with XWPE_TEST_FAULT=gdb-holds-the-end:1.
Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_gdb_holds_the_end.py
"""
import sys

import pytest
from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
F8 = "\033[19~"
START_S = 60
F8_PRESSES = 8                  # more lines than any program here has left
EXITED = "Program exited with code 3"
LET_GO = "the program's end is let go"
INTERFACES = ["cli", "mi"]

PRINTS = """#include <stdio.h>
int main(void)
{
 printf("last words\\n");
 return 3;
}
"""
OWN_EXIT = """#include <stdio.h>
static void _exit(int n)
{
 printf("his own %d\\n", n);
}
int main(void)
{
 _exit(1);
 printf("last words\\n");
 return 3;
}
"""
OWN_METHOD = """#include <cstdio>
struct Door
{
 void _exit() { std::printf("a door\\n"); }
};
int main()
{
 Door d;
 d._exit();
 std::printf("last words\\n");
 return 3;
}
"""


def _session(tmp_path, source, filename, interface):
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-holds-the-end:1",
           "XWPE_UI_TRACE": str(tmp_path / "trace")}
    return WpeSession(str(tmp_path), source, filename=filename, wait=2.0, env_extra=env)


@pytest.mark.parametrize("interface", INTERFACES)
def test_the_system_is_asked_and_where_it_keeps_the_text_nothing_is_held(tmp_path, interface):
    """No test variable: the editor asks the system itself, as a user's editor does."""
    require("gdb", "gcc")
    if not sys.platform.startswith("linux"):
        pytest.skip("only Linux is known to keep the text")
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_UI_TRACE": str(tmp_path / "trace")}
    with WpeSession(str(tmp_path), PRINTS, filename="hold.c", wait=2.0, env_extra=env) as w:
        _start(w)
        assert "not started" not in _text(w), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        _ends(w)
    said = _trace(tmp_path)
    assert "child unplanned" not in said, said
    assert LET_GO not in said, said


def _text(w):
    return "\n".join(w.display())


def _marked(w):
    """The row on the screen that carries the current-line mark, or nothing."""
    row = w.mark_line()
    return "" if row is None else w.display()[row]


def _trace(tmp_path):
    return (tmp_path / "trace").read_text(errors="replace")


def _start(w):
    """Run to the stop at the start of main."""
    w.key(CTRL_G, "r", delay=0.5)
    assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the start of main"), _text(w)


def _ends(w):
    assert wait_until(w, lambda: EXITED in _text(w), START_S, what=EXITED), _text(w)


def _whole_and_unseen(w, tmp_path):
    _ends(w)
    shown = _text(w)
    assert "last words" in shown, shown
    assert "Breakpoint -" not in shown and "_exit.c" not in shown, shown
    assert LET_GO in _trace(tmp_path), _trace(tmp_path)


@pytest.mark.parametrize("interface", INTERFACES)
def test_a_program_that_ends_shows_its_text_and_nothing_of_the_hold(tmp_path, interface):
    require("gdb", "gcc")
    with _session(tmp_path, PRINTS, "hold.c", interface) as w:
        _start(w)
        w.key(CTRL_G, "r", delay=0.5)
        _whole_and_unseen(w, tmp_path)


def _step_to_the_end(w):
    for _ in range(F8_PRESSES):
        w.key(F8, delay=1.0)
        if EXITED in _text(w):
            break


@pytest.mark.parametrize("interface", INTERFACES)
def test_stepping_over_the_end_of_main_reaches_the_end(tmp_path, interface):
    require("gdb", "gcc")
    with _session(tmp_path, PRINTS, "hold.c", interface) as w:
        _start(w)
        _step_to_the_end(w)
        _whole_and_unseen(w, tmp_path)


@pytest.mark.parametrize("interface", INTERFACES)
@pytest.mark.parametrize("source,filename,call,after", [(OWN_EXIT, "own.c", 8, 9), (OWN_METHOD, "own.cpp", 9, 10)])
def test_stepping_over_his_own_exit_goes_to_the_next_line(tmp_path, interface, source, filename, call, after):
    require("gdb", "gcc", "g++")
    with _session(tmp_path, source, filename, interface) as w:
        _start(w)
        for _ in range(F8_PRESSES):
            if source.splitlines()[call - 1].strip() in _marked(w):
                break
            w.key(F8, delay=1.0)
        assert source.splitlines()[call - 1].strip() in _marked(w), _text(w)
        w.key(F8, delay=1.0)
        want = source.splitlines()[after - 1].strip()
        assert wait_until(w, lambda: want in _marked(w), START_S, what="the next line"), _text(w)
