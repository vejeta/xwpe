"""Resizing the X11 window re-lays-out the editor and never crashes.

X11 handles resize in its ConfigureNotify handler (drain to the final size,
re-fit the grid, re-lay-out, repaint).  This drives a shrink/grow sweep of the
xwpe window, including a deep shrink where the bottom key-hint bar no longer
fits (the case whose off-grid extbyte write corrupted the heap on Wayland and
was latent here) -- xwpe must survive every size.

This is also the safety net for refactoring the (duplicated) ConfigureNotify
handler: it fails if a resize stops re-laying-out or starts crashing.

The back buffer has one owner (we_xbackbuf.c).  The editor has no buffer when
Xft finds no font (it then draws with the core font straight on the window) or
when the build has no Xft at all; the same sweep runs in that state too.
"""
import os
import time

import pytest

from conftest import HERE, wait_for
from resize_owner import assert_grids_moved, make_the_window_sizeable, send_size

# A fontconfig configuration with no font directory: Xft finds nothing, and
# the editor falls back to the core font.  Given to the editor only (the
# per-session environment), never to the X server or the test process.
NO_FONT_FONTCONFIG = os.path.join(HERE, "fontconfig-empty.conf")
NO_FONT_ENV = {"FONTCONFIG_FILE": NO_FONT_FONTCONFIG}

# The editor must still be running this long after its window is mapped: the
# first size the window manager gives it is what used to end it.
ALIVE_AFTER_MAP_S = 3.0
# A window the editor painted shows many pixels that are not the black of an
# unpainted one.
PAINTED_MIN_PIXELS = 2000
BLACK_LEVEL = 24


TRACE = "ui.trace"
# The sweep goes through many sizes of the grid; far fewer than that means the editor did not take them.
SWEEP_GRIDS_MIN = 8


def _sweep(xwpe, tmp_path):
    """Shrink deep and grow again twice, then settle at 1000x750, with a window the manager leaves to its size."""
    make_the_window_sizeable(xwpe)
    xwpe.key("i")  # ensure the editor has focus / is interactive
    for rep in range(2):
        for w in range(1000, 360, -24):        # shrink deep (bottom bar overflows)
            send_size(xwpe, w, int(w * 0.75))
            time.sleep(0.03)
        for w in range(360, 1000, 24):
            send_size(xwpe, w, int(w * 0.75))
            time.sleep(0.03)
        assert xwpe.proc.poll() is None, "xwpe died during X11 resize (rep %d)" % rep
    send_size(xwpe, 1000, 750)
    time.sleep(0.4)
    assert xwpe.proc.poll() is None, "xwpe died after X11 resize sweep"
    assert_grids_moved(str(tmp_path / TRACE), SWEEP_GRIDS_MIN)


def _painted_pixels(image):
    """How many pixels of the capture are not (nearly) black."""
    return sum(image.convert("L").histogram()[BLACK_LEVEL + 1:])


@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": TRACE}], indirect=True)
def test_x11_resize_sweep_survives(xwpe, tmp_path):
    _sweep(xwpe, tmp_path)


# The bottom row and a little more, in pixels: the core font is 13 high.
BOTTOM_BAND_PX = 20


def _bottom_band(xwpe):
    """The pixels of the bottom row."""
    shot = xwpe.screenshot().convert("RGB")
    return shot.crop((0, shot.height - BOTTOM_BAND_PX, shot.width, shot.height)).tobytes()


@pytest.mark.parametrize("xwpe", [NO_FONT_ENV], indirect=True)
def test_x11_bottom_row_keeps_no_outline_of_the_row_before(xwpe):
    """With the core font the bottom row's buttons have outlines.  An Undo with
    nothing to undo says so on that row; the next key brings the buttons back,
    with no line of the message through their words."""
    wait_for(lambda: _painted_pixels(xwpe.screenshot()) > PAINTED_MIN_PIXELS,
             "the core-font editor to paint its window", 10.0)
    xwpe.key("Right")
    before = _bottom_band(xwpe)
    xwpe.key("ctrl+u")
    wait_for(lambda: _bottom_band(xwpe) != before, "the message on the bottom row", 5.0)
    xwpe.key("Right")
    wait_for(lambda: _bottom_band(xwpe) == before, "the buttons as they were", 5.0)


# @scenario SC-x11-backbuf-01
@pytest.mark.parametrize("xwpe", [dict(NO_FONT_ENV, XWPE_UI_TRACE=TRACE)], indirect=True)
def test_x11_starts_and_survives_resize_without_an_xft_font(xwpe, tmp_path):
    """Xft finds no font, so the editor draws with the core font and has no
    back buffer.  It used to end at start-up with BadDrawable (a copy from
    pixmap 0) at the first size the window manager gave it, and on the first
    resize under any other.  Now it stays up after its window is mapped, paints
    the window, and survives the same sweep."""
    time.sleep(ALIVE_AFTER_MAP_S)
    assert xwpe.proc.poll() is None, \
        "xwpe ended within %.0f s of its window being mapped" % ALIVE_AFTER_MAP_S
    wait_for(lambda: _painted_pixels(xwpe.screenshot()) > PAINTED_MIN_PIXELS,
             "the core-font editor to paint its window", 10.0)
    _sweep(xwpe, tmp_path)
