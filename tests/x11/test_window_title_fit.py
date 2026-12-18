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
test_two_same_named_files_get_different_titles
    Two windows of main.c from sibling folders each keep the folder that
    tells them apart.
test_closing_a_twin_under_another_window_redraws_the_other
    Closing one of them while a third window comes on top gives the other
    its plain title back at once.
test_title_follows_a_resize
    The title is fitted again whenever the window changes size.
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


# Two windows of files named main.c.  The folder above the leaf is wider than
# the room, and the root is so wide that the head of the fit takes nothing of
# the folder that tells the two apart.
TWIN_ROOT = "r" * 100
TWIN_SHARED = "s" * 110
TWIN_LEAF = "main.c"
TWIN_KEEP_TAIL = 3             # main.c, the shared folder, a or b
TWIN_A = os.path.join(TWIN_ROOT, "a", TWIN_SHARED, TWIN_LEAF)
TWIN_B = os.path.join(TWIN_ROOT, "b", TWIN_SHARED, TWIN_LEAF)
TWIN_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
            "XWPE_TEST_FILE": TWIN_A, "XWPE_TEST_ALSO": {TWIN_B: ""}}
ALT_W = "\033w"
WINDOW_TILE = "t"
# A path that the 128-cell window holds whole and a 70-cell one does not.
RESIZE_FOLDERS = ["folder_%02d_abcdefghij" % n for n in range(3)]
RESIZE_PATH = os.path.join(*(RESIZE_FOLDERS + [LONG_NAME]))
RESIZE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
              "XWPE_TEST_FILE": RESIZE_PATH}
WIDE_PX = (1024, 768)          # the size every graphical row starts at
NARROW_PX = (560, 560)
RESIZE_WAIT_S = 12
NEUTRAL_KEY = "\033"           # a key that changes nothing, to get a fresh dump


def _let_the_window_be_sized(xwpe):
    """The harness's window manager keeps an application window full-screen;
    a window it does not manage keeps the size it is given, as for a user."""
    if getattr(xwpe, "win", None) is None:
        return                               # Wayland: the editor is up
    door = xwpe.door
    door.tool("set_window", "--overrideredirect", "1", xwpe.win)
    door.tool("windowunmap", "--sync", xwpe.win)
    door.tool("windowmap", "--sync", xwpe.win)
    xwpe.focus()


def _size(xwpe, width, height):
    xwpe.door.resize(getattr(xwpe, "win", None) or xwpe.wid, width, height)


@pytest.mark.parametrize("xwpe", [TWIN_ROW], indirect=True)
def test_two_same_named_files_get_different_titles(xwpe, tmp_path):
    """Two windows of main.c tiled: each title, read from the drawn cells, is
    the oracle's fit with the folder that sets it apart, and the two differ."""
    drv.fit_set_home(str(tmp_path))
    try:
        ses = GuiEditSession(xwpe, TWIN_A)
        ses.send([ALT_W])
        dump = ses.send([WINDOW_TILE])
        home = os.path.realpath(str(tmp_path))
        paths = {1: os.path.join(home, TWIN_B), 2: os.path.join(home, TWIN_A)}
        assert sorted(n for n in dump.windows if n > 0) == [1, 2], sorted(dump.windows)
        for n, path in paths.items():
            plain = drv.fit_path(path, _room_of(dump, n), 0)
            twin = drv.fit_path(paths[3 - n], _room_of(dump, 3 - n), 0)
            assert plain.text == twin.text, (
                "the premise: the natural fit already tells them apart: %r" % plain.text)
            want = drv.fit_path(path, _room_of(dump, n), TWIN_KEEP_TAIL).text
            got = dump.frame_title(n)
            assert got == want, "window %d: title %r, the fit gives %r" % (n, got, want)
        assert dump.frame_title(1) != dump.frame_title(2), "the two titles read alike"
    finally:
        drv.fit_set_home(None)


OTHER_FILE = "other.c"
WINDOW_CLOSE = "c"
# main.c of folder a is window 1, other.c window 2 and main.c of folder b is
# window 3, on top; tiled, the first two side by side over the third.
CLOSE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
             "XWPE_TEST_FILE": TWIN_B,
             "XWPE_TEST_ALSO": {TWIN_A: "", OTHER_FILE: ""}}


@pytest.mark.parametrize("xwpe", [CLOSE_ROW], indirect=True)
def test_closing_a_twin_under_another_window_redraws_the_other(xwpe, tmp_path):
    """main.c of folder a, other.c and main.c of folder b are tiled; closing
    b's main.c brings other.c on top.  Window 1, read from the drawn cells,
    no longer shares its file name and gets the plain fit back at once."""
    drv.fit_set_home(str(tmp_path))
    try:
        ses = GuiEditSession(xwpe, TWIN_B)
        ses.send([ALT_W])
        dump = ses.send([WINDOW_TILE])
        # The fixture opens the files of XWPE_TEST_ALSO as ./<name>.
        path = os.path.join(os.path.realpath(str(tmp_path)), ".", TWIN_A)
        twin = drv.fit_path(path, _room_of(dump, 1), TWIN_KEEP_TAIL).text
        assert dump.frame_title(1) == twin, (
            "the premise: window 1 has its twin: %r" % dump.frame_title(1))
        ses.send([ALT_W])
        dump = ses.send([WINDOW_CLOSE])
        assert sorted(n for n in dump.windows if n > 0) == [1, 2] and dump.top == 2, (
            "the premise: other.c is on top of window 1: %r" % sorted(dump.windows))
        want = drv.fit_path(path, _room_of(dump, 1), 0).text
        assert want != twin, "the premise: the twin changed nothing: %r" % want
        got = dump.frame_title(1)
        assert got == want, "window 1 reads %r, the plain fit gives %r" % (got, want)
    finally:
        drv.fit_set_home(None)


def _room_of(dump, n):
    """The title room of window @n's frame, from where the dump has it."""
    view = dump.windows[n].view
    return view[5] - view[3] - ROOM_LESS_THAN_FRAME


def _dump_after_the_layout_changed(ses, before):
    """The dump of the first key at which the top window's right edge is no
    longer @before: the editor lays its windows out when it takes the new
    size, which a resize of the window does not announce with a key."""
    def laid_out():
        dump = ses.send([NEUTRAL_KEY])
        return dump if dump.windows[dump.top].view[5] != before else None

    return owner_api.wait_for(laid_out, "the editor to lay its windows out at the new size",
                              RESIZE_WAIT_S)


@pytest.mark.parametrize("xwpe", [RESIZE_ROW], indirect=True)
def test_title_follows_a_resize(xwpe, tmp_path):
    """The window is 1024 px wide, then 560, then 1024 again: the title read
    from the drawn cells is the whole path, the path cut with the file name
    kept, the whole path again, each as the oracle gives for that width."""
    drv.fit_set_home(str(tmp_path))
    try:
        ses = GuiEditSession(xwpe, RESIZE_PATH)
        _let_the_window_be_sized(xwpe)
        path = os.path.realpath(xwpe.srcfile)
        seen = []
        dump = ses.send([NEUTRAL_KEY])
        for size in (None, NARROW_PX, WIDE_PX):
            if size is not None:
                before = dump.windows[dump.top].view[5]
                _size(xwpe, size[0], size[1])
                dump = _dump_after_the_layout_changed(ses, before)
            want = drv.fit_path(path, _room_of(dump, dump.top))
            seen.append((dump.windows[dump.top].view[5], dump.frame_title(dump.top),
                         want.text, want.cut))
        assert [s[1] == s[2] for s in seen] == [True] * len(seen), seen
        assert seen[1][3] and not seen[0][3], "the premise: only the narrow window cuts: %r" % (seen,)
        assert seen[1][1].endswith(LONG_NAME), seen
        assert seen[2][1] == seen[0][1], seen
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
