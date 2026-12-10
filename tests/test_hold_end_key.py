"""How a held button ends other than by its release (terminal).

A key typed while a button is held ends the hold with its own reason: it is
not a release, so what the click would have chosen is not chosen, and the key
itself is read after the hold as the key it is.  A release on a dropdown
divider runs nothing, and a press on the open dropdown's own title closes it.

The hold is a raw SGR press with motion reports and no release, the way a
terminal reports a button still down.  Rows are found by their text on the
screen, never by a fixed row number.  Every display ends a hold on a key the
same way; the X11 and Wayland twins of the key rows and of the own-title rows
are in tests/x11/test_hold_end_key.py.  The release that follows a key-ended
hold belongs to the hold: it is not read as a click.
"""
import pytest

from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen

SEED = "int main() { return 0; }\n"
MENU_BAR_ROW = 1                  # 1-based
FILE_COL = 7                      # 1-based: on the File title
ON_THE_TEXT = (60, 15)            # 1-based (col, row): off every dropdown
SETTLE_S = 0.8
ESC = "\x1b"
AI_ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _lines(w):
    return list(w.display())


def _screen(w):
    return "\n".join(_lines(w))


def _find(w, text):
    """The 1-based (col, row) of the first cell of @text on the screen."""
    for i, line in enumerate(_lines(w)):
        j = line.find(text)
        if j >= 0:
            return (j + 1, i + 1)
    raise AssertionError("%r is not on the screen:\n%s" % (text, _screen(w)))


def _press_file_title(w):
    """Press the File title and wait for its dropdown to be drawn."""
    w.key(_sgr(0, FILE_COL, MENU_BAR_ROW), delay=SETTLE_S)
    assert wait_screen(w, "Quick Open"), "the File dropdown did not open"


# @scenario SC-hold-end-key-01
def test_a_key_typed_during_a_menu_hold_chooses_nothing(tmp_path):
    """Pressed on File and dragged to New, Esc typed: the menu closes as Esc
    closes it and New did not run, also after the release comes."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        col, row = _find(w, "Quick Open")
        w.key(_sgr(32, col + 1, row - 1), delay=SETTLE_S)      # the New row
        w.key(ESC, delay=SETTLE_S)
        assert "Quick Open" not in _screen(w), "Esc did not close the menu"
        w.key(_sgr(0, col + 1, row - 1, press=False), delay=SETTLE_S)
        assert "Noname" not in _screen(w), "New ran after a key ended the hold"
        assert w.alive()


# @scenario SC-hold-end-key-02
def test_a_key_typed_during_a_menu_hold_acts_as_that_key(tmp_path):
    """The key is not lost: Left typed while File is held moves to the
    neighbouring menu, as it does for a menu that was opened by a click."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        assert "Quick Open" in _screen(w)
        w.key("\x1b[C", delay=SETTLE_S)                         # Right
        shown = _screen(w)
        assert "Quick Open" not in shown and "Paste" in shown, \
            "the key typed during the hold was lost"


# @scenario SC-hold-end-key-03
def test_a_key_typed_while_a_dialog_button_is_held_presses_nothing(tmp_path):
    """The Grep dialog is open, its Cancel button is pressed, a key is typed
    and the button let go: the button was not pressed, the dialog stays."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(ALT.FILE, delay=SETTLE_S)
        w.key("g", delay=SETTLE_S)
        assert "Search Recursive" in _screen(w), "the Grep dialog did not open"
        col, row = _find(w, "Cancel")
        w.key(_sgr(0, col + 2, row), delay=SETTLE_S)
        w.key("\x1b[B", delay=SETTLE_S)                         # Down
        w.key(_sgr(0, col + 2, row, press=False), delay=SETTLE_S)
        assert "Search Recursive" in _screen(w), \
            "the button was pressed by a release after a key ended the hold"
        assert w.alive()


# @scenario SC-hold-end-key-04
@requires("enable-ai")
def test_a_release_on_a_divider_runs_nothing(tmp_path):
    """The assistant's dropdown is open (the only dropdown with a divider),
    the divider below Build & fix is clicked: nothing ran and the dropdown
    stays open.  Guard row: no bar menu has a divider and a hold is not
    running over the assistant's dropdown (its opening click was already
    released), so the release-on-a-divider branch of the follow loop has no
    user path; the same rule is kept there for a dropdown that gains one."""
    env = dict(AI_ENV, XWPE_AI_MOCK_REPLY="ok")
    with WpeSession(str(tmp_path), "hello\n", filename="notes.txt",
                    env_extra=env) as w:
        w.key(ALT.AI, delay=SETTLE_S)
        assert wait_screen(w, "Build & fix"), "the assistant dropdown did not open"
        col, row = _find(w, "Build & fix")
        w.key(_sgr(0, col + 1, row + 1), delay=SETTLE_S)        # the divider
        w.key(_sgr(0, col + 1, row + 1, press=False), delay=SETTLE_S)
        assert "Ask (chat)" in _screen(w), \
            "the dropdown closed or its highlighted row ran on a divider release"
        assert w.alive()


# @scenario SC-hold-end-key-05
def test_a_press_on_the_open_menus_own_title_closes_it(tmp_path):
    """File is clicked (it stays open for the keys) and clicked again: the
    dropdown closes instead of opening again."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        w.key(_sgr(0, FILE_COL, MENU_BAR_ROW, press=False), delay=SETTLE_S)
        assert "Quick Open" in _screen(w), "the first click did not leave File open"
        _press_file_title(w)
        w.key(_sgr(0, FILE_COL, MENU_BAR_ROW, press=False), delay=SETTLE_S)
        assert "Quick Open" not in _screen(w), \
            "a press on the open menu's own title opened it again"


# @scenario SC-hold-end-key-08
def test_a_quick_click_on_the_open_menus_own_title_closes_it(tmp_path):
    """File is clicked (it stays open) and clicked again so fast that the
    release is already read when the dropdown looks: it closes all the same."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        w.key(_sgr(0, FILE_COL, MENU_BAR_ROW, press=False), delay=SETTLE_S)
        assert "Quick Open" in _screen(w), "the first click did not leave File open"
        w.key(_sgr(0, FILE_COL, MENU_BAR_ROW)
              + _sgr(0, FILE_COL, MENU_BAR_ROW, press=False), delay=SETTLE_S)
        assert "Quick Open" not in _screen(w), \
            "a quick click on the open menu's own title did not close it"


# @scenario SC-hold-end-key-06
@pytest.mark.parametrize("typed", ["\x1b[B", "z"], ids=["down", "letter"])
def test_the_release_after_a_key_ended_the_hold_chooses_nothing(tmp_path, typed):
    """Pressed on File and dragged to New, a key typed that leaves the
    dropdown open, then the button let go on New: the release belongs to the
    hold the key ended, so New did not run, and Esc still closes the menu."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        col, row = _find(w, "Quick Open")
        w.key(_sgr(32, col + 1, row - 1), delay=SETTLE_S)      # the New row
        w.key(typed, delay=SETTLE_S)
        w.key(_sgr(0, col + 1, row - 1, press=False), delay=SETTLE_S)
        assert "Noname" not in _screen(w), \
            "New ran on the release that followed a key"
        w.key(ESC, delay=SETTLE_S)
        assert "Quick Open" not in _screen(w), "Esc did not close the menu"
        assert w.alive()


# @scenario SC-hold-end-key-09
def test_a_drag_report_after_a_key_ended_the_hold_is_not_a_press(tmp_path):
    """As the row above, with one more motion report between the key and the
    release: a drag report moves the pointer and presses nothing, so New did
    not run.  The terminal entry has no SGR mouse key, so the raw reports
    reach the editor's own decoder."""
    with WpeSession(str(tmp_path), SEED, env_extra={"TERM": "vt220"}) as w:
        _press_file_title(w)
        col, row = _find(w, "Quick Open")
        w.key(_sgr(32, col + 1, row - 1), delay=SETTLE_S)      # the New row
        w.key("z", delay=SETTLE_S)
        w.key(_sgr(32, col + 2, row - 1), delay=SETTLE_S)      # one more motion
        w.key(_sgr(0, col + 2, row - 1, press=False), delay=SETTLE_S)
        assert "Noname" not in _screen(w), \
            "a motion report after a key was taken as a press and ran New"
        w.key(ESC, delay=SETTLE_S)
        assert "Quick Open" not in _screen(w), "Esc did not close the menu"
        assert w.alive()


# @scenario SC-hold-end-key-07
def test_a_drag_from_the_open_menus_own_title_runs_the_row_let_go_on(tmp_path):
    """File is clicked (it stays open) and pressed again, then dragged to New
    and let go there: New runs, as in Turbo Vision.  Only a release on the
    title itself closes the menu."""
    with WpeSession(str(tmp_path), SEED) as w:
        _press_file_title(w)
        col, row = _find(w, "Quick Open")
        w.key(_sgr(0, FILE_COL, MENU_BAR_ROW, press=False), delay=SETTLE_S)
        _press_file_title(w)
        w.key(_sgr(32, col + 1, row - 1), delay=SETTLE_S)      # the New row
        w.key(_sgr(0, col + 1, row - 1, press=False), delay=SETTLE_S)
        assert "Noname" in _screen(w), \
            "the row under the pointer did not run after a drag from the title"
        assert w.alive()
