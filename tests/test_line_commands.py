"""The Modern style's line commands: comment, move, duplicate, unindent, and the
keys that switch window.

Each row sends what a terminal sends (the control byte 0x1f for Ctrl-/, the
xterm forms of Alt-Up and Ctrl-Shift-Alt-Down, the modifyOtherKeys form where a
byte cannot say the key) and reads an effect: the file on disk, the status
row, the lines a breakpoint is on.  Never the focus.  The Borland twin of a
row that shares a key holds the classic meaning in place.

The graphical twins are tests/x11/test_line_commands.py and
tests/wayland/test_line_commands.py.
"""
import pytest

import wpe_driver
from wpe_driver import WpeSession

MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}

CTRL_SLASH_LEGACY = "\x1f"             # every terminal sends 0x1f for Ctrl-/ and Ctrl-_
CTRL_SLASH_PROTOCOL = "\x1b[27;5;47~"  # modifyOtherKeys: Ctrl-/ as itself
ALT_UP, ALT_DOWN = "\x1b[1;3A", "\x1b[1;3B"
ALT_SHIFT_UP = "\x1b[1;4A"
CTRL_SHIFT_ALT_UP, CTRL_SHIFT_ALT_DOWN = "\x1b[1;8A", "\x1b[1;8B"
CTRL_PGUP, CTRL_PGDN = "\x1b[5;5~", "\x1b[6;5~"
SHIFT_TAB, TAB = "\x1b[Z", "\t"
CTRL_TAB = "\x1b[27;5;9~"
CTRL_SHIFT_TAB_MOK, CTRL_SHIFT_TAB_KITTY = "\x1b[27;6;9~", "\x1b[9;6u"
SHIFT_DOWN, SHIFT_UP = "\x1b[1;2B", "\x1b[1;2A"
DOWN, UP, END = "\x1b[B", "\x1b[A", "\x1b[F"
CTRL_K, CTRL_C_BYTE, CTRL_U_BYTE, CTRL_Z, CTRL_A, CTRL_N = "\x0b", "\x03", "\x15", "\x1a", "\x01", "\x0e"
F9 = "\x1b[20~"                        # Modern: toggle breakpoint
F1 = "\x1bOP"                          # the help viewer
SAY_NO_MARK = "No comment mark is known for this kind of file"
SAY_FIRST = "Already on the first line"
SAY_LAST = "Already on the last line"
SAY_CLOSES = "A line holds the comment end"


def _text(tmp_path, seed, keys, filename="t.txt", extra=MODERN):
    """The file on disk after @keys were sent to a window of @seed and saved."""
    with WpeSession(str(tmp_path), seed, filename=filename, env_extra=extra) as w:
        w.key(*keys, delay=0.4)
        w.save()
        return w.text()


def _screen_after(tmp_path, seed, keys, filename="t.txt", extra=MODERN):
    with WpeSession(str(tmp_path), seed, filename=filename, env_extra=extra) as w:
        w.key(*keys, delay=0.6)
        return "\n".join(w.display())


KEY_FORMS = [CTRL_SLASH_LEGACY, CTRL_SLASH_PROTOCOL]
KEY_IDS = ["byte-0x1f", "modifyOtherKeys"]


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("key", KEY_FORMS, ids=KEY_IDS)
def test_ctrl_slash_comments_the_cursor_line_with_the_languages_mark(tmp_path, key):
    assert _text(tmp_path, "int a;\n  int b;\n", [key], "t.cpp") == "// int a;\n  int b;\n"


# @scenario SC-modern-keymap-14
def test_ctrl_slash_again_takes_the_comment_off(tmp_path):
    seed = "int a;\n  int b;\n"
    with WpeSession(str(tmp_path), seed, filename="t.cpp", env_extra=MODERN) as w:
        w.key(CTRL_SLASH_LEGACY, delay=0.4)
        w.save()
        assert w.text() == "// int a;\n  int b;\n"
        w.key(CTRL_SLASH_LEGACY, delay=0.4)
        w.save()
        assert w.text() == seed


# @scenario SC-modern-keymap-14
def test_a_selection_is_commented_at_the_column_its_lines_share(tmp_path):
    """Two lines, one indented deeper: the marks line up at the shallower indent."""
    seed = "    a = 1\n      b = 2\nc = 3\n"
    keys = [SHIFT_DOWN, SHIFT_DOWN, CTRL_SLASH_LEGACY]
    assert _text(tmp_path, seed, keys, "t.py") == "    # a = 1\n    #   b = 2\nc = 3\n"


# @scenario SC-modern-keymap-14
def test_blank_lines_in_a_selection_are_left_alone(tmp_path):
    keys = [CTRL_A, CTRL_SLASH_LEGACY]
    assert _text(tmp_path, "a;\n\nb;\n", keys, "t.cpp") == "// a;\n\n// b;\n"


# @scenario SC-modern-keymap-14
def test_toggle_comments_every_line_when_one_of_them_is_not_commented(tmp_path):
    """The lines already commented get a second mark, as VS Code does."""
    keys = [CTRL_A, CTRL_SLASH_LEGACY]
    assert _text(tmp_path, "# a\nb\n", keys, "t.py") == "# # a\n# b\n"


# @scenario SC-modern-keymap-14
def test_a_language_with_only_a_pair_wraps_each_line_and_gives_it_back(tmp_path):
    seed = "int a;\n  int b;\n"
    keys = [CTRL_A, CTRL_SLASH_LEGACY]
    assert _text(tmp_path, seed, keys, "t.c") == "/* int a; */\n/*   int b; */\n"
    other = tmp_path / "back"
    other.mkdir()
    assert _text(other, seed, keys + keys, "t.c") == seed


# @scenario SC-modern-keymap-14
def test_a_line_that_holds_the_comment_end_is_refused_and_nothing_changes(tmp_path):
    """Wrapping it would end the comment before the line's end."""
    with WpeSession(str(tmp_path), "a /* b */ c\n", filename="t.c", env_extra=MODERN) as w:
        w.key(CTRL_SLASH_LEGACY, delay=0.6)
        assert SAY_CLOSES in "\n".join(w.display()), "\n".join(w.display())
        w.save()
        assert w.text() == "a /* b */ c\n"


# @scenario SC-modern-keymap-14
def test_a_file_with_no_comment_mark_says_so_and_stays_as_it_was(tmp_path):
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", env_extra=MODERN) as w:
        w.key(CTRL_SLASH_LEGACY, delay=0.6)
        assert SAY_NO_MARK in "\n".join(w.display()), "\n".join(w.display())
        w.save()
        assert w.text() == "abc\n"


# @scenario SC-modern-keymap-14
def test_ctrl_k_ctrl_c_comments_and_ctrl_k_ctrl_u_uncomments(tmp_path):
    seed = "a = 1\nb = 2\n"
    assert _text(tmp_path, seed, [CTRL_K, CTRL_C_BYTE], "t.py") == "# a = 1\nb = 2\n"
    other = tmp_path / "off"
    other.mkdir()
    keys = [CTRL_K, CTRL_C_BYTE, CTRL_K, CTRL_U_BYTE]
    assert _text(other, seed, keys, "t.py") == seed
    third = tmp_path / "idle"
    third.mkdir()
    assert _text(third, seed, [CTRL_K, CTRL_U_BYTE], "t.py") == seed


# @scenario SC-modern-keymap-14
def test_one_ctrl_z_takes_a_comment_of_many_lines_back(tmp_path):
    seed = "a = 1\nb = 2\nc = 3\n"
    with WpeSession(str(tmp_path), seed, filename="t.py", env_extra=MODERN) as w:
        w.key(CTRL_A, CTRL_SLASH_LEGACY, delay=0.4)
        w.save()
        assert w.text() == "# a = 1\n# b = 2\n# c = 3\n"
        w.key(CTRL_Z, delay=0.4)
        w.save()
        assert w.text() == seed


# @scenario SC-modern-keymap-14
def test_the_cursor_stays_on_its_character_when_its_line_is_commented(tmp_path):
    """The cursor is on the a of `int a;` in an indented line: the mark goes in
    at column 4 and the cursor is still before the a, so the typed X lands there."""
    keys = [RIGHT] * 8 + [CTRL_SLASH_LEGACY, "X"]
    assert _text(tmp_path, "    int a;\n", keys, "t.cpp") == "    // int Xa;\n"


# @scenario SC-modern-keymap-14
def test_the_cursor_in_the_indent_stays_where_it_was_when_its_line_is_commented(tmp_path):
    keys = [CTRL_SLASH_LEGACY, "X"]
    assert _text(tmp_path, "    int a;\n", keys, "t.cpp") == "X    // int a;\n"


# @scenario SC-modern-keymap-14
def test_the_cursor_stays_on_its_character_when_its_line_is_uncommented(tmp_path):
    keys = [RIGHT] * 11 + [CTRL_SLASH_LEGACY, "X"]
    assert _text(tmp_path, "    // int a;\n", keys, "t.cpp") == "    int Xa;\n"


# @scenario SC-modern-keymap-14
def test_a_commented_selection_stays_selected_and_shift_down_extends_it(tmp_path):
    """a and b are selected, the cursor at the start of c; Ctrl-/ comments them;
    Shift-Down then extends the same selection over c and X replaces all three."""
    keys = [SHIFT_DOWN, SHIFT_DOWN, CTRL_SLASH_LEGACY, SHIFT_DOWN, "X"]
    assert _text(tmp_path, "a\nb\nc\nd\n", keys, "t.py") == "Xd\n"


# @scenario SC-modern-keymap-14
def test_a_commented_selection_keeps_its_lines_selected(tmp_path):
    """The selection still covers a and b: X replaces both comment lines."""
    keys = [SHIFT_DOWN, SHIFT_DOWN, CTRL_SLASH_LEGACY, "X"]
    assert _text(tmp_path, "a\nb\nc\n", keys, "t.py") == "Xc\n"


# @scenario SC-modern-keymap-14
def test_ctrl_z_puts_the_cursor_back_where_a_comment_found_it(tmp_path):
    keys = [RIGHT] * 8 + [CTRL_SLASH_LEGACY, CTRL_Z, "X"]
    assert _text(tmp_path, "    int a;\n", keys, "t.cpp") == "    int Xa;\n"


# @scenario SC-modern-keymap-14
def test_ctrl_y_puts_the_cursor_where_a_comment_left_it(tmp_path):
    keys = [RIGHT] * 8 + [CTRL_SLASH_LEGACY, CTRL_Z, CTRL_Y, "X"]
    assert _text(tmp_path, "    int a;\n", keys, "t.cpp") == "    // int Xa;\n"


TEN = "abcdefghij"
LONG_LINE = TEN * 20                  # two rows: wider than Max. Columns already
WRAPS_WITH_MARK = TEN * 11 + "abcdefghi"   # one row, two rows once the mark is in


# @scenario SC-modern-keymap-14
def test_the_cursor_stays_on_its_character_in_a_line_of_two_rows(tmp_path):
    keys = [RIGHT] * 5 + [CTRL_SLASH_LEGACY, "X"]
    want = "# " + LONG_LINE[:5] + "X" + LONG_LINE[5:] + "\n"
    assert _text(tmp_path, LONG_LINE + "\n", keys, "t.py") == want


ALPHABET_LINE = ("abcdefghijklmnopqrstuvwxyz" * 8)[:205]   # two rows, the second of 85 bytes


# @scenario SC-modern-keymap-14
def test_the_cursor_on_the_second_row_of_a_line_stays_on_its_character(tmp_path):
    """Down, then three Right: the cursor is before the t, 123 bytes into the line."""
    keys = [DOWN] + [RIGHT] * 3 + [CTRL_SLASH_LEGACY, "X"]
    want = "# " + ALPHABET_LINE[:123] + "X" + ALPHABET_LINE[123:] + "\n"
    assert _text(tmp_path, ALPHABET_LINE + "\n", keys, "t.py") == want


PAIR_SEEDS = {"ascii": "a" * 201, "utf8": "a" + "é" * 100}   # 201 bytes: two rows in the file


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("kind", sorted(PAIR_SEEDS))
def test_ctrl_z_takes_a_pair_comment_of_a_line_of_two_rows_back_whole(tmp_path, kind):
    """C comments with a pair: the front mark goes in the first row, the end
    mark after the last.  One Ctrl-Z gives the line back byte for byte, and
    Ctrl-Y puts both marks again."""
    line = PAIR_SEEDS[kind]
    seed = line + "\nint b;\n"
    commented = "/* " + line + " */\nint b;\n"
    assert _text(tmp_path, seed, [RIGHT] * 6 + [CTRL_SLASH_LEGACY], "t.c") == commented
    undone = tmp_path / "undone"
    undone.mkdir()
    assert _text(undone, seed, [RIGHT] * 6 + [CTRL_SLASH_LEGACY, CTRL_Z], "t.c") == seed
    redone = tmp_path / "redone"
    redone.mkdir()
    assert _text(redone, seed, [RIGHT] * 6 + [CTRL_SLASH_LEGACY, CTRL_Z, CTRL_Y], "t.c") == commented


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("length", [117, 201], ids=["one-row-wraps", "two-rows"])
def test_ctrl_z_takes_a_pair_comment_of_a_line_that_wraps_back_whole(tmp_path, length):
    """A line that is one row and wraps once the pair is in, and a line of two
    rows: Ctrl-Z gives the line back byte for byte, and the pair comes off
    again with Ctrl-/."""
    line = "a" * length
    plain = line + "\nint b;\n"
    commented = "/* " + line + " */\nint b;\n"
    assert _text(tmp_path, plain, [CTRL_SLASH_LEGACY, CTRL_Z], "t.c") == plain
    off = tmp_path / "off"
    off.mkdir()
    assert _text(off, commented, [CTRL_SLASH_LEGACY], "t.c") == plain


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("length", [117, 201], ids=["one-row-wraps", "two-rows"])
def test_ctrl_z_takes_a_pair_uncomment_of_a_line_that_wraps_back_whole(tmp_path, length):
    line = "a" * length
    commented = "/* " + line + " */\nint b;\n"
    assert _text(tmp_path, commented, [CTRL_SLASH_LEGACY, CTRL_Z], "t.c") == commented


# @scenario SC-modern-keymap-14
def test_the_cursor_stays_on_its_character_in_a_line_the_mark_makes_wrap(tmp_path):
    keys = [RIGHT] * 5 + [CTRL_SLASH_LEGACY, "X"]
    want = "# " + WRAPS_WITH_MARK[:5] + "X" + WRAPS_WITH_MARK[5:] + "\n"
    assert _text(tmp_path, WRAPS_WITH_MARK + "\n", keys, "t.py") == want


# @scenario SC-modern-keymap-14
def test_ctrl_z_and_ctrl_y_keep_the_cursor_in_a_line_the_mark_makes_wrap(tmp_path):
    keys = [RIGHT] * 5 + [CTRL_SLASH_LEGACY, CTRL_Z, "X"]
    want = WRAPS_WITH_MARK[:5] + "X" + WRAPS_WITH_MARK[5:] + "\n"
    assert _text(tmp_path, WRAPS_WITH_MARK + "\n", keys, "t.py") == want
    other = tmp_path / "redo"
    other.mkdir()
    keys = [RIGHT] * 5 + [CTRL_SLASH_LEGACY, CTRL_Z, CTRL_Y, "X"]
    want = "# " + WRAPS_WITH_MARK[:5] + "X" + WRAPS_WITH_MARK[5:] + "\n"
    assert _text(other, WRAPS_WITH_MARK + "\n", keys, "t.py") == want


# @scenario SC-modern-keymap-14
def test_the_cursor_at_the_mark_column_stays_on_its_character(tmp_path):
    """Four blanks and the cursor in front of the i: the mark goes in at column
    4, and the cursor is behind it, before the i."""
    keys = [RIGHT] * 4 + [CTRL_SLASH_LEGACY, "X"]
    assert _text(tmp_path, "    int a;\n", keys, "t.cpp") == "    // Xint a;\n"


# @scenario SC-modern-keymap-14
def test_a_cursor_on_the_begin_of_the_block_at_the_mark_column_stays_on_the_begin(tmp_path):
    """The selection runs from the start of a up to the start of c, the cursor
    on its begin.  After Ctrl-/ the begin is in front of the mark, so a
    Shift-Right takes the first byte of the mark out of the selection and
    the typed X replaces the rest of it."""
    keys = [DOWN, DOWN, SHIFT_UP, SHIFT_UP, CTRL_SLASH_LEGACY, SHIFT_RIGHT, "X"]
    assert _text(tmp_path, "a\nb\nc\n", keys, "t.py") == "#Xc\n"


# @scenario SC-modern-keymap-14
def test_ctrl_z_of_a_commented_selection_gives_the_selection_back(tmp_path):
    keys = [SHIFT_DOWN, SHIFT_DOWN, CTRL_SLASH_LEGACY, CTRL_Z, "X"]
    assert _text(tmp_path, "a\nb\nc\n", keys, "t.py") == "Xc\n"


# @scenario SC-modern-keymap-14
def test_ctrl_slash_does_nothing_in_the_borland_style(tmp_path):
    assert _text(tmp_path, "int a;\n", [CTRL_SLASH_LEGACY], "t.cpp", extra=BORLAND) == "int a;\n"


# @scenario SC-modern-keymap-15
def test_alt_down_moves_the_line_down_and_the_cursor_goes_with_it(tmp_path):
    assert _text(tmp_path, "a\nb\nc\n", [ALT_DOWN, "X"]) == "b\nXa\nc\n"


# @scenario SC-modern-keymap-15
def test_alt_up_moves_the_line_up_and_the_cursor_goes_with_it(tmp_path):
    assert _text(tmp_path, "a\nb\nc\n", [DOWN, DOWN, ALT_UP, "X"]) == "a\nXc\nb\n"


# @scenario SC-modern-keymap-15
def test_alt_down_moves_a_selection_of_lines_and_it_stays_selected(tmp_path):
    """Typing replaces the selection, so what is left shows where it went."""
    keys = [SHIFT_DOWN, SHIFT_DOWN, ALT_DOWN, "X"]
    assert _text(tmp_path, "a\nb\nc\nd\n", keys) == "c\nXd\n"


# @scenario SC-modern-keymap-15
def test_the_last_line_moves_up_and_a_file_without_a_final_break_keeps_none(tmp_path):
    assert _text(tmp_path, "a\nb", [DOWN, ALT_UP]) == "b\na"
    other = tmp_path / "final"
    other.mkdir()
    assert _text(other, "a\nb\n", [DOWN, ALT_UP]) == "b\na\n"


# @scenario SC-modern-keymap-15
def test_a_line_moved_onto_the_last_one_leaves_the_file_whole(tmp_path):
    assert _text(tmp_path, "a\nb", [ALT_DOWN]) == "b\na"


# @scenario SC-modern-keymap-15
def test_one_ctrl_z_puts_a_moved_line_back(tmp_path):
    assert _text(tmp_path, "a\nb\nc\n", [ALT_DOWN, CTRL_Z, "X"]) == "Xa\nb\nc\n"


# @scenario SC-modern-keymap-15
def test_the_first_line_cannot_go_up_and_the_last_cannot_go_down(tmp_path):
    first = _screen_after(tmp_path, "a\nb\n", [ALT_UP])
    assert SAY_FIRST in first, first
    other = tmp_path / "last"
    other.mkdir()
    last = _screen_after(other, "a\nb\n", [DOWN, ALT_DOWN])
    assert SAY_LAST in last, last


PAGE_TEXT = "".join("line%d\n" % n for n in range(1, 61))
ALT_SHIFT_DOWN = "\x1b[1;4B"


def _line_of_x(text):
    """The 1-based line a typed X landed on."""
    return [i + 1 for i, row in enumerate(text.split("\n")) if "X" in row][0]


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("key", [ALT_DOWN, ALT_SHIFT_DOWN], ids=["alt", "alt-shift"])
def test_alt_down_still_pages_in_the_borland_style(tmp_path, key):
    """Borland keeps Alt-Down (and Shift-Alt-Down) as the page keys: a key set
    that binds nothing to the new Alt-Down code reads it as PgDn."""
    got = _text(tmp_path, PAGE_TEXT, [key, "X"], extra=BORLAND)
    assert _line_of_x(got) > 10, "X went on line %d" % _line_of_x(got)


# @scenario SC-modern-keymap-15
def test_a_breakpoint_travels_with_its_line(tmp_path):
    """F9 sets a breakpoint on line 2; Alt-Up moves that line to line 1 and the
    breakpoint is on it, not left on the line that came down; Ctrl-Z gives both
    back.  The margin reports source lines from 1."""
    with WpeSession(str(tmp_path), "int a;\nint b;\nint c;\n", filename="t.c",
                    env_extra=MODERN) as w:
        w.key(DOWN, F9, delay=0.5)
        assert w.breakpoint_lines(drain=0.4) == [2], w.breakpoint_lines()
        w.key(ALT_UP, delay=0.5)
        assert w.breakpoint_lines(drain=0.4) == [1], w.breakpoint_lines()
        w.key(CTRL_Z, delay=0.5)
        assert w.breakpoint_lines(drain=0.4) == [2], w.breakpoint_lines()


# @scenario SC-modern-keymap-16
def test_ctrl_shift_alt_down_copies_the_line_below_and_the_cursor_goes_to_the_copy(tmp_path):
    assert _text(tmp_path, "a\nb\n", [CTRL_SHIFT_ALT_DOWN, "X"]) == "a\nXa\nb\n"


# @scenario SC-modern-keymap-16
def test_ctrl_shift_alt_up_copies_the_line_above_and_the_cursor_stays_on_the_upper_copy(tmp_path):
    assert _text(tmp_path, "a\nb\n", [CTRL_SHIFT_ALT_UP, "X"]) == "Xa\na\nb\n"


# @scenario SC-modern-keymap-16
def test_a_selection_of_lines_is_copied_below_itself_and_the_copy_is_selected(tmp_path):
    keys = [SHIFT_DOWN, SHIFT_DOWN, CTRL_SHIFT_ALT_DOWN, "X"]
    assert _text(tmp_path, "a\nb\nc\n", keys) == "a\nb\nXc\n"   # X replaced the copy and its breaks


# @scenario SC-modern-keymap-16
def test_the_last_line_is_copied_and_keeps_the_files_ending(tmp_path):
    assert _text(tmp_path, "a\nb", [DOWN, CTRL_SHIFT_ALT_DOWN]) == "a\nb\nb"


# @scenario SC-modern-keymap-16
def test_one_ctrl_z_takes_the_copy_away(tmp_path):
    with WpeSession(str(tmp_path), "a\nb\n", filename="t.txt", env_extra=MODERN) as w:
        w.key(CTRL_SHIFT_ALT_DOWN, delay=0.4)
        w.save()
        assert w.text() == "a\na\nb\n"
        w.key(CTRL_Z, delay=0.4)
        w.save()
        assert w.text() == "a\nb\n"


# @scenario SC-modern-keymap-17
def test_ctrl_page_down_and_up_switch_window_in_modern(tmp_path):
    """A second window is made with Ctrl-N; Ctrl-PgUp goes back to the file."""
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", env_extra=MODERN) as w:
        w.key(CTRL_N, delay=0.6)
        w.key("Z", CTRL_PGUP, delay=0.6)       # the new window gets Z, then the file is shown
        w.key("Y", delay=0.4)
        w.save()
        assert w.text() == "Yabc\n"


# @scenario SC-modern-keymap-17
def test_ctrl_page_down_goes_to_the_end_of_the_text_in_borland(tmp_path):
    seed = "".join("line%d\n" % n for n in range(1, 31))
    got = _text(tmp_path, seed, [CTRL_PGDN, "X"], extra=BORLAND)
    assert got.endswith("line30X\n"), got[-20:]


# @scenario SC-modern-keymap-18
def test_tab_indents_and_shift_tab_unindents_a_selection_of_lines(tmp_path):
    """One step is Tabstops / 2 columns, the step Block > Move to LefT takes."""
    seed = "        a\n        b\nc\n"
    keys = [SHIFT_DOWN, SHIFT_DOWN, SHIFT_TAB]
    assert _text(tmp_path, seed, keys) == "    a\n    b\nc\n"


# @scenario SC-modern-keymap-18
def test_shift_tab_without_a_selection_unindents_the_cursors_line(tmp_path):
    seed = "        a\n        b\n"
    assert _text(tmp_path, seed, [DOWN, SHIFT_TAB]) == "        a\n    b\n"


# @scenario SC-modern-keymap-18
def test_shift_tab_is_silent_on_a_line_with_nothing_to_take_off(tmp_path):
    """The first line has no indent and says nothing; the next one still unindents."""
    with WpeSession(str(tmp_path), "a\n        b\n", filename="t.txt", env_extra=MODERN) as w:
        w.key(SHIFT_TAB, delay=0.4)
        assert "unchanged" not in "\n".join(w.display()), "\n".join(w.display())
        w.key(DOWN, SHIFT_TAB, delay=0.4)
        w.save()
        assert w.text() == "a\n    b\n"


# @scenario SC-modern-keymap-18
def test_shift_tab_does_nothing_in_the_borland_style(tmp_path):
    assert _text(tmp_path, "    a\n", [SHIFT_TAB], extra=BORLAND) == "    a\n"


# ---- the fix round of the line commands ----

CTRL_Y = "\x19"
ENTER = "\r"
RIGHT = "\x1b[C"
SHIFT_RIGHT = "\x1b[1;2C"
SAY_NO_COMMENT = "No comment mark on these lines"
FIVE = "l1\nl2\nl3\nl4\nl5\n"


def _palette_modern(w, name):
    """Ctrl-P, '>' and the command's name, Enter."""
    w.key("\x10", delay=0.5)
    w.key(">" + name, delay=0.6)
    w.key(ENTER, delay=0.8)


def _palette_borland(w, name):
    """Help > Command palette, the command's name, Enter."""
    w.menu(wpe_driver.ALT.HELP, "c")
    assert wpe_driver.wait_screen(w, "Command palette"), "\n".join(w.display())
    w.key(name, delay=0.6)
    w.key(ENTER, delay=0.8)


def _block_on_lines_3_and_4(w):
    """Borland: mark l3 and l4 (Ctrl-K B on l3, Ctrl-K K on the start of l5)
    and put the cursor back on l1."""
    w.key(DOWN, DOWN, CTRL_K, "b", DOWN, DOWN, CTRL_K, "k", UP, UP, UP, UP, delay=0.3)


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("command, want", [
    ("move line down", "Xl1\nl2\nl5\nl3\nl4\n"),
    ("duplicate line", "Xl1\nl2\nl3\nl4\nl3\nl4\nl5\n"),
    ("move line up", "Xl1\nl3\nl4\nl2\nl5\n"),
    ("duplicate line up", "Xl1\nl2\nl3\nl4\nl3\nl4\nl5\n"),
], ids=["move-down", "duplicate", "move-up", "duplicate-up"])
def test_a_palette_line_command_keeps_a_cursor_that_is_not_on_the_lines(tmp_path, command, want):
    """The block is on l3 and l4 and the cursor on l1: the command works on the
    block's lines and the cursor stays on l1, where the typed X goes."""
    with WpeSession(str(tmp_path), FIVE, filename="t.txt", env_extra=BORLAND) as w:
        _block_on_lines_3_and_4(w)
        _palette_borland(w, command)
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == want, w.text()


# @scenario SC-modern-keymap-15
def test_a_cursor_on_the_block_end_follows_the_block_end(tmp_path):
    """Borland: the block l1-l2 ends at the start of l3, where the cursor is
    after Ctrl-K K.  The block goes down past l3 and the cursor, being the
    block's end, goes with it to the start of l4."""
    with WpeSession(str(tmp_path), FIVE, filename="t.txt", env_extra=BORLAND) as w:
        w.key(CTRL_K, "b", DOWN, DOWN, CTRL_K, "k", delay=0.3)
        _palette_borland(w, "move line down")
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == "l3\nl1\nl2\nXl4\nl5\n", w.text()


# @scenario SC-modern-keymap-15
def test_a_cursor_on_the_traded_line_that_is_not_a_block_end_goes_the_other_way(tmp_path):
    """Borland: the block l1-l2 ends at the start of l3; the cursor then moves
    right on l3, so it is not a block end.  The block goes down past l3 and the
    cursor, on l3, goes up with it to the first line."""
    with WpeSession(str(tmp_path), FIVE, filename="t.txt", env_extra=BORLAND) as w:
        w.key(CTRL_K, "b", DOWN, DOWN, CTRL_K, "k", RIGHT, delay=0.3)
        _palette_borland(w, "move line down")
        w.key("X", delay=0.4)
        w.save()
        assert w.text() == "lX3\nl1\nl2\nl4\nl5\n", w.text()


# @scenario SC-modern-keymap-15
def test_modern_move_down_of_a_shift_selection_lets_the_next_shift_down_extend_it(tmp_path):
    """Shift-Down twice selects a and b; Alt-Down moves them under c; the next
    Shift-Down extends that selection over d, and X replaces all three."""
    keys = [SHIFT_DOWN, SHIFT_DOWN, ALT_DOWN, SHIFT_DOWN, "X"]
    assert _text(tmp_path, "a\nb\nc\nd\ne\n", keys) == "c\nXe\n"


# @scenario SC-modern-keymap-15
def test_modern_move_up_of_a_shift_selection_lets_the_next_shift_down_extend_it(tmp_path):
    """Down to c, Shift-Down selects c, Alt-Up moves it above b; the next
    Shift-Down extends the moved selection over b, and X replaces both."""
    keys = [DOWN, DOWN, SHIFT_DOWN, ALT_UP, SHIFT_DOWN, "X"]
    assert _text(tmp_path, "a\nb\nc\nd\n", keys) == "a\nXd\n"


# @scenario SC-modern-keymap-15
def test_modern_duplicate_up_of_a_shift_selection_lets_the_next_shift_down_extend_it(tmp_path):
    """Shift-Down selects a; duplicating it upward leaves the selection on the
    copy that the cursor stays with; the next Shift-Down extends it."""
    keys = [SHIFT_DOWN, CTRL_SHIFT_ALT_UP, SHIFT_DOWN, "X"]
    assert _text(tmp_path, "a\nb\nc\n", keys) == "Xb\nc\n"


# @scenario SC-modern-keymap-18
def test_unindent_of_the_cursors_line_leaves_a_block_marked_elsewhere(tmp_path):
    """Borland: 'ab' is the block on line 3, the cursor is on line 1.  The
    palette's Unindent takes the indent off line 1, and Ctrl-K Y still deletes
    the block."""
    seed = "        x\nl2\nab\nl4\n"
    with WpeSession(str(tmp_path), seed, filename="t.txt", env_extra=BORLAND) as w:
        w.key(DOWN, DOWN, CTRL_K, "b", RIGHT, RIGHT, CTRL_K, "k", UP, UP, delay=0.3)
        _palette_borland(w, "unindent")
        w.key(CTRL_K, "y", delay=0.5)
        w.save()
        assert w.text() == "    x\nl2\n\nl4\n", w.text()


# @scenario SC-modern-keymap-18
def test_shift_tab_keeps_the_cursor_on_the_same_character(tmp_path):
    seed = "        a\n"
    assert _text(tmp_path, seed, [RIGHT] * 8 + [SHIFT_TAB, "X"]) == "    Xa\n"


# @scenario SC-modern-keymap-18
def test_shift_tab_gives_back_the_blanks_of_a_tab_it_cuts(tmp_path):
    """Tabstops is 8 here, so a step is 4 columns: of two tabs, the second goes
    and 4 blanks stay in its place."""
    assert _text(tmp_path, "\t\ta\n", [SHIFT_TAB]) == "\t    a\n"


# @scenario SC-modern-keymap-14
def test_a_line_with_two_comments_and_code_between_is_not_one_wrapped_comment(tmp_path):
    """'/* a */ int b; /* c */' starts and ends with the marks but is code in
    the middle: Ctrl-/ refuses it, as it does a line that holds the comment end,
    and Ctrl-K Ctrl-U says there is nothing to take off."""
    seed = "/* a */ int b; /* c */\n"
    with WpeSession(str(tmp_path), seed, filename="t.c", env_extra=MODERN) as w:
        w.key(CTRL_SLASH_LEGACY, delay=0.6)
        assert SAY_CLOSES in "\n".join(w.display()), "\n".join(w.display())
        w.key(CTRL_K, CTRL_U_BYTE, delay=0.6)
        assert SAY_NO_COMMENT in "\n".join(w.display()), "\n".join(w.display())
        w.save()
        assert w.text() == seed


# @scenario SC-modern-keymap-14
def test_taking_the_comment_off_lines_with_none_says_so_and_changes_nothing(tmp_path):
    with WpeSession(str(tmp_path), "a = 1\nb = 2\n", filename="t.py", env_extra=MODERN) as w:
        w.key(CTRL_A, CTRL_K, CTRL_U_BYTE, delay=0.6)
        assert SAY_NO_COMMENT in "\n".join(w.display()), "\n".join(w.display())
        w.save()
        assert w.text() == "a = 1\nb = 2\n"


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("keys, seed, filename, want", [
    ([CTRL_SLASH_LEGACY], "a = 1\nb = 2\n", "t.py", "# a = 1\nb = 2\n"),
    ([ALT_DOWN], "a\nb\nc\n", "t.txt", "b\na\nc\n"),
    ([CTRL_SHIFT_ALT_DOWN], "a\nb\n", "t.txt", "a\na\nb\n"),
    ([SHIFT_TAB], "        a\nb\n", "t.txt", "    a\nb\n"),
], ids=["comment", "move", "duplicate", "unindent"])
def test_ctrl_y_gives_each_line_command_back_after_ctrl_z(tmp_path, keys, seed, filename, want):
    with WpeSession(str(tmp_path), seed, filename=filename, env_extra=MODERN) as w:
        w.key(*keys, delay=0.4)
        w.key(CTRL_Z, delay=0.4)
        w.save()
        assert w.text() == seed, w.text()
        w.key(CTRL_Y, delay=0.4)
        w.save()
        assert w.text() == want, w.text()


# @scenario SC-modern-keymap-14
def test_the_line_commands_keep_utf8_and_wide_lines_whole(tmp_path):
    seed = "é日本 = 1\nb = 2\n"
    assert _text(tmp_path, seed, [CTRL_SLASH_LEGACY], "t.py") == "# " + seed
    one = tmp_path / "move"
    one.mkdir()
    assert _text(one, seed, [ALT_DOWN], "t.py") == "b = 2\né日本 = 1\n"
    two = tmp_path / "copy"
    two.mkdir()
    assert _text(two, seed, [CTRL_SHIFT_ALT_DOWN], "t.py") == "é日本 = 1\n" + seed
    three = tmp_path / "unindent"
    three.mkdir()
    assert _text(three, "        é日\n", [SHIFT_TAB], "t.py") == "    é日\n"


def _fault_env(tmp_path, point, n, extra=MODERN):
    env = dict(extra)
    env["XWPE_TEST_FAULT"] = "%s:%d" % (point, n)
    env["XWPE_UI_TRACE"] = str(tmp_path / "ui.trace")
    return env


def _trace(tmp_path):
    path = tmp_path / "ui.trace"
    return path.read_text() if path.exists() else ""


def _faulted(tmp_path, point, n, seed, keys, filename, whole):
    """Run @keys with memory cut at the n-th allocation of @point: the file is
    @whole (the command was made) or @seed with the status row saying so."""
    with WpeSession(str(tmp_path), seed, filename=filename,
                    env_extra=_fault_env(tmp_path, point, n)) as w:
        w.key(*keys, delay=0.5)
        screen = "\n".join(w.display(drain=0.3))
        w.save()
        got = w.text()
    assert "buffer fault %s armed" % point in _trace(tmp_path), _trace(tmp_path)
    assert got in (seed, whole), "neither the old text nor the whole change: %r" % got
    if got == seed:
        assert "Out of memory" in screen, screen
    return got


FAULT_COUNTS = range(1, 7)


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("n", FAULT_COUNTS)
def test_a_line_move_refused_for_memory_changes_nothing(tmp_path, n):
    seed = "a\nb\nc\n"
    got = _faulted(tmp_path, "block-move", n, seed, [ALT_DOWN], "t.txt", "b\na\nc\n")
    if n == 1:
        assert got == seed


# @scenario SC-modern-keymap-16
@pytest.mark.parametrize("n", FAULT_COUNTS)
def test_a_line_copy_refused_for_memory_changes_nothing(tmp_path, n):
    seed = "a\nb\n"
    got = _faulted(tmp_path, "block-copy", n, seed, [CTRL_SHIFT_ALT_DOWN], "t.txt", "a\na\nb\n")
    if n == 1:
        assert got == seed


# @scenario SC-modern-keymap-14
@pytest.mark.parametrize("n", FAULT_COUNTS)
def test_a_comment_refused_for_memory_changes_nothing(tmp_path, n):
    seed = "a = 1\nb = 2\n"
    got = _faulted(tmp_path, "comment", n, seed, [CTRL_A, CTRL_SLASH_LEGACY], "t.py",
                   "# a = 1\n# b = 2\n")
    if n == 1:
        assert got == seed


READ_ONLY_SAY = "Read-only window: the text is unchanged"


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("key, seed, filename", [
    (CTRL_SLASH_LEGACY, "a = 1\n", "t.py"),
    (CTRL_SHIFT_ALT_DOWN, "a\nb\n", "t.txt"),
    ("\x10>unindent\r", "    a\n", "t.txt"),
], ids=["comment", "duplicate", "unindent-by-name"])
def test_a_line_command_in_a_read_only_file_says_so_and_changes_nothing(tmp_path, key, seed,
                                                                        filename):
    from edit_model.oracle import EditSession
    with EditSession(str(tmp_path), seed, filename=filename, file_mode=0o444,
                     env_extra=MODERN) as s:
        before = s.last.win.text_rows()
        s.send(["\x10"] + list(">unindent") + ["\r"] if key.startswith("\x10") else [key])
        assert READ_ONLY_SAY in s.display()[-1], "\n".join(s.display())
        assert s.last.win.text_rows() == before


# @scenario SC-modern-keymap-15
def test_a_move_by_name_in_a_read_only_file_says_so_and_changes_nothing(tmp_path):
    """The palette's "move line down" runs the move line command itself, not
    the key, so the read-only refusal is the command's own guard.  The file has
    one line, the last: without the guard the command would say "Already on the
    last line" before the buffer ever refused."""
    from edit_model.oracle import EditSession
    with EditSession(str(tmp_path), "a\n", filename="t.txt", file_mode=0o444,
                     env_extra=MODERN) as s:
        before = s.last.win.text_rows()
        s.send(["\x10"] + list(">move line down") + ["\r"])
        assert READ_ONLY_SAY in s.display()[-1], "\n".join(s.display())
        assert s.last.win.text_rows() == before


def _cursor_line(rows):
    """The line number the window's frame says the cursor is on ("18:1")."""
    import re
    for row in rows:
        found = re.search(r"(\d+):\d+\s+q", row)
        if found:
            return int(found.group(1))
    return None


# @scenario SC-modern-keymap-15
@pytest.mark.parametrize("key", [ALT_DOWN, ALT_UP], ids=["down", "up"])
def test_alt_arrows_page_a_read_only_file_instead_of_refusing_a_move(tmp_path, key):
    """A window whose text cannot change has no line to move: Alt-Down pages it
    as the console always did, Alt-Up pages back, and neither says the window
    is read-only.  The key table folds the key, not the move line command."""
    from edit_model.oracle import EditSession
    with EditSession(str(tmp_path), PAGE_TEXT, filename="t.txt", file_mode=0o444,
                     env_extra=MODERN) as s:
        s.send([ALT_DOWN])
        down = "\n".join(s.display())
        assert _cursor_line(s.display()) > 1, down
        assert READ_ONLY_SAY not in down, down
        if key == ALT_UP:
            s.send([ALT_UP])
            up = "\n".join(s.display())
            assert up != down, up
            assert _cursor_line(s.display()) == 1, up
            assert READ_ONLY_SAY not in up, up


# Alt-Up presses that bring the Messages window back to its first line.
MESSAGES_PAGES_BACK = 8


def _messages_rows(rows):
    """The text rows of the Messages window: between its title row and its
    bottom border, without the frame and the scroll bar."""
    inside = []
    seen_title = False
    for row in rows:
        if " Messages " in row:
            seen_title = True
        elif seen_title and row.startswith("m"):
            break
        elif seen_title:
            inside.append(row[1:-1].rstrip())
    return [row for row in inside if row]


# @scenario SC-modern-keymap-15
def test_alt_down_does_not_say_read_only_in_the_messages_window(tmp_path):
    """Window > Messages is a window nobody types into: Alt-Down there is the
    page key, not a refused line move."""
    seed = "".join("int v%d = ;\n" % n for n in range(1, 40))
    with WpeSession(str(tmp_path), seed, filename="t.c", env_extra=MODERN) as w:
        w.key(wpe_driver.ALT.RUN, "\r", delay=2.5)
        w.key(wpe_driver.ALT.WINDOW, "m", delay=0.8)
        before = _messages_rows(w.display())
        assert before and "gcc -c" in before[0], before
        w.key(ALT_DOWN, delay=0.6)
        screen = "\n".join(w.display())
        assert READ_ONLY_SAY not in screen, screen
        assert _messages_rows(w.display()) != before, "Alt-Down did not move the view:\n" + screen
        w.key(*[ALT_UP] * MESSAGES_PAGES_BACK, delay=0.4)
        back = _messages_rows(w.display())
        # paging back past the first line leaves a blank row on top, which
        # shortens the text by a row at the foot: the rows left are the same
        assert len(back) >= len(before) - 1 and back == before[:len(back)], \
            "the text of Messages changed:\n%r\n%r" % (before, back)


# @scenario SC-modern-keymap-15
def test_alt_arrows_page_the_help_viewer_instead_of_refusing_a_move(tmp_path):
    """F1 opens the help viewer, the other window nobody types into: Alt-Down
    pages it as the console always did, Alt-Up brings the same page back, and
    neither says the window is read-only."""
    with WpeSession(str(tmp_path), "abc\n", filename="t.c", env_extra=MODERN) as w:
        w.key(F1, delay=1.0)
        opened = w.display()
        assert any("<BSP> Back" in row for row in opened), "\n".join(opened)
        w.key(ALT_DOWN, delay=0.6)
        down = w.display()
        assert down != opened, "Alt-Down did not page the help viewer:\n" + "\n".join(down)
        assert READ_ONLY_SAY not in "\n".join(down), "\n".join(down)
        w.key(ALT_UP, delay=0.6)
        up = w.display()
        assert READ_ONLY_SAY not in "\n".join(up), "\n".join(up)
        assert up == opened, "Alt-Up did not bring the first page back:\n" + "\n".join(up)


# @scenario SC-modern-keymap-17
def test_ctrl_page_up_twice_walks_the_ring_back_the_way_page_down_walks_it(tmp_path):
    """Three windows, the file first.  Ctrl-PgUp twice from the third reaches
    the file (third, second, file); the old step swapped the last two and came
    back to the third."""
    got = _text(tmp_path, "abc\n", [CTRL_N, CTRL_N, CTRL_PGUP, CTRL_PGUP, "Y"])
    assert got == "Yabc\n", got


# @scenario SC-modern-keymap-17
def test_ctrl_page_up_undoes_ctrl_page_down_in_a_ring_of_three(tmp_path):
    """Down, up, up, down, down walks file, third, second, third, file."""
    keys = [CTRL_N, CTRL_N, CTRL_PGDN, CTRL_PGUP, CTRL_PGUP, CTRL_PGDN, CTRL_PGDN, "Y"]
    got = _text(tmp_path, "abc\n", keys)
    assert got == "Yabc\n", got


# @scenario SC-modern-keymap-17
@pytest.mark.parametrize("report", [
    pytest.param(CTRL_SHIFT_TAB_MOK, id="modifyOtherKeys"),
    pytest.param(CTRL_SHIFT_TAB_KITTY, id="kitty"),
])
def test_ctrl_shift_tab_walks_the_ring_back_as_ctrl_page_up_does(tmp_path, report):
    """Three windows, the file first.  Ctrl-Shift-Tab twice from the third
    reaches the file, as Ctrl-PgUp twice does; it was Shift-Tab, which
    unindented the third window."""
    got = _text(tmp_path, "abc\n", [CTRL_N, CTRL_N, report, report, "Y"])
    assert got == "Yabc\n", got


# @scenario SC-modern-keymap-17
def test_ctrl_shift_tab_undoes_ctrl_tab_in_a_ring_of_three(tmp_path):
    """Ctrl-Tab goes to the next window and Ctrl-Shift-Tab back: from the
    third window of three, two forward reach the second and one back reaches
    the file, where the next letter goes."""
    keys = [CTRL_N, CTRL_N, CTRL_TAB, CTRL_TAB, CTRL_SHIFT_TAB_MOK, "Y"]
    got = _text(tmp_path, "abc\n", keys)
    assert got == "Yabc\n", got


# @scenario SC-modern-keymap-17
@pytest.mark.parametrize("style,open_replace", [
    pytest.param(BORLAND, "\x1b[1;3S", id="borland-alt-f4"),
    pytest.param(MODERN, "\x12", id="modern-ctrl-r"),
])
def test_ctrl_shift_tab_moves_the_focus_back_in_a_box_as_shift_tab_does(tmp_path, style,
                                                                       open_replace):
    """In a box nothing binds Ctrl-Shift-Tab, and a legacy terminal sends
    Shift-Tab's sequence for it, so it moves the focus back as Shift-Tab
    does.  In the Replace box: type A, Tab to New Text and type B, then the key
    and C: the C goes into Text to Find, where it replaces the A.  A key that
    was lost would leave the focus in New Text and put the C there."""
    rows = _screen_after(tmp_path, "abc\n",
                         [open_replace, "A", "\t", "B", CTRL_SHIFT_TAB_MOK, "C"],
                         extra=style).splitlines()
    find = [r for r in rows if "Text to Find:" in r]
    new = [r for r in rows if "New Text:" in r]
    assert find and "Text to Find:  C" in find[0], "\n".join(rows)
    assert new and "New Text:      B" in new[0], "\n".join(rows)


def _front_window_number(rows):
    """The number on the frame row that carries the close box: only the
    window in front has one."""
    boxed = [r for r in rows if "✕" in r]
    assert len(boxed) == 1, rows[:6]
    digits = boxed[0].split("✕")[0].rstrip(" □q")
    return digits[-1]


# @scenario SC-modern-keymap-17
def test_ctrl_page_keys_redraw_the_frames_of_the_new_front_window(tmp_path):
    """Three windows: after each Ctrl-PgUp and Ctrl-PgDn the close box is on the
    frame of the window now in front, so the screen follows the stack."""
    with WpeSession(str(tmp_path), "abc\n", filename="t.c", env_extra=MODERN) as w:
        w.key(CTRL_N, CTRL_N, delay=0.6)
        assert _front_window_number(w.display()) == "3"
        w.key(CTRL_PGUP, delay=0.6)
        assert _front_window_number(w.display()) == "2"
        w.key(CTRL_PGDN, delay=0.6)
        assert _front_window_number(w.display()) == "3"
