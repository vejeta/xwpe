"""A folder's output folder outside the folder is shown before F9 writes there, on X11.

The question and the plan it lists are the dialog the terminal, X11 and
Wayland share.  Here the start folder's xwperc names an output folder
(Exedir) outside the folder, holding an object file older than the source:
F9 says the object is written outside the folder, and Escape leaves that
file as it was (the old build removed it and compiled there unasked).  The
editor's trace (XWPE_UI_TRACE) carries each line of the plan; the pixels say
a box was drawn.  The Wayland twin (tests/wayland/test_startplan.py) runs
this same body.  The terminal rows are in tests/test_startplan.py.
"""
import os

import pytest

from conftest import _sleep, changed_pixels, wait_for

TRACE = "ui.trace"
# The trace, and the state folder under the session's HOME (an empty value
# is unset to the editor), so the remembered answers are this test's own.
SESSION = {"XWPE_UI_TRACE": TRACE, "XDG_STATE_HOME": ""}
ASK_WAIT_S = 8             # F9 has reached the question by then
SETTLE_S = 1.5             # the box is drawn, or gone, by then
BOX_PX_MIN = 2000          # a box is thousands of changed pixels
OLD_MTIME = 1000000000     # the object's time: long before t.c was written
MARKER = "marker\n"
PLAN_LINE = "startplan line "


def _trace(tmp_path):
    try:
        return (tmp_path / TRACE).read_text()
    except OSError:
        return ""


def _plan_lines(tmp_path):
    return [l.split(PLAN_LINE, 1)[1] for l in _trace(tmp_path).splitlines() if PLAN_LINE in l]


@pytest.fixture
def folder_exedir_outside(tmp_path):
    """The start folder's xwperc names an output folder beside the folder,
    holding an object older than t.c."""
    elsewhere = tmp_path.parent / (tmp_path.name + "-elsewhere")
    elsewhere.mkdir()
    marker = elsewhere / "t.o"
    marker.write_text(MARKER)
    os.utime(str(marker), (OLD_MTIME, OLD_MTIME))
    (tmp_path / "xwperc").write_text("[Programming]\nExedir : %s\n" % elsewhere)
    return marker


# @scenario SC-compile-29
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_startplan_exedir_outside_never_removes(folder_exedir_outside, xwpe, tmp_path):
    """F9: the box is drawn and lists the object written outside the
    folder; Esc leaves that file as it was."""
    _sleep(SETTLE_S)
    before = xwpe.screenshot()
    xwpe.key("F9", delay=0.4)
    listed = "  %s" % folder_exedir_outside
    wait_for(lambda: listed in _plan_lines(tmp_path), "the plan to list the object outside",
             ASK_WAIT_S, state_fn=lambda: _trace(tmp_path))
    _sleep(SETTLE_S)
    drawn = changed_pixels(before, xwpe.screenshot())
    xwpe.key("Escape", delay=0.4)
    _sleep(SETTLE_S)
    assert drawn >= BOX_PX_MIN, "the question was not drawn (%d pixels changed)" % drawn
    assert folder_exedir_outside.read_text() == MARKER, \
        "the object outside the folder was removed or written"
    assert xwpe.proc.poll() is None, "xwpe died answering the question"
