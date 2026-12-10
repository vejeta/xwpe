"""The text band of the native Wayland editor drawing a source file, for the
Wayland twins of the syntax colour rows (tests/x11/test_syntax_*.py).

The X11 rows draw the same text three times and compare the pictures: the
case, a reference that must look the same up to a few glyphs, and a text that
must look different by a page of colour.  The pictures there are screenshots
of the editor's X window.  Here they are the frames the native backend dumps
(XWPE_WL_DUMP), so the colour is read where the Wayland backend wrote it.

The X11 modules cannot run under this directory's conftest (they use the X
window of the editor, which a Wayland editor does not have), so the rows are
written out here with the same texts and the same thresholds.
"""
import hashlib
import os
import shutil

from conftest import (
    HERE, WINDOW_S, _door_of, _load_ppm, _wait_dump_stopped, frame_dump_path,
    launch_editor,
)
from gui_owner import wait_for

SYNTAX_DEF = os.path.normpath(os.path.join(HERE, "..", "..", "syntax_def"))
TEXT_BAND = (0, 70, 1024, 680)
BELOW_ROWS = ["  below words here and more words %d int a = 1; return 0;\n" % n
              for n in range(18)]
PAINT_S = 20                # the longest a file takes to be drawn
BLANK_COLOURS = 12          # distinct colours a drawn text has above a blank window
ONE_GLYPH_PIXELS = 150      # the glyph that differs between A and B, and no more
PAGE_OF_TEXT_PIXELS = 1500  # what a page of text painted the other colour is


def _text(first_row):
    """The file: the plain row, the case's first row, then the rows below."""
    return "int plain = 1;\n" + first_row + "\n" + "".join(BELOW_ROWS)


def _text_is_drawn(dump):
    """Whether the text band of the last frame holds more than a blank
    window's colours."""
    if not os.path.exists(dump):
        return False
    colours = _load_ppm(dump).crop(TEXT_BAND).getcolors(maxcolors=65536)
    return colours is not None and len(colours) > BLANK_COLOURS


def _band_has_settled(dump):
    """An event function: true once the text band of the frame is the one it
    was at the previous poll, so a picture taken then is a complete one."""
    last = [None]

    def settled():
        if not os.path.exists(dump):
            return False
        now = hashlib.md5(_load_ppm(dump).crop(TEXT_BAND).tobytes()).digest()
        same = now == last[0]
        last[0] = now
        return same
    return settled


def _start(owner, compositor, request, folder, text):
    """Start the editor on folder/t.c holding TEXT with this tree's
    syntax_def, and wait until the text is drawn.  Return its record and
    the path of its frame dump."""
    xd = folder / ".xwpe"
    xd.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(SYNTAX_DEF, str(xd / "syntax_def"))
    src = folder / "t.c"
    src.write_text(text)
    dump = frame_dump_path(folder)
    door = _door_of(owner, compositor)
    owned = launch_editor(owner, folder, request, [str(src)])
    wait_for(lambda: door.weston_window() if os.path.exists(dump) else None,
             "weston's window and the first frame of the editor", WINDOW_S,
             state_fn=owned.log_text)
    wait_for(lambda: _text_is_drawn(dump), "the file to be drawn", PAINT_S,
             state_fn=owned.log_text)
    wait_for(_band_has_settled(dump), "the drawn text to stop changing", PAINT_S,
             state_fn=owned.log_text)
    return owned, dump


def band_of(owner, compositor, request, tmp_path, name, first_row):
    """The text band of the editor drawing the file with FIRST_ROW."""
    folder = tmp_path / name
    folder.mkdir()
    owned, dump = _start(owner, compositor, request, folder, _text(first_row))
    try:
        return _load_ppm(dump).crop(TEXT_BAND)
    finally:
        owned.end()
        _wait_dump_stopped(dump)


def colour_changed(img_a, img_b, thresh=60):
    """Pixels whose colour differs by more than THRESH in any channel."""
    from PIL import ImageChops
    diff = ImageChops.difference(img_a, img_b)
    r, g, b = diff.split()
    peak = ImageChops.lighter(ImageChops.lighter(r, g), b)
    return peak.point(lambda p: 255 if p > thresh else 0).histogram()[255]
