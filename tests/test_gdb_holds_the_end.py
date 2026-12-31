"""Where the system throws away a program's unread text when the program ends, gdb holds the program at _exit
until the editor has read its terminal.  The user sees nothing of that stop.  Linux keeps the text, so the rows
ask for the hold with XWPE_TEST_FAULT=gdb-holds-the-end:1.
Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_gdb_holds_the_end.py
"""
import os
import shutil
import subprocess
import sys

import pytest
from host_tools import gdb_program, require, stand_in_head
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
CTRL_F2 = "\033[1;5Q"           # Debug > Quit from the keyboard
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
HIS_WITHOUT_LINES = """#include <stdio.h>
extern void _exit(int n);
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
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_UI_TRACE": str(tmp_path / "trace")}
    with WpeSession(str(tmp_path), PRINTS, filename="hold.c", wait=2.0, env_extra=env) as w:
        _start(w)
        assert "not started" not in _text(w), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        _ends(w)
    said = _trace(tmp_path)
    assert "child unplanned" not in said, said
    if sys.platform.startswith("linux"):        # Linux keeps the text: nothing is held
        assert LET_GO not in said, said


def _text(w):
    return "\n".join(w.display())


def _marked(w):
    """The row on the screen that carries the current-line mark, or nothing."""
    row = w.mark_line()
    return "" if row is None else w.display()[row + 1]       # line 1 is on screen row 2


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


LIBRARY = """#include <stdio.h>
static void _exit(int n)
{
 printf("in the library %d\\n", n);
}
void leave_the_room(void)
{
 _exit(1);
}
"""
LOADS_IT = """#include <stdio.h>
#include <dlfcn.h>
int main(void)
{
 void *lib = dlopen("%s", RTLD_NOW);
 void (*leave)(void) = (void (*)(void))dlsym(lib, "leave_the_room");
 leave();
 printf("last words\\n");
 return 3;
}
"""
FORKS = """#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
int main(void)
{
 if (fork() == 0)
 {
  printf("the child\\n");
  return 0;
 }
 wait(NULL);
 printf("last words\\n");
 return 3;
}
"""
CRASHES = """#include <stdio.h>
#include <stdlib.h>
int main(void)
{
 printf("last words\\n");
 abort();
}
"""
# gdb's own words go through; the stand-in does one thing to what the editor says.
GDB_IN_THE_MIDDLE = """
import os, select, signal, subprocess
gdb = subprocess.Popen([%(gdb)r] + sys.argv[1:], stdin=subprocess.PIPE, bufsize=0)
signal.signal(signal.SIGINT, lambda *_: gdb.send_signal(signal.SIGINT))
kept = b""
while gdb.poll() is None:
    if kept and os.path.exists(%(gate)r):
        gdb.stdin.write(kept)
        kept = b""
    if not select.select([0], [], [], 0.05)[0]:
        continue
    said = os.read(0, 65536)
    if not said:
        break
    if %(no_python)r:
        said = said.replace(b"python gdb", b"no-python gdb").replace(b"python print('xwpe-hold'", b"no-python")
        said = said.replace(b"python type(", b"no-python type(")
    if %(hold_the_list)r and b"info breakpoints" in said and not os.path.exists(%(gate)r):
        kept += said
        open(%(asked)r, "w").close()
        continue
    gdb.stdin.write(said)
gdb.stdin.close()
sys.exit(gdb.wait())
"""


def _gdb_in_the_middle(tmp_path, no_python=False, hold_the_list=False):
    """PATH with a gdb that stands between the editor and the real one."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    stand_in = bindir / gdb_program()
    stand_in.write_text(stand_in_head() + GDB_IN_THE_MIDDLE % {
        "gdb": shutil.which(gdb_program()), "gate": str(tmp_path / "gate"), "asked": str(tmp_path / "asked"),
        "no_python": no_python, "hold_the_list": hold_the_list})
    stand_in.chmod(0o755)
    return "%s:%s" % (bindir, os.environ["PATH"])


def _run_on_to_the_end(w, tmp_path):
    w.key(CTRL_G, "r", delay=0.5)
    _ends(w)
    assert "last words" in _text(w), _text(w)


@pytest.mark.parametrize("interface", INTERFACES)
def test_a_second_run_is_held_as_the_first(tmp_path, interface):
    require("gdb", "gcc")
    with _session(tmp_path, PRINTS, "hold.c", interface) as w:
        for _ in range(2):
            _start(w)
            _run_on_to_the_end(w, tmp_path)
            assert wait_until(w, lambda: w.mark_line() is None, START_S, what="the session over"), _text(w)
    assert _trace(tmp_path).count(LET_GO) == 2, _trace(tmp_path)


@pytest.mark.parametrize("interface", INTERFACES)
def test_a_forked_child_runs_to_its_end_and_the_program_is_held_once(tmp_path, interface):
    require("gdb", "gcc")
    with _session(tmp_path, FORKS, "fork.c", interface) as w:
        _start(w)
        _run_on_to_the_end(w, tmp_path)
        assert "the child" in _text(w) and "Breakpoint -" not in _text(w), _text(w)
    assert _trace(tmp_path).count(LET_GO) == 1, _trace(tmp_path)


HOLDS_THE_WORD = """#include <stdio.h>
int main(void)
{
 int exited = 0;
 exited = 3;
 printf("last words\\n");
 return exited;
}
"""


# @scenario SC-debug-14
@pytest.mark.parametrize("interface", INTERFACES)
def test_a_line_of_his_with_the_word_exited_does_not_end_the_session(tmp_path, interface):
    """gdb writes his source row at a stop: "exited" in it is not gdb's word for the program's end."""
    require("gdb", "gcc")
    env = {"XWPE_GDB_INTERFACE": interface}
    with WpeSession(str(tmp_path), HOLDS_THE_WORD, filename="word.c", wait=2.0, env_extra=env) as w:
        _start(w)
        for line in (5, 6, 7):
            w.key(F8, delay=0.3)
            assert wait_until(w, lambda: w.mark_line() == line, START_S, what="line %d" % line), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        _ends(w)


# Two threads at the end, so gdb names the one that ends: 'Thread 1 "a hit b" hit Breakpoint -1, ...', and
# writes a line for each that is gone, "[Thread 0x... (LWP 7) exited]", above the one with the program's code.
TWO_THREADS = """#include <pthread.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <unistd.h>
static void *waits(void *arg)
{
 pause();
 return arg;
}
int main(void)
{
 pthread_t other;
 prctl(PR_SET_NAME, "%s", 0, 0, 0);
 pthread_create(&other, NULL, waits, NULL);
 printf("last words\\n");
 return 3;
}
"""


# @scenario SC-debug-14
@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="prctl names a thread on Linux only")
@pytest.mark.parametrize("name", ["plain", "a hit b"])
@pytest.mark.parametrize("interface", INTERFACES)
def test_a_program_of_two_threads_ends_with_its_code_and_unseen(tmp_path, interface, name):
    require("gdb", "gcc")
    with _session(tmp_path, TWO_THREADS % name, "named.c", interface) as w:
        _start(w)
        w.key(CTRL_G, "r", delay=0.5)
        _whole_and_unseen(w, tmp_path)


@pytest.mark.parametrize("interface", INTERFACES)
def test_a_program_that_crashes_stops_there_and_its_text_is_shown(tmp_path, interface):
    require("gdb", "gcc")
    with _session(tmp_path, CRASHES, "crash.c", interface) as w:
        _start(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "SIGABRT" in _text(w), START_S, what="the signal"), _text(w)
        assert "last words" in _text(w) and "Breakpoint -" not in _text(w), _text(w)
    assert LET_GO not in _trace(tmp_path), _trace(tmp_path)


@pytest.mark.parametrize("interface", INTERFACES)
def test_quit_behind_a_line_just_printed_keeps_the_line(tmp_path, interface):
    require("gdb", "gcc")
    with _session(tmp_path, PRINTS, "hold.c", interface) as w:
        _start(w)
        w.key(F8, delay=0.1)
        w.key(CTRL_F2, delay=1.0)
        assert "Quit Debugger ?" in _text(w), _text(w)
        w.key("y", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is None, START_S, what="the session over"), _text(w)
        assert "last words" in [row.strip("│x ") for row in w.display()], _text(w)


@pytest.mark.parametrize("interface", INTERFACES)
def test_his_breakpoint_on_exit_stops_as_his_own(tmp_path, interface):
    """The stop is in the C library, which the editor leaves by itself as it does without the hold."""
    require("gdb", "gcc")
    home = tmp_path / "home"
    home.mkdir()
    (home / ".gdbinit").write_text("set breakpoint pending on\nbreak _exit\n")
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-holds-the-end:1",
           "XWPE_UI_TRACE": str(tmp_path / "trace"), "HOME": str(home)}
    with WpeSession(str(tmp_path), PRINTS, filename="hold.c", wait=2.0, env_extra=env) as w:
        _start(w)
        _run_on_to_the_end(w, tmp_path)
    assert LET_GO not in _trace(tmp_path), _trace(tmp_path)     # taken for his stop, not the editor's


@pytest.mark.parametrize("interface", INTERFACES)
def test_his_breakpoint_set_behind_the_hold_is_found_in_gdbs_list(tmp_path, interface):
    """gdb names the hold alone when both stop at one place: his is in "info breakpoints" only."""
    require("gdb", "gcc")
    home = tmp_path / "home"
    home.mkdir()
    (home / ".gdbinit").write_text("set breakpoint pending on\ndefine hook-run\nbreak _exit\nend\n")
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-holds-the-end:1",
           "XWPE_UI_TRACE": str(tmp_path / "trace"), "HOME": str(home)}
    with WpeSession(str(tmp_path), PRINTS, filename="hold.c", wait=2.0, env_extra=env) as w:
        _start(w)
        _run_on_to_the_end(w, tmp_path)
    assert LET_GO not in _trace(tmp_path), _trace(tmp_path)     # taken for his stop, not the editor's


@pytest.mark.parametrize("interface", INTERFACES)
def test_his_own_exit_built_without_lines_is_stepped_over(tmp_path, interface):
    """gdb has no symbol of the language for it, only the linker's name: the editor cannot know it before the run."""
    require("gdb", "gcc")
    mine = tmp_path / "mine.o"
    (tmp_path / "mine.c").write_text("int puts(const char *);\nvoid _exit(int n)\n{\n puts(\"his own\");\n}\n")
    subprocess.run(["gcc", "-w", "-c", "-fno-builtin", "-o", str(mine), str(tmp_path / "mine.c")],
                   check=True, timeout=START_S)
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gcc = bindir / "gcc"                # his Makefile's link line: the object goes in with the program
    gcc.write_text("#!/bin/sh\ncase \" $* \" in *\" -c \"*) exec %s -fno-builtin \"$@\";; esac\nexec %s \"$@\" %s\n"
                   % (shutil.which("gcc"), shutil.which("gcc"), mine))
    gcc.chmod(0o755)
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-holds-the-end:1",
           "XWPE_UI_TRACE": str(tmp_path / "trace"), "PATH": "%s:%s" % (bindir, os.environ["PATH"])}
    with WpeSession(str(tmp_path), HIS_WITHOUT_LINES, filename="own.c", wait=2.0, env_extra=env) as w:
        _start(w)
        assert "_exit(1);" in _marked(w), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: "printf(\"last words" in _marked(w), START_S, what="the next line"), _text(w)


@pytest.mark.parametrize("interface", INTERFACES)
def test_an_exit_of_a_library_loaded_later_is_not_taken_for_the_end(tmp_path, interface):
    require("gdb", "gcc")
    lib = tmp_path / "room.so"
    (tmp_path / "room.c").write_text(LIBRARY)
    subprocess.run(["gcc", "-g", "-shared", "-fPIC", "-o", str(lib), str(tmp_path / "room.c")], check=True, timeout=START_S)
    with _session(tmp_path, LOADS_IT % lib, "loads.c", interface) as w:
        _start(w)
        for _ in range(F8_PRESSES):
            if "leave();" in _marked(w):
                break
            w.key(F8, delay=1.0)
        assert "leave();" in _marked(w), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: "printf(\"last words" in _marked(w), START_S, what="the next line"), _text(w)


@pytest.mark.parametrize("interface", INTERFACES)
def test_a_pause_that_meets_the_hold_is_over_with_the_program(tmp_path, interface):
    require("gdb", "gcc")
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-holds-the-end:1",
           "XWPE_UI_TRACE": str(tmp_path / "trace"), "PATH": _gdb_in_the_middle(tmp_path, hold_the_list=True)}
    with WpeSession(str(tmp_path), PRINTS, filename="hold.c", wait=2.0, env_extra=env) as w:
        _start(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: (tmp_path / "asked").exists(), START_S, what="the hold"), _text(w)
        w.key(CTRL_G, "i", delay=0.5)
        (tmp_path / "gate").touch()
        _ends(w)
        assert "last words" in _text(w) and "Breakpoint -" not in _text(w), _text(w)
        _start(w)                                   # no old interrupt is left for the next run
        _run_on_to_the_end(w, tmp_path)


@pytest.mark.parametrize("interface", INTERFACES)
def test_a_gdb_without_python_runs_the_program_as_before(tmp_path, interface):
    require("gdb", "gcc")
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-holds-the-end:1",
           "XWPE_UI_TRACE": str(tmp_path / "trace"), "PATH": _gdb_in_the_middle(tmp_path, no_python=True)}
    with WpeSession(str(tmp_path), PRINTS, filename="hold.c", wait=2.0, env_extra=env) as w:
        _start(w)
        _run_on_to_the_end(w, tmp_path)
        assert "no-python" not in _text(w) and "Undefined command" not in _text(w), _text(w)
    assert LET_GO not in _trace(tmp_path), _trace(tmp_path)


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
