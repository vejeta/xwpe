"""Boxes of the layout owner that the first graphical rows left out, on X11.

The terminal rows of the same names are in tests/test_box_layout.py:

- the assistant's review box is placed again, on the new grid, after a resize;
- the language-server tooltip is placed again after a resize and stays open;
- the Alt-Q prefix, waiting for its letter, does not take a resize as that
  letter and so opens no menu;
- a question longer than the window still shows Yes, No and Cancel.

The Wayland twin (tests/wayland/test_box_layout_gaps.py) runs the same body.
"""
import os
import re

import pytest
from build_config import requires_gui
from host_tools import needs

from conftest import _sleep
from test_box_layout import (_size, _let_the_window_be_sized, _placements,
                             TRACE_NAME, TRACED, SMALL_W, SMALL_H,
                             START_W, START_H, SETTLE_S)


def _inside_the_grid(placed):
    """Whether a placement (cols, rows, left, top, width, height) lies on the
    grid it was made for, the status row left free."""
    cols, rows, left, top, width, height = placed
    return left >= 0 and top >= 0 and left + width <= cols \
        and top + height <= rows - 1


def _times_placed(xwpe, what):
    """How many times the owner placed the box named `what` so far, whether
    or not the window had been resized yet (a placement before the first
    resize has no grid in the trace, so _placements does not list it)."""
    trace = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    with open(trace) as fh:
        return sum(1 for line in fh if "layout placed %s at" % what in line)


REVIEW_SEED ="int a = 1;\nint b = 2;\nint c = 3;\n"
REVIEW_REPLY = "int a = 1;\nint b = 22;\nint c = 3;\n"
REVIEW_BOX_NAME = "the review box"
REVIEW_ENV = {"XWPE_UI_TRACE": TRACE_NAME, "XWPE_AI_ENABLE": "1",
              "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": REVIEW_REPLY,
              "XWPE_TEST_SOURCE": REVIEW_SEED}


# @scenario SC-box-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [REVIEW_ENV], indirect=True)
def test_the_review_box_is_placed_again_after_a_resize(xwpe):
    """The assistant's review box is a box of the owner: the window made
    smaller under it, it is placed again by its rule for the new grid and
    lies on that grid, the status row free."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, START_W, START_H)
        xwpe.key("alt+a", delay=0.4)
        xwpe.key("e", delay=0.4)
        xwpe.type("do it", delay=0.3)
        xwpe.key("Return", delay=1.5)
        _sleep(SETTLE_S)
        assert _times_placed(xwpe, REVIEW_BOX_NAME), \
            "the review box did not open through the owner"
        _size(xwpe, SMALL_W, SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under the review"
        placed = _placements(xwpe, REVIEW_BOX_NAME)
        assert placed, \
            "the owner did not place the review box again after the resize"
        assert _inside_the_grid(placed[-1]), \
            "the review box lies outside its grid: %r" % (placed[-1],)
        xwpe.key("n", delay=0.6)
        assert xwpe.proc.poll() is None, "xwpe died refusing the change"
    finally:
        _size(xwpe, START_W, START_H)


LSP_PROG = (
    "#include <vector>\n"
    "int compute(const std::vector<int>& v) { return (int) v.size(); }\n"
    "int main() { std::vector<int> v; return compute(v); }\n")
LSP_TIP_NAME = "the language-server tooltip"
LSP_START_S = 8.0                 # a cold language server's start
LSP_ENV = {"XWPE_UI_TRACE": TRACE_NAME, "XWPE_TEST_SOURCE": LSP_PROG,
           "XWPE_TEST_FILE": "demo.cpp"}


# @scenario SC-box-04
@needs("clangd")
@pytest.mark.parametrize("xwpe", [LSP_ENV], indirect=True)
def test_the_language_server_tooltip_is_placed_again_after_a_resize(xwpe):
    """The hover tooltip stays beside the cursor when the window is resized:
    the owner places it again for the new grid; the resize used to close it."""
    with open(os.path.join(os.path.dirname(xwpe.srcfile),
                           "compile_flags.txt"), "w") as fh:
        fh.write("-std=c++17\n")
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, START_W, START_H)
        xwpe.key("alt+q", delay=0.4)
        xwpe.key("e", delay=LSP_START_S)
        xwpe.key("alt+s", delay=0.6)
        xwpe.key("f", delay=0.6)
        xwpe.type("compute", delay=0.05)
        xwpe.key("Return", delay=1.0)
        xwpe.key("alt+q", delay=0.4)
        xwpe.key("h", delay=3.0)
        if not _times_placed(xwpe, LSP_TIP_NAME):
            pytest.fail("clangd returned no hover (cold start)")
        _size(xwpe, SMALL_W, SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under the tooltip"
        placed = _placements(xwpe, LSP_TIP_NAME)
        assert placed, "the tooltip was not placed again by the resize"
        assert _inside_the_grid(placed[-1]), \
            "the tooltip lies outside its grid: %r" % (placed[-1],)
        xwpe.key("Escape", delay=0.8)
        assert xwpe.proc.poll() is None, "xwpe died closing the tooltip"
    finally:
        _size(xwpe, START_W, START_H)


LSP_KEY_TRACE = re.compile(r"e_lsp_ui_key c=(\d+)")
LSP_ESC = 27


# @scenario SC-box-04
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_alt_q_then_a_resize_opens_no_menu(xwpe):
    """Alt-Q waits for its letter; a resize while it waits is the display's
    notice and not that letter, so no language-server menu opens and the
    key typed after the resize is the one the prefix takes."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, START_W, START_H)
        xwpe.key("alt+q", delay=0.6)
        _size(xwpe, SMALL_W, SMALL_H)
        assert xwpe.proc.poll() is None, "xwpe died on the resize under Alt-Q"
        xwpe.key("Escape", delay=0.8)
        _sleep(SETTLE_S)
        trace = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
        with open(trace) as fh:
            taken = [int(m.group(1)) for m in map(LSP_KEY_TRACE.search, fh)
                     if m]
        assert taken == [LSP_ESC], \
            "the prefix took %r as its letters, not just Escape" % (taken,)
    finally:
        _size(xwpe, START_W, START_H)


LONG_CONFIG_BYTES = 3500          # a configuration folder far over the window
QUESTION_BOX_NAME = "a dialog"
LONG_ENV = dict(TRACED, XWPE_TEST_LONG_CONFIG=LONG_CONFIG_BYTES)
PAGE_DOWN_KEY = "Next"
PAGES_OF_THE_PATH = 40            # more pages than the path has in the small window; PgDn stays at the end


def _options_saved(xwpe):
    """True once an options file is under the session's configuration folder."""
    config = os.path.join(os.path.dirname(xwpe.srcfile), "cfg")
    return any("xwperc" in files for _root, _dirs, files in os.walk(config))


# @scenario SC-box-08
@pytest.mark.parametrize("xwpe", [LONG_ENV], indirect=True)
def test_a_question_longer_than_the_screen_still_shows_its_buttons(xwpe):
    """Save Options in a 3500 byte configuration folder asks "Save the options
    to <the path>?": the path is more lines than the window holds.  The box is
    cut to the grid, so Yes, No and Cancel stay in the window, and Y answers
    once PgDn has brought the rest of the words; the buttons used to fall
    below the window and only Esc was left."""
    _let_the_window_be_sized(xwpe)
    try:
        _size(xwpe, SMALL_W, SMALL_H)
        xwpe.key("alt+o", delay=1.0)
        xwpe.key("s", delay=1.5)
        placed = _placements(xwpe, QUESTION_BOX_NAME)
        assert placed, "the question did not open through the owner"
        assert _inside_the_grid(placed[-1]), \
            "the question lies outside its grid: %r" % (placed[-1],)
        xwpe.key("y", delay=1.5)
        unread = _options_saved(xwpe)
        for _ in range(PAGES_OF_THE_PATH):
            xwpe.key(PAGE_DOWN_KEY, delay=0.3)
        xwpe.key("y", delay=1.5)
    finally:
        _size(xwpe, START_W, START_H)
    assert not unread, "Y saved the options before the whole question was in view"
    assert _options_saved(xwpe), "Y did not save the options under the long folder"
