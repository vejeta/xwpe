"""The line commands on the graphical display: comment, move, duplicate, and
the palette-only commands, and Alt-Down still paging in the Borland style.

The terminal rows (tests/test_line_commands.py) send the bytes a terminal
sends.  A graphical display has no text screen, so these press the keys on an
X11 keyboard and read the file on disk the editor saved.  The file is the
fixture's small C file, whose language comments with a pair of marks.  The
Wayland twin runs this body under its own fixture.
"""
import pytest

import gui_owner

MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}
FIRST = "int main(){\n"
SECOND = "  int a = 1;\n"
WAIT_S = 8


def _saved_starts_with(xwpe, text):
    """Is the file on disk, as the editor wrote it, starting with @text?"""
    return xwpe.saved_text().startswith(text)


def _save_and_wait(xwpe, text):
    """Save with Ctrl-S and wait for the file to start with @text."""
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _saved_starts_with(xwpe, text),
                       "the saved file to start with %r" % text, WAIT_S)


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_ctrl_slash_wraps_the_line_in_the_languages_pair_and_again_takes_it_off(xwpe):
    xwpe.key("ctrl+slash")
    _save_and_wait(xwpe, "/* int main(){ */\n")
    xwpe.key("ctrl+slash")
    _save_and_wait(xwpe, FIRST + SECOND)


def _comment_after_four_rights(xwpe, *then):
    """Four Right (the cursor before the m of main), Ctrl-/, then @then."""
    xwpe.key("Right", "Right", "Right", "Right", "ctrl+slash", *then)


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_the_cursor_stays_on_its_character_when_the_line_is_commented(xwpe):
    """The pair goes in at column 0 and the cursor, before the m, is behind it."""
    _comment_after_four_rights(xwpe)
    xwpe.type("X")
    _save_and_wait(xwpe, "/* int Xmain(){ */\n")


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_ctrl_z_puts_the_cursor_back_where_the_comment_found_it(xwpe):
    _comment_after_four_rights(xwpe, "ctrl+z")
    xwpe.type("X")
    _save_and_wait(xwpe, "int Xmain(){\n")


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_ctrl_y_puts_the_cursor_where_the_comment_left_it(xwpe):
    _comment_after_four_rights(xwpe, "ctrl+z", "ctrl+y")
    xwpe.type("X")
    _save_and_wait(xwpe, "/* int Xmain(){ */\n")


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_alt_down_moves_the_line_below_its_neighbour(xwpe):
    xwpe.key("alt+Down")
    _save_and_wait(xwpe, SECOND + FIRST)


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("xwpe", [BORLAND], indirect=True)
def test_alt_down_still_pages_in_the_borland_style(xwpe):
    """The nine lines of the file fit one page: Alt-Down goes to the end of the
    text, so the typed letter is not on the first line, which stays whole."""
    xwpe.key("alt+Down")
    xwpe.type("X")
    xwpe.save()
    gui_owner.wait_for(lambda: "X" in xwpe.saved_text(),
                       "the typed letter to be saved", WAIT_S)
    assert _saved_starts_with(xwpe, FIRST + SECOND), xwpe.saved_text()


# @scenario SC-modern-keymap-17
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_ctrl_page_up_twice_from_the_third_window_reaches_the_file(xwpe):
    """Two new windows make a ring of three, the file first.  Ctrl-PgUp walks it
    the way Ctrl-PgDn does, backwards: third, second, file.  The typed letter
    lands in the file, which the old swap of the last two never reached."""
    xwpe.key("ctrl+n")
    xwpe.key("ctrl+n")
    xwpe.key("ctrl+Prior")
    xwpe.key("ctrl+Prior")
    xwpe.type("Y")
    _save_and_wait(xwpe, "Y" + FIRST)


# @scenario SC-modern-keymap-17
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_ctrl_shift_tab_walks_the_ring_back_as_ctrl_page_up_does(xwpe):
    """Two new windows make a ring of three, the file first.  Ctrl-Shift-Tab
    twice from the third window reaches the file, as Ctrl-PgUp twice does.
    The code for Tab with Ctrl and Shift is wpe_key_code_tab's, and that is
    what this row guards; before the chord had a code the key was read as
    Shift-Tab.  The display decides a Ctrl chord by the key's place on the
    keyboard (e_x_chord_code on X11, chord_cp on Wayland), but on X11 the row
    does not depend on it: a chord it gives nothing for goes on to the keysym
    table, which asks wpe_key_code_tab for the same code."""
    xwpe.key("ctrl+n")
    xwpe.key("ctrl+n")
    xwpe.key("ctrl+shift+Tab")
    xwpe.key("ctrl+shift+Tab")
    xwpe.type("Y")
    _save_and_wait(xwpe, "Y" + FIRST)


# @scenario SC-modern-keymap-16
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_command_only_the_palette_has_duplicates_the_line(xwpe):
    """Duplicate Line is in no menu and has no Modern key: Ctrl-P, '>duplicate
    line', Enter puts a second copy of the first line under it."""
    xwpe.key("ctrl+p")
    xwpe.type(">duplicate line")
    xwpe.key("Return")
    _save_and_wait(xwpe, FIRST + FIRST + SECOND)
