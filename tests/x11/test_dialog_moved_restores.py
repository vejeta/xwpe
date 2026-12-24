"""A dialog moved over the windows gives back what it covered (X11).

Find is opened, moved one row down with Alt-F2 and Down, moved one row up again, and closed with Esc.  The
window under it is drawn from its text at each step, so no cell of the box stays behind: the picture of the
text area at the end is the picture before the box was opened.  The scroll bar under the text is left out:
the ends of its slider are drawn again with another shade of one pixel after any dialog.

The Wayland twin runs the body of this module (tests/wayland/test_dialog_moved_restores.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_dialog_moved_restores.py
"""
import time

from PIL import ImageChops

from conftest import wait_for

BODY = "".join("int f%d(int x) { return x * %d; }\n" % (i, i) for i in range(12))
MOVE_SETTLE_S = 1.0
SETTLE_TRIES = 20
SETTLE_POLL_S = 0.5
TEXT_AREA_BOTTOM_PX = 500       # the picture above the bar under the text: the compared rows


def _text_area(xwpe):
    shot = xwpe.screenshot()
    return shot.crop((0, 0, shot.width, TEXT_AREA_BOTTOM_PX))


def _settled(xwpe):
    """The picture once the editor has stopped drawing: two in a row alike (typed text arrives late)."""
    last = _text_area(xwpe)
    for _ in range(SETTLE_TRIES):
        time.sleep(SETTLE_POLL_S)
        now = _text_area(xwpe)
        if ImageChops.difference(last, now).getbbox() is None:
            return now
        last = now
    return last


def _move(xwpe, direction):
    xwpe.key("alt+F2", delay=MOVE_SETTLE_S)
    xwpe.key(direction, delay=MOVE_SETTLE_S)
    xwpe.key("Return", delay=MOVE_SETTLE_S)


# @scenario SC-dialog-move-restore-01
def test_a_dialog_moved_down_and_up_leaves_nothing_of_its_places(xwpe):
    xwpe.type(BODY)
    xwpe.key("ctrl+Home")
    wait_for(lambda: xwpe.proc.poll() is None, "the editor to be alive", 3.0)
    before = _settled(xwpe)
    xwpe.menu("s", "f")
    xwpe.key("Tab", delay=MOVE_SETTLE_S)           # off the text entry, which takes the keys it knows
    _move(xwpe, "Down")
    _move(xwpe, "Up")
    xwpe.key("Escape", delay=MOVE_SETTLE_S)
    after = _settled(xwpe)
    assert before.size == after.size
    assert ImageChops.difference(before, after).getbbox() is None, \
        "something of the dialog stayed on the screen at %r" % (ImageChops.difference(before, after).getbbox(),)
