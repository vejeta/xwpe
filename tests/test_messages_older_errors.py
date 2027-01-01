"""Next Error after a debugger refused to build, with older errors in Messages.

The words of a debugger that could not build the program are read from the
first row they wrote: the editor goes to the line just refused, never to an
error of an older build that still stands above, and the folder an older make
named is not where the new words are from.
"""
import os
import shutil

import pytest

from host_tools import needs
from test_go_dap import (ALT_T, BOX_SAID, BROKEN, BROKEN_LINE, BUILD_ANSWER_S,
                         CTRL_G, CTRL_HOME, F6, QUIET_LINE, _status_line_no, _text,
                         _write_go_module)
from wpe_driver import WpeSession, wait_trace, wait_until

ALT_1 = "\0331"            # the window of the file given first
OPEN_WAIT_S = 20
OLDER_TEXT = "an older place"
OLDER_ROWS = {
    "an-older-error": "older.go:3:1: undefined: older\n",
    "a-make-that-never-left": "make[1]: Entering directory '%s/sub'\n",
}


# @scenario SC-compile-61
@needs("dlv", "go")
@pytest.mark.parametrize("older", OLDER_ROWS.values(), ids=OLDER_ROWS.keys())
def test_next_error_goes_to_the_line_just_refused(tmp_path, older):
    """Messages holds rows of an older build when dlv refuses to build main.go:
    the editor, and Next Error after it, go to the line refused now."""
    _write_go_module(tmp_path)
    (tmp_path / "older.go").write_text("package main\n\n// %s\n" % OLDER_TEXT)
    (tmp_path / "main.go").write_text(BROKEN)
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "main.go").write_text("package sub\n" + "// %s\n" % OLDER_TEXT * 9)
    log = (older % tmp_path if "%s" in older else older) + "a row of a long talk\n" * 30
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), log, filename="build.log", wait=2.0,
                    args=("main.go", "-pm"), env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.key(ALT_1, delay=0.6)
        assert wait_until(w, lambda: "nn2" in _text(w), OPEN_WAIT_S, what="the program in front"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: BOX_SAID in _text(w), BUILD_ANSWER_S,
                          what="the box that says what to do"), _text(w)
        assert OLDER_TEXT not in _text(w), "the editor went to an older place:\n" + _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, BUILD_ANSWER_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        w.key(CTRL_HOME, delay=0.4)
        w.key(ALT_T, delay=0.8)
        assert OLDER_TEXT not in _text(w), "Next Error went to an older place:\n" + _text(w)
        assert _status_line_no(w) == BROKEN_LINE, _text(w)


WIDE, NARROW, ROWS = 200, 50, 24
LINES_PUT_ABOVE = 2
KEY_CLOSE_WINDOW = "\x17"
HELD_DLV = "#!/bin/sh\n[ -p '%(gate)s' ] && read _ < '%(gate)s'\nexec '%(dlv)s' \"$@\"\n"


@needs("dlv", "go")
def test_the_line_just_refused_is_found_when_messages_comes_back_narrower(tmp_path):
    """dlv refuses, he puts lines above the error and starts again.  While dlv builds he closes Messages and makes
    the terminal narrower.  The rows of the first refusal take more room then, and the editor still goes to the line
    refused now, not to the one the first refusal named."""
    _write_go_module(tmp_path)
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gate, trace = tmp_path / "gate", tmp_path / "ui.trace"
    (bindir / "dlv").write_text(HELD_DLV % {"gate": gate, "dlv": shutil.which("dlv")})
    (bindir / "dlv").chmod(0o755)
    env = {"XWPE_UI_TRACE": str(trace), "PATH": "%s:%s" % (bindir, os.environ["PATH"])}
    with WpeSession(str(tmp_path), BROKEN, filename="main.go", wait=2.0, cols=WIDE, rows=ROWS, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: BOX_SAID in _text(w), BUILD_ANSWER_S, what="the first refusal"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, BUILD_ANSWER_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        assert _status_line_no(w) == BROKEN_LINE, _text(w)
        w.key(CTRL_HOME, *["\r"] * LINES_PUT_ABOVE, delay=0.4)
        os.mkfifo(gate)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "starting dlv" in _text(w), OPEN_WAIT_S, what="the start"), _text(w)
        if not any("Messages" in r and "✕" in r for r in w.display()):
            w.key(F6, delay=0.5)
        w.key(KEY_CLOSE_WINDOW, delay=0.6)
        assert "Messages" not in _text(w), "Messages is still open:\n" + _text(w)
        w.resize(NARROW, ROWS)
        gate.write_text("go\n")
        assert wait_trace(w, str(trace), "messages wrapped at", BUILD_ANSWER_S), "Messages was not wrapped again"
        assert wait_trace(w, str(trace), QUIET_LINE, BUILD_ANSWER_S, count=2), "the second box never came"
        w.key("\r", delay=0.6)
        assert _status_line_no(w) == BROKEN_LINE + LINES_PUT_ABOVE, _text(w)
