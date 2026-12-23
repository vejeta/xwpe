"""The command palette, quick open and the key-codes view, on the graphical display.

The terminal rows (tests/test_palette.py) read the box from the screen.  A
graphical display has no text screen and these rows have no state channel but
the file on disk and the editor's own trace (XWPE_UI_TRACE), so they press the
keys on an X11 keyboard and read what the box did: the command ran (the file
was saved), the file opened (the typed letter lands in it), the box closed
without running anything, and the key-codes view named the keysym the display
reported.  The Wayland twin runs this body under its own fixture.
"""
import os

import pytest

import gui_owner

TRACE = "trace.txt"
MODERN = {"XWPE_KEYS": "modern", "XWPE_UI_TRACE": TRACE}
BETA = "BETA-ONE\nBETA-TWO\n"
WAIT_S = 8


def _workdir(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _trace(xwpe):
    path = os.path.join(_workdir(xwpe), TRACE)
    if not os.path.exists(path):
        return ""
    with open(path) as fh:
        return fh.read()


def _trace_line(xwpe, start):
    """The newest trace line that starts with @start, or None."""
    lines = [l for l in _trace(xwpe).splitlines() if l.startswith(start)]
    return lines[-1] if lines else None


def _beta(xwpe):
    path = os.path.join(_workdir(xwpe), "sub")
    os.makedirs(path, exist_ok=True)
    with open(os.path.join(path, "beta_notes.txt"), "w") as fh:
        fh.write(BETA)
    return os.path.join(path, "beta_notes.txt")


def _file_starts_with(path, text):
    with open(path) as fh:
        return fh.read().startswith(text)


# @scenario SC-palette-12
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_command_chosen_in_the_palette_runs(xwpe):
    """Ctrl-P, '>save', Enter: the typed X is on disk, written by the menu's Save."""
    xwpe.type("X")
    assert not xwpe.saved_text().startswith("X"), "the file was saved before the palette"
    xwpe.key("ctrl+p")
    xwpe.type(">save")
    xwpe.key("Return")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "X"),
                       "Save from the palette to write the file", WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died in the palette"


# @scenario SC-palette-13
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_quick_open_opens_a_file_by_scattered_letters(xwpe):
    """Ctrl-P and 'bnotes' open sub/beta_notes.txt: a letter typed after it
    and saved lands in that file."""
    beta = _beta(xwpe)
    xwpe.key("ctrl+p")
    xwpe.type("bnotes")
    xwpe.key("Return")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(beta, "ZBETA-ONE"),
                       "the opened file to hold the typed letter", WAIT_S)


# @scenario SC-palette-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_escape_closes_the_palette_and_runs_nothing(xwpe):
    xwpe.type("X")
    xwpe.key("ctrl+p")
    xwpe.type(">save")
    xwpe.key("Escape")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "palette closed: cancelled"),
                       "the palette to close unchosen", WAIT_S)
    assert not xwpe.saved_text().startswith("X"), "Esc must not run Save"


# @scenario SC-palette-15
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_the_key_codes_view_names_the_keysym_and_what_it_does(xwpe):
    """Help > Show Key Codes, then Ctrl-Shift-P: the trace has the keysym the
    display reported and the action the Modern table gives it; q closes the
    view and the editor takes keys again."""
    xwpe.menu("h", "s")
    xwpe.key("ctrl+shift+p")
    line = gui_owner.wait_for(lambda: _trace_line(xwpe, "key codes:"),
                              "the view to trace the key", WAIT_S)
    assert "keysym" in line and "does [Command palette" in line, line
    xwpe.key("q")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "Z"),
                       "the editor to take keys after q", WAIT_S)


# @scenario SC-palette-15b
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_click_in_the_key_codes_view_is_not_shown_as_a_key(xwpe):
    """A click is a pointer event: the view keeps the last key's lines and the trace gains no line."""
    xwpe.menu("h", "s")
    xwpe.key("ctrl+shift+p")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "key codes:"),
                       "the view to trace the key", WAIT_S)
    before = [l for l in _trace(xwpe).splitlines() if l.startswith("key codes:")]
    xwpe.click(40, 100)
    xwpe.key("ctrl+shift+p")
    gui_owner.wait_for(lambda: len([l for l in _trace(xwpe).splitlines() if l.startswith("key codes:")]) > len(before),
                       "the next key to be traced", WAIT_S)
    after = [l for l in _trace(xwpe).splitlines() if l.startswith("key codes:")]
    assert len(after) == len(before) + 1, "the click was shown as a key:\n" + "\n".join(after)


def _palette_command(xwpe, text):
    """Ctrl-P, the typed @text after '>', Enter."""
    xwpe.key("ctrl+p")
    xwpe.type(">" + text)
    xwpe.key("Return")


# @scenario SC-palette-37
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_command_with_no_menu_row_runs_by_name(xwpe):
    """Toggle Comment is in no menu: '>toggle comment' wraps the first line of
    the C file in its pair of comment marks."""
    _palette_command(xwpe, "toggle comment")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "/* int main(){ */\n"),
                       "the line to be commented and saved", WAIT_S)


# @scenario SC-palette-37
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_move_line_down_is_a_command_by_name(xwpe):
    _palette_command(xwpe, "move line down")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "  int a = 1;\nint main(){\n"),
                       "the moved line to be saved", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_colon_and_a_number_goes_to_that_line(xwpe):
    """Ctrl-P, ':2', Enter and a typed letter lands on the second line."""
    xwpe.key("ctrl+p")
    xwpe.type(":2")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "int main(){\nX  int a = 1;\n"),
                       "the letter to land on line 2", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_set_marker_by_name_asks_which_marker_and_sets_it(xwpe):
    """'>set marker', 3, Enter on line 3; after Ctrl-Home, ':m3' goes back."""
    xwpe.key("Down", "Down")
    _palette_command(xwpe, "set marker")
    xwpe.key("BackSpace", "BackSpace", "BackSpace")
    xwpe.type("3")
    xwpe.key("Return")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+p")
    xwpe.type(":m3")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: "X  int b = 2;\n" in open(xwpe.srcfile).read(),
                       "the letter to land on line 3", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_cancelling_set_marker_sets_no_marker(xwpe):
    """'>set marker' on line 3, then Esc: marker 0 was never set, so after
    Ctrl-Home ':m0' leaves the cursor on line 1 and the letter lands there."""
    xwpe.key("Down", "Down")
    _palette_command(xwpe, "set marker")
    xwpe.key("Escape")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+p")
    xwpe.type(":m0")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "Xint main(){\n"),
                       "the letter to land on line 1", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_colon_m_and_a_digit_goes_to_the_marker(xwpe):
    """Ctrl-K 3 sets marker 3 on line 3; after Ctrl-Home, ':m3' goes back."""
    xwpe.key("Down", "Down", "ctrl+k")
    xwpe.type("3")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+p")
    xwpe.type(":m3")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: "X  int b = 2;\n" in open(xwpe.srcfile).read(),
                       "the letter to land on line 3", WAIT_S)
