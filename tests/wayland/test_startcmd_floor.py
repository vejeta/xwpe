"""Wayland: a window under the least grid offers no Run it to a question that runs a program.

The frame brings a window smaller than the editor's least grid up to the floor of 30 x 6 cells before the grid
owner sees it, so the grid is the same at the floor and under it.  The editor is told the cells the window
really has, so the question that offers to run a folder's command knows the screen is cut, offers no Run it,
and Alt-R starts nothing.  The terminal rows are in tests/test_startcmd_reflow_keys.py, the X11 row in
tests/x11/test_startcmd_reflow.py.
"""
import os
import stat

import pytest

from conftest import wait_for
import gui_owner

TRACE = "ui.trace"
ENV = {"XWPE_UI_TRACE": TRACE, "XDG_STATE_HOME": ""}
# 244 pixels are 30 columns, the floor; 150 pixels are 18: the grid is the floor both times.
DESCENT = ((244, 640), (150, 640))
ASK_S = 20.0
SETTLE_S = 1.5

FAKE = '''#!/bin/sh
touch "%(marker)s"
exit 1
'''


def _trace(tmp_path):
    try:
        return (tmp_path / TRACE).read_text()
    except OSError:
        return ""


@pytest.fixture
def folder_compiler(tmp_path):
    fake = tmp_path / "fake-cc"
    fake.write_text(FAKE % {"marker": tmp_path / "ran-fake"})
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    (tmp_path / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc\n")
    return tmp_path


# @scenario SC-compile-28
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_window_under_the_floor_offers_no_run_it_and_alt_r_starts_nothing(folder_compiler, xwpe):
    xwpe.key("F9", delay=0.4)
    wait_for(lambda: "startcmd ask build/C" in _trace(folder_compiler), "the question", ASK_S,
             state_fn=lambda: _trace(folder_compiler))
    gui_owner.hold_for(SETTLE_S, "the box to be drawn and its first second to pass")
    for width, height in DESCENT:
        xwpe.door.resize(xwpe.wid, width, height)
        gui_owner.hold_for(SETTLE_S, "the editor to take the size and build the box again")
    xwpe.key("alt+r", delay=0.6)
    assert not os.path.exists(str(folder_compiler / "ran-fake")), \
        "Alt-R ran a command nobody could read:\n" + _trace(folder_compiler)[-600:]
    assert xwpe.proc.poll() is None
