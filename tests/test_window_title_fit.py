"""The title of a window keeps what the reader needs when it does not fit.

A window's title is the path of its file.  Wider than the frame it used to be
cut at the byte `width - 17` with three dots: the file name, the part the
reader needs, was the part that went, a cut could split a letter, and a letter
above ASCII was drawn as blanks.  The frame now asks the fit owner (we_fit.c)
for the title and draws it a character at a time (e_pr_text): the file name
and the folders next to it stay, `...` stands for the folders left out, `~`
for the home folder, and a name with accented or wide letters is drawn whole.

Every row reads the title from the screen, as the user sees it, and compares
it with the oracle of tests/wpe_driver.py (fit_path) for the room the frame
has: (xe - xa) - 15 cells with a window number, the cell before the number
being the title's own blank.  The same rows run on the graphical editors from
the dump's screen rows (tests/x11/test_window_title_fit.py and its twin).

Run: WPE_BIN=$PWD/wpe pytest tests/test_window_title_fit.py
"""
import os

import pytest

pytest.importorskip("pyte")

import wpe_driver as drv                              # noqa: E402
from edit_model.oracle import EditSession             # noqa: E402

SEED = b"int main(void) { return 0; }\n"
WIDTHS = [80, 120]
# The room of a frame with a window number, as the design counts it: the text
# starts 7 cells right of the left corner and ends one cell before the number
# (7 left of the right corner), the blank after it being that cell.
ROOM_LESS_THAN_FRAME = 15
FOLDER_COUNT = 7
FOLDER_FORM = "folder_%02d_abcdefghij"      # 20 bytes: 7 of them pass 140
LONG_NAME = "name_to_keep_in_the_title.c"
WORD_FOLDERS = ["año_ñandú_número", "日本語の名前", "señal_ñoño_cañón",
                "名前のフォルダー", "añoñá_número_largo", "日本語_ñ"]
# A file name of 130 cells: wider than either frame, so the title is its start
# and end with the mark between, and takes the whole room.
WIDE_NAME = "start_" + "m" * 118 + "_end.c"
ACCENT_NAME = "ñandú-日本語.c"
NUMBER_COL_FROM_RIGHT = 7
# One letter only once, so its column is the title's first cell.
SHORT_NAME = "short.c"


def _folders():
    return [FOLDER_FORM % n for n in range(FOLDER_COUNT)]


def _start(tmp_path, folders, leaf, cols):
    """The editor on @leaf inside the nested @folders of @tmp_path, with the
    folders made; the HOME of the editor is @tmp_path, so the oracle's home is
    too.  Returns (session, the file's absolute path)."""
    os.makedirs(os.path.join(str(tmp_path), *folders))
    rel = os.path.join(*(folders + [leaf]))
    drv.fit_set_home(str(tmp_path))
    session = EditSession(str(tmp_path), SEED, filename=rel, cols=cols)
    return session, os.path.join(os.path.realpath(str(tmp_path)), rel)


def _room(dump):
    """The cells of the top window's title room, from where its frame is."""
    view = dump.win.view
    return view[5] - view[3] - ROOM_LESS_THAN_FRAME


def _shown(session):
    """The title of the active window as the screen draws it."""
    return drv.active_window_title(session.display()).text


# @scenario SC-test-paths-03
@pytest.mark.parametrize("cols", WIDTHS)
def test_long_path_title_keeps_the_file_name(tmp_path, cols):
    """A path far wider than the frame keeps its file name: the title is what
    the oracle gives for the frame's room and ends with the name.  Red when
    the frame keeps the start of the path and loses the end."""
    try:
        s, path = _start(tmp_path, _folders(), LONG_NAME, cols)
        with s:
            want = drv.fit_path(path, _room(s.last))
            assert want.cut, "the premise: the path fits, there is nothing to cut"
            got = _shown(s)
            assert got == want.text, "title %r, the fit gives %r" % (got, want.text)
            assert got.endswith(LONG_NAME), "the file name is gone: %r" % got
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
@pytest.mark.parametrize("cols", WIDTHS)
def test_cut_title_does_not_touch_the_window_number(tmp_path, cols):
    """A cut title ends one cell before the window number: that cell is the
    title's blank and the number is drawn.  Red when the title is given a
    room that includes the number's cell."""
    drv.fit_set_home(str(tmp_path))
    try:
        # A name wider than the frame is cut in its middle to exactly the
        # room, whatever the room is: the title fills it to the last cell.
        with EditSession(str(tmp_path), SEED, filename=WIDE_NAME, cols=cols) as s:
            d = s.last
            top, view = d.top, d.win.view
            cells = dict(d.screen_cells(view[2]))
            before = cells.get(view[5] - NUMBER_COL_FROM_RIGHT - 1)
            want = drv.fit_path(WIDE_NAME, _room(d))
            assert want.cut and want.cells == _room(d), (
                "the premise: the title does not fill the room: %r" % want.text)
            assert before == " ", "the cell before the number is %r, not blank" % before
            assert d.frame_number(top) == str(top), (
                "the number %d is not drawn: %r" % (top, d.frame_number(top)))
            assert _shown(s) == want.text, "title %r, the fit gives %r" % (_shown(s), want.text)
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
@pytest.mark.parametrize("cols", WIDTHS)
def test_title_draws_letters_above_ascii(tmp_path, cols):
    """A name with letters above ASCII and wide characters, that fits, is on
    the screen whole, a wide character in two cells.  Red when the frame
    draws a byte to a cell: the letters turn into blanks."""
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=ACCENT_NAME, cols=cols) as s:
            d = s.last
            assert _shown(s) == ACCENT_NAME, "the screen shows %r" % _shown(s)
            assert d.frame_title(d.top) == ACCENT_NAME, (
                "the dump's cells hold %r" % d.frame_title(d.top))
            columns = {char: at for at, char in d.screen_cells(d.win.view[2])}
            assert columns["本"] - columns["日"] == 2, "a wide character is not two cells"
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
@pytest.mark.parametrize("cols", WIDTHS)
def test_long_utf8_path_title_is_cut_between_letters(tmp_path, cols):
    """A path of two-byte and wide folders, far wider than the frame, is the
    oracle's title and every cell is a whole character, none a half letter
    or a replacement.  Red when the room is counted in bytes."""
    try:
        s, path = _start(tmp_path, WORD_FOLDERS, ACCENT_NAME, cols)
        with s:
            want = drv.fit_path(path, _room(s.last))
            assert want.cut, "the premise: the path fits, there is nothing to cut"
            got = _shown(s)
            assert got == want.text, "title %r, the fit gives %r" % (got, want.text)
            assert got.endswith(ACCENT_NAME), "the name is cut: %r" % got
            assert "�" not in got and "?" not in got, "half a letter: %r" % got
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
@pytest.mark.parametrize("cols", WIDTHS)
def test_title_that_fits_stays_centred_over_the_frame(tmp_path, cols):
    """A short name that fits its room is drawn where it always was: centred
    over the frame, its first cell at (left + right - cells) / 2.  Red when
    every title starts at the room's first cell."""
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=SHORT_NAME, cols=cols) as s:
            d = s.last
            top, left, right = d.win.view[2], d.win.view[3], d.win.view[5]
            assert d.frame_title(d.top) == SHORT_NAME, (
                "the premise: the name is the title: %r" % d.frame_title(d.top))
            columns = {char: at for at, char in d.screen_cells(top)}
            want = (left + right - len(SHORT_NAME)) // 2
            assert columns[SHORT_NAME[0]] == want, (
                "the title starts at column %d, centred it starts at %d"
                % (columns[SHORT_NAME[0]], want))
    finally:
        drv.fit_set_home(None)
