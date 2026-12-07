"""The hooks' question under X11: its gate, and a resize that keeps what was shown.

The terminal rows are in tests/test_ai_contain_d185_box.py and tests/test_ai_contain_d185_box_callers.py.  The
box is pixels here, so each row asserts on the editor's trace and on the disk: an `a` pressed before the whole
change was on the screen answers nothing (the trace says so and the file is as it was); after the change was
paged through, `a` writes it; and a resize of the window in between does not forget what was shown.  The same
module runs under the native Wayland backend through tests/wayland/test_ai_contain_box_view.py.  Self-skips if
the X11 harness, git or --enable-ai is missing.
"""
import os
import subprocess
import sys

import pytest
from host_tools import needs
from conftest import wait_for, XWPE_BIN
from test_box_layout import _door

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from test_ai_contain_round13 import _hooks                                # noqa: E402
from test_ai_contain_round11 import IDENT_ENV                             # noqa: E402
from gui_owner import REVIEW_SETTLED, box_settled                         # noqa: E402

pytestmark = needs("git")

TRACE_WAIT_S = 60.0
TRACE_NAME = "ai.trace"
UI_TRACE_NAME = "ui.trace"
RESIZED = "layout resized"
REFUSED_A = "key=A refused"
SETTLED = "ask review-hook-apply dropped="       # the box settled again: what was typed before the last paint is dropped
# A window about 45 columns wide: narrower than the box's keys, so a rewrap changes the box's width.
NARROW_W, NARROW_H = 360, 270
RUN_TWO = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"
LINES = 80
U_SOURCE = "int u;\n"
BIG = "".join("int v%d;\n" % i for i in range(1, LINES + 1))
HOOK = "#!/bin/sh\nfor i in $(seq 1 %d); do echo \"int v$i;\"; done > u.c\ngit add u.c\n" % LINES
BOX_SETTLED = box_settled("review-hook-apply")   # the hooks' question is drawn and has dropped what was typed before it
COMMIT_END = "changeset commit end"
PAGES = 20


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN], stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


def _env():
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(["TOOL run_command %s" % RUN_TWO, "DONE ran it"]),
        "XWPE_AI_TRACE": TRACE_NAME,
        "XWPE_UI_TRACE": UI_TRACE_NAME,
        "XDG_STATE_HOME": "state",
        "XWPE_TEST_FILE": "u.c",
        "XWPE_TEST_SOURCE": U_SOURCE,
    }
    env.update(IDENT_ENV)
    return env


@pytest.fixture
def repo(tmp_path):
    _hooks(tmp_path, {"pre-commit": HOOK})
    return tmp_path


def _trace(folder):
    try:
        with open(os.path.join(str(folder), TRACE_NAME)) as fh:
            return fh.read()
    except OSError:
        return ""


def _ui_trace(folder):
    try:
        with open(os.path.join(str(folder), UI_TRACE_NAME)) as fh:
            return fh.read()
    except OSError:
        return ""


def _wait_trace(folder, needle):
    wait_for(lambda: needle in _trace(folder), "the editor's trace to say %r" % needle, TRACE_WAIT_S)


def _text(folder, name):
    with open(os.path.join(str(folder), name)) as fh:
        return fh.read()


def _to_the_question(xwpe, folder):
    xwpe.key("alt+g")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    _wait_trace(folder, REVIEW_SETTLED)      # `changeset n=` comes before the question settles: a key sent then is dropped
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=1.5)
    _wait_trace(folder, BOX_SETTLED)         # a key sent at `box ... open` is dropped as well


def _page_through(xwpe):
    for _ in range(PAGES):
        xwpe.key("Next", delay=0.3)


# @scenario SC-ai-contain-d185-box-gate-x11
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env()], indirect=True)
def test_a_is_not_taken_before_the_whole_change_was_shown_under_x11(repo, xwpe):
    _to_the_question(xwpe, repo)
    xwpe.key("a", delay=1.0)
    assert "key=A refused" in _trace(repo), _trace(repo)[-500:]
    assert _text(repo, "u.c") == "int u2;\n", "an early a wrote the change"
    _page_through(xwpe)
    xwpe.key("a", delay=1.0)
    _wait_trace(repo, COMMIT_END)
    assert _text(repo, "u.c") == BIG


# @scenario SC-ai-contain-d185-box-resize-x11
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env()], indirect=True)
def test_a_resize_keeps_what_was_shown_under_x11(repo, xwpe):
    """The window is made narrower than the box, so the box lays its rows out again at a new width.

    Under the native Wayland backend the resize reaches the editor and the row asserts it did (the trace says
    `layout resized`).  Under X11 the window manager of the harness owns the window's size and keeps it, so
    the editor never sees a resize there: the row still runs the same steps, but it cannot prove the relayout
    on that display, and the Wayland twin and the terminal row are its guards."""
    _to_the_question(xwpe, repo)
    _page_through(xwpe)
    window = getattr(xwpe, "win", None) or xwpe.wid         # the X11 window, or the weston one under Wayland
    # The X11 window is managed, so the size is a request and not one to wait for.
    _door(xwpe).resize(window, NARROW_W, NARROW_H, wait=False)
    xwpe.key("Next", delay=1.0)
    reached = RESIZED in _ui_trace(repo)
    _door(xwpe).resize(window, 1000, 750, wait=False)
    xwpe.key("a", delay=1.0)
    _wait_trace(repo, COMMIT_END)
    if getattr(xwpe, "win", None) is None:
        assert reached, "the narrow window never reached the editor (no `layout resized`):\n" + _ui_trace(repo)[-500:]
    assert "key=A refused" not in _trace(repo), "a resize closed the keys of a box that was shown whole"
    assert _text(repo, "u.c") == BIG


# @scenario SC-ai-contain-d185-box-typeahead-x11
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env()], indirect=True)
def test_a_typed_with_the_last_pgdn_answers_nothing_under_x11(repo, xwpe):
    """`Next Next a` typed in one burst: the display's own settle drops the a that was typed before the last
    lines were drawn, so a box whose last page was just painted does not take it as an answer."""
    _to_the_question(xwpe, repo)
    window = getattr(xwpe, "win", None) or xwpe.wid
    for _ in range(PAGES):
        refused = _trace(repo).count(REFUSED_A)
        settled = _ui_trace(repo).count(SETTLED)
        _door(xwpe).key("--delay", "0", "Next", "Next", "a", window=window)   # one burst
        wait_for(lambda: _trace(repo).count(REFUSED_A) > refused or _ui_trace(repo).count(SETTLED) > settled,
                 "the burst's a to be refused, or the box to settle again", TRACE_WAIT_S)
        if _trace(repo).count(REFUSED_A) == refused:
            break                                   # this burst's `a` was dropped by the settle (or, wrongly, taken)
    text = _text(repo, "u.c")
    xwpe.key("Escape", delay=1.0)
    _wait_trace(repo, COMMIT_END)
    assert text == "int u2;\n", "an a typed with the last PgDn applied the change:\n" + _trace(repo)[-500:]
    assert "answer=A" not in _trace(repo), _trace(repo)[-500:]
