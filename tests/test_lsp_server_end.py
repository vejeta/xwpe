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


STUB_REQ = '    note("REQ %s" % method)\n'
CHATTY_AFTER_CLOSING_INPUT = (
    '    if method == "textDocument/hover":\n'
    '        import time\n'
    '        os.close(0)\n'
    '        for _ in range(200):\n'
    '            time.sleep(0.1)\n'
    '            send({"jsonrpc": "2.0", "method": "window/logMessage",\n'
    '                  "params": {"type": 4, "message": "still here"}})\n'
    '        os._exit(0)\n')


# @scenario SC-debug-90
def test_a_server_that_stops_reading_but_keeps_writing_does_not_crash_the_editor(
        tmp_path, stub_cleanup):
    """The stand-in closes its input at a hover and goes on writing: the
    editor tells that the server stopped and stays up, whatever the user
    types and asks next."""
    env = _server_env(tmp_path, [])
    stub = tmp_path / "bin" / "clangd"
    text = stub.read_text()
    assert STUB_REQ in text
    stub.write_text(text.replace(STUB_REQ, STUB_REQ + CHATTY_AFTER_CLOSING_INPUT, 1))
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5, env_extra=env) as w:
        assert _started(w, tmp_path), _screen(w)
        assert _ask(w, tmp_path, "h", HOVER), _screen(w)
        w.key("Z", delay=0.3)
        w.key(ALT_Q, delay=0.3)
        w.key("h", delay=0.1)
        w._drain(SETTLE_S * 2)
        assert w.alive(), "the editor died:\n" + _screen(w)
        assert _wait_for(w, lambda: "Language server stopped" in _screen(w), SAID_S), \
            _screen(w)


CLOSES_ITS_OUTPUT_AND_LIVES = (
    '    if method == "textDocument/hover":\n'
    '        import time\n'
    '        os.close(1)\n'
    '        time.sleep(60)\n'
    '        os._exit(0)\n')
ALIVE_S = 4.0


def _alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return os.path.exists("/proc/%d/stat" % pid) and \
        " Z " not in open("/proc/%d/stat" % pid).read()


# @scenario SC-debug-90
def test_a_server_that_closes_only_its_output_is_not_said_to_have_exited(
        tmp_path, stub_cleanup):
    env = _server_env(tmp_path, [])
    stub = tmp_path / "bin" / "clangd"
    text = stub.read_text()
    assert STUB_REQ in text
    stub.write_text(text.replace(STUB_REQ, STUB_REQ + CLOSES_ITS_OUTPUT_AND_LIVES, 1))
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5, env_extra=env) as w:
        assert _started(w, tmp_path), _screen(w)
        pid = _stub_pid(tmp_path)
        assert _ask(w, tmp_path, "h", HOVER), _screen(w)
        assert _wait_for(w, lambda: "Language server stopped" in _screen(w), SAID_S), \
            _screen(w)
        assert "it exited" not in _screen(w), _screen(w)
        assert "stopped answering" in _screen(w), _screen(w)
        assert _wait_for(w, lambda: not _alive(pid), ALIVE_S), \
            "the server that stopped answering was left running"


# @scenario SC-debug-90
def test_a_server_outlives_its_closed_window_and_ends_with_the_editor(
        tmp_path, stub_cleanup):
    """The server runs for the file after its window closed (its news is not
    drawn there), says nothing of an end, and is gone when the editor quits."""
    with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                    env_extra=_server_env(tmp_path, [])) as w:
        assert _started(w, tmp_path), _screen(w)
        pid = _stub_pid(tmp_path)
        w.key(CTRL_W, delay=0.5)
        w._drain(SETTLE_S)
        assert "Language server stopped" not in _screen(w), _screen(w)
        assert _alive(pid), "closing the window ended the server"
        w.key("\033x", delay=0.5)                 # Alt-X
        assert _wait_for(w, lambda: not _alive(pid), ALIVE_S), \
            "the server was left running after the editor was quit"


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
