"""The crash rule of the test owner, for a terminal row and for what a row left.

A `wpe` that ends by a signal (SIGSEGV, SIGABRT, SIGBUS) at the end of a
terminal row used to pass unless the row looked for itself.  The owner now
judges how every process it ends came to its end: a terminal row fails when
its editor died of a crash signal, unless the row declared the crash with
expect_crash; and a process no row ended, which the owner ends when the
session does, is judged too and named, so a crash is never lost for want of a
row to hand it to.

The rows run a stand-in for the editor (a python script named like it) through
WpeSession, the way every terminal row starts the editor, and through
Terminal.start on an owner of their own for the leftover case.  No stand-in
leaves a core file: each sets its own limit to nothing, or is started by the
owner with the limit of a declared crash.
"""
import os
import pty
import signal
import stat
import sys

import pytest

import gui_owner
import wpe_driver

# What a stand-in does first, so that dying of a signal leaves no core file.
NO_CORE = ("import resource\n"
           "resource.setrlimit(resource.RLIMIT_CORE, (0, 0))\n")
# How a stand-in dies of SIGSEGV.  A Linux with a crash collector
# (systemd-coredump) hands it a crash with a core limit of 0 too, and the
# dying process waits until it is read: seconds on a machine with many
# crashes, in which the row finds the stand-in still running.  A process that
# is not dumpable is never handed over.  Set only here, at the last moment:
# the owner reads the /proc entries of a running process.
CRASH = """import ctypes, os, signal, sys
PR_SET_DUMPABLE = 4
def crash(*_):
    if sys.platform.startswith("linux"):
        ctypes.CDLL(None).prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)
    os.kill(os.getpid(), signal.SIGSEGV)
"""
# A stand-in editor for WpeSession: it ends of SIGSEGV when the owner asks it
# to end (the crash is at the end of the row) or at once when it is given
# --now (the crash is before the row ends it), and ends quietly with
# --clean.
EDITOR_STAND_IN = ("#!%s\n" % sys.executable + NO_CORE + CRASH + """
if "--now" in sys.argv:
    crash()
if "--clean" in sys.argv:
    signal.signal(signal.SIGTERM, lambda *_: os._exit(0))
else:
    signal.signal(signal.SIGTERM, crash)
while True:
    signal.pause()
""")
SEGV_AT_ONCE = CRASH + "crash()\n"
STANDIN_STARTS_S = 10.0
SETTLE_S = 0.2


@pytest.fixture
def stand_in_editor(tmp_path, monkeypatch):
    """The path of a stand-in editor, made the editor the driver starts."""
    path = tmp_path / "wpe"
    path.write_text(EDITOR_STAND_IN)
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(path))
    return str(path)


def _end_the_row(before):
    """Give the row's last word as the owner does when a row ends; return the
    error it raised, or None."""
    try:
        gui_owner.current().end_since(before)
    except AssertionError as error:
        return error
    return None


def _run_session(tmp_path, args=(), expect_crash=None):
    """Start the stand-in through WpeSession, end it as a `with` block does,
    and return the row's error or None."""
    before = gui_owner.current().ledger.pids()
    work = tmp_path / "work"
    work.mkdir()
    with wpe_driver.WpeSession(str(work), "x\n", wait=SETTLE_S, args=args,
                               expect_crash=expect_crash):
        pass
    return _end_the_row(before)


# @scenario SC-harness-owner-93
def test_a_wpe_that_dies_of_sigsegv_at_the_end_of_a_row_fails_the_row(
        tmp_path, stand_in_editor):
    """Red when the terminal kind has no crash rule: the editor is ended by
    the owner, dies of SIGSEGV on the way, and the row passes."""
    error = _run_session(tmp_path)
    assert isinstance(error, gui_owner.UnexpectedExit), error
    assert "SIGSEGV" in str(error), error


# @scenario SC-harness-owner-93
def test_a_wpe_that_dies_of_sigsegv_before_the_end_fails_the_row(
        tmp_path, stand_in_editor):
    error = _run_session(tmp_path, args=("--now",))
    assert isinstance(error, gui_owner.UnexpectedExit), error
    assert "SIGSEGV" in str(error), error


# @scenario SC-harness-owner-93
def test_a_declared_crash_through_the_driver_passes(tmp_path, stand_in_editor):
    error = _run_session(tmp_path, args=("--now",),
                         expect_crash=signal.SIGSEGV)
    assert error is None, error


# @scenario SC-harness-owner-93
def test_a_wpe_that_ends_cleanly_passes(tmp_path, stand_in_editor):
    error = _run_session(tmp_path, args=("--clean",))
    assert error is None, error


@pytest.fixture
def own_owner(tmp_path):
    """An owner of the row's own, begun as the session's is; the row ends it."""
    own = gui_owner.Owner(str(tmp_path / "out"))
    own.begin()
    yield own
    own.finish()


def _leave_standin(own, tmp_path, name, code, expect_crash=None):
    """Start a stand-in through Terminal.start and let it end by itself;
    the row never ends it, as a driver that was forgotten."""
    log_dir = str(tmp_path / name)
    os.makedirs(log_dir)
    master, slave = pty.openpty()
    owned = gui_owner.Terminal.start(
        own, sys.executable, ["-E", "-s", "-c", code], log_dir, log_dir,
        master, slave, label=name, expect_crash=expect_crash)
    os.close(slave)
    gui_owner.wait_for(lambda: not owned.running(),
                       "the stand-in to end by itself", STANDIN_STARTS_S)
    return master


# @scenario SC-harness-owner-94
def test_a_leftover_that_crashed_is_named_when_the_owner_finishes(
        own_owner, tmp_path):
    """Red when the owner only ends what a row left: the crash of "t-left"
    is dropped and the session ends green."""
    master = _leave_standin(own_owner, tmp_path, "t-left", NO_CORE + SEGV_AT_ONCE)
    with pytest.raises(gui_owner.UnexpectedExit) as raised:
        own_owner.finish()
    os.close(master)
    assert "t-left" in str(raised.value), raised.value
    assert "SIGSEGV" in str(raised.value), raised.value


# @scenario SC-harness-owner-94
def test_a_leftover_that_ended_cleanly_is_not_judged(own_owner, tmp_path):
    master = _leave_standin(own_owner, tmp_path, "t-clean", "raise SystemExit(0)\n")
    assert own_owner.finish() == []
    os.close(master)


# @scenario SC-harness-owner-94
def test_a_leftover_with_a_declared_crash_passes(own_owner, tmp_path):
    master = _leave_standin(own_owner, tmp_path, "t-declared", SEGV_AT_ONCE,
                            expect_crash=signal.SIGSEGV)
    assert own_owner.finish() == []
    os.close(master)
