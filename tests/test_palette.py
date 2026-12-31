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
import re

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


def _view_line(w, label):
    """The text of the key-codes line that starts with @label, between the
    frame's two borders and with the spacing squeezed; None when absent."""
    for row in w.display(drain=0):
        start = row.find("x " + label)
        if start >= 0:
            inner = row[start + 2:row.rindex("x")]
            return " ".join(inner.split())
    return None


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
        assert _view_line(w, "Sent:") == "Sent: 1b 5b 32 37 3b 36 3b 38 30 7e", shown
        assert "Ctrl-Shift-P" in shown, shown
        assert "Command palette" in shown, shown
        assert "Modern" in shown, shown


# @scenario SC-palette-30
def test_a_terminal_reply_is_not_shown_as_part_of_the_next_key(tmp_path):
    """The terminal answers a keyboard query with CSI ?1u, which the editor
    swallows.  The key typed after it is shown with its own byte only."""
    with _session(tmp_path) as w:
        w.menu(ALT.HELP, "s")
        expect_screen(w, "Key codes")
        w.key("\x1b[?1u", "x", delay=0.6)
        assert _view_line(w, "Sent:") == "Sent: 78", _screen(w)


# @scenario SC-palette-31
def test_a_key_the_editor_reads_as_another_names_the_other(tmp_path):
    """Ctrl-H as a protocol terminal reports it is read as Backspace in the
    Borland style: the view names Backspace's action and keeps the raw key."""
    with _session(tmp_path, extra=BORLAND) as w:
        w.menu(ALT.HELP, "s")
        expect_screen(w, "Key codes")
        w.key("\x1b[104;5u", delay=0.6)
        code = _view_line(w, "Code:")
        does = _view_line(w, "Does:")
        assert code is not None and "Backspace (Ctrl-H is read as it)" in code, _screen(w)
        assert does == "Does: Backspace (deletes left)", _screen(w)


def _frame_cells(row):
    """The first and last cell of the box on a screen row: its two borders."""
    left = row.index("x ")
    right = row.rindex("x")
    return left, right


# @scenario SC-palette-21
def test_the_boxs_rows_keep_both_borders(tmp_path):
    """Every row of the list, the input row and the hint row end in the
    frame's own vertical line on both sides."""
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("bnotes", delay=0.6)
        rows = [r for r in w.display(drain=0) if "beta_notes.txt" in r or "bnotes_" in r]
        assert len(rows) == 2, _screen(w)
        for row in rows:
            left, right = _frame_cells(row)
            assert row[left + 2:right].strip() and row[right] == "x", row
        w.key("zzzzqq", delay=0.6)
        hint = _row_with(w, "Nothing matches")
        assert hint is not None and hint.count("x") >= 2, _screen(w)
        assert hint.index("x") < hint.index("Nothing") and hint.rindex("x") > hint.index("matches"), hint
        w.key(ESC, delay=0.4)


# @scenario SC-palette-22
def test_a_name_with_accents_and_wide_glyphs_shows_whole(tmp_path):
    (tmp_path / "café_日本.txt").write_text("x\n")
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("caf", delay=0.6)
        assert _row_with(w, "café_日本.txt") is not None, _screen(w)
        w.key(ESC, delay=0.4)


# @scenario SC-palette-23
def test_enter_with_nothing_matched_does_nothing(tmp_path):
    """No match: Enter closes the box and runs nothing, not the first command
    of the table."""
    with _session(tmp_path) as w:
        w.key(delay=0.5)
        before = w.display()
        w.key(CTRL_P, delay=0.5)
        w.key(">zzzzqqxx", delay=0.6)
        expect_screen(w, "Nothing matches")
        w.key(ENTER, delay=0.8)
        assert "Command palette" not in _screen(w), _screen(w)
        assert w.display() == before, "Enter with no match changed the screen:\n" + _screen(w)
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "Zabc\n",
                     what="the editor to take keys after an empty choice")


# @scenario SC-palette-24
def test_hidden_folders_and_node_modules_are_not_looked_through(tmp_path):
    for folder in (".hidden", "node_modules"):
        (tmp_path / folder).mkdir()
        inner = "inside_%s.txt" % folder.strip(".")
        (tmp_path / folder / inner).write_text("x\n")
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("inside", delay=0.6)
        shown = _screen(w)
        assert "Nothing matches" in shown, shown
        w.key(ESC, delay=0.4)
        w.key(CTRL_P, delay=0.5)
        w.key("alpha", delay=0.6)
        assert _row_with(w, "alpha.txt") is not None, _screen(w)


# @scenario SC-palette-25
def test_a_line_and_a_column_after_the_name_put_the_cursor_there(tmp_path):
    (tmp_path / "long.txt").write_text("".join("0123456789\n" for _ in range(15)))
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("long:12:4", delay=0.6)
        w.key(ENTER, delay=0.8)
        w.key("Z", CTRL_S, delay=0.8)
        want = "".join(("012Z3456789\n" if n == 12 else "0123456789\n") for n in range(1, 16))
        expect_until(w, lambda: _disk(tmp_path, "long.txt") == want,
                     what="the letter to land on line 12, column 4")


# @scenario SC-palette-26
@pytest.mark.parametrize("typed", ["long:0:5", "long:2:0"])
def test_a_line_or_column_of_zero_is_refused_not_opened(tmp_path, typed):
    (tmp_path / "long.txt").write_text("0123456789\n" * 3)
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(typed, delay=0.6)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "starts at 1")
        w.key(ENTER, delay=0.5)
        assert "long.txt" not in _screen(w).split("\n")[1], _screen(w)


# @scenario SC-palette-27
def test_a_line_number_too_large_goes_nowhere(tmp_path):
    """:4294967298 is not line 2 (the number wrapped): it is refused."""
    with _session(tmp_path, seed=FIVE_LINES) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(":4294967298", delay=0.6)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "too large for a line")
        w.key(ENTER, delay=0.5)
        w.key("Z", CTRL_S, delay=0.8)
        expect_until(w, lambda: _disk(tmp_path, "t.txt") == "Z" + FIVE_LINES,
                     what="the letter to land on line 1")


# @scenario SC-palette-28
def test_a_link_to_a_file_is_listed_and_a_link_to_a_folder_is_not_entered(tmp_path):
    (tmp_path / "real_target.txt").write_text("x\n")
    os.symlink("real_target.txt", str(tmp_path / "linked_file.txt"))
    (tmp_path / "realdir").mkdir()
    (tmp_path / "realdir" / "deep_inside.txt").write_text("x\n")
    os.symlink("realdir", str(tmp_path / "linkdir"))
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("linked_file", delay=0.6)
        assert _row_with(w, "linked_file.txt") is not None, _screen(w)
        w.key(ESC, delay=0.4)
        w.key(CTRL_P, delay=0.5)
        w.key("linkdir", delay=0.6)
        assert "Nothing matches" in _screen(w), _screen(w)


# @scenario SC-palette-29
def test_a_tree_over_the_cap_says_the_list_was_cut(tmp_path):
    bulk = tmp_path / "bulk"
    bulk.mkdir()
    for n in range(4100):
        (bulk / ("f%04d.txt" % n)).write_text("")
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=1.5)
        expect_screen(w, "list cut")
        w.key(ESC, delay=0.4)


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


# @scenario SC-palette-32
def test_a_long_input_of_wide_and_plain_glyphs_keeps_the_cursor_mark_in_the_box(tmp_path):
    """Forty wide glyphs are eighty cells, more than the box: the input shows
    its tail, and the cursor mark '_' is the last thing before the border."""
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("ab", delay=0.2)
        for _ in range(4):
            w.key("日" * 10, delay=0.4)
        w.key("cd", delay=0.8)
        row = _row_with(w, "cd_")
        assert row is not None, _screen(w)
        assert re.search(r"cd_ {0,3}x", row), row
        w.key(ESC, delay=0.4)


# @scenario SC-palette-33
def test_a_control_character_in_a_name_is_drawn_as_caret_x(tmp_path):
    (tmp_path / "ctl\x01name.txt").write_text("x\n")
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("ctlname", delay=0.6)
        row = _row_with(w, "ctl^Aname.txt")
        assert row is not None, _screen(w)
        w.key(ESC, delay=0.4)


# @scenario SC-palette-34
def test_a_delete_byte_in_a_name_is_drawn_as_caret_question_and_keeps_the_frame(tmp_path):
    (tmp_path / "invdel\x7f.txt").write_text("x\n")
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("invdel", delay=0.6)
        row = _row_with(w, "invdel^?.txt")
        title = _row_with(w, "Quick open")
        assert row is not None, _screen(w)
        assert row[title.rindex("k")] == "x", (row, title)
        w.key(ESC, delay=0.4)


# @scenario SC-palette-35
def test_an_unbound_ctrl_shift_letter_reads_as_the_bound_ctrl_letter_in_borland(tmp_path):
    """Borland binds Ctrl-Y and not Ctrl-Shift-Y: the view says what Ctrl-Y
    does for both, so the key the editor really acts on is the one named."""
    with _session(tmp_path, extra=BORLAND) as w:
        w.menu(ALT.HELP, "s")
        expect_screen(w, "Key codes")
        w.key("\x19", delay=0.6)
        plain = _view_line(w, "Does:")
        w.key("\x1b[27;6;89~", delay=0.6)
        shifted = _view_line(w, "Does:")
        assert plain is not None and "nothing bound" not in plain, _screen(w)
        assert shifted == plain, (shifted, plain)


# @scenario SC-palette-36
def test_a_line_too_large_after_a_name_is_said_to_be_too_large(tmp_path):
    (tmp_path / "long.txt").write_text("0123456789\n" * 3)
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("long:99999999999", delay=0.6)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "too large for a line")


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row)."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


# The commands only the palette names: a binding with no menu row, the switches
# of the key style and of the block mode.
def _cpp_session(tmp_path, seed, extra=MODERN):
    _make_tree(tmp_path)
    return WpeSession(str(tmp_path), seed, filename="t.cpp", env_extra=extra)


# @scenario SC-palette-37
def test_a_command_with_no_menu_row_is_found_by_name_with_its_key_and_runs(tmp_path):
    """Toggle Comment is in no menu: '>toggle comment' lists it with Ctrl-/
    beside it, and Enter comments the line."""
    with _cpp_session(tmp_path, "int a;\n") as w:
        w.key(CTRL_P, delay=0.5)
        w.key(">toggle comment", delay=0.6)
        row = _row_with(w, "Edit: Toggle Comment", "Ctrl-/")
        assert row is not None, "Toggle Comment should show Ctrl-/:\n%s" % _screen(w)
        w.key(ENTER, delay=0.8)
        w.save()
        assert w.text() == "// int a;\n"


# @scenario SC-palette-37
def test_move_line_down_and_duplicate_line_are_commands_by_name(tmp_path):
    with _cpp_session(tmp_path, "a\nb\n") as w:
        w.key(CTRL_P, delay=0.5)
        w.key(">move line down", delay=0.6)
        assert _row_with(w, "Edit: Move Line Down", "Alt-Down") is not None, _screen(w)
        w.key(ENTER, delay=0.8)
        w.save()
        assert w.text() == "b\na\n"
        w.key(CTRL_P, delay=0.5)
        w.key(">duplicate line", delay=0.6)
        w.key(ENTER, delay=0.8)
        w.save()
        assert w.text() == "b\na\na\n"


# @scenario SC-palette-38
def test_a_command_a_menu_hides_in_this_mode_is_still_there_by_name(tmp_path):
    """Block > MarK Word is not in the Borland menus with anchor blocks (Ctrl-D
    is delete there), but the palette lists it, with no key, and runs it."""
    with _session(tmp_path, seed="hello world\n", extra=BORLAND) as w:
        w.menu(ALT.HELP, "c")
        expect_screen(w, "Command palette")
        w.key("mark word", delay=0.6)
        row = _row_with(w, "Block: Mark Word")
        assert row is not None, _screen(w)
        assert "Ctrl-D" not in row, row
        w.key(ENTER, delay=0.8)
        w.key("\x0b", "y", delay=0.5)           # Ctrl-K Y deletes the block it marked
        w.save()
        assert w.text() == " world\n", w.text()


# @scenario SC-palette-39
def test_the_palette_switches_the_keys_both_ways(tmp_path):
    """Options: Keys: Borland makes F2 save and Options: Keys: Modern Ctrl-S."""
    with _session(tmp_path, extra=MODERN) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(">keys borland", delay=0.6)
        w.key(ENTER, delay=0.8)
        w.key("X", delay=0.6)
        w.saved_text("\x1bOQ", delay=0.6)         # F2
        assert _disk(tmp_path, "t.txt") == "Xabc\n", _disk(tmp_path, "t.txt")
        w.menu(ALT.HELP, "c")
        expect_screen(w, "Command palette")
        w.key("keys modern", delay=0.6)
        w.key(ENTER, delay=0.8)
        w.key("Y", delay=0.6)
        w.saved_text(CTRL_S, delay=0.6)
        assert _disk(tmp_path, "t.txt") == "XYabc\n", _disk(tmp_path, "t.txt")


# @scenario SC-palette-39
def test_the_palette_switches_how_a_block_is_marked(tmp_path):
    """Selection blocks: Shift-Down selects the line and typing replaces it.
    After Options: Blocks: Anchor the same keys select nothing."""
    with _session(tmp_path, seed="a\nb\n", extra=MODERN) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(">blocks anchor", delay=0.6)
        w.key(ENTER, delay=0.8)
        w.key("\x1b[1;2B", "X", delay=0.6)
        w.save()
        assert w.text() == "a\nXb\n", w.text()
    other = tmp_path / "sel"
    other.mkdir()
    with _session(other, seed="a\nb\n", extra=MODERN) as w:
        w.key("\x1b[1;2B", "X", delay=0.6)
        w.save()
        assert w.text() == "Xb\n", w.text()


# @scenario SC-palette-40
def test_colon_m_and_a_digit_jumps_to_the_marker(tmp_path):
    """Ctrl-K 3 sets marker 3 on the third line; after Ctrl-Home, ':m3' goes back."""
    with _session(tmp_path, seed="a\nb\nc\nd\n", extra=MODERN) as w:
        w.key("\x1b[B", "\x1b[B", "\x0b", "3", "\x1b[1;5H", delay=0.5)
        w.key(CTRL_P, delay=0.5)
        w.key(":m3", delay=0.5)
        w.key(ENTER, delay=0.8)
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == "a\nb\nXc\nd\n", w.text()


# @scenario SC-palette-40
def test_set_marker_is_a_command_by_name_and_asks_which_marker(tmp_path):
    """'>set marker' names the command, asks for 0 to 9, and marker 3 is then
    where the cursor was: after Ctrl-Home, ':m3' goes back to the third line.
    Cancel sets nothing: ':m4' after it leaves the cursor where it is."""
    with _session(tmp_path, seed="a\nb\nc\nd\n", extra=MODERN) as w:
        w.key("\x1b[B", "\x1b[B", delay=0.5)
        w.key(CTRL_P, delay=0.5)
        w.key(">set marker", delay=0.6)
        assert _row_with(w, "Edit: Set Marker") is not None, _screen(w)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "Set Marker")
        w.key("\x08" * 3, "3", ENTER, delay=0.6)       # the field holds a number: replace it
        w.key("\x1b[1;5H", delay=0.5)
        w.key(CTRL_P, delay=0.5)
        w.key(":m3", delay=0.5)
        w.key(ENTER, delay=0.8)
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == "a\nb\nXc\nd\n", w.text()


# @scenario SC-palette-40
def test_cancelling_set_marker_sets_no_marker(tmp_path):
    with _session(tmp_path, seed="a\nb\nc\nd\n", extra=MODERN) as w:
        w.key("\x1b[B", "\x1b[B", delay=0.5)
        w.key(CTRL_P, delay=0.5)
        w.key(">set marker", delay=0.6)
        w.key(ENTER, delay=0.8)
        expect_screen(w, "Set Marker")
        w.key(ESC, delay=0.6)
        w.key("\x1b[1;5H", delay=0.5)             # Ctrl-Home: the first line
        w.key(CTRL_P, delay=0.5)
        w.key(":m0", delay=0.5)                   # marker 0 was never set
        w.key(ENTER, delay=0.8)
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == "Xa\nb\nc\nd\n", w.text()


# @scenario SC-palette-40
def test_colon_and_a_number_still_goes_to_a_line(tmp_path):
    with _session(tmp_path, seed="a\nb\nc\n", extra=MODERN) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(":2", delay=0.5)
        w.key(ENTER, delay=0.8)
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == "a\nXb\nc\n", w.text()


# @scenario SC-palette-41
def test_the_modern_bar_names_the_key_of_the_palette_and_borland_does_not(tmp_path):
    with _session(tmp_path, extra=MODERN) as w:
        bar = w.display()[-1]
        assert "^P Cmd" in bar, repr(bar)
    other = tmp_path / "borland"
    other.mkdir()
    with _session(other, extra=BORLAND) as w:
        assert "^P Cmd" not in w.display()[-1], repr(w.display()[-1])


# @scenario SC-palette-41
def test_the_modern_bar_with_cmd_still_ends_with_the_whole_quit_entry(tmp_path):
    """At 80 columns every entry fits: the drawn row ends with '^Q Quit', not
    a cut '^Q Qui'.  A render check, not the column table."""
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", cols=80,
                    env_extra=MODERN) as w:
        bar = w.display()[-1]
        assert "^P Cmd" in bar, repr(bar)
        assert bar.rstrip().endswith("^Q Quit"), repr(bar)


# @scenario SC-palette-41
def test_a_click_on_the_cmd_entry_opens_the_box(tmp_path):
    with _session(tmp_path, extra=MODERN) as w:
        rows = w.display()
        x = rows[-1].index("^P Cmd")
        w.key(_sgr(0, x + 3, len(rows), True), _sgr(0, x + 3, len(rows), False), delay=0.7)
        expect_screen(w, "Quick open")


ACCENT = "\u0301"                    # a combining acute: no cell of its own
ACCENTED_LETTER = "\u00e9"           # what one cell holds for a letter and it
NAME_MARKED = "cafe" + ACCENT + ".txt"
NAME_ACCENTED = "caf" + ACCENTED_LETTER + ".txt"   # the same name, precomposed
ACCENTS = 30                         # on one letter: macOS refuses a name with more (EILSEQ)
NAME_PILE = "inv" + ACCENT * ACCENTS + "o" + ACCENT * ACCENTS + "x" + ACCENT * ACCENTS + ".txt"


def _cells(w, y):
    """What the terminal holds in each column of screen row @y: a letter with
    the accents drawn on it is one cell."""
    return [w.screen.buffer[y][x].data for x in range(w.screen.columns)]


def _listed_row(workdir, typed, needle):
    """The cells of the palette's one list row that holds @needle, with the
    box open on @workdir and @typed in it."""
    with _session(workdir) as w:
        w.key(CTRL_P, delay=0.5)
        w.key(typed, delay=0.6)
        rows = w.display(drain=0)
        tops = [y for y, r in enumerate(rows) if "Quick open" in r]
        assert len(tops) == 1, _screen(w)
        hits = [y for y, r in enumerate(rows) if y > tops[0] and needle in r]
        assert len(hits) == 1, _screen(w)
        cells = _cells(w, hits[0])
        w.key(ESC, delay=0.4)
    return cells


def _name_end(cells):
    """The column the listed name ends at: the last cell of its '.txt'."""
    return max(x for x, c in enumerate(cells) if "t" in c)


# @scenario SC-palette-42
def test_a_listed_name_counts_its_accent_once(tmp_path, tmp_path_factory):
    """A file named cafe<accent>.txt is listed in the cells its letters take:
    the accent is drawn on its letter, so no blank cell follows it and the
    name ends at the column the same name written precomposed ends at."""
    (tmp_path / NAME_MARKED).write_text("x\n")
    accented = tmp_path_factory.mktemp("accented")
    (accented / NAME_ACCENTED).write_text("x\n")
    marked = _listed_row(tmp_path, "caf", ".txt")
    written = _listed_row(accented, "caf", ".txt")
    assert ACCENTED_LETTER in marked, \
        "the premise: the accent is drawn on its letter in %r" % marked
    at = marked.index(ACCENTED_LETTER)
    assert marked[at + 1] == ".", \
        "the accent takes a cell of its own: the cell after the letter holds " \
        "%r in %r" % (marked[at + 1], marked)
    assert _name_end(marked) == _name_end(written), \
        "a letter and its accent end at column %d, the same name precomposed " \
        "at %d: %r against %r" % (_name_end(marked), _name_end(written),
                                   marked, written)


# @scenario SC-palette-43
def test_a_pile_of_accents_in_a_listed_name_shows_its_tail(tmp_path):
    """Thirty accents on one letter are one letter to the user, so the list
    shows the name's tail: a name of nine letters fits the box with the
    ninety accents of three of them."""
    (tmp_path / NAME_PILE).write_text("x\n")
    cells = _listed_row(tmp_path, "in", "inv")
    shown = "".join(cells)
    assert ".txt" in shown, \
        "the accents took a cell each and pushed the name's tail out of the " \
        "box: %r" % cells


INVISIBLE_NAMES = ["a\u200dz.txt", "b\ufe0fz.txt", "c" + "\ufe0f" * 30 + "z.txt",
                   "d" + "\u200b" * 12 + "z.txt", "plainz.txt"]
BOX_BORDER = "x"


def _border_columns(w, names):
    """The columns of the box's right border on the rows that list @names,
    read from the cells the terminal holds."""
    columns = {}
    for y, row in enumerate(w.display(drain=0)):
        if "z.txt" not in row.replace("\ufe0f", "").replace("\u200b", ""):
            continue
        cells = _cells(w, y)
        borders = [x for x, c in enumerate(cells) if c == BOX_BORDER]
        columns[y] = borders[-1]
    return columns


# @scenario SC-palette-44
def test_a_joiner_a_selector_and_an_invisible_space_keep_the_box_whole(tmp_path):
    """Names with a joiner, a variation selector (alone and in a pile) and
    zero-width spaces are listed, and the box's right border stands in one
    column on every row, however many cells the invisible characters have."""
    for name in INVISIBLE_NAMES:
        (tmp_path / name).write_text("x\n")
    with _session(tmp_path) as w:
        w.key(CTRL_P, delay=0.5)
        w.key("z.txt", delay=0.6)
        columns = _border_columns(w, INVISIBLE_NAMES)
        shown = _screen(w)
        w.key(ESC, delay=0.4)
    # The names and the line the query was typed on.
    assert len(columns) == len(INVISIBLE_NAMES) + 1, \
        "not every name is listed (%r):\n%s" % (columns, shown)
    assert len(set(columns.values())) == 1, \
        "the box's right border is not in one column: %r\n%s" % (columns, shown)
