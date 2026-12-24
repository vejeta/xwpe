"""The start question is built again when the window of the graphical editor changes size.

The question shares its rows among the command and its buttons when it opens; a window that shrinks takes
buttons out of the layout while the focused one waits for a key.  The editor must stay alive, the box must
answer, and nothing runs that was not answered.  The terminal rows are in tests/test_startcmd_reflow.py and
tests/test_startcmd_reflow_keys.py; this is the same box on the graphical display.
"""
import os
import stat

import pytest

import gui_owner
from gui_owner import holds_within
from resize_owner import make_the_window_sizeable, resize_window

TRACE = "ui.trace"
SESSION = {"XWPE_UI_TRACE": TRACE, "XDG_STATE_HOME": ""}
ASK_WAIT_S = 8
SETTLE_S = 1.5
LONG_ARGS = " ".join("-DWORD%03d=value%03d" % (i, i) for i in range(18))
SIZES = [(700, 330), (420, 250), (700, 330), (1000, 750)]
BOX_READ = "ask Command from ./xwperc"      # the trace line of the box's first read after it was drawn

FAKE = '''#!/bin/sh
touch "%(marker)s"
exit 1
'''


def _wait(predicate, timeout, event="the editor's start-command trace line"):
    return holds_within(predicate, event, timeout, poll=0.2)


def _trace(tmp_path):
    try:
        return (tmp_path / TRACE).read_text()
    except OSError:
        return ""


@pytest.fixture
def folder_long_command(tmp_path):
    """The start folder's xwperc names ./fake-cc with a command too long to be shown whole when small."""
    fake = tmp_path / "fake-cc"
    fake.write_text(FAKE % {"marker": tmp_path / "ran-fake"})
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    (tmp_path / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc%s\n" % LONG_ARGS)
    return tmp_path


@pytest.fixture
def folder_short_command(tmp_path):
    """The start folder's xwperc names ./fake-cc: the whole command is shown at any size that is not cut."""
    fake = tmp_path / "fake-cc"
    fake.write_text(FAKE % {"marker": tmp_path / "ran-fake"})
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    (tmp_path / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc\n")
    return tmp_path


# The window as wide as the grid's floor (30 columns), then narrower: the grid is the same both times.
FLOOR_WIDTH_PX = 244
UNDER_FLOOR_WIDTH_PX = 150


# @scenario SC-compile-28
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_startcmd_run_it_is_gone_under_the_floor_after_a_stop_at_the_floor(folder_short_command, xwpe):
    """The window shrinks to exactly the least grid and then under it: nothing is laid out again for the
    same grid, yet Run it must go and Alt-R must start nothing."""
    make_the_window_sizeable(xwpe)
    xwpe.key("F9", delay=0.4)
    assert _wait(lambda: "startcmd ask build/C" in _trace(folder_short_command), ASK_WAIT_S), \
        _trace(folder_short_command)
    gui_owner.hold_for(SETTLE_S, "the box to be drawn and its first second to pass")
    trace = str(folder_short_command / TRACE)
    for width in (FLOOR_WIDTH_PX, UNDER_FLOOR_WIDTH_PX):
        resize_window(xwpe, width, 640, trace)
    xwpe.key("alt+r", delay=0.6)
    assert not os.path.exists(str(folder_short_command / "ran-fake")), \
        "Alt-R ran a command nobody could read\n" + _trace(folder_short_command)
    resize_window(xwpe, 1000, 640, trace)
    xwpe.key("Escape", delay=0.4)
    assert xwpe.proc.poll() is None
    assert not os.path.exists(str(folder_short_command / "ran-fake"))


# @scenario SC-compile-28
@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
@pytest.mark.parametrize("tabs", [0, 1, 2], ids=["first-button", "second-button", "third-button"])
def test_startcmd_box_lives_through_the_window_changing_size(folder_long_command, xwpe, tabs):
    """The focus is on each of the buttons in turn when the window shrinks: the one that waits for a key
    must not be read again after the box was built for the new size."""
    make_the_window_sizeable(xwpe)
    xwpe.key("F9", delay=0.4)
    assert _wait(lambda: "startcmd ask build/C" in _trace(folder_long_command), ASK_WAIT_S), \
        _trace(folder_long_command)
    gui_owner.hold_for(SETTLE_S, "the box to be drawn and its first second to pass")
    for _ in range(tabs):
        xwpe.key("Tab", delay=0.4)
    trace = str(folder_long_command / TRACE)
    for width, height in SIZES:
        reads = _trace(folder_long_command).count(BOX_READ)
        resize_window(xwpe, width, height, trace)
        assert xwpe.proc.poll() is None, "xwpe died when the window became %dx%d" % (width, height)
        # The box is drawn and has read again after the new size: a key sent before that is dropped, as it should be.
        assert _wait(lambda: _trace(folder_long_command).count(BOX_READ) > reads, ASK_WAIT_S,
                     "the box to read again after the new size"), _trace(folder_long_command)[-600:]
    xwpe.key("Escape", delay=0.4)
    assert _wait(lambda: "startcmd answer build/C cancel" in _trace(folder_long_command),
                 ASK_WAIT_S), _trace(folder_long_command)
    assert not os.path.exists(str(folder_long_command / "ran-fake")), "the command ran after Esc"
    assert xwpe.proc.poll() is None
