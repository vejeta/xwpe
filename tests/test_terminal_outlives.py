"""The terminal of a program under Run or jdb where the system throws away what
a program wrote last (FreeBSD, when the leader of a terminal's session ends).

There a process of the editor's leads the session and ends after the editor
has read the terminal.  Linux keeps the text, so the rows ask for that leader
with XWPE_TEST_FAULT=terminal-outlives:1 and hold what the user must not
notice: exit codes, signals, Ctrl-C, Ctrl-Z, a child that lives on, a setsid
of the program's own, and nothing left running.
"""
import ctypes
import os
import signal
import subprocess
import sys

import pytest

import gui_owner
from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_F9 = "\033[20;5~"
CTRL_C = "\x03"
CTRL_Z = "\x1a"
DEBUG_RUN = "\x07r"
LED = {"XWPE_TEST_FAULT": "terminal-outlives:1"}
RUN_END_S = 40
JAVA_S = 90
GONE_S = 10
LATE_S = 2                  # how late the editor reads
RETURN_LINE = "Return-Code: %d"

HEAD = r"""#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static void facts(void)
{
 FILE *f = fopen("facts.new", "w");
 fprintf(f, "%d %d %d %d %d", (int)getpid(), (int)getppid(), (int)getpgrp(), (int)getsid(0), (int)tcgetpgrp(0));
 fclose(f);
 rename("facts.new", "facts");
}
int main(void)
{
"""
TAIL = "\n printf(\"last words\\n\");\n return 5;\n}\n"
WAITS = " facts();\n printf(\"READY\\n\");\n fflush(stdout);\n for (;;) pause();\n"


def _screen(w):
    return "\n".join(w.display(drain=0))


def _shown(w, text, timeout=RUN_END_S):
    return wait_until(w, lambda: text in _screen(w), timeout, what=text)


def _facts(tmp_path):
    """The program's number, its parent, group, session and the terminal's foreground group."""
    return [int(n) for n in (tmp_path / "facts").read_text().split()]


def _gone(w, pid):
    return wait_until(w, lambda: not gui_owner.process_running(pid), GONE_S, what="its end")


def _run(tmp_path, body, env=None):
    return WpeSession(str(tmp_path), HEAD + body + TAIL, filename="t.c", wait=1.5,
                      env_extra=LED if env is None else env)


def _session_is_led_as_it_can_be(session, program):
    """Another process leads the program's session, or the program does where no other can.

    The editor puts a process of its own at the head only where it can adopt
    the program from it (prctl or procctl); macOS has neither call and holds a
    program until its text is read, so there the program leads as ever."""
    libc = ctypes.CDLL(None)
    adopts = hasattr(libc, "prctl") or hasattr(libc, "procctl")
    print("the system adopts:", adopts, "session", session, "program", program)
    return (session == program) is not adopts


def test_the_program_is_the_editors_child_in_a_session_it_does_not_lead(tmp_path):
    """The program's group is in front as it was; only the session is another's, and that one ends."""
    with _run(tmp_path, " facts();") as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, RETURN_LINE % 5), _screen(w)
        assert "last words" in _screen(w), _screen(w)
        _pid, _parent, group, session, front = _facts(tmp_path)
        assert front == group
        assert _session_is_led_as_it_can_be(session, group)
        assert _gone(w, session), "the leader of the session was left running"


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="a system that may lose the text")
def test_where_the_system_keeps_the_text_the_program_leads_as_ever(tmp_path):
    with _run(tmp_path, " facts();", env={}) as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, RETURN_LINE % 5), _screen(w)
        _pid, _parent, group, session, _front = _facts(tmp_path)
        assert session == group


@pytest.mark.parametrize("sig", [signal.SIGKILL, signal.SIGABRT])
def test_a_killed_program_reports_its_signal(tmp_path, sig):
    with _run(tmp_path, " facts();\n printf(\"before\\n\");\n fflush(stdout);\n kill(getpid(), %d);" % sig) as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, RETURN_LINE % (128 + sig)), _screen(w)
        assert "before" in _screen(w), _screen(w)
        assert _gone(w, _facts(tmp_path)[3])


def test_ctrl_z_does_nothing_and_ctrl_c_ends_the_program_and_its_child(tmp_path):
    body = " FILE *f;\n pid_t later = fork();\n if (later == 0) for (;;) pause();\n" \
           " f = fopen(\"later\", \"w\");\n fprintf(f, \"%d\", (int)later);\n fclose(f);\n" + WAITS
    with _run(tmp_path, body) as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, "READY"), _screen(w)
        w.key(CTRL_Z, delay=0.5)
        pid, _parent, _group, session, _front = _facts(tmp_path)
        assert gui_owner.process_running(pid)
        w.key(CTRL_C, delay=0.1)
        assert _shown(w, RETURN_LINE % 130), _screen(w)
        assert _gone(w, int((tmp_path / "later").read_text())) and _gone(w, session)


def test_the_text_stays_when_a_child_lives_on_and_the_editor_reads_late(tmp_path):
    """The two ways FreeBSD lost it: the terminal still open in a child, and an editor that reads a second late.

    Where the system holds the program until its text is read (NetBSD, for five seconds) it has not ended by then."""
    body = " facts();\n if (fork() == 0) for (;;) pause();\n fclose(fopen(\"go\", \"r\"));"
    os.mkfifo(str(tmp_path / "go"))
    with _run(tmp_path, body) as w:
        w.key(CTRL_F9, delay=0.5)
        assert wait_until(w, lambda: (tmp_path / "facts").exists(), RUN_END_S, what="the program")
        program = _facts(tmp_path)[0]
        os.kill(w.proc.pid, signal.SIGSTOP)
        try:
            (tmp_path / "go").write_text("")
            late = gui_owner.Stopwatch()
            gui_owner.wait_for(lambda: not gui_owner.process_running(program) or late.took() > LATE_S,
                               "the program's end", GONE_S)
        finally:
            os.kill(w.proc.pid, signal.SIGCONT)
        assert _shown(w, RETURN_LINE % 5), _screen(w)
        assert "last words" in _screen(w), _screen(w)


def test_nothing_is_left_when_the_editor_ends(tmp_path):
    with _run(tmp_path, WAITS) as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, "READY"), _screen(w)
        pid, _parent, _group, session, _front = _facts(tmp_path)
    for left, who in ((pid, "the program"), (session, "the leader")):
        gui_owner.wait_for(lambda: not gui_owner.process_running(left), "the end of " + who, GONE_S)


# A library in front of the editor that breaks a led start at one place.  It
# counts the forks a process stands behind from the moment the editor adopts:
# the leader is at 1, the process that forks the program at 2, the program at 3.
BREAKS = r"""#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
static int adopting, depth;
static int breaks(const char *how) { const char *w = getenv("BREAKS"); return adopting && w && !strcmp(w, how); }
int prctl(int op, ...)
{
 unsigned long a[4];
 va_list more;
 int i;
 va_start(more, op);
 for (i = 0; i < 4; i++) a[i] = va_arg(more, unsigned long);
 va_end(more);
 if (op == PR_SET_CHILD_SUBREAPER) { adopting = (int)a[0]; depth = 0; }
 return (int)syscall(SYS_prctl, op, a[0], a[1], a[2], a[3]);
}
pid_t waitpid(pid_t pid, int *status, int flags)
{
 if (depth == 1 && breaks("leader-killed")) raise(SIGKILL);
 return (pid_t)syscall(SYS_wait4, pid, status, flags, 0);
}
pid_t fork(void)
{
 static pid_t (*system_fork)(void);
 pid_t pid;
 if (!system_fork) system_fork = (pid_t (*)(void))dlsym(RTLD_NEXT, "fork");
 if ((depth == 0 && breaks("no-leader")) || (depth == 1 && breaks("no-forker")) || (depth == 2 && breaks("no-program")))
 { errno = EAGAIN; return -1; }
 pid = system_fork();
 if (pid == 0 && adopting) depth++;
 if (pid == 0 && depth == 2 && breaks("forker-killed")) raise(SIGKILL);
 return pid;
}
"""


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="the library stands in for calls of Linux")
@pytest.mark.parametrize("how", ["no-leader", "no-forker", "no-program", "forker-killed", "leader-killed"])
def test_a_led_start_that_breaks_becomes_a_plain_one(tmp_path, how):
    """A system out of processes, or one of the start's killed: the program is started once, in the plain way,
    and the editor never waits for a word that cannot come."""
    require("cc", "fact:ld-preload")
    (tmp_path / "breaks.c").write_text(BREAKS)
    library = str(tmp_path / "breaks.so")
    subprocess.run(["cc", "-w", "-shared", "-fPIC", "-o", library, str(tmp_path / "breaks.c")], check=True,
                   timeout=RUN_END_S)
    body = " FILE *f = fopen(\"starts\", \"a\");\n fputc('x', f);\n fclose(f);\n facts();"
    with _run(tmp_path, body, env=dict(LED, LD_PRELOAD=library, BREAKS=how)) as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, RETURN_LINE % 5), _screen(w)
        assert "last words" in _screen(w), _screen(w)
        assert "without a controlling terminal" not in _screen(w), _screen(w)
        assert (tmp_path / "starts").read_text() == "x"
        _pid, _parent, group, session, front = _facts(tmp_path)
        assert session == group == front


def test_the_program_may_not_make_a_session_and_holds_nothing_of_the_editors(tmp_path):
    """As under a plain start: setsid is refused to the leader of a group, and only 0, 1 and 2 are open."""
    body = " int fd, open_ones = 0;\n for (fd = 3; fd < 256; fd++) open_ones += fcntl(fd, F_GETFD) >= 0;\n" \
           " if (getpgrp() == getpid()) printf(\"setsid %d\\n\", (int)setsid());\n else printf(\"setsid -1\\n\");\n" \
           " printf(\"open %d\\n\", open_ones);"
    with _run(tmp_path, body) as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, RETURN_LINE % 5), _screen(w)
        assert "setsid -1" in _screen(w) and "open 0" in _screen(w), _screen(w)


JAVA = """public class P {
  public static void main(String[] a) throws Exception {
    java.nio.file.Files.write(java.nio.file.Paths.get("facts.new"), ("" + ProcessHandle.current().pid()).getBytes());
    java.nio.file.Files.move(java.nio.file.Paths.get("facts.new"), java.nio.file.Paths.get("facts"));
    new java.io.FileInputStream("go").read();
    System.out.println("last words");
    Runtime.getRuntime().halt(5);
  }
}
"""


def test_a_program_under_jdb_has_such_a_terminal_too(tmp_path):
    require("jdb", "javac")
    os.mkfifo(str(tmp_path / "go"))
    with WpeSession(str(tmp_path), JAVA, filename="P.java", wait=2.0, env_extra=LED) as w:
        w.key(DEBUG_RUN, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, JAVA_S, what="the first stop"), _screen(w)
        w.key(DEBUG_RUN, delay=1.0)
        assert wait_until(w, lambda: (tmp_path / "facts").exists(), JAVA_S, what="the program"), _screen(w)
        pid = _facts(tmp_path)[0]
        try:
            session = os.getsid(pid)
        except PermissionError:          # OpenBSD names no session but the asker's own; its ps names the group
            session = int(gui_owner.run_tool(["ps", "-o", "pgid=", "-p", str(pid)], GONE_S).stdout)
        assert _session_is_led_as_it_can_be(session, pid)
        (tmp_path / "go").write_text("")
        assert _shown(w, "exited with code 5", JAVA_S), _screen(w)
        assert "last words" in _screen(w), _screen(w)
        assert _gone(w, session), "the leader of the session was left running"
