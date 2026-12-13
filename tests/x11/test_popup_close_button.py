"""Popup close button for xwpe (X11/Xft) -- twin of tests/test_popup_close_button.py.

The wpe test pins the glyphs (close kept, maximize gone).  Here we verify the
behaviour that makes the modernized top-right [X] worth keeping: clicking it
dismisses the dialog, exactly like pressing Esc.  We locate the close glyph by
its red colour (so the test does not hard-code font metrics) and click it.
"""
from conftest import changed_pixels
from gui_owner import wait_for


def _find_close_x(img):
    """Pixel centroid of the red close glyph in a dialog's top border.

    The close box is the only red glyph along the top edge of a centred
    dialog; scanning a top band for red pixels finds it without assuming a
    cell size."""
    w, h = img.size
    px = img.load()
    pts = []
    for y in range(int(h * 0.10), int(h * 0.20)):
        for x in range(int(w * 0.30), int(w * 0.70)):
            r, g, b = px[x, y]
            if r > 140 and g < 80 and b < 80:
                pts.append((x, y))
    if not pts:
        return None
    return (sum(p[0] for p in pts) // len(pts),
            sum(p[1] for p in pts) // len(pts))


# Pixels a frame may differ from the editor's own and still be the editor.
SAME_AS_EDITOR_PIXELS = 1500
# Seconds (times the wait scale) the dialog is given to close after the click.
CLOSE_WAIT_S = 10


def _back_to_state(xwpe, seen):
    """What a timed-out wait for the editor to come back saw: the pixels the last frame differed by, the limit
    that counts as the editor, whether the dialog was still open, and whether the editor was still running."""
    last = seen.get("changed")
    if last is None:
        return "no frame was taken (editor running: %s)" % (xwpe.proc.poll() is None)
    return ("last frame differed from the editor by %d pixels (limit %d): the dialog was %s; frames taken %d; "
            "editor running: %s" % (last, SAME_AS_EDITOR_PIXELS,
                                    "still open" if last >= SAME_AS_EDITOR_PIXELS else "closed",
                                    seen.get("frames", 0), xwpe.proc.poll() is None))


def _shot_back_to(xwpe, editor, seen=None):
    """A screenshot that shows the editor again, or None while it does not.

    The click's effect is read from the frames, not after a guessed delay:
    the row goes on at the first frame that matches the editor, and fails
    with the owner's message when none does in time."""
    shot = xwpe.screenshot()
    changed = changed_pixels(editor, shot)
    if seen is not None:
        seen["changed"] = changed
        seen["frames"] = seen.get("frames", 0) + 1
    if changed < SAME_AS_EDITOR_PIXELS:
        return shot
    return None


# @scenario SC-dialog-engine-17
def test_clicking_close_box_dismisses_dialog(xwpe):
    """Click the dialog's [X] -> the Editor-Options dialog closes (back to editor)."""
    editor = xwpe.screenshot()
    xwpe.key("alt+o", delay=0.7)         # Options
    xwpe.key("e", delay=1.0)             # Editor -> dialog opens
    opened = xwpe.screenshot()
    assert changed_pixels(editor, opened) > 2000, "dialog did not open"

    spot = _find_close_x(opened)
    assert spot, "could not locate the red close [X] on the dialog title bar"
    xwpe.click(spot[0], spot[1])
    seen = {}
    closed = wait_for(lambda: _shot_back_to(xwpe, editor, seen),
                      "the dialog to close and the editor to come back",
                      CLOSE_WAIT_S, state_fn=lambda: _back_to_state(xwpe, seen))

    assert xwpe.proc.poll() is None, "xwpe died clicking the close box"
    assert changed_pixels(editor, closed) < SAME_AS_EDITOR_PIXELS, \
        "clicking [X] should dismiss the dialog and restore the editor"
