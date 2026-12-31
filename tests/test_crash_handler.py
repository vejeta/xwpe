"""A crash ends the editor, whatever state the crash left it in.

A crash the C library reports from inside malloc or free holds the heap's
lock: a handler that then allocates waits for it for ever, and the user has a
frozen window.  The same is true of a handler that faults itself, that has no
stack left to run on, or that meets a call that never returns.  Each row types
text that is not saved, sets one of those off (XWPE_TEST_CRASH, at the first
'~'), and asks that the editor is gone within seconds, by the signal of the
crash, with the terminal given back, the crash file written, and the file on
disk as it was: a crash saves nothing.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_crash_handler.py
"""
import contextlib
import errno
import os
import signal
import sys
import termios

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import terminfo  # noqa: E402
from crash_rows import CRASHES, CRASH_KEY, CRASH_LINES, END_S, SEED, TYPED, assert_crash_left  # noqa: E402
from host_tools import needs, skip_where_the_crash_cannot_be_made  # noqa: E402
from test_terminal_owner import release_string  # noqa: E402
from wpe_driver import WPE_BIN, WpeSession  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))

# @scenario SC-platform-crash-end-01
KIND_STOPPED = "thread"      # a plain fault, the one the stopped terminal's row uses


@needs("infocmp", "tic")
@pytest.mark.parametrize("kind", sorted(CRASHES))
def test_a_crash_ends_the_editor_and_gives_the_terminal_back(tmp_path, kind):
    skip_where_the_crash_cannot_be_made(kind, WPE_BIN)
    state = str(tmp_path / "state")
    database = terminfo.private_database(tmp_path)
    env = dict(terminfo.environment(database), XDG_STATE_HOME=state, XWPE_TEST_CRASH=kind)
    sig = CRASHES[kind][0]
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c",
                    expect_crash=sig) as w:
        pid = w.proc.pid
        w.key(TYPED, delay=0.5)
        w.key(CRASH_KEY, delay=0)
        code = w.ended_within(END_S, "the editor to crash")
        raw = bytes(w.raw)
    assert code == -sig, code
    released, _, after = raw.partition(release_string(database))
    assert released != raw, "the terminal was not given back:\n%r" % raw[-200:]
    crash = os.path.join(state, "xwpe", "crash-%d.txt" % pid)
    assert after.decode().replace("\r\n", "\n") in [line % crash for line in CRASH_LINES], after
    assert_crash_left(tmp_path, state, pid, kind, str(tmp_path / "t.c"))


# The line settings a shell needs back: it reads lines and echoes them.
LINE_SETTINGS = termios.ICANON | termios.ECHO
# What a BSD answers on an open of a terminal whose session's leader has ended.
REVOKED_ERRNOS = (errno.ENOTTY, errno.EBADF)


def _line_settings(w):
    """The line settings of the editor's terminal, running or ended.

    Read through the master end: a BSD revokes every open of the other end
    when the process that leads its session ends, and the editor leads it."""
    return termios.tcgetattr(w.master_fd)[3]


@contextlib.contextmanager
def _stopped_terminal(w):
    """The editor's terminal with its output stopped, as Ctrl-S leaves it."""
    line = os.dup(w.slave_fd)
    try:
        termios.tcflow(line, termios.TCOOFF)
        yield
    finally:
        _let_output_go(w, line)
        os.close(line)


def _let_output_go(w, line):
    """Start the output again, where the ended editor left a terminal to start."""
    try:
        termios.tcflow(line, termios.TCOON)
    except termios.error as why:
        if w.proc.poll() is None or why.args[0] not in REVOKED_ERRNOS:
            raise


# @scenario SC-platform-crash-end-04
def test_a_crash_on_a_stopped_terminal_still_gives_the_line_settings_back(tmp_path):
    """The terminal's output is stopped (Ctrl-S, a stalled connection): the
    write that gives the screen back never returns, and the editor still ends,
    with the line settings the shell had."""
    state = str(tmp_path / "state")
    env = {"XDG_STATE_HOME": state, "XWPE_TEST_CRASH": KIND_STOPPED}
    sig = CRASHES[KIND_STOPPED][0]
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c",
                    expect_crash=sig) as w:
        pid = w.proc.pid
        w.key(TYPED, delay=0.5)
        assert not _line_settings(w) & LINE_SETTINGS, "the editor is not raw"
        with _stopped_terminal(w):
            w.key(CRASH_KEY, delay=0)
            code = w.ended_within(END_S, "the editor to crash")
            after = _line_settings(w)
    assert code == -sig, code
    assert after & LINE_SETTINGS == LINE_SETTINGS, "the line settings stayed raw"
    assert_crash_left(tmp_path, state, pid, KIND_STOPPED, str(tmp_path / "t.c"))


# @scenario SC-editor-end-175
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP], ids=["term", "hangup"])
def test_an_end_on_a_stopped_terminal_keeps_the_text_and_ends(tmp_path, sig):
    """Ctrl-S, then a logout: the copy is written, the line settings come back and the editor ends."""
    env = {"XDG_STATE_HOME": str(tmp_path / "state")}
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as w:
        w.key(TYPED, delay=0.5)
        with _stopped_terminal(w):
            os.kill(w.proc.pid, sig)
            code = w.ended_within(END_S, "the editor to end")
            after = _line_settings(w)
    assert code == -sig, code
    assert after & LINE_SETTINGS == LINE_SETTINGS, "the line settings stayed raw"
    assert (tmp_path / "t.c.ESV").read_text().startswith(TYPED)


BUILD_S = 60
# dlsym() is in the C library of the BSDs, and OpenBSD and NetBSD have no libdl.
DL_LIBS = ("-ldl",) if sys.platform.startswith("linux") else ()


@pytest.fixture(scope="module")
def held_output(tmp_path_factory):
    """A library that gives the editor the stopped terminal of macOS."""
    lib = str(tmp_path_factory.mktemp("shim") / "held_output_shim.so")
    built = gui_owner.run_tool(["cc", "-D_GNU_SOURCE", "-shared", "-fPIC", "-I", HERE, "-o", lib,
                                os.path.join(HERE, "held_output_shim.c"), *DL_LIBS], BUILD_S)
    assert built.returncode == 0, "the shim did not build:\n" + str(built.stderr)
    return lib


# @scenario SC-platform-crash-end-09
@needs("fact:ld-preload")        # measured by building one, so it answers for the compiler too
@pytest.mark.skipif(gui_owner.is_sanitizer_build(WPE_BIN), reason="a sanitizer wants to be the first library")
@pytest.mark.parametrize("sig", [CRASHES[KIND_STOPPED][0], signal.SIGTERM, signal.SIGHUP],
                         ids=["crash", "term", "hangup"])
def test_output_a_stopped_terminal_keeps_does_not_hold_the_end(tmp_path, held_output, sig):
    """macOS takes the bytes written to a stopped terminal into a queue, and the end of the editor
    that leads the session waits for it: the editor lets go of them after its bound."""
    state = str(tmp_path / "state")
    crashes = sig == CRASHES[KIND_STOPPED][0]
    env = {"XDG_STATE_HOME": state, "LD_PRELOAD": held_output}
    if crashes:
        env["XWPE_TEST_CRASH"] = KIND_STOPPED
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c",
                    expect_crash=sig) as w:
        pid = w.proc.pid
        w.key(TYPED, delay=0.5)
        with _stopped_terminal(w):
            if crashes:
                w.key(CRASH_KEY, delay=0)
            else:
                os.kill(pid, sig)
            code = w.ended_within(END_S)
            after = _line_settings(w)
    assert code == -sig, code
    assert after & LINE_SETTINGS == LINE_SETTINGS, "the line settings stayed raw"
    if crashes:
        assert_crash_left(tmp_path, state, pid, KIND_STOPPED, str(tmp_path / "t.c"))
    else:
        assert (tmp_path / "t.c.ESV").read_text().startswith(TYPED)


# Long enough for the C library to have met the damaged heap and to be writing
# its word about it to the terminal, which takes nothing.
HEAP_MET_S = 0.5


# @scenario SC-editor-end-176
def test_a_signal_ends_an_editor_stuck_in_a_word_to_a_stopped_terminal(tmp_path):
    """The heap is found damaged while the terminal is stopped: the C library's message never gets
    out, so no crash handler runs, and SIGTERM still ends the editor with the line settings back."""
    skip_where_the_crash_cannot_be_made("heap", WPE_BIN)
    env = {"XDG_STATE_HOME": str(tmp_path / "state"), "XWPE_TEST_CRASH": "heap"}
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c",
                    expect_crash=signal.SIGTERM) as w:
        with _stopped_terminal(w):
            w.key(CRASH_KEY, delay=0)
            w._read_for(HEAP_MET_S, 0)
            assert w.proc.poll() is None, "the message got out: the row shows nothing"
            os.kill(w.proc.pid, signal.SIGTERM)
            code = w.ended_within(END_S, "the editor to end")
            after = _line_settings(w)
    assert code == -signal.SIGTERM, code
    assert after & LINE_SETTINGS == LINE_SETTINGS, "the line settings stayed raw"
