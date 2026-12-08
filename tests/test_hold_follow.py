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
GREP_ROW = 11                     # 1-based: the File dropdown's Grep row
ON_THE_TEXT = (60, 15)            # 1-based (col, row): off every dropdown
FILE_MARK = "New"                 # a row of the File dropdown
EDIT_MARK = "Paste"               # a row of the Edit dropdown
GREP_MARK = "Search Recursive"    # the Grep dialog, which the Grep row opens
SETTLE_S = 0.8
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_WATCH_S = 2.0


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _screen(w):
    return "\n".join(w.display())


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
        w.key(_sgr(32, FILE_COL + 3, GREP_ROW), delay=SETTLE_S)
        w.key(_sgr(0, FILE_COL + 3, GREP_ROW, press=False), delay=SETTLE_S)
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
