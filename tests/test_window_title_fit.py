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
from edit_model.oracle import F3, EditSession         # noqa: E402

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


# Two windows of files named main.c in sibling folders.  The folder the two
# share is wider than the room of a 40-column window, so each path is cut to
# its file name and nothing else unless the fit is told what sets the two
# apart: the folder named a or b, three segments from the end.
TWIN_COLS = 42                # narrower than 40 shows bare names, no folders
TWIN_ROOT = "common_root_folder"
TWIN_SHARED = "shared_library_folder"
TWIN_LEAF = "main.c"
TWIN_KEEP_TAIL = 3            # main.c, the shared folder, a or b
NARROW_COLS = 40
ALT_W = "\033w"
WINDOW_TILE = "t"
WINDOW_CLOSE = "c"
PIPE_FAULT = {"XWPE_TEST_FAULT": "window-from-pipe:1"}
PIPE_MARK = " [pipe]"
PIPE_COLS = 60
PIPE_NARROW_COLS = 36         # room 20: a third of it is narrower than the mark
PIPE_NAME = "start_" + "m" * 50 + "_end.c"      # 62 cells, the room is 44
TAB_NAME = "a\tb.c"
TAB_SHOWN = "a^Ib.c"
RESIZE_WIDE, RESIZE_NARROW = 120, 60
RESIZE_ROWS = 30
ROOM_FROM_COLS = 16           # a maximised window: room = columns - 16


def _twin_path(tmp_path, side):
    return os.path.join(os.path.realpath(str(tmp_path)), TWIN_ROOT, side, TWIN_SHARED,
                        TWIN_LEAF)


def _twin_session(tmp_path):
    """The editor on <root>/a/<shared>/main.c and <root>/b/<shared>/main.c,
    tiled."""
    for side in ("a", "b"):
        os.makedirs(os.path.join(str(tmp_path), TWIN_ROOT, side, TWIN_SHARED))
        with open(os.path.join(str(tmp_path), TWIN_ROOT, side, TWIN_SHARED, TWIN_LEAF),
                  "wb") as fh:
            fh.write(SEED)
    drv.fit_set_home(str(tmp_path))
    s = EditSession(str(tmp_path), SEED,
                    filename=os.path.join(TWIN_ROOT, "a", TWIN_SHARED, TWIN_LEAF),
                    cols=TWIN_COLS,
                    more_files=[os.path.join(TWIN_ROOT, "b", TWIN_SHARED, TWIN_LEAF)])
    s.send([ALT_W])
    s.send([WINDOW_TILE])
    return s


def _titles(session):
    """The titles of the two tiled windows, 1 then 2, as the screen has them."""
    dump = session.last
    return [dump.frame_title(n) for n in sorted(dump.windows) if n > 0]


# @scenario SC-test-paths-03
def test_two_same_named_files_get_different_titles(tmp_path):
    """Two windows of files named main.c in sibling folders, tiled to 40
    columns: each title keeps the folder that sets it apart (a or b), so the
    two do not read alike.  Red when the fit is not told which folders tell
    the paths apart: both read .../main.c."""
    try:
        with _twin_session(tmp_path) as s:
            top = s.last.windows[s.last.top]
            room = top.view[5] - top.view[3] - ROOM_LESS_THAN_FRAME
            want = [drv.fit_path(_twin_path(tmp_path, side), room, TWIN_KEEP_TAIL).text
                    for side in ("a", "b")]
            plain = drv.fit_path(_twin_path(tmp_path, "a"), room, 0).text
            assert plain == drv.fit_path(_twin_path(tmp_path, "b"), room, 0).text, (
                "the premise: the natural fit already tells them apart: %r" % plain)
            got = _titles(s)
            assert got == want, "titles %r, the fit gives %r" % (got, want)
            assert got[0] != got[1], "the two titles read alike: %r" % got
            assert "a/" in got[0] and "b/" in got[1], "the folders are gone: %r" % got
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
def test_closing_the_twin_gives_the_plain_title_back(tmp_path):
    """Closing the second main.c leaves the first alone with that name: its
    title is the fit of its path with nothing to tell apart.  Red when the
    folder kept for the twin stays after the twin is gone."""
    try:
        with _twin_session(tmp_path) as s:
            s.send([ALT_W])
            s.send([WINDOW_CLOSE])
            dump = s.last
            assert [n for n in dump.windows if n > 0] == [1], (
                "the premise: the twin is still open: %r" % sorted(dump.windows))
            view = dump.windows[1].view
            room = view[5] - view[3] - ROOM_LESS_THAN_FRAME
            want = drv.fit_path(_twin_path(tmp_path, "a"), room, 0)
            got = dump.frame_title(1)
            assert got == want.text, "title %r, the fit gives %r" % (got, want.text)
    finally:
        drv.fit_set_home(None)


OTHER_FILE = "other.c"
ENTER = "\r"
THREE_TILE_COLS = 2 * TWIN_COLS     # three tiles: two side by side over the third


def _make_twin(tmp_path, side):
    """<root>/<side>/<shared>/main.c on disk; returns its path from @tmp_path."""
    folder = os.path.join(str(tmp_path), TWIN_ROOT, side, TWIN_SHARED)
    os.makedirs(folder)
    with open(os.path.join(folder, TWIN_LEAF), "wb") as fh:
        fh.write(SEED)
    return os.path.join(TWIN_ROOT, side, TWIN_SHARED, TWIN_LEAF)


def _room_of_window(dump, n):
    view = dump.windows[n].view
    return view[5] - view[3] - ROOM_LESS_THAN_FRAME


# @scenario SC-test-paths-03
def test_opening_a_twin_redraws_the_other_title(tmp_path):
    """main.c of folder a and other.c are tiled; the user opens main.c of
    folder b with F3.  Window 1, which is neither the new window nor the one
    that was on top, now shares its file name: its title shows the folder
    that tells it apart at once, without the user going to it.  Red when only
    the new window and the one it covered are drawn: window 1 keeps the title
    it had before the twin came."""
    a = _make_twin(tmp_path, "a")
    b = _make_twin(tmp_path, "b")
    with open(os.path.join(str(tmp_path), OTHER_FILE), "wb") as fh:
        fh.write(SEED)
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=a, cols=TWIN_COLS,
                         more_files=[OTHER_FILE]) as s:
            s.send([ALT_W])
            s.send([WINDOW_TILE])
            room = _room_of_window(s.last, 1)
            alone = drv.fit_path(_twin_path(tmp_path, "a"), room, 0).text
            assert s.last.frame_title(1) == alone, (
                "the premise: window 1 alone: %r" % s.last.frame_title(1))
            s.send([F3])
            s.send(list(b) + [ENTER])
            dump = s.send([ENTER])
            # The File Manager stays open under the new window, over other.c.
            assert dump.top not in (1, 2) and dump.frame_title(dump.top) == TWIN_LEAF, (
                "the premise: b's main.c is open on top: %r %r"
                % (dump.top, sorted(dump.windows)))
            want = drv.fit_path(_twin_path(tmp_path, "a"), room, TWIN_KEEP_TAIL).text
            assert want != alone, "the premise: the twin changes nothing: %r" % want
            got = dump.frame_title(1)
            assert got == want, "window 1 reads %r, the fit with its twin gives %r" % (got, want)
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
def test_closing_a_twin_under_another_window_redraws_the_other(tmp_path):
    """main.c of folder a, other.c and main.c of folder b are tiled; the
    user closes b's main.c and other.c comes on top.  Window 1 no longer
    shares its file name: its title goes back to the plain fit at once.  Red
    when only the new top window is drawn: what was under the closed window
    comes back as it was, window 1 still naming the folder of a twin that is
    gone."""
    a = _make_twin(tmp_path, "a")
    b = _make_twin(tmp_path, "b")
    with open(os.path.join(str(tmp_path), OTHER_FILE), "wb") as fh:
        fh.write(SEED)
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=a, cols=THREE_TILE_COLS,
                         more_files=[OTHER_FILE, b]) as s:
            s.send([ALT_W])
            s.send([WINDOW_TILE])
            room = _room_of_window(s.last, 1)
            twin = drv.fit_path(_twin_path(tmp_path, "a"), room, TWIN_KEEP_TAIL).text
            assert s.last.frame_title(1) == twin, (
                "the premise: window 1 has its twin: %r" % s.last.frame_title(1))
            s.send([ALT_W])
            dump = s.send([WINDOW_CLOSE])
            assert sorted(n for n in dump.windows if n > 0) == [1, 2] and dump.top == 2, (
                "the premise: other.c is on top of window 1: %r" % sorted(dump.windows))
            want = drv.fit_path(_twin_path(tmp_path, "a"), _room_of_window(dump, 1), 0).text
            assert want != twin, "the premise: the twin changed nothing: %r %r" % (
                want, {n: w.view for n, w in dump.windows.items()})
            got = dump.frame_title(1)
            assert got == want, "window 1 reads %r, the plain fit gives %r" % (got, want)
    finally:
        drv.fit_set_home(None)


ALT_F = "\033f"
SAVE_AS = "a"
# Options2 with syntax colours off: the Borland keys and the defaults but
# for ED_SYNTAX_HIGHLIGHT (0x08), whose Save As redraws every window anyway.
OPTIONS2_NO_COLOURS = 144


# @scenario SC-test-paths-03
def test_saving_as_a_twin_redraws_the_other_title(tmp_path):
    """main.c of folder a and other.c are tiled, syntax colours off; the user
    saves other.c as main.c in folder b.  Window 1 now shares its file name:
    its title shows the folder that tells it apart at once.  Red when only the
    renamed window is drawn again: window 1 keeps the title it had alone."""
    a = _make_twin(tmp_path, "a")
    os.makedirs(os.path.join(str(tmp_path), TWIN_ROOT, "b", TWIN_SHARED))
    b = os.path.join(TWIN_ROOT, "b", TWIN_SHARED, TWIN_LEAF)
    with open(os.path.join(str(tmp_path), OTHER_FILE), "wb") as fh:
        fh.write(SEED)
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=a, cols=TWIN_COLS,
                         more_files=[OTHER_FILE],
                         xwperc="[General]\nOptions2 : %d\n" % OPTIONS2_NO_COLOURS) as s:
            s.send([ALT_W])
            s.send([WINDOW_TILE])
            room = _room_of_window(s.last, 1)
            alone = drv.fit_path(_twin_path(tmp_path, "a"), room, 0).text
            assert s.last.frame_title(1) == alone, (
                "the premise: window 1 alone: %r" % s.last.frame_title(1))
            s.send([ALT_F, SAVE_AS])
            # The first Enter takes the File Manager into b's folder, the
            # second saves under the name left in the field, as for F3.
            s.send(list(b) + [ENTER])
            dump = s.send([ENTER])
            assert os.path.exists(os.path.join(str(tmp_path), b)), (
                "the premise: Save As wrote b's main.c")
            assert dump.top == 2 and dump.frame_title(2).endswith(TWIN_LEAF), (
                "the premise: window 2 is b's main.c on top: %r %r"
                % (dump.top, dump.frame_title(2)))
            want = drv.fit_path(_twin_path(tmp_path, "a"), room, TWIN_KEEP_TAIL).text
            got = dump.frame_title(1)
            assert got == want, "window 1 reads %r, the fit with its twin gives %r" % (got, want)
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
@pytest.mark.parametrize("cols", [PIPE_COLS, PIPE_NARROW_COLS])
def test_pipe_mark_survives_a_long_name(tmp_path, cols):
    """A window from a pipe with a long name: the title ends in [pipe] whole
    and the name gives way to it.  Red when the mark is part of the name the
    frame cuts: the cut keeps the name's end and the mark only while the room
    leaves a third of it for them (60 columns, where the cut is in the wrong
    place); at 36 columns the cut lands inside the mark."""
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=PIPE_NAME, cols=cols,
                         env_extra=PIPE_FAULT) as s:
            room = _room(s.last)
            want = drv.fit_line(room, [(drv.FIT_PATH, PIPE_NAME, 0),
                                       (drv.FIT_KEEP, PIPE_MARK, 0)])
            got = _shown(s)
            assert want.cut, "the premise: the title fits, there is nothing to cut"
            assert got.endswith("[pipe]"), "the mark is gone: %r" % got
            assert got == want.text, "title %r, the fit gives %r" % (got, want.text)
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
def test_name_wider_than_the_window_keeps_both_ends(tmp_path):
    """A file name of 90 cells in a 40 column window: the title is its start,
    the mark and its end, as the oracle gives, and the end of the name is
    there.  Red when a name wider than the room is cut to its start."""
    name = "start_" + "m" * 78 + "_end.c"
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=name, cols=NARROW_COLS) as s:
            room = _room(s.last)
            want = drv.fit_path(name, room)
            got = _shown(s)
            assert want.cut and want.cells == room, "the premise: %r" % want.text
            assert got == want.text, "title %r, the fit gives %r" % (got, want.text)
            assert got.endswith("_end.c"), "the end of the name is gone: %r" % got
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
def test_title_follows_a_resize(tmp_path):
    """The window is 120 columns wide, then 60, then 120 again: the title is
    the whole path, the path cut with the file name kept, the whole path
    again, each as the oracle gives for that width.  Red when the title is
    fitted once, when the window opens."""
    try:
        folders = _folders()
        os.makedirs(os.path.join(str(tmp_path), *folders))
        rel = os.path.join(*(folders + [LONG_NAME]))
        drv.fit_set_home(str(tmp_path))
        path = os.path.join(os.path.realpath(str(tmp_path)), rel)
        with drv.WpeSession(str(tmp_path), SEED, filename=rel, cols=RESIZE_WIDE,
                            rows=RESIZE_ROWS) as w:
            seen = []
            for cols in (RESIZE_WIDE, RESIZE_NARROW, RESIZE_WIDE):
                if cols != RESIZE_WIDE or seen:
                    w.resize(cols, RESIZE_ROWS, delay=1.0)
                want = drv.fit_path(path, cols - ROOM_FROM_COLS)
                got = drv.active_window_title(w.display()).text
                seen.append((cols, got, want.text, want.cut))
            assert [s[1] == s[2] for s in seen] == [True] * len(seen), seen
            assert seen[1][3], "the premise: 60 columns do not hold the path: %r" % (seen,)
            assert seen[1][1].endswith(LONG_NAME), seen
            assert seen[1][1] != seen[0][1] and seen[2][1] == seen[0][1], seen
    finally:
        drv.fit_set_home(None)


# A project file whose name is wider than the question's frame: the folder's
# Project key puts the question "Command from <file>" up before F9 builds.
BOX_WORDS = "Command from "
BOX_COLS = 100
BOX_ROWS = 40
BOX_ROOM = 63                 # the box is 76 wide: room = 76 - 13
BOX_WAIT_S = 12
PROJECT_STEM = "project_" + "p" * 80
F9 = "\033[20~"
ESC = "\033"


# @scenario SC-test-paths-03
def test_command_box_title_keeps_the_file_name(tmp_path):
    """The question a folder's project file puts up names the file in its
    title; a name wider than the frame keeps its start and its end as the
    oracle gives, so the .prj the user must recognise is there.  Red when
    the title is cut as plain words: the end, the file's own name, goes."""
    project = PROJECT_STEM + ".prj"
    with open(os.path.join(str(tmp_path), project), "w") as fh:
        fh.write("#\n# xwpe - project-file: %s\nCMP=\tgcc\nCMPFLAGS=\t-g\n"
                 "EXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tt.c \n" % project)
    with open(os.path.join(str(tmp_path), "xwperc"), "w") as fh:
        fh.write("[Programming]\nProject : %s\n" % project)
    drv.fit_set_home(str(tmp_path))
    try:
        with drv.WpeSession(str(tmp_path), SEED, filename="t.c", wait=2.0,
                            cols=BOX_COLS, rows=BOX_ROWS) as w:
            w.key(F9, delay=1.0)
            assert drv.wait_screen(w, BOX_WORDS, tmo=BOX_WAIT_S), "the question did not come up"
            row = next(r for r in w.display() if BOX_WORDS in r)
            w.key(ESC, delay=0.5)
        want = drv.fit_line(BOX_ROOM, [(drv.FIT_KEEP, BOX_WORDS, 0),
                                       (drv.FIT_PATH, project, 0)])
        assert want.cut, "the premise: the title fits, there is nothing to cut"
        assert want.text in row, "title row %r, the fit gives %r" % (row, want.text)
        assert want.text.endswith(".prj"), want.text
    finally:
        drv.fit_set_home(None)


# @scenario SC-test-paths-03
def test_name_with_a_tab_shows_the_tab(tmp_path):
    """A file named a<TAB>b.c: the title writes the tab as ^I, and no control
    byte is on the screen.  Red when the frame draws the name's bytes."""
    drv.fit_set_home(str(tmp_path))
    try:
        with EditSession(str(tmp_path), SEED, filename=TAB_NAME, cols=WIDTHS[0]) as s:
            got = _shown(s)
            assert got == TAB_SHOWN, "title %r, the name written out is %r" % (got, TAB_SHOWN)
            assert "\t" not in "".join(s.display()), "a tab reached the screen"
    finally:
        drv.fit_set_home(None)
