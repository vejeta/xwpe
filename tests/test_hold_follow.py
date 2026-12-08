"""A menu is opened by the press and followed by the pointer (terminal).

The press on a title opens its dropdown at once, the pointer is followed
across the other titles while the button is down (the dropdown under it
opens), the release on a row runs it and a release anywhere else closes the
menu.  The editor sleeps in its own loop meanwhile, through the one owner of
held buttons (we_hold.c).  The X11 and Wayland rows are in
tests/x11/test_hold_follow.py.

The hold is a raw SGR press with motion reports and no release, the way a
terminal reports a button still down.
"""
import os
import signal

from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from wpe_driver import WpeSession, ALT

SEED = "int main() { return 0; }\n"
MENU_BAR_ROW = 1                  # 1-based
FILE_COL, EDIT_COL = 7, 12        # 1-based: on the File and Edit titles
DROPDOWN_WIDTH = 18               # columns of a dropdown, from its title's column
ON_THE_TEXT = (60, 15)            # 1-based (col, row): off every dropdown
FILE_MARK = "New"                 # a row of the File dropdown
EDIT_MARK = "Paste"               # a row of the Edit dropdown
GREP_MARK = "Search Recursive"    # the Grep dialog, which the Grep row opens
NEW_RAN_MARK = "Noname"           # the window the New row opens
SETTLE_S = 0.8
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_WATCH_S = 2.0


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _screen(w):
    return "\n".join(w.display())


def _file_row(w, label):
    """The 1-based screen row of the File dropdown's row `label`, read from
    the open dropdown so the rows keep working when the menu gains or loses
    entries.  Fails with the screen when no row inside the dropdown's
    columns starts with the label."""
    lines = w.display()
    for number, line in enumerate(lines[MENU_BAR_ROW:], start=MENU_BAR_ROW + 1):
        inside = line[FILE_COL - 1:FILE_COL - 1 + DROPDOWN_WIDTH]
        if inside.strip(" |│").startswith(label):
            return number
    raise AssertionError("no File dropdown row %r on the screen:\n%s" % (label, "\n".join(lines)))


def _press_file_title(w):
    """Press on File and keep the button down."""
    w.key(_sgr(0, FILE_COL, MENU_BAR_ROW), delay=SETTLE_S)


# @scenario SC-hold-follow-01
def test_a_press_on_a_title_opens_its_dropdown_at_once(tmp_path):
    """The File title is pressed and held: the dropdown is there before the
    button comes up."""
    with WpeSession(str(tmp_path), SEED) as w:
        assert FILE_MARK not in _screen(w)
        _press_file_title(w)
        assert FILE_MARK in _screen(w), "the dropdown did not open under the press"


# @scenario SC-hold-follow-02
def test_dragging_across_titles_switches_the_open_menu(tmp_path):
    """Pressed on File and dragged to Edit with the button down: the Edit
    dropdown replaces the File one."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        w.key(_sgr(32, EDIT_COL, MENU_BAR_ROW), delay=SETTLE_S)
        shown = _screen(w)
        assert EDIT_MARK in shown and FILE_MARK not in shown, \
            "the Edit dropdown did not open while the pointer was dragged to it"


# @scenario SC-hold-follow-03
def test_a_release_on_a_row_runs_it(tmp_path):
    """Pressed on File, dragged to the Grep row and let go: its dialog opens."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        grep_row = _file_row(w, "Grep")
        w.key(_sgr(32, FILE_COL + 3, grep_row), delay=SETTLE_S)
        w.key(_sgr(0, FILE_COL + 3, grep_row, press=False), delay=SETTLE_S)
        assert GREP_MARK in _screen(w), "the row under the pointer did not run"


# @scenario SC-hold-follow-04
def test_a_release_off_the_menu_closes_it_and_runs_nothing(tmp_path):
    """Pressed on File, dragged out onto the text and let go: the menu is
    closed and nothing ran."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        w.key(_sgr(32, ON_THE_TEXT[0], ON_THE_TEXT[1]), delay=SETTLE_S)
        w.key(_sgr(0, ON_THE_TEXT[0], ON_THE_TEXT[1], press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert FILE_MARK not in shown and GREP_MARK not in shown, \
            "the menu stayed open or a row ran after a release off the menu"
        assert w.alive()


# @scenario SC-hold-follow-07
def test_an_old_click_where_the_dropdown_will_be_runs_no_row(tmp_path):
    """A click and its release on the text, where the File dropdown's Grep
    row will be, then Alt-F: the dropdown shows and no row ran."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(ALT.FILE, delay=SETTLE_S)
        grep_row = _file_row(w, "Grep")
        w.key("\x1b", delay=SETTLE_S)
        assert FILE_MARK not in _screen(w), "the dropdown did not close on Escape"
        w.key(_sgr(0, FILE_COL + 3, grep_row), delay=SETTLE_S)
        w.key(_sgr(0, FILE_COL + 3, grep_row, press=False), delay=SETTLE_S)
        w.key(ALT.FILE, delay=SETTLE_S)
        shown = _screen(w)
        assert FILE_MARK in shown, "the File dropdown did not open on Alt-F"
        assert GREP_MARK not in shown, "a row ran from a click made before the menu opened"


# @scenario SC-hold-follow-08
def test_a_hold_cut_short_by_a_new_size_chooses_no_row(tmp_path):
    """Pressed on File, dragged to the New row, the terminal resized and the
    button let go on New: nothing ran and the dropdown is drawn again."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        new_row = _file_row(w, "New")
        w.key(_sgr(32, FILE_COL + 3, new_row), delay=SETTLE_S)
        w.resize(100, 32)
        w.key(_sgr(0, FILE_COL + 3, new_row, press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert NEW_RAN_MARK not in shown, "the row ran after a hold a new size cut short"
        assert FILE_MARK in shown, "the dropdown was not drawn again after the new size"
        assert w.alive()


# @scenario SC-hold-follow-09
def test_a_click_on_a_row_cut_short_by_a_new_size_runs_nothing(tmp_path):
    """Alt-F opens the dropdown, the New row is pressed, the terminal is
    resized and the button let go: nothing ran."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(ALT.FILE, delay=SETTLE_S)
        new_row = _file_row(w, "New")
        w.key(_sgr(0, FILE_COL + 3, new_row), delay=SETTLE_S)
        w.resize(100, 32)
        w.key(_sgr(0, FILE_COL + 3, new_row, press=False), delay=SETTLE_S)
        assert NEW_RAN_MARK not in _screen(w), "the row ran after a click a new size cut short"
        assert w.alive()


# @scenario SC-hold-follow-10
def test_a_release_on_another_title_opens_its_dropdown(tmp_path):
    """Pressed on File and let go on Edit with no motion between: the Edit
    dropdown is open."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        w.key(_sgr(0, EDIT_COL, MENU_BAR_ROW, press=False), delay=SETTLE_S)
        shown = _screen(w)
        assert EDIT_MARK in shown and FILE_MARK not in shown, \
            "the Edit dropdown did not open on a release over its title"


# @scenario SC-hold-follow-05
def test_a_menu_held_open_uses_no_cpu(tmp_path):
    """The File title held for seconds with the pointer still: the editor
    sleeps."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        used = _cpu_fraction(w.proc.pid, CPU_WATCH_S)
        assert used < CPU_BOUND, \
            "the editor used %.0f%% of a core with a menu held open" % (used * 100)


# @scenario SC-hold-follow-06
def test_sigterm_with_a_menu_held_open_ends_the_editor(tmp_path):
    """The File title held and SIGTERM: the editor ends within seconds."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        os.kill(w.proc.pid, signal.SIGTERM)
        w.ended_within(END_BOUND_S, "the editor to end by SIGTERM with a menu held open")
        assert w.proc.poll() == -signal.SIGTERM
