"""A write the hosted engine asks about is approved in the diff box, under the X11/Xft backend.

Backend parity: the box is the editor's own write box, shared UI.  The pyte rows in
tests/test_ai_host_ask_box.py read its text in the terminal; this drives a real xwpe under the
headless X server and asserts the box painted, that its rows held the diff (the editor's own trace
counts them) and that `n` is the user's no.  The same module runs under the native Wayland backend
through tests/wayland/test_ai_host_ask_write.py.  Self-skips if the X11 harness, --enable-ai or
--enable-ai-agent-host is missing.
"""
import json
import os
import re

import pytest
from build_config import requires_gui
from conftest import changed_pixels, wait_for

TRACE_WAIT_S = 20.0
BOX_MIN_PIXELS = 1500
TRACE_NAME = "ai.trace"          # relative: the editor runs in the row's folder
STUB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host_stub_perm.py")
DENIED = "Denied by the user"
BOX_OPEN = re.compile(r"box diff-box open rows=(\d+)")
# The request: an Edit of the fixture's t.c, and a Write beyond the folder.
EDIT_REQUEST = {"tool": "Edit", "input": {"file_path": "t.c", "old_string": "return 0;",
                                          "new_string": "return NEWTOKEN;"}}


# The cell, mode, type rows, a blank row, the old source and the new one.
CELL_BOX_ROWS_MIN = 6


def _env(policy):
    """The stand-in engine, tracing into the row's folder."""
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_AGENT_ENGINE": "claude-code",
        "XWPE_AI_POLICY": policy,
        "XWPE_AI_HOST_CMD": "python3 %s" % os.path.normpath(STUB),
        "XWPE_AI_WEB": "1",
        "XWPE_AI_TRACE": TRACE_NAME,
    }


def _folder(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _trace(xwpe):
    try:
        with open(os.path.join(_folder(xwpe), TRACE_NAME)) as fh:
            return fh.read()
    except OSError:
        return ""


def _wait_trace(xwpe, needle):
    wait_for(lambda: needle in _trace(xwpe), "the editor's trace to say %r" % needle, TRACE_WAIT_S)


def _ask_the_engine(xwpe, request):
    with open(os.path.join(_folder(xwpe), "stub_request.json"), "w") as fh:
        json.dump(request, fh)
    xwpe.key("alt+a")                 # AI prefix
    xwpe.key("g", delay=0.6)          # g = Agent -> prompt dialog
    xwpe.type("use the tool")
    xwpe.key("Return", delay=1.0)


def _answer(xwpe):
    path = os.path.join(_folder(xwpe), "perm_resp.txt")
    wait_for(lambda: os.path.exists(path), "the engine to be answered", TRACE_WAIT_S)
    with open(path) as fh:
        return json.loads(fh.read())["response"]["response"]


def _rows_in_the_box(xwpe):
    return int(BOX_OPEN.search(_trace(xwpe)).group(1))


# @scenario SC-ai-agent-51
@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("xwpe", [_env("ask")], indirect=True)
def test_an_edit_under_ask_is_shown_as_a_diff_under_x11(xwpe):
    before = xwpe.screenshot()
    _ask_the_engine(xwpe, EDIT_REQUEST)
    _wait_trace(xwpe, "box diff-box settled")
    boxed = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "xwpe died at the question"
    assert changed_pixels(before, boxed) > BOX_MIN_PIXELS, "the diff box did not paint under X11/Xft"
    assert _rows_in_the_box(xwpe) >= 3, "the box holds no diff, only a field:\n" + _trace(xwpe)
    xwpe.key("n", delay=0.8)
    answer = _answer(xwpe)
    assert answer["behavior"] == "deny" and answer["message"] == DENIED, answer
    assert "host write confirm Edit" in _trace(xwpe) and "-> deny" in _trace(xwpe), _trace(xwpe)


NOTEBOOK = json.dumps({"nbformat": 4, "nbformat_minor": 5, "metadata": {}, "cells": [
    {"id": "c1", "cell_type": "code", "metadata": {}, "execution_count": None, "outputs": [],
     "source": ["OLDCELL = 1\n"]}]})
CELL_REQUEST = {"tool": "NotebookEdit", "input": {"notebook_path": "n.ipynb", "new_source": "NEWCELL = 2\n",
                                                   "cell_id": "c1", "cell_type": "code",
                                                   "edit_mode": "replace"}}


# @scenario SC-ai-agent-137
@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("xwpe", [_env("ask")], indirect=True)
def test_a_notebook_edit_shows_the_cell_it_replaces_under_x11(xwpe):
    with open(os.path.join(_folder(xwpe), "n.ipynb"), "w") as fh:
        fh.write(NOTEBOOK)
    before = xwpe.screenshot()
    _ask_the_engine(xwpe, CELL_REQUEST)
    _wait_trace(xwpe, "box diff-box settled")
    boxed = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "xwpe died at the question"
    assert changed_pixels(before, boxed) > BOX_MIN_PIXELS, "the notebook box did not paint under X11/Xft"
    assert "host notebook old cell shown" in _trace(xwpe), _trace(xwpe)
    assert _rows_in_the_box(xwpe) >= CELL_BOX_ROWS_MIN, "the box holds no old cell beside the new one:\n" + _trace(xwpe)
    xwpe.key("n", delay=0.8)
    answer = _answer(xwpe)
    assert answer["behavior"] == "deny" and answer["message"] == DENIED, answer


# @scenario SC-ai-agent-51
@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("xwpe", [_env("auto")], indirect=True)
def test_a_write_beyond_the_folder_is_shown_with_its_text_under_x11(xwpe):
    outside = _folder(xwpe) + "-outside"
    os.mkdir(outside)
    target = os.path.join(outside, "w.txt")
    before = xwpe.screenshot()
    _ask_the_engine(xwpe, {"tool": "Write", "input": {"file_path": target, "content": "OUTSIDETOKEN\n"}})
    _wait_trace(xwpe, "box diff-box settled")
    boxed = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "xwpe died at the question"
    assert changed_pixels(before, boxed) > BOX_MIN_PIXELS, "the marked box did not paint under X11/Xft"
    assert _rows_in_the_box(xwpe) >= 2, "the box holds the mark and no text:\n" + _trace(xwpe)
    xwpe.key("n", delay=0.8)
    answer = _answer(xwpe)
    assert answer["behavior"] == "deny" and answer["message"] == DENIED, answer
    assert "host write confirm Write %s mark=outside -> deny" % target in _trace(xwpe), _trace(xwpe)
    assert not os.path.exists(target), "a refused write landed"
