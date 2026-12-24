"""The language server's start question, built again when the window changes size, keeps his text, on X11.

He types for his file under the box; the window changes size twice (the box is built again each time, its quiet
second begins again, the line that names his file stays); what he typed before, between and after is in his file
in the order he typed it.  The terminal rows are in tests/test_start_box_reflow_text.py.
"""
import os

import pytest

from resize_owner import make_the_window_sizeable, resize_window
from test_lsp_start_box_letters import AFTER, BEFORE, SOURCE, START_BOX, UI, Rig, _ui, _wait_ui

DURING_ONE = ("L",)
DURING_TWO = ("L", "7", "space", "BackSpace", "BackSpace", "dead_acute", "e")
SAID = "HELL\u00e9O"
NARROW_W, NARROW_H = 420, 250
FULL_W, FULL_H = 1000, 750


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "Demo.scala"}], indirect=True)
def test_letters_typed_across_two_resizes_reach_the_file_in_order(xwpe, tmp_path):
    trace = str(tmp_path / UI)
    make_the_window_sizeable(xwpe)
    _wait_ui(tmp_path, "the editor to stop before the box's first read", "hold %s" % START_BOX)
    for key in BEFORE:
        xwpe.key_now(key)
    keeper = os.open(str(tmp_path / "box.fifo"), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_ui(tmp_path, "the box to read its first key", "ask %s dropped=" % START_BOX)
    for key in DURING_ONE:
        xwpe.key_now(key)
    resize_window(xwpe, NARROW_W, NARROW_H, trace)
    for key in DURING_TWO[:3]:
        xwpe.key_now(key)
    resize_window(xwpe, FULL_W, FULL_H, trace)
    for key in DURING_TWO[3:]:
        xwpe.key_now(key)
    xwpe.key("alt+r", delay=0.3)
    _wait_ui(tmp_path, "the answer", "startcmd answer lsp/metals run")
    for key in AFTER:
        xwpe.key_now(key)
    xwpe.save()
    assert xwpe.saved_text().startswith(SAID + SOURCE), xwpe.saved_text() + _ui(tmp_path)
