"""The title of a window keeps what the reader needs, on the graphical editor.

Twin of tests/test_window_title_fit.py for the rows that read the title from
the dump's screen rows (we_testdump.c): the cells the editor drew, not a
terminal.  The frame's room is the same formula on every backend, so the
title equals the oracle's fit (tests/wpe_driver.py fit_path) for the room the
window's own frame has.  The Wayland twin runs these bodies.

test_long_path_title_keeps_the_file_name
    A path far wider than the frame keeps its file name.
test_title_draws_letters_above_ascii
    A name with accented and wide letters is on the screen whole, a wide
    character in two cells.
"""
import os

import pytest

import gui_owner as owner_api
import wpe_driver as drv
from conftest import XWPE_BIN  # noqa: F401  (the layer's binary)

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from edit_model.gui_session import GuiEditSession  # noqa: E402

LONG_NAME = "name_to_keep_in_the_title.c"
# The graphical window is 128 cells wide, so its frame's room is 112.  The
# last folder is the width that makes ".../<folder>/<name>" exactly 113 cells:
# with the room right the title is "~/.../<name>", and a room one cell wider
# would bring the folder in, so the row tells a room that is a cell off.
GRID_ROOM = 112
LAST_FOLDER = "z" * (GRID_ROOM + 1 - len(".../") - len("/") - len(LONG_NAME))
FOLDERS = ["folder_%02d_abcdefghij" % n for n in range(6)] + [LAST_FOLDER]
ACCENT_NAME = "ñandú-日本語.c"
ROOM_LESS_THAN_FRAME = 15
WIDE_CELLS = 2
LONG_PATH_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
                 "XWPE_TEST_FILE": os.path.join(*(FOLDERS + [LONG_NAME]))}
ACCENT_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
              "XWPE_TEST_FILE": ACCENT_NAME}


def _room(dump):
    """The cells of the top window's title room, from where its frame is."""
    view = dump.win.view
    return view[5] - view[3] - ROOM_LESS_THAN_FRAME


@pytest.mark.parametrize("xwpe", [LONG_PATH_ROW], indirect=True)
def test_long_path_title_keeps_the_file_name(xwpe, tmp_path):
    """The title read from the drawn cells is the oracle's fit of the file's
    path to the frame's room, and ends with the file name."""
    drv.fit_set_home(str(tmp_path))
    try:
        dump = GuiEditSession(xwpe, LONG_NAME).last
        want = drv.fit_path(os.path.realpath(xwpe.srcfile), _room(dump))
        got = dump.frame_title(dump.top)
        one_more = drv.fit_path(os.path.realpath(xwpe.srcfile), _room(dump) + 1)
        assert want.cut, "the premise: the path fits, there is nothing to cut"
        assert one_more.text != want.text, (
            "the premise: a room of one cell more gives the same title, so a "
            "row cannot tell the room: %r" % want.text)
        assert got == want.text, "title %r, the fit gives %r" % (got, want.text)
        assert got.endswith(LONG_NAME), "the file name is gone: %r" % got
    finally:
        drv.fit_set_home(None)


@pytest.mark.parametrize("xwpe", [ACCENT_ROW], indirect=True)
def test_title_draws_letters_above_ascii(xwpe, tmp_path):
    """The name with letters above ASCII is in the cells whole, and the wide
    characters take two columns each."""
    drv.fit_set_home(str(tmp_path))
    try:
        dump = GuiEditSession(xwpe, ACCENT_NAME).last
        got = dump.frame_title(dump.top)
        assert got == ACCENT_NAME, "the cells hold %r" % got
        columns = {char: at for at, char in dump.screen_cells(dump.win.view[2])}
        assert columns["本"] - columns["日"] == WIDE_CELLS, "a wide character is not two cells"
    finally:
        drv.fit_set_home(None)
