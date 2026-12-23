"""A build server another session holds does not leave a Scala start waiting
in silence (X11).

The debug launch asks the build server for the debug session.  With no answer
in the time the editor allows (XWPE_BSP_LAUNCH_S, 20 s unless set) it is asked
once more on a fresh launcher, and Messages says so; a second silence ends the
start with the sentence that another session may be using the server.  The
terminal rows are in tests/test_bsp_start.py; the editor's words are read here
from the trace line "start said ...", which the graphical backends write for
each, and the stand-in server is the one of that file.  The Wayland twin
(tests/wayland/test_bsp_launch.py) runs this body.
"""
import os
import sys

import pytest

from gui_owner import holds_within

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))

import test_bsp_start as term          # noqa: E402  (the stand-in server)

TRACE = "ui.trace"
SAID = "start said "
LAUNCH_WAIT_S = 40
SESSION = {"XWPE_UI_TRACE": TRACE, "XWPE_TEST_FILE": "p.scala",
           "XWPE_TEST_SOURCE": term.SEED}


def _said(xwpe):
    """What the editor said about the start, in order."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path) as fh:
            return [line.rstrip("\n")[len(SAID):] for line in fh
                    if line.startswith(SAID)]
    except OSError:
        return []


def _wait(predicate, event):
    return holds_within(predicate, event, LAUNCH_WAIT_S, poll=0.2)


def _server(tmp_path, monkeypatch, launch_from):
    """The stand-in build server, answering every request but the debug
    launch before its start number @launch_from; the editor's environment is
    the process's, so the stand-in's PATH and the short wait are set here."""
    env = term._project(tmp_path, answers=1, launch_from=launch_from,
                        launch_s=term.LAUNCH_S)
    for name, value in env.items():
        monkeypatch.setenv(name, value)


# @scenario SC-debug-93
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_a_silent_build_server_is_asked_once_more_and_then_named(
        tmp_path, monkeypatch, xwpe):
    """No answer to the debug launch twice: the editor says it asks once
    more, then ends the start with the busy sentence, and started the
    launcher no third time."""
    _server(tmp_path, monkeypatch, launch_from=99)
    xwpe.key("ctrl+g", "r", delay=0.8)
    assert _wait(lambda: term.ASKING_AGAIN in _said(xwpe),
                 "the editor to say it asks the build server once more"), \
        "said: %r" % (_said(xwpe),)
    assert _wait(lambda: term.BUSY in _said(xwpe),
                 "the second silence to end the start with the busy "
                 "sentence"), "said: %r" % (_said(xwpe),)
    assert term._starts(tmp_path) == 2, term._stub_log(tmp_path)
    term._end_the_stub(tmp_path)


# @scenario SC-debug-93
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_a_build_server_that_answers_the_second_ask_is_not_called_busy(
        tmp_path, monkeypatch, xwpe):
    """The ask on the fresh launcher is answered: the editor said it asked
    once more and never ended the start with the busy sentence."""
    _server(tmp_path, monkeypatch, launch_from=2)
    xwpe.key("ctrl+g", "r", delay=0.8)
    assert _wait(lambda: term.ASKING_AGAIN in _said(xwpe),
                 "the editor to say it asks the build server once more"), \
        "said: %r" % (_said(xwpe),)
    assert _wait(lambda: term._launches(tmp_path) == 2,
                 "the second launcher to be asked for the debug session"), \
        term._stub_log(tmp_path)
    assert term.BUSY not in _said(xwpe), _said(xwpe)
    term._end_the_stub(tmp_path)
