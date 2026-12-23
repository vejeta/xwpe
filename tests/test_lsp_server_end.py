"""A language server that is killed is told to the user once, with how it ended.

The stand-in `clangd` of tests/test_lsp_on_the_loop.py is killed from outside
(SIGKILL).  The editor reads, once, in Messages and the status row, that the
server stopped and how ("Language server stopped (killed by signal 9). Alt-Q
restarts it."), whatever the editor was doing: nothing, waiting for the
server's first answer, waiting for a request, or holding a box that nobody may
paint over.  The line waits for the box to close.  The waiting line is gone
and Alt-Q starts a fresh server.  The terminal rows; the graphical twins are
tests/x11/test_lsp_server_end.py and tests/wayland/test_lsp_server_end.py.
"""
import os
import signal

import pytest

from wpe_driver import WpeSession
from test_lsp_on_the_loop import (ALT_Q, ESC, SAID_S, SEED, STARTED_S, WAITING_FOR,
                                  STUB_RELEASE, _ask, _end_the_stub, _release_the_stub,
                                  _screen, _server_env, _started, _stub_log,
                                  _stub_pid, _wait_for)

KILLED = "Language server stopped (killed by signal 9)"
CTRL_W = "\x17"
SAVE_ASK = "NOT saved"        # the close question of a window with edits
HOVER = "textDocument/hover"
SETTLE_S = 1.5                # the end has been noticed by then, box or not


def _kill_the_stub(tmp_path):
    """SIGKILL the stand-in, as something outside the editor would."""
    pid = _stub_pid(tmp_path)
    assert pid > 0, "the stand-in has not written its PID"
    os.kill(pid, signal.SIGKILL)


@pytest.fixture
def stub_cleanup(tmp_path):
    yield
    _release_the_stub(tmp_path)
    _end_the_stub(tmp_path)


# @scenario SC-debug-90
def test_a_server_killed_while_idle_is_told_once_with_how(tmp_path, stub_cleanup):
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                    env_extra=_server_env(tmp_path, [])) as w:
        assert _started(w, tmp_path), _screen(w)
        _kill_the_stub(tmp_path)
        assert _wait_for(w, lambda: KILLED in _screen(w), SAID_S), \
            "the editor did not say the server was killed:\n%s" % _screen(w)
        assert w.alive(), "the editor ended"
        assert _screen(w).count(KILLED) == 1, "said more than once:\n%s" % _screen(w)


# @scenario SC-debug-90
def test_a_server_killed_with_a_request_out_ends_the_waiting_line(tmp_path, stub_cleanup):
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                    env_extra=_server_env(tmp_path, [HOVER])) as w:
        assert _started(w, tmp_path), _screen(w)
        assert _ask(w, tmp_path, "h", HOVER), _screen(w)
        assert _wait_for(w, lambda: (WAITING_FOR % HOVER) in _screen(w), SAID_S), _screen(w)
        _kill_the_stub(tmp_path)
        assert _wait_for(w, lambda: KILLED in _screen(w), SAID_S), \
            "the editor did not say the server was killed:\n%s" % _screen(w)
        assert (WAITING_FOR % HOVER) not in _screen(w), \
            "the waiting line is still there:\n%s" % _screen(w)


# @scenario SC-debug-90
def test_a_server_killed_before_its_first_answer_is_told(tmp_path, stub_cleanup):
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                    env_extra=_server_env(tmp_path, ["initialize"])) as w:
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=0.1)
        assert _wait_for(w, lambda: "REQ initialize" in _stub_log(tmp_path), STARTED_S), \
            _screen(w)
        _kill_the_stub(tmp_path)
        assert _wait_for(w, lambda: "Language server" in _screen(w) and
                         ("stopped" in _screen(w) or "ended" in _screen(w) or
                          "could not" in _screen(w).lower()), SAID_S), \
            "nothing was said about the server that was killed:\n%s" % _screen(w)
        assert w.alive(), "the editor ended"


# @scenario SC-debug-90
def test_a_server_killed_under_a_box_is_told_after_the_box(tmp_path, stub_cleanup):
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                    env_extra=_server_env(tmp_path, [])) as w:
        assert _started(w, tmp_path), _screen(w)
        w.key("X", delay=0.3)                     # an edit, so closing asks
        w.key(CTRL_W, delay=0.5)
        assert _wait_for(w, lambda: SAVE_ASK in _screen(w), SAID_S), _screen(w)
        _kill_the_stub(tmp_path)
        w._drain(SETTLE_S)                        # time for the end to be noticed
        assert SAVE_ASK in _screen(w), "the box was painted over or went away"
        assert KILLED not in _screen(w), \
            "the line was painted while a box was up:\n%s" % _screen(w)
        w.key(ESC, delay=0.6)
        assert _wait_for(w, lambda: KILLED in _screen(w), SAID_S), \
            "the line did not come when the box closed:\n%s" % _screen(w)


# @scenario SC-debug-90
def test_a_restarted_server_that_is_killed_again_is_told_again(tmp_path, stub_cleanup):
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                    env_extra=_server_env(tmp_path, [])) as w:
        assert _started(w, tmp_path), _screen(w)
        _kill_the_stub(tmp_path)
        assert _wait_for(w, lambda: KILLED in _screen(w), SAID_S), _screen(w)
        first = _stub_pid(tmp_path)
        os.unlink(str(tmp_path / STUB_RELEASE))      # the stand-in makes its pipe afresh
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=0.1)
        assert _wait_for(w, lambda: _stub_pid(tmp_path) != first and
                         _stub_log(tmp_path).count("NOTE textDocument/didOpen") >= 2,
                         STARTED_S), \
            "Alt-Q E should start a fresh server:\n" + _screen(w)
        _kill_the_stub(tmp_path)
        assert _wait_for(w, lambda: KILLED in _screen(w), SAID_S), \
            "the second kill was not told:\n%s" % _screen(w)
