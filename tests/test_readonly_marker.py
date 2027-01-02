"""A read-only file window is visibly marked: a padlock at the left of the title
bar (the filename is also drawn dimmed).  xwpe opens any non-writable file
read-only (f->ins==8); we open a 0444 file and check the title bar.  No compiler
or language server needed."""
import os
import pty

import pyte
import pytest

import gui_owner
from test_utf8_border import SafeScreen

WPE_BIN = os.environ.get("WPE_BIN") or os.path.join(os.path.dirname(__file__), "..", "wpe")
COLS, ROWS = 80, 30
# How long the editor gets to paint the file's window.
FIRST_PAINT_S = 2.0
# How long a menu gets to come and to go.
MENU_S = 1.0
FILE_MENU = b"\033f"
ESC = b"\033"


def _open(workdir, name, body, mode):
    path = os.path.join(workdir, name)
    with open(path, "w") as fh:
        fh.write(body)
    os.chmod(path, mode)
    screen = SafeScreen(COLS, ROWS)
    stream = pyte.Stream(screen)
    mfd, slave = pty.openpty()
    owned = gui_owner.Terminal.start(
        gui_owner.current(), WPE_BIN, [name], workdir, workdir, mfd, slave,
        (COLS, ROWS),
        on_output=gui_owner.screen_feeder(stream),
        read_in_waits=True)
    os.close(slave)
    gui_owner.read_for(FIRST_PAINT_S, "the editor's first paint")
    return owned, mfd, screen


def _close(owned, mfd):
    owned.end_for_row()
    try:
        os.close(mfd)
    except Exception:
        pass


def test_readonly_file_shows_lock_in_titlebar(tmp_path):
    """A 0444 file opens read-only -> a padlock (U+1F512, '#' on a non-UTF
    terminal) sits at the left of the title bar."""
    owned, mfd, screen = _open(str(tmp_path), "locked.txt",
                               "line one\nline two\n", 0o444)
    try:
        title = screen.display[1]
        assert "locked.txt" in title, "title bar missing the filename\n%s" % title
        assert ("\U0001F512" in title or "#" in title), \
            "read-only padlock not shown in the title bar:\n%r" % title
    finally:
        _close(owned, mfd)


@pytest.mark.parametrize("mode", [0o444, 0o644])
def test_a_menu_over_half_a_wide_character_leaves_it_whole(tmp_path, mode):
    """The File menu's box begins on the second cell of a padlock in the title
    and of a wide letter at the start of a row.  Closed again, both stand as
    before; they were gone until the whole screen was drawn again."""
    owned, mfd, screen = _open(str(tmp_path), "notes.txt", "x界 and more\n" * 4, mode)
    try:
        before = screen.display[1:6]
        assert ("\U0001F512" in before[0]) == (mode == 0o444), before[0]
        assert "x界 and more" in before[1], before[1]
        os.write(mfd, FILE_MENU)
        gui_owner.read_for(MENU_S, "the File menu")
        assert "New" in "\n".join(screen.display), "no File menu:\n" + "\n".join(screen.display)
        os.write(mfd, ESC)
        gui_owner.read_for(MENU_S, "the screen without the menu")
        assert screen.display[1:6] == before, "\n".join(screen.display[1:6])
    finally:
        _close(owned, mfd)


def test_writable_file_has_no_lock(tmp_path):
    """A normal writable (0644) file shows NO padlock -- the marker is specific to
    read-only windows."""
    owned, mfd, screen = _open(str(tmp_path), "editable.txt",
                               "line one\nline two\n", 0o644)
    try:
        title = screen.display[1]
        assert "editable.txt" in title, "title bar missing the filename\n%s" % title
        assert "\U0001F512" not in title and "#" not in title, \
            "a writable file should not show the read-only padlock:\n%r" % title
    finally:
        _close(owned, mfd)
