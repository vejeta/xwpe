"""A terminal that draws a joined emoji sequence as one picture (private mode 2027: foot, Ghostty, WezTerm, Contour) is
told not to while the editor has it: the editor counts the cells of the parts, so the cursor stands where he types.

The stand-in terminal here answers the editor's question as each kind of terminal does, and the rows read the bytes the
editor writes to it.  The mode is given back wherever the keyboard's modes are.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_joined_emoji.py
"""
import os
import re
import signal
import stat
import sys

import pytest

import wpe_driver
from wpe_driver import WpeSession, ALT, wait_until
from test_file_shell import SHELL_MARK, SHELL_ENTRY, write_marker_shell
from test_terminal_owner import (ALT_SCREEN_OFF, ALT_SCREEN_ON, KEYS_ON, SLEEP_MARK, assert_nothing_reset_after,
                                 end_the_editor, shell_has_the_terminal, write_sleeping_shell)

ASK = b"\x1b[?2027$p"
JOIN, APART = b"\x1b[?2027h", b"\x1b[?2027l"
JOINS_NOW, APART_NOW, ALWAYS_JOINS, UNKNOWN_MODE = 1, 2, 3, 0
WORD = "FAMILYROW"
SEED = WORD + "\n"
WAIT_S = 8
ALT_X = "\x1bx"
STOPPED = b"JOBSTOPPED"


def answer(state):
    """What a terminal in @state says to the question."""
    return b"\x1b[?2027;%d$y" % state


class Terminal(WpeSession):
    """A session on a terminal that answers the question with @says (bytes), or not at all with None."""

    def __init__(self, workdir, says, **kw):
        self.says = says
        super().__init__(workdir, SEED, **kw)

    def _take_output(self, data):
        super()._take_output(data)
        if self.says is not None and ASK in self.raw:
            said, self.says = self.says, None
            os.write(self.input_fd, said)

    def wrote(self, what, after=0):
        """Wait until the editor wrote @what behind the byte @after; return where it begins."""
        assert wait_until(self, lambda: bytes(self.raw).find(what, after) >= 0, WAIT_S, what="%r from the editor" % what), \
            "the editor did not write %r:\n%r" % (what, bytes(self.raw)[after:][-400:])
        return bytes(self.raw).find(what, after)


# @scenario SC-term-joined-01
def test_a_terminal_that_joins_is_told_not_to_and_painted_again(tmp_path):
    """What was drawn before the answer came was drawn joined, so the whole screen is written once more."""
    with Terminal(str(tmp_path), answer(JOINS_NOW)) as w:
        told = w.wrote(APART)
        w.wrote(WORD.encode(), told)
        raw = bytes(w.raw)
    assert raw.count(ASK) == 1, "it was asked %d times" % raw.count(ASK)
    assert raw.find(ASK) > raw.find(ALT_SCREEN_ON) >= 0, "it was asked before the editor's screen"
    assert JOIN not in raw, "the mode was given back while the editor has the terminal"


# @scenario SC-term-joined-02
@pytest.mark.parametrize("says", [answer(APART_NOW), answer(ALWAYS_JOINS), answer(UNKNOWN_MODE), None],
                         ids=["apart", "always", "unknown", "silent"])
def test_any_other_terminal_is_left_as_it_is(tmp_path, says):
    """Nothing to switch, or nothing that can be: no mode is written, at the start or at the end, and no key is lost."""
    with Terminal(str(tmp_path), says) as w:
        w.key("a", delay=0.3)
        assert w.saved_text() == "a" + SEED
        raw = bytes(w.raw)
        raw += end_the_editor(w, lambda s: s.key(ALT_X, delay=0.3))[0]
    assert ASK in raw, "the terminal was not asked"
    assert JOIN not in raw and APART not in raw, "a mode was written that is not the editor's"


# @scenario SC-term-joined-03
@pytest.mark.parametrize("parts", [(b"\x1b[?20", b"27;1$y"), (b"\x1b[?2027;1", b"$y"), (b"\x1b[?2027;1$", b"y")])
def test_an_answer_that_comes_late_and_in_two_is_not_typed(tmp_path, parts):
    """He types already when the first half comes; the text holds his letters only, and the answer counts."""
    with Terminal(str(tmp_path), None) as w:
        w.key("a", delay=0.3)
        for part in parts:
            os.write(w.input_fd, part)
            w._drain(0.6)
        w.wrote(APART)
        w.key("b", delay=0.3)
        assert w.saved_text() == "ab" + SEED


# @scenario SC-term-joined-04
@pytest.mark.parametrize("how", ["quit", "sigterm", "crash"])
def test_the_shell_gets_the_mode_back_at_the_end(tmp_path, how):
    """Given back once, on the editor's own screen, and not taken again."""
    ends = {"quit": lambda s: s.key(ALT_X, delay=0.3),
            "sigterm": lambda s: os.kill(s.proc.pid, signal.SIGTERM),
            "crash": lambda s: os.kill(s.proc.pid, signal.SIGSEGV)}
    kw = {"expect_crash": signal.SIGSEGV} if how == "crash" else {}
    with Terminal(str(tmp_path), answer(JOINS_NOW), **kw) as w:
        w.wrote(APART)
        raw, _ = end_the_editor(w, ends[how])
    assert raw.count(JOIN) == 1, "given back %d times:\n%r" % (raw.count(JOIN), raw[-300:])
    assert APART not in raw, "taken again at the end:\n%r" % raw[-300:]
    assert raw.find(JOIN) < raw.rfind(ALT_SCREEN_OFF), "given back on the shell's screen:\n%r" % raw[-300:]


# @scenario SC-term-joined-05
def test_a_program_gets_the_mode_back_and_the_editor_takes_it_before_it_paints(tmp_path):
    """File > Shell: the shell sees his terminal; the text painted after it is painted with the mode off."""
    workdir = str(tmp_path)
    shell = write_marker_shell(workdir)
    with Terminal(workdir, answer(JOINS_NOW), env_extra={"SHELL": shell}) as w:
        w.wrote(APART)
        del w.raw[:]
        w.menu(ALT.FILE, SHELL_ENTRY, delay=1.0)
        w.wrote(KEYS_ON)
        raw = bytes(w.raw)
    ran = raw.find(SHELL_MARK)
    assert 0 <= raw.find(JOIN) < ran, "the shell did not get the mode back:\n%r" % raw[:400]
    taken = raw.find(APART)
    assert ran < taken < raw.rfind(WORD.encode()), "the text was painted before the mode was off again:\n%r" % raw[ran:][:400]


JOB = '''#!%s
"""A shell with one job: the editor in a group of its own, stopped once and continued."""
import os, signal, sys
signal.signal(signal.SIGTTOU, signal.SIG_IGN)
job = os.fork()
if job == 0:
    os.setpgid(0, 0)
    os.tcsetpgrp(0, os.getpid())
    signal.signal(signal.SIGTTOU, signal.SIG_DFL)
    os.execv(%r, ["wpe"] + sys.argv[1:])
with open(%r, "w") as out:
    out.write(str(job))
while True:
    _, state = os.waitpid(job, os.WUNTRACED)
    if not os.WIFSTOPPED(state):
        os._exit(0)
    os.tcsetpgrp(0, os.getpid())
    os.write(1, b"JOBSTOPPED")
    os.tcsetpgrp(0, job)
    os.kill(job, signal.SIGCONT)
'''


@pytest.fixture
def stop_the_job(tmp_path, monkeypatch):
    """Start the editor as a job of a shell; calling the fixture stops it, and the shell brings it back at once."""
    pid_file = str(tmp_path / "job.pid")
    job = tmp_path / "job" / "wpe"
    job.parent.mkdir()
    job.write_text(JOB % (sys.executable, os.path.abspath(wpe_driver.WPE_BIN), pid_file))
    job.chmod(job.stat().st_mode | stat.S_IXUSR)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(job))

    def stop():
        with open(pid_file) as fh:
            os.kill(int(fh.read()), signal.SIGTSTP)
    return stop


# @scenario SC-term-joined-06
def test_a_stop_gives_the_mode_back_and_the_repaint_after_it_has_it_off(tmp_path, stop_the_job):
    """Ctrl-Z in a shell with jobs: curses paints the screen as soon as the editor goes on, so the mode is off by then."""
    with Terminal(str(tmp_path), answer(JOINS_NOW)) as w:
        w.wrote(APART)
        w._drain(0.5)
        del w.raw[:]
        stop_the_job()
        stopped = w.wrote(STOPPED)
        w.wrote(KEYS_ON, stopped)
        raw = bytes(w.raw)
        w.key("a", delay=0.3)
        assert w.saved_text() == "a" + SEED
    assert 0 <= raw.find(JOIN) < stopped, "the shell did not get the mode back:\n%r" % raw
    painted = raw.find(WORD.encode(), stopped)
    assert painted > 0, "the screen was not painted again:\n%r" % raw[stopped:]
    assert stopped < raw.find(APART, stopped) < painted, "painted before the mode was off:\n%r" % raw[stopped:][:300]


# @scenario SC-term-joined-07
def test_a_stop_while_a_program_has_the_terminal_writes_nothing(tmp_path, stop_the_job):
    """Ctrl-Z reaches the editor too when it waits for a program: it stops, twice too, and paints nothing over the
    program when both go on."""
    shell = write_sleeping_shell(str(tmp_path))
    with Terminal(str(tmp_path), answer(JOINS_NOW), env_extra={"SHELL": shell}) as w:
        w.wrote(APART)
        mark = shell_has_the_terminal(w)
        after = mark
        for _ in range(2):
            stop_the_job()
            after = w.wrote(STOPPED, after) + len(STOPPED)
            w._drain(1.0)
        raw = bytes(w.raw)
        assert w.alive(), "the editor died on SIGTSTP"
    assert SLEEP_MARK in raw[:mark], "the shell did not run"
    assert_nothing_reset_after(raw, mark, "SIGTSTP in a shell")
    assert not re.search(rb"\x1b\[\?\d+h|\x1b\[>", raw[mark:]), "a mode went on under the program:\n%r" % raw[mark:]
