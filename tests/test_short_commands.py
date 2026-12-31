"""The short commands the editor runs on the children's owner.

Printing, opening a compressed file, help on a word, the Run fallback when
no terminal can be made, and the editor's exit each used to run a shell
command that held the editor and pasted a file name or a word into shell
text.  Now the editor's own words are arguments, the wait is the loop's, and
what a command could not do is an error the user sees.

Every stub, fake lib folder and config is built inside the test's own
folder, which is the editor's HOME: nothing of the machine's is read.
"""
import glob
import gzip
import os
import signal
import stat
import sys

import pytest

import gui_owner
import program_gate
from host_tools import needs
from wpe_driver import (WpeSession, WPE_BIN, XWPE_LIB_DIR, ALT,
                        wait_until, watch_for)

F1 = "\033OP"                      # Help
CTRL_F9 = "\033[20;5~"             # Run
POLL_S = 0.2
SAID_S = 15
RUN_END_S = 40
PRINTED_S = 15
PRINT_ANSWER = "y"
HOSTILE_DIR = "lib dir;touch STRAY;x"   # a space and a ';' in a folder's name
HOSTILE_FILE = "pr int;x.c"             # the same in a file's name
STRAY = "STRAY"
LONG_WORD = "x" * 90                    # longer than the editor's 80 bytes
SEED_LINES = 400
ENDED_S = 30


def _screen(w):
    return "\n".join(w.display(drain=0))


def _wait_for(w, predicate, timeout):
    """Read the editor until predicate() holds or the scaled timeout ends."""
    return wait_until(w, predicate, timeout) or predicate()


def _read(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _write_executable(path, text):
    with open(path, "w") as fh:
        fh.write(text)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)


def _options(tmp_path, text):
    """The user's own option file (the session's HOME is its folder).  A
    print command in an xwperc of the start folder would first be shown and
    asked about (tests/test_startcmd.py); these rows test the user's own."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    with open(str(cfg / "xwperc"), "w") as fh:
        fh.write(text)


# A print command that records where it ran, the name it was given and the
# file it was given.
PRINT_STUB = '''#!/bin/sh
pwd > "%(dir)s/printed.dir"
printf '%%s' "$1" > "%(dir)s/printed.name"
cp -- "$1" "%(dir)s/printed.out"
'''


def _print_setup(tmp_path):
    stub = str(tmp_path / "printstub")
    _write_executable(stub, PRINT_STUB % {"dir": str(tmp_path)})
    _options(tmp_path, "[General]\nPrintCmd : %s\n" % stub)


def _seed():
    return "".join("line %d of the file\n" % i for i in range(SEED_LINES))


# @scenario SC-debug-104
def test_print_hands_the_whole_file_to_the_users_command(tmp_path):
    """File > Print File runs the user's print command on the file: the
    command gets the file's name as an argument, in the editor's temp folder,
    and the whole file is there (the command was once cut to 7 bytes and
    never ran)."""
    _print_setup(tmp_path)
    seed = _seed()
    with WpeSession(str(tmp_path), seed, filename=HOSTILE_FILE) as w:
        w.menu(ALT.FILE, "p", delay=0.8)
        w.key(PRINT_ANSWER, delay=0.6)
        assert _wait_for(w, lambda: _read(str(tmp_path / "printed.out")) == seed,
                         PRINTED_S), \
            "the print command should get the whole file; it got %d bytes:\n%s" \
            % (len(_read(str(tmp_path / "printed.out"))), _screen(w))
        assert _read(str(tmp_path / "printed.name")) == HOSTILE_FILE
        assert _read(str(tmp_path / "printed.dir")).strip() != str(tmp_path), \
            "the command should run in the editor's temp folder"
        assert w.alive()


# @scenario SC-debug-105
def test_a_compressed_help_file_with_a_hostile_folder_name_opens(tmp_path):
    """Help reads a compressed help file from a library folder whose name has
    a space and a ';': the text appears, and nothing in the name is run."""
    lib = tmp_path / HOSTILE_DIR
    lib.mkdir()
    with open(os.path.join(XWPE_LIB_DIR, "help.xwpe_eng"), "rb") as src:
        with gzip.open(str(lib / "help.xwpe.gz"), "wb") as dst:
            dst.write(src.read())
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra={"XWPE_LIB": str(lib)}) as w:
        w.key(F1, delay=1.0)
        assert _wait_for(w, lambda: "can be used with or without"
                         in _screen(w), SAID_S), \
            "Help should show the unpacked text:\n%s" % _screen(w)
        assert not os.path.exists(str(tmp_path / STRAY)), \
            "the ';' in the name was run as a command"
        assert w.alive()


# @scenario SC-debug-106
def test_help_on_a_word_longer_than_the_buffer_does_not_crash(tmp_path):
    """Help on a 90 letter word under the cursor (Topic Search) ends in
    "No manual entry", and the editor goes on."""
    with WpeSession(str(tmp_path), LONG_WORD + "\n") as w:
        w.menu(ALT.HELP, "t", delay=1.0)
        assert _wait_for(w, lambda: "No manual entry for x" in _screen(w),
                         SAID_S) or not w.alive(), _screen(w)
        assert w.alive(), "the editor ended on help for a long word"
        assert "No manual entry for x" in _screen(w), _screen(w)


# Plants what the exit must leave alone: a link inside the temp folder to a
# folder outside it.
def _plant_link(tmp_path):
    outside = tmp_path / "outside"
    outside.mkdir()
    (outside / "kept.txt").write_text("kept\n")
    return outside


# @scenario SC-debug-107
def test_exit_removes_the_temp_folder_and_not_what_a_link_points_at(tmp_path):
    """The editor's exit removes its temp folder with what is in it, and a
    link inside it to a folder outside leaves that folder alone."""
    _print_setup(tmp_path)
    outside = _plant_link(tmp_path)
    with WpeSession(str(tmp_path), _seed(), filename="t.c") as w:
        w.menu(ALT.FILE, "p", delay=0.8)
        w.key(PRINT_ANSWER, delay=0.6)
        assert _wait_for(w, lambda: _read(str(tmp_path / "printed.dir")), PRINTED_S)
        temp = _read(str(tmp_path / "printed.dir")).strip()
        assert os.path.isdir(temp), temp
        os.symlink(str(outside), os.path.join(temp, "link"))
        with open(os.path.join(temp, "inside.txt"), "w") as fh:
            fh.write("gone\n")
        w.key("\033x", delay=0.5)              # Alt-X: Quit
        assert wait_until(w, lambda: not w.alive(), ENDED_S, what="the editor to end"), \
            "File > Quit should end the editor:\n%s" % _screen(w)
    assert not os.path.exists(temp), "the temp folder should be removed"
    assert (outside / "kept.txt").read_text() == "kept\n", \
        "what the link pointed at must be left alone"


# The editor's own test seam: it makes every openpty of the editor fail (Run
# opens one of its own first, to see whether the system keeps a program's last
# words), so the machine has no terminal to give the program.  The same on
# every system.
NO_PTY_ENV = {"XWPE_TEST_FAULT": "openpty:9"}
# The variable the seam used to be read from.  Nothing reads it any more: a
# copy of it in a user's shell, with the guard or without, changes nothing.
STRAY_STEP_WORD = "XWPE_TEST_FAIL"
# What the programs below print of their output when it was given no
# terminal: computed by the program (the source shows only "tty=%d"), so it
# is on the screen only when the program ran and had none.
NO_TERMINAL_SAYS = "tty=0"
# What the editor says on its status row when it could not make the terminal.
REFUSED_SAYS = "cannot give the program a terminal"

RUN_SRC = '''#include <stdio.h>
#include <unistd.h>
int main(void)
{
    printf("first line\\n");
    printf("second line\\n");
    printf("tty=%d\\n", isatty(1));
    return 3;
}
'''


# @scenario SC-debug-108
@needs("gcc")
def test_run_without_a_terminal_shows_the_output_and_the_code(tmp_path):
    """Run when no terminal can be made for the program: its output goes to
    Messages line by line and its exit code is reported, as before."""
    with WpeSession(str(tmp_path), RUN_SRC, filename="t.c", wait=1.5,
                    env_extra=NO_PTY_ENV) as w:
        w.key(CTRL_F9, delay=1.0)
        assert _wait_for(w, lambda: "Return-Code: 3" in _screen(w), RUN_END_S), \
            "Run should report the program's code:\n%s" % _screen(w)
        screen = _screen(w)
        assert "first line" in screen and "second line" in screen, screen
        assert NO_TERMINAL_SAYS in screen, \
            "the program was given a terminal, so the fallback did not run:\n%s" % screen


# @scenario SC-debug-108
@needs("gcc")
@pytest.mark.parametrize("guard", ["with the guard", "without the guard"])
def test_a_stray_openpty_word_in_the_environment_does_not_refuse_the_terminal(tmp_path, guard):
    """XWPE_TEST_FAIL=openpty, the way a user's shell might still hold it, leaves the program its terminal.

    Red when the editor reads that variable itself: the program then has no
    terminal (tty=0) and the status row says the editor could not give it one.
    Green with only the seam (XWPE_TEST_FAULT with the guard) able to refuse it.
    """
    extra = {STRAY_STEP_WORD: "openpty"}
    if guard == "without the guard":
        extra[gui_owner.TEST_SEAMS_GUARD_VAR] = None
    with WpeSession(str(tmp_path), RUN_SRC, filename="t.c", wait=1.5, env_extra=extra) as w:
        w.key(CTRL_F9, delay=1.0)
        assert _wait_for(w, lambda: "Return-Code: 3" in _screen(w), RUN_END_S), \
            "Run should report the program's code:\n%s" % _screen(w)
        screen = _screen(w)
        assert "tty=1" in screen, "the program was given no terminal:\n%s" % screen
        assert REFUSED_SAYS not in screen, screen


# A fake java that waits at a gate before printing its version.  The row
# opens the gate once the storm has run JAVA_ANSWER_AFTER_S, so the probe is
# read under the storm for that long, and the storm goes on until the probe's
# result is seen.
FAKE_JAVA = '''#!/bin/sh
echo "start $*" >> "%(dir)s/java.log"
@@GATE@@
echo 'openjdk version "26.0.1" 2026-01-20' >&2
echo "end" >> "%(dir)s/java.log"
'''
STORM_S = 4.0                     # maximum storm duration (scaled)
# The owner's finest look is 0.05 s; the storm used to signal every 0.02 s,
# so each look sends STORM_BURST signals (three keep about the old rate).
STORM_STEP_S = gui_owner.DEFAULT_POLL_S
STORM_BURST = 3
PINNED_S = 20
# How long java answers late under the storm, in real time and not scaled:
# the editor's deadline for the probe is a fixed 5 s.  The delay is read off
# the clock, not counted in looks, so a loaded machine that looks less often
# cannot push the answer past that deadline.
JAVA_ANSWER_AFTER_S = 2.0
# What the build tool's stand-in is run with: the editor pins JAVA_HOME to an
# LTS JDK for it when it learned that the default Java is too new.
FAKE_SCALA_CLI = '''#!/bin/sh
echo "[$JAVA_HOME]" >> "%(dir)s/scala.log"
exit 0
'''
SEED_SCALA = ("object P:\n"
              "  def main(args: Array[String]): Unit =\n"
              "    println(1)\n")


def _send_sigchld(w):
    """STORM_BURST SIGCHLDs to the editor, as children that end would send
    them.  Returns False: the storm never says the wait is over, the pin
    does."""
    for _ in range(STORM_BURST):
        try:
            os.kill(w.proc.pid, signal.SIGCHLD)
        except ProcessLookupError:
            break
    return False


def _storm_until_pinned(w, gate, tmp_path):
    """The look of the storm's wait: each look sends the signals, the first
    look JAVA_ANSWER_AFTER_S after the storm began opens java's gate, and the
    wait is over once the build tool has run pinned.

    java answers late in its own time, which the wait scale must not stretch
    (the editor's deadline for the probe is a fixed 5 s), so the delay is
    read off the clock and not counted in looks."""
    answer_due = gui_owner.RealDelay(JAVA_ANSWER_AFTER_S)

    def look():
        _send_sigchld(w)
        if answer_due.passed():
            gate.open(1)       # java answers now (opening twice is harmless)
        return _pinned(tmp_path)
    return look


def _pinned(tmp_path):
    """Has the build tool been run with JAVA_HOME at an LTS JDK?"""
    return "[/usr/lib/jvm/" in _read(str(tmp_path / "scala.log"))


# @scenario SC-debug-109
def test_the_jdk_version_probe_survives_a_sigchld_storm(tmp_path):
    """The editor asks the default Java for its version before a Scala
    session.  A `java` that waits at a gate while children end (SIGCHLD again
    and again) is still read whole: the editor learns the JDK is too new and
    runs the build tool with JAVA_HOME at an LTS JDK."""
    if not glob.glob("/usr/lib/jvm/*21*/bin/java") and \
            not glob.glob("/usr/lib/jvm/*17*/bin/java"):
        pytest.skip("no LTS JDK installed to pin")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gate = program_gate.ProgramGate(tmp_path)
    _write_executable(str(bindir / "java"),
                      (FAKE_JAVA % {"dir": str(tmp_path)}).replace("@@GATE@@",
                                                                    gate.line("sh", fixed_pass=1)))
    _write_executable(str(bindir / "scala-cli"),
                      FAKE_SCALA_CLI % {"dir": str(tmp_path)})
    env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
           "JAVA_HOME": ""}
    with WpeSession(str(tmp_path), SEED_SCALA, filename="p.scala", wait=1.5,
                    env_extra=env) as w:
        w.key("\x07", "r", delay=0.3)          # Ctrl-G R: start the session
        pinned = wait_until(w, _storm_until_pinned(w, gate, tmp_path), STORM_S,
                            what="the build tool run with JAVA_HOME pinned",
                            turn_s=STORM_STEP_S)
        # The first probe is the one the storm was meant for: a probe cut
        # short is tried again once the storm is over, which is too late.
        assert pinned, \
            "the first probe should read `java -version` whole, so the " \
            "build tool runs with JAVA_HOME pinned (its log %r, java's log " \
            "%r):\n%s" % (_read(str(tmp_path / "scala.log")),
                          _read(str(tmp_path / "java.log")), _screen(w))
        assert w.alive()


CTRL_C = "\x03"
SIGINT_CODE = 130                 # 128 + SIGINT, as a shell reports it
STOP_S = 15
TICK = "tick"
# Each tick says whether the program had a terminal, so the last lines of
# Messages (which is all that shows once it has run a while) still say it.
# The loop is a gate ticker: the program prints while the row looks at the
# editor, and the row opens the gate when it sends Ctrl-C.
RUN_FOREVER_SRC = (
    "#include <stdio.h>\n"
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  @@GATE@@\n"
    "  return 0;\n"
    "}\n"
)
# The ticker body and its last run (when the gate opens).
RUN_FOREVER_BODY = 'printf("%s tty=%%d\\n" , isatty(1))' % TICK
RUN_FOREVER_LAST = 'printf("%s tty=%%d\\n" , isatty(1))' % TICK


# @scenario SC-debug-112
@needs("gcc")
def test_ctrl_c_stops_a_program_run_without_a_terminal(tmp_path):
    """Run when no terminal can be made, of a program that never ends:
    Ctrl-C stops it, as it does on a terminal, and its code is the one a
    shell reports for SIGINT."""
    gate = program_gate.ProgramGate(tmp_path)
    prog = gate.fill_with(RUN_FOREVER_SRC,
                          gate.ticker_line("c", RUN_FOREVER_BODY, RUN_FOREVER_LAST))
    with WpeSession(str(tmp_path), prog, filename="t.c", wait=1.5,
                    env_extra=NO_PTY_ENV) as w:
        w.key(CTRL_F9, delay=1.0)
        assert _wait_for(w, lambda: REFUSED_SAYS in _screen(w),
                         RUN_END_S), \
            "the editor should say it could not give the program a " \
            "terminal:\n%s" % _screen(w)
        w.key(CTRL_C, delay=0.1)
        gate.open(1)               # let the ticker end after Ctrl-C
        line = "Return-Code: %d" % SIGINT_CODE
        assert _wait_for(w, lambda: line in _screen(w), STOP_S), \
            "Ctrl-C should stop the program:\n%s" % _screen(w)
        assert TICK + " " + NO_TERMINAL_SAYS in _screen(w), \
            "the program's output should show, and say it had no " \
            "terminal:\n%s" % _screen(w)
        assert w.alive()


# A gunzip that never ends, as on an input that never ends (a pipe, a
# damaged stream): it records its pid and stays at the program gate, so the
# row does not race a clock.
ENDLESS_GUNZIP = '''#!/bin/sh
echo $$ > "%(dir)s/gunzip.pid"
@@STAY@@
'''
UNPACK_DEADLINE_S = 30
UNPACK_SAYS = "Waiting for gunzip (at most 30 s)"
SAYS_S = 8


def _pid_alive(pid):
    """True while pid runs.  An ended process pytest has adopted and not yet
    collected (a zombie) is gone, though kill(pid, 0) still finds it."""
    return gui_owner.process_running(pid)


# @scenario SC-debug-113
def test_an_unpack_that_never_ends_is_named_and_ended_at_its_deadline(tmp_path):
    """Help on a compressed help file whose unpack never ends: the status row
    names the wait and its deadline, and the unpack is ended there instead
    of holding the editor, whose keys wait meanwhile."""
    lib = tmp_path / "lib"
    lib.mkdir()
    with gzip.open(str(lib / "help.xwpe.gz"), "wb") as dst:
        dst.write(b"never read\n")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gate = program_gate.ProgramGate(tmp_path)
    _write_executable(str(bindir / "gunzip"),
                      gate.fill_markers(ENDLESS_GUNZIP % {"dir": str(tmp_path)},
                                        "sh"))
    env = {"XWPE_LIB": str(lib),
           "PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env) as w:
        w.key(F1, delay=0.5)
        assert _wait_for(w, lambda: UNPACK_SAYS in _screen(w), SAYS_S), \
            "the status row should name the unpack and its deadline:\n%s" \
            % _screen(w)
        pid = int(_read(str(tmp_path / "gunzip.pid")).strip())
        assert _wait_for(w, lambda: not _pid_alive(pid),
                         UNPACK_DEADLINE_S + SAYS_S), \
            "the unpack should be ended at its deadline"
        assert w.alive()


# A print command that waits at the gate until the row opens it: the editor
# waits for it while the row types.
GATED_PRINT = '''#!/bin/sh
echo $$ > "%(dir)s/print.pid"
@@GATE@@
'''
QUIT_KEY = "\033x"              # Alt-X: quits an editor whose text is unchanged
KEY_WATCH_S = 1.0               # the window that proves the key waits


def _gated_print_setup(tmp_path):
    """The user's print command as a program that waits at a gate; returns
    its gate and pid file."""
    gate = program_gate.ProgramGate(tmp_path)
    stub = tmp_path / "gatedprint"
    _write_executable(str(stub),
                      gate.fill_markers(GATED_PRINT % {"dir": str(tmp_path)}, "sh"))
    _options(tmp_path, "[General]\nPrintCmd : %s\n" % stub)
    return gate, tmp_path / "print.pid"


# @scenario SC-debug-113
def test_a_key_typed_while_a_short_command_runs_reaches_the_editor_after_it(tmp_path):
    """File > Print runs a command that stays at its gate.  While the editor
    waits for it, the user types Alt-X: the console's keyboard waits for the
    editor (we_fdloop.c, wpe_fd_wait_serving leaves it unread), so the key
    neither ends the editor during the wait nor is lost.  Once the command
    ends, the editor reads the key and quits.  This is the terminal's twin
    of what tests/x11/test_short_command_cancel.py pins on a display."""
    gate, pid_file = _gated_print_setup(tmp_path)
    with WpeSession(str(tmp_path), _seed(), filename=HOSTILE_FILE) as w:
        w.menu(ALT.FILE, "p", delay=0.8)
        w.key(PRINT_ANSWER, delay=0.6)
        assert _wait_for(w, lambda: _read(str(pid_file)), PRINTED_S), \
            "the print command never ran:\n%s" % _screen(w)
        pid = int(_read(str(pid_file)).strip())

        def the_key_still_waits():
            assert w.alive(), \
                "the editor read the key during the wait:\n%s" % _screen(w)

        w.key(QUIT_KEY, delay=0.2)
        watch_for(w, KEY_WATCH_S, the_key_still_waits)
        assert _pid_alive(pid), "the command ended by itself: the row proves nothing"
        gate.open(1)
        w.ended_within(ENDED_S, "the editor to read the key typed while it waited")
