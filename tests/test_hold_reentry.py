"""A click on the menu bar under a dropdown acts when the button comes up (terminal).

A press on another title of the menu bar, with a dropdown open, used to
switch menus at the press.  It now waits for the release like every other
click, through the one owner of held buttons (we_hold.c), and the editor
serves its loop while the button is down.  The X11 and Wayland rows of the
same class are in tests/x11/test_hold_reentry.py (the display that used to
answer the same click again and again, and spin).

The rows read the screen: the File dropdown stays while the press is held
and the Edit dropdown is there after the release.
"""
from wpe_driver import WpeSession, ALT

SEED = "int main() { return 0; }\n"
MENU_BAR_ROW = 1                  # 1-based
EDIT_COL = 12                     # 1-based: on the Edit title of the menu bar
FILE_MARK = "New"                 # a row of the File dropdown
EDIT_MARK = "Paste"               # a row of the Edit dropdown


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row)."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _screen(w):
    return "\n".join(w.display())


# @scenario SC-hold-reentry-06
def test_a_press_on_another_menu_title_switches_menus_after_the_release(tmp_path):
    """The File dropdown is open and the Edit title is pressed: the File
    dropdown stays while the button is down and the Edit dropdown comes when
    it is let go."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(ALT.FILE, delay=0.8)
        assert FILE_MARK in _screen(w), "the File dropdown did not open"
        w.key(_sgr(0, EDIT_COL, MENU_BAR_ROW), delay=0.8)
        held = _screen(w)
        assert FILE_MARK in held and EDIT_MARK not in held, \
            "the menus switched under the held button"
        w.key(_sgr(0, EDIT_COL, MENU_BAR_ROW, press=False), delay=0.8)
        assert EDIT_MARK in _screen(w), "the Edit dropdown did not come after the release"
        assert w.alive()
