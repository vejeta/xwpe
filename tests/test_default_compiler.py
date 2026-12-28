"""The default compiler of C and C++ is the one the machine has.

The editor's default C compiler is gcc and its C++ one g++.  A machine with
only cc and c++ (FreeBSD and OpenBSD, where the base compiler is clang) must
build all the same: the default is found once per session, gcc if it is on the
PATH and else cc (g++, else c++), a compiler the user or a project set by hand
is never replaced, and a machine with neither says so in words that name what
was looked for, not in a shell's.

Each row runs the editor with a PATH of its own: a folder holding only the
programs the row names.  `cc` and `c++` there are small scripts that run the
host's compiler, so the build is real.
"""
import os
import shutil
import stat

import pytest

from host_tools import require
from test_startplan_debug import _screen, _wait
from wpe_driver import WpeSession

F9 = "\033[20~"                    # Make: compile and link
CTRL_F9 = "\033[20;5~"             # Run
CTRL_G = "\x07"                    # then r: the debugger
HELLO_C = '#include <stdio.h>\nint main(void)\n{\n puts("hello");\n return 0;\n}\n'
HELLO_CPP = '#include <cstdio>\nint main()\n{\n std::puts("hello");\n return 0;\n}\n'
BUILD_WAIT = 30                    # a compile and a link of a small file
NO_COMPILER_SAID = "no C compiler found (looked for gcc and cc)"
NO_CXX_COMPILER_SAID = "no C++ compiler found (looked for g++ and c++)"
HOST_PATH = "/usr/local/bin:/usr/bin:/bin"


def _script(path, body):
    path.write_text("#!/bin/sh\n" + body)
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def _path_with(tmp_path, programs):
    """A folder of small scripts, one per (name, host program) of @programs,
    each running the host's program; return it as the whole PATH.  `sh` and
    the tools a compiler needs are reached by the scripts through HOST_PATH,
    never through this PATH, so the editor sees only the names given."""
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name, host in programs:
        real = shutil.which(host)
        _script(bin_dir / name, 'PATH=%s exec %s "$@"\n' % (HOST_PATH, real))
    return str(bin_dir)


def _session(tmp_path, source, filename, programs, extra=None):
    env = {"HOME": str(tmp_path / "home"), "PATH": _path_with(tmp_path, programs)}
    env.update(extra or {})
    (tmp_path / "home").mkdir(exist_ok=True)
    return WpeSession(str(tmp_path), source, filename=filename, env_extra=env)


def _built(tmp_path, stem):
    return (tmp_path / (stem + ".e")).exists()


# @scenario SC-debug-170
def test_a_machine_with_only_cc_builds_a_c_file(tmp_path):
    """F9 on a C file where the PATH holds cc and no gcc: the program is made."""
    require("gcc")
    with _session(tmp_path, HELLO_C, "hello.c", [("cc", "gcc")]) as s:
        s.key(F9, delay=1.0)
        made = _wait(s, lambda: _built(tmp_path, "hello"), BUILD_WAIT)
        screen = _screen(s)
    assert made, "no program was made with only cc on the PATH:\n%s" % screen


# @scenario SC-debug-170
def test_a_machine_with_only_c_plus_plus_builds_a_cpp_file(tmp_path):
    """F9 on a C++ file where the PATH holds c++ and no g++: the program is made."""
    require("g++")
    with _session(tmp_path, HELLO_CPP, "hello.cpp", [("c++", "g++")]) as s:
        s.key(F9, delay=1.0)
        made = _wait(s, lambda: _built(tmp_path, "hello"), BUILD_WAIT)
        screen = _screen(s)
    assert made, "no program was made with only c++ on the PATH:\n%s" % screen


# @scenario SC-debug-170
def test_gcc_is_chosen_when_both_are_there(tmp_path):
    """gcc and cc on the PATH: the compiler that runs is gcc."""
    require("gcc")
    log = tmp_path / "which"
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    real = shutil.which("gcc")
    _script(bin_dir / "gcc", 'echo gcc >> %s\nPATH=%s exec %s "$@"\n' % (log, HOST_PATH, real))
    _script(bin_dir / "cc", 'echo cc >> %s\nPATH=%s exec %s "$@"\n' % (log, HOST_PATH, real))
    (tmp_path / "home").mkdir(exist_ok=True)
    env = {"HOME": str(tmp_path / "home"), "PATH": str(bin_dir)}
    with WpeSession(str(tmp_path), HELLO_C, filename="hello.c", env_extra=env) as s:
        s.key(F9, delay=1.0)
        made = _wait(s, lambda: _built(tmp_path, "hello"), BUILD_WAIT)
    assert made, "no program was made"
    assert set(log.read_text().split()) == {"gcc"}, log.read_text()


# @scenario SC-debug-170
def test_a_compiler_the_user_named_is_not_replaced(tmp_path):
    """The user's own xwperc names a compiler that is not on the PATH: the
    build says that one cannot run, and does not fall back to cc."""
    require("gcc")
    home = tmp_path / "home"
    config = home / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[Language/C]\nCompiler : mycompiler\n")
    with _session(tmp_path, HELLO_C, "hello.c", [("cc", "gcc")]) as s:
        s.key(F9, delay=1.0)
        s._drain(3.0)
        screen = _screen(s)
        made = _built(tmp_path, "hello")
    assert not made, "the user's compiler was replaced by cc:\n%s" % screen


# @scenario SC-debug-170
@pytest.mark.parametrize("installed,taken", [(("python3.9", "python3.14"), "python3.14"),
                                             (("python3.14", "python3"), "python3")],
                         ids=["only-with-a-version", "the-plain-name"])
def test_python_is_found_by_the_name_the_machine_gives_it(tmp_path, installed, taken):
    """NetBSD's packages give python3.14 and no python3: Run and the debugger
    start the newest one there, and python3 itself wherever it is."""
    require("python3")
    log = tmp_path / "which"
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name in installed:
        _script(bin_dir / name, 'echo %s >> %s\nPATH=%s exec %s "$@"\n' % (name, log, HOST_PATH, shutil.which("python3")))
    (tmp_path / "home").mkdir()
    env = {"HOME": str(tmp_path / "home"), "PATH": str(bin_dir)}
    with WpeSession(str(tmp_path), "n = 6 * 7\nprint('says', n)\n", filename="t.py", env_extra=env) as s:
        s.key(CTRL_F9, delay=1.0)
        assert _wait(s, lambda: "says 42" in _screen(s), BUILD_WAIT), "it did not run:\n%s" % _screen(s)
        assert set(log.read_text().split()) == {taken}, log.read_text()
        s.key(CTRL_G, "r", delay=1.0)                     # no breakpoint: the script runs to its end
        assert _wait(s, lambda: "End of Debugging" in _screen(s), BUILD_WAIT), "it was not debugged:\n%s" % _screen(s)
    assert set(log.read_text().split()) == {taken}, log.read_text()


# @scenario SC-debug-171
def test_a_machine_with_no_c_compiler_says_what_it_looked_for(tmp_path):
    """Neither gcc nor cc on the PATH: the build says so in the editor's words."""
    with _session(tmp_path, HELLO_C, "hello.c", []) as s:
        s.key(F9, delay=1.0)
        said = _wait(s, lambda: NO_COMPILER_SAID in _screen(s), BUILD_WAIT)
        screen = _screen(s)
    assert said, "the build did not say what it looked for:\n%s" % screen
    assert not _built(tmp_path, "hello")


# @scenario SC-debug-171
def test_a_machine_with_no_cpp_compiler_says_what_it_looked_for(tmp_path):
    """Neither g++ nor c++ on the PATH: the same, for C++."""
    with _session(tmp_path, HELLO_CPP, "hello.cpp", []) as s:
        s.key(F9, delay=1.0)
        said = _wait(s, lambda: NO_CXX_COMPILER_SAID in _screen(s), BUILD_WAIT)
        screen = _screen(s)
    assert said, "the build did not say what it looked for:\n%s" % screen
