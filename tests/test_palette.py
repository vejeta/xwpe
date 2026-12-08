"""The command palette, quick open and the key-codes view, on the terminal.

Ctrl-P opens one box.  With nothing typed it lists the files under the current
folder and a few letters open one (quick open); a '>' first turns it into the
palette of every command of the menus, each beside the key the style in use
gives it; ':' goes to a line and '#' switches window.  Help > Show Key Codes
shows, for each key pressed, the bytes it sent and what the editor made of it.

Each row sends only what a terminal sends and reads an effect: the file on
disk, the box that opened, the key text beside a command.  Never the focus.
The graphical twins are tests/x11/test_palette.py and
tests/wayland/test_palette.py; the commands and the search themselves are
test_commands in `make check`.
"""
import os

import pytest

import wpe_driver
from wpe_driver import ALT, WpeSession


def expect_screen(w, needle):
    """Wait for @needle on the screen and fail with the screen when it never comes."""
    assert wpe_driver.wait_screen(w, needle), \
        "%r never appeared:\n%s" % (needle, "\n".join(w.display()))


def expect_until(w, ready, what):
    """Wait until @ready() is true and fail naming @what when it never is."""
    assert wpe_driver.wait_until(w, ready, what=what), \
        "%s never happened:\n%s" % (what, "\n".join(w.display()))


MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}
CTRL_P, CTRL_E, CTRL_S = "\x10", "\x05", "\x13"
CTRL_SHIFT_P = "\x1b[27;6;80~"       # modifyOtherKeys, a terminal's Ctrl-Shift-P
ENTER, ESC = "\r", "\x1b"
BETA = "BETA-ONE\nBETA-TWO\nBETA-THREE\n"
FIVE_LINES = "".join("line%d\n" % n for n in range(1, 6))


def _screen(w):
    return "\n".join(w.display())


def _row_with(w, *needles):
    """The screen row that holds every needle, or None."""
    for row in w.display(drain=0):
        if all(n in row for n in needles):
            return row
    return None


def _make_tree(tmp_path):
    sub = tmp_path / "sub"
    sub.mkdir()
    (sub / "beta_notes.txt").write_text(BETA)
    (tmp_path / "alpha.txt").write_text("ALPHA\n")


def _session(tmp_path, seed="abc\n", extra=MODERN):
    _make_tree(tmp_path)
    return WpeSession(str(tmp_path), seed, filename="t.txt", env_extra=extra)


def _disk(tmp_path, name):
    with open(os.path.join(str(tmp_path), name)) as fh:
        return fh.read()


# @scenario SC-palette-01
def test_ctrl_p_then_a_command_name_runs_the_command_and_shows_its_key(tmp_path):
    """'>save' lists File: Save with its Modern key beside it, and Enter runs
    the same function the menu item runs: the typed X is on disk."""
    with _session(tmp_path) as w:
        w.key("X", CTRL_P, delay=0.5)
        expect_screen(w, "Quick open")
        w.key(">save", delay=0.6)
        row = _row_with(w, "File: Save", "Ctrl-S")
        assert row is not None, "File: Save should show Ctrl-S:\n%s" % _screen(w)
        assert "Command palette" in _screen(w), _screen(w)
        w.key(ENTER, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "Xabc\n",
                     what="the palette's Save to write the file")
        assert "Command palette" not in _screen(w), "the box should be gone"


# @scenario SC-palette-02
def test_the_palette_is_reached_from_the_help_menu_in_borland(tmp_path):
    """Borland has no key for it: Help > Command Palette opens it on the
    commands, with Borland's own key (F2) beside Save."""
    with _session(tmp_path, extra=BORLAND) as w:
        w.key("X", delay=0.3)
        w.menu(ALT.HELP, "c")
        expect_screen(w, "Command palette")
        w.key("save", delay=0.6)
        assert _row_with(w, "File: Save", "F2") is not None, _screen(w)
        w.key(ENTER, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "Xabc\n",
                     what="the palette's Save to write the file")


# @scenario SC-palette-03
def test_a_terminal_that_keeps_every_chord_reaches_a_command_by_name(tmp_path):
    """The GNOME-like run: only the legacy byte of Ctrl-P and letters, no
    protocol and no Alt, and Go to Line (whose key a terminal may keep) opens
    through the palette."""
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(">go to line", delay=0.6)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "Goto Line Number")
        w.key(ESC, delay=0.4)


# @scenario SC-palette-04
def test_quick_open_finds_a_file_by_scattered_letters_and_opens_it(tmp_path):
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("bnotes", delay=0.6)
        assert _row_with(w, "sub/beta_notes.txt") is not None, _screen(w)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "BETA-ONE")
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "sub/beta_notes.txt").startswith("ZBETA-ONE"),
                     what="the opened file to take the typed letter")


# @scenario SC-palette-05
def test_quick_open_takes_a_line_after_the_name(tmp_path):
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("beta_notes:2", delay=0.6)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "BETA-TWO")
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "sub/beta_notes.txt") == "BETA-ONE\nZBETA-TWO\nBETA-THREE\n",
                     what="the letter to land on line 2")


# @scenario SC-palette-06
def test_colon_goes_to_the_line_typed(tmp_path):
    with _session(tmp_path, seed=FIVE_LINES) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(":4", delay=0.6)
        assert "Go to line" in _screen(w), _screen(w)
        w.key(ENTER, delay=0.8)
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "line1\nline2\nline3\nZline4\nline5\n",
                     what="the letter to land on line 4")


# @scenario SC-palette-07
def test_hash_lists_the_windows_and_switches_to_the_one_chosen(tmp_path):
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("beta_notes", delay=0.5)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "BETA-ONE")
        w.key(CTRL_P, delay=0.5)
        w.key("#", delay=0.6)
        shown = _screen(w)
        assert "Windows" in shown and "t.txt" in shown and "beta_notes" in shown, shown
        w.key("t.txt", delay=0.5)
        w.key(ENTER, delay=0.8)
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "Zabc\n",
                     what="the letter to land in t.txt")


# @scenario SC-palette-08
@pytest.mark.parametrize("key,title", [(CTRL_P, "Quick open"), (CTRL_E, "Quick open"),
                                       (CTRL_SHIFT_P, "Command palette")],
                         ids=["ctrl-p", "ctrl-e", "ctrl-shift-p"])
def test_the_modern_keys_open_the_box(tmp_path, key, title):
    with _session(tmp_path) as w:
        w.key(key, delay=0.5)
        expect_screen(w, title)


# @scenario SC-palette-09
def test_escape_closes_the_palette_and_runs_nothing(tmp_path):
    with _session(tmp_path) as w:
        w.key("X", CTRL_P, delay=0.5)
        w.key(">save", delay=0.6)
        w.key(ESC, delay=0.8)
        assert "Command palette" not in _screen(w)
        assert _disk(tmp_path, "t.txt") == "abc\n", "Esc must not run Save"


# @scenario SC-palette-10
def test_the_key_codes_view_shows_the_bytes_and_what_they_do(tmp_path):
    """Help > Show Key Codes, then Ctrl-Shift-P as a terminal reports it: the
    bytes of the report, the code the editor decoded and the action the
    Modern table gives it."""
    with _session(tmp_path) as w:
        w.menu(ALT.HELP, "s")
        expect_screen(w, "Key codes")
        w.key(CTRL_SHIFT_P, delay=0.6)
        shown = _screen(w)
        assert "1b 5b 32 37 3b 36 3b 38 30 7e" in shown, shown
        assert "Ctrl-Shift-P" in shown, shown
        assert "Command palette" in shown, shown
        assert "Modern" in shown, shown


# @scenario SC-palette-11
def test_q_closes_the_key_codes_view_and_the_editor_takes_keys_again(tmp_path):
    with _session(tmp_path) as w:
        w.menu(ALT.HELP, "s")
        expect_screen(w, "Key codes")
        w.key("q", delay=0.6)
        assert "Key codes" not in _screen(w)
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "Zabc\n",
                     what="the editor to take keys after the view closed")
