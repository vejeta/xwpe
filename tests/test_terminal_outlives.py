"""The terminal of a program under Run or jdb where the system throws away what
a program wrote last (FreeBSD, when the leader of a terminal's session ends).

There a process of the editor's leads the session and ends after the editor
has read the terminal.  Linux keeps the text, so the rows ask for that leader
with XWPE_TEST_FAULT=terminal-outlives:1 and hold what the user must not
notice: exit codes, signals, Ctrl-C, Ctrl-Z, a child that lives on, a setsid
of the program's own, and nothing left running.
"""
import os
import signal
import sys

import pytest

import gui_owner
from host_tools import require
from wpe_driver import WpeSession, wait_until, watch_for

CTRL_F9 = "\033[20;5~"
CTRL_C = "\x03"
CTRL_Z = "\x1a"
DEBUG_RUN = "\x07r"
LED = {"XWPE_TEST_FAULT": "terminal-outlives:1"}
RUN_END_S = 40
JAVA_S = 90
GONE_S = 10
STOPPED_S = 2.5                   # past the second FreeBSD holds a leader's end
RETURN_LINE = "Return-Code: %d"

HEAD = r"""#include <errno.h>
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


def test_the_program_is_the_editors_child_in_a_session_it_does_not_lead(tmp_path):
    """The program's group is in front as it was; only the session is another's, and that one ends."""
    with _run(tmp_path, " facts();") as w:
        w.key(CTRL_F9, delay=0.5)
        assert _shown(w, RETURN_LINE % 5), _screen(w)
        assert "last words" in _screen(w), _screen(w)
        _pid, _parent, group, session, front = _facts(tmp_path)
        assert front == group
        assert session != group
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
    body = " if (fork() == 0) { FILE *f = fopen(\"later\", \"w\"); fprintf(f, \"%d\", (int)getpid()); fclose(f);" \
           " for (;;) pause(); }\n while (access(\"later\", F_OK) != 0) usleep(10000);\n" + WAITS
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
    """The two ways FreeBSD lost it: the terminal still open in a child, and an editor that reads a second late."""
    body = " facts();\n if (fork() == 0) { signal(SIGHUP, SIG_IGN); sleep(6); _exit(0); }\n" \
           " while (access(\"go\", F_OK) != 0) usleep(10000);"
    with _run(tmp_path, body) as w:
        w.key(CTRL_F9, delay=0.5)
        assert wait_until(w, lambda: (tmp_path / "facts").exists(), RUN_END_S, what="the program")
        os.kill(w.proc.pid, signal.SIGSTOP)
        try:
            (tmp_path / "go").write_text("")
            watch_for(w, STOPPED_S, lambda: False)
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


JAVA = """public class P {
  public static void main(String[] a) throws Exception {
    java.nio.file.Files.write(java.nio.file.Paths.get("facts.new"), ("" + ProcessHandle.current().pid()).getBytes());
    java.nio.file.Files.move(java.nio.file.Paths.get("facts.new"), java.nio.file.Paths.get("facts"));
    while (!new java.io.File("go").exists()) Thread.sleep(20);
    System.out.println("last words");
    Runtime.getRuntime().halt(5);
  }
}
"""


def test_a_program_under_jdb_has_such_a_terminal_too(tmp_path):
    require("jdb", "javac")
    with WpeSession(str(tmp_path), JAVA, filename="P.java", wait=2.0, env_extra=LED) as w:
        w.key(DEBUG_RUN, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, JAVA_S, what="the first stop"), _screen(w)
        w.key(DEBUG_RUN, delay=1.0)
        assert wait_until(w, lambda: (tmp_path / "facts").exists(), JAVA_S, what="the program"), _screen(w)
        pid = _facts(tmp_path)[0]
        session = os.getsid(pid)
        assert session != pid
        (tmp_path / "go").write_text("")
        assert _shown(w, "exited with code 5", JAVA_S), _screen(w)
        assert "last words" in _screen(w), _screen(w)
        assert _gone(w, session), "the leader of the session was left running"
