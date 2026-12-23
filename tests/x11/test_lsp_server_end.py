"""A language server that is killed is told once, at the key loop's turn (X11 and Wayland).

The stand-in `clangd` is killed from outside.  A graphical row cannot read the
screen, so it reads the editor's trace: the end is told by the screen's owner
at the key loop's turn ("paint turn the language server's end"), once, and
never while a box holds the screen.  The terminal rows, which read the words
the user reads, are in tests/test_lsp_server_end.py.  The Wayland twin runs
this same body.
"""
import os
import signal

import pytest

import test_lsp_on_the_loop as L
from conftest import _sleep
from test_lsp_turn_gap import _param, _started, _ui, _wait  # noqa: F401

END_LINE = "paint turn the language server's end"
END_S = 15
SETTLE_S = 1.5


def _kill_the_stub(tmp_path):
    os.kill(L._stub_pid(tmp_path), signal.SIGKILL)


@pytest.mark.parametrize("xwpe", [_param([])], indirect=True)
def test_a_killed_server_is_told_once_at_the_turn(xwpe, tmp_path):
    _started(xwpe, tmp_path)
    _kill_the_stub(tmp_path)
    _wait(tmp_path, "the end to be told at the turn", lambda: END_LINE in _ui(tmp_path), END_S)
    _sleep(SETTLE_S)
    assert _ui(tmp_path).count(END_LINE) == 1, _ui(tmp_path)
    assert xwpe.proc.poll() is None, "the editor ended"


@pytest.mark.parametrize("xwpe", [_param([])], indirect=True)
def test_a_killed_server_under_a_box_is_told_when_the_box_closes(xwpe, tmp_path):
    _started(xwpe, tmp_path)
    xwpe.key("X", delay=0.3)               # an edit, so closing asks
    xwpe.key("ctrl+w", delay=0.6)
    _kill_the_stub(tmp_path)
    _sleep(SETTLE_S)
    assert END_LINE not in _ui(tmp_path), \
        "the end was told while a box held the screen:\n%s" % _ui(tmp_path)
    xwpe.key("Escape", delay=0.4)
    _wait(tmp_path, "the end to be told once the box closed",
          lambda: END_LINE in _ui(tmp_path), END_S)
