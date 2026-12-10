"""The rows below a comment opened after a character constant, as the X11
editor draws them.

The pyte sibling (tests/test_syntax_row_owner.py) reads the colour of each
cell the terminal paints.  This one proves the colour reaches the screen of
the graphical backend: a painter and a scan that hands a row's state to the
next row are the same walk, so the rows below `char q = '"'; /* opened` are
painted as comment.

Method: the same text is drawn three times.  A is the case.  B is the
reference, a first row that opens the comment with no character constant
(`'1'` for `'"'`, one glyph of difference), so every row below is a comment.
C closes the comment on its row, so every row below is code.  The rows below
hold most of the picture: A must equal B up to the one glyph and must differ
from C by a whole page of text.  A scan blind to the constant would make A
look like C.
"""
import os
import shutil

from conftest import (
    HERE, WINDOW_GONE_S, _find_xwpe_window, _force_window_geometry,
    _window_ids, launch_editor, XwpeSession,
)
from gui_owner import wait_for

SYNTAX_DEF = os.path.normpath(os.path.join(HERE, "..", "..", "syntax_def"))
TEXT_BAND = (0, 70, 1024, 680)
BELOW_ROWS = ["  below words here and more words %d int a = 1; return 0;\n" % n
              for n in range(18)]
PAINT_S = 20                # the longest a file takes to be drawn
BLANK_COLOURS = 12          # distinct colours a drawn text has above a blank window
ONE_GLYPH_PIXELS = 150     # the glyph that differs between A and B, and no more
PAGE_OF_TEXT_PIXELS = 1500  # what a page of text painted the other colour is


def _text(first_row):
    """The file: the plain row, the case's first row, then the rows below."""
    return "int plain = 1;\n" + first_row + "\n" + "".join(BELOW_ROWS)


def _launch(owner, request, tmp_path, text):
    """Start xwpe on tmp_path/t.c holding TEXT, with this tree's syntax_def."""
    xd = tmp_path / ".xwpe"
    xd.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(SYNTAX_DEF, str(xd / "syntax_def"))
    src = tmp_path / "t.c"
    src.write_text(text)
    owned = launch_editor(owner, tmp_path, request, [str(src)])
    win = _find_xwpe_window()
    assert win, "xwpe window did not appear"
    _force_window_geometry(win)
    session = XwpeSession(owned.proc, win, owned)
    session.srcfile = str(src)
    session.focus()
    wait_for(lambda: _text_is_drawn(session), "the file to be drawn", PAINT_S,
             state_fn=lambda: _text_is_drawn(session))
    return session


def _text_is_drawn(session):
    """Whether the text band holds more than a blank window's colours."""
    colours = session.screenshot().crop(TEXT_BAND).getcolors(maxcolors=65536)
    return colours is not None and len(colours) > BLANK_COLOURS


def _close(session):
    """End the editor and wait for its window to leave the display."""
    session.owned.end()
    wait_for(lambda: not _window_ids(),
             "the ended editor's window to leave the display", WINDOW_GONE_S,
             state_fn=_window_ids)


def _band_of(owner, request, tmp_path, name, first_row):
    """The text band of the editor drawing the file with FIRST_ROW."""
    folder = tmp_path / name
    folder.mkdir()
    session = _launch(owner, request, folder, _text(first_row))
    try:
        return session.screenshot().crop(TEXT_BAND)
    finally:
        _close(session)


def _colour_changed(img_a, img_b, thresh=60):
    """Pixels whose colour differs by more than THRESH in any channel."""
    from PIL import ImageChops
    diff = ImageChops.difference(img_a, img_b)
    r, g, b = diff.split()
    peak = ImageChops.lighter(ImageChops.lighter(r, g), b)
    return peak.point(lambda p: 255 if p > thresh else 0).histogram()[255]


# @scenario SC-synrow-R1x
def test_rows_below_a_comment_after_a_quote_constant_are_comment(
        xserver, gui_owner, request, tmp_path):
    case = _band_of(gui_owner, request, tmp_path, "case",
                    "char q = '\"'; /* opened")
    comment = _band_of(gui_owner, request, tmp_path, "comment",
                       "char q = '1'; /* opened")
    code = _band_of(gui_owner, request, tmp_path, "code",
                    "char q = '\"'; /* opened */")
    near = _colour_changed(case, comment)
    far = _colour_changed(case, code)
    apart = _colour_changed(comment, code)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the closed comment is drawn like the open one (%d changed pixels): "
        "the reference cannot tell a comment from code" % apart)
    assert near < ONE_GLYPH_PIXELS, (
        "the rows below `char q = '\"'; /* opened` are not drawn as a "
        "comment: %d pixels differ from the reference, %d from code"
        % (near, far))
