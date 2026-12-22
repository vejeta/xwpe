"""Every key of the Modern table drives its action, and the keys that matter
do what they say.

The first group is generated from the table: tools/keymap-texi --dump modern
lists every Modern row, and one row of this file per key sends it as a
terminal would and reads, from the editor's own trace (XWPE_UI_TRACE), which
action the key table gave the dispatcher.  A binding added to the table is
tested the day it is added; a key the table binds and the editor never reads
shows here.

The second group runs the keys on text: Ctrl-S saves, Ctrl-Z and Ctrl-Y undo
and redo, Ctrl-A, Ctrl-L, Ctrl-D and Esc select and drop a selection, and
the keys the Modern style gives up (Ctrl-P is quick open there, Ctrl-K Ctrl-X
is a chord) do what the Borland style's did only in the Borland style.
"""
import os
import re
import subprocess

import pytest

from wpe_driver import WPE_BIN, WpeSession

TOOL = os.path.join(os.path.dirname(os.path.abspath(WPE_BIN)), "tools", "keymap-texi")
# The most the table's dump takes, asked at collection, before any row.
DUMP_S = 30
DIRECT_CONTEXTS = ("Windows and menus", "Programming", "Debugger", "Editing", "Cursor keys",
                   "After Ctrl-K")
MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}
SEED_C = "int main(void) { return 0; }\n"
QUIT_WAIT_S = 6.0

# What a terminal sends: the xterm forms, and the modifyOtherKeys form for a
# key that has no legacy byte of its own.
FIRST_CODE_CTRL_SHIFT = 1100
CTRL_SHIFT_LAST = 1125
SPECIAL = {
    "Ctrl-H": "\x1b[27;5;104~",       # the key of its own, not Backspace
    "Ctrl-Tab": "\x1b[27;5;9~",
    "Ctrl-Shift-Tab": "\x1b[27;6;9~",
    "Ctrl-Space": "\x1b[27;5;32~",
    "Ctrl-`": "\x1b[27;5;96~",
    "Ctrl-Shift-Space": "\x1b[27;6;32~",
    "Ctrl-.": "\x1b[27;5;46~",
    "Ctrl-]": "\x1b[27;5;93~",
    "Ctrl-[": "\x1b[27;5;91~",
    "Ctrl-Backspace": "\x1b[27;5;127~",
    "Ins": "\x1b[2~",
    "Ctrl-Del": "\x1b[3;5~",
    "Shift-Del": "\x1b[3;2~",
    "Ctrl-Ins": "\x1b[2;5~",
    "Shift-Ins": "\x1b[2;2~",
    "Alt-Backspace": "\x1b\x7f",
    "Alt-Space": "\x1b ",
    "Alt-0": "\x1b0",
    "Ctrl-/": "\x1b[27;5;47~",          # the key of its own; 0x1f is the next row
    "Ctrl-_": "\x1f",                   # what every terminal sends for Ctrl-/
    "Alt-Up": "\x1b[1;3A",
    "Alt-Down": "\x1b[1;3B",
    "Ctrl-Shift-Alt-Up": "\x1b[1;8A",
    "Ctrl-Shift-Alt-Down": "\x1b[1;8B",
    "Shift-Tab": "\x1b[Z",
}
FUNCTION = re.compile(r"^(?:(Shift|Ctrl|Alt)-)?F(\d+)$")
CTRL_LETTER = re.compile(r"^Ctrl-([A-Z])$")
ALT_LETTER = re.compile(r"^Alt-([A-Z])$")
MODIFIER = {None: 0, "Shift": 2, "Alt": 3, "Ctrl": 5}
TILDE_CODE = {5: 15, 6: 17, 7: 18, 8: 19, 9: 20, 10: 21, 11: 23, 12: 24}
CURSOR_KEY = re.compile(r"^(Ctrl-Shift-|Ctrl-|Shift-)?(Up|Down|Left|Right|Home|End|PgUp|PgDn)$")
CURSOR_MODIFIER = {None: 0, "Shift-": 2, "Ctrl-": 5, "Ctrl-Shift-": 6}
CURSOR_FINAL = {"Up": "A", "Down": "B", "Right": "C", "Left": "D", "Home": "H", "End": "F"}
CURSOR_TILDE = {"PgUp": 5, "PgDn": 6}
CHORD = re.compile(r"^Ctrl-K Ctrl-([A-Z])$")
CTRL_K = chr(11)


def cursor_key_bytes(name):
    """The bytes of an arrow, Home, End or page key with Ctrl and Shift held,
    or None when @name is not one."""
    m = CURSOR_KEY.match(name)
    if not m:
        return None
    mod, key = CURSOR_MODIFIER[m.group(1)], m.group(2)
    if key in CURSOR_TILDE:
        return "\x1b[%d~" % CURSOR_TILDE[key] if not mod else "\x1b[%d;%d~" % (CURSOR_TILDE[key], mod)
    return "\x1b[%s" % CURSOR_FINAL[key] if not mod else "\x1b[1;%d%s" % (mod, CURSOR_FINAL[key])


def key_bytes(code, name):
    """The bytes a terminal sends for a table row, or None for a row no
    terminal sends (a click, a Sun key, a range)."""
    if name in SPECIAL:
        return SPECIAL[name]
    cursor = cursor_key_bytes(name)
    if cursor:
        return cursor
    m = CHORD.match(name)
    if m:
        return CTRL_K + chr(ord(m.group(1)) - ord("A") + 1)
    m = FUNCTION.match(name)
    if m:
        mod, n = MODIFIER[m.group(1)], int(m.group(2))
        if n <= 4:
            letter = "PQRS"[n - 1]
            return "\x1b[1;%d%s" % (mod, letter) if mod else "\x1bO" + letter
        return ("\x1b[%d;%d~" % (TILDE_CODE[n], mod)) if mod else "\x1b[%d~" % TILDE_CODE[n]
    if name.startswith("Ctrl-Shift-") and FIRST_CODE_CTRL_SHIFT <= code <= CTRL_SHIFT_LAST:
        return "\x1b[27;6;%d~" % ord(name[-1])
    m = CTRL_LETTER.match(name)
    if m and code < 32:
        return chr(code)
    m = ALT_LETTER.match(name)
    if m:
        return "\x1b" + m.group(1).lower()
    return None


def modern_rows():
    """(context, code, key name, key bytes, the actions the table gives that
    code in that context) for every Modern row a terminal can send."""
    if not os.path.exists(TOOL):
        return []
    out = subprocess.run([TOOL, "--dump", "modern"], capture_output=True, text=True,
                         check=True, timeout=DUMP_S).stdout
    by_key = {}
    for line in out.splitlines():
        ctx, code, name, action = [f.strip() for f in line.split(" | ")]
        if ctx not in DIRECT_CONTEXTS:
            continue
        by_key.setdefault((int(code), name), []).append((ctx, action))
    rows = []
    for (code, name), where in sorted(by_key.items()):
        data = key_bytes(code, name)
        if data is None:
            continue
        rows.append((code, name, data, sorted({a for _c, a in where})))
    return rows


ROWS = modern_rows()


def _trace_actions(path):
    if not os.path.exists(path):
        return set()
    found = set()
    with open(path) as fh:
        for line in fh:
            m = re.match(r"binding context=.* code=(\d+) action=(.*)$", line.strip())
            if m:
                found.add((int(m.group(1)), m.group(2)))
    return found


# @scenario SC-modern-keymap-05
@pytest.mark.parametrize("code, name, data, actions", ROWS,
                         ids=["%s" % r[1] for r in ROWS])
def test_the_key_reaches_its_action(tmp_path, code, name, data, actions):
    trace = os.path.join(str(tmp_path), "trace.txt")
    extra = dict(MODERN, XWPE_UI_TRACE=trace)
    with WpeSession(str(tmp_path), SEED_C, filename="t.c", env_extra=extra, wait=1.0) as w:
        w.key(data, delay=0.6)
    got = _trace_actions(trace)
    names = {a for c, a in got if c == code}
    assert names & set(actions), \
        "%s (%r) should reach one of %s, the table gave %s" % (name, data, actions, sorted(got))


def test_the_table_has_rows_to_test():
    assert len(ROWS) > 40, "the generated rows are missing: is tools/keymap-texi built?"


def _edit(tmp_path, seed, keys, extra=MODERN, save=True, filename="t.txt"):
    with WpeSession(str(tmp_path), seed, filename=filename, env_extra=extra) as w:
        w.key(*keys, delay=0.4)
        if save:
            w.save()
            return w.text()
        return w


CTRL_A, CTRL_D, CTRL_L, CTRL_Q, CTRL_S, CTRL_X, CTRL_Y, CTRL_Z = (
    chr(1), chr(4), chr(12), chr(17), chr(19), chr(24), chr(25), chr(26))
CTRL_K, CTRL_P = chr(11), chr(16)
DOWN = "\x1b[B"


# @scenario SC-modern-keymap-06
def test_ctrl_s_saves(tmp_path):
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", env_extra=MODERN) as w:
        w.key("X", delay=0.5)
        assert w.saved_text(CTRL_S) == "Xabc\n"


# @scenario SC-modern-keymap-06
def test_ctrl_z_undoes_and_ctrl_y_redoes(tmp_path):
    assert _edit(tmp_path, "abc\n", ["X", CTRL_Z]) == "abc\n"
    other = tmp_path / "redo"
    other.mkdir()
    assert _edit(other, "abc\n", ["X", CTRL_Z, CTRL_Y]) == "Xabc\n"


# @scenario SC-modern-keymap-07
def test_ctrl_a_selects_everything_and_typing_replaces_it(tmp_path):
    # the file had a final line break, and Modern keeps it
    assert _edit(tmp_path, "one\ntwo\n", [CTRL_A, "Z"]) == "Z\n"


# @scenario SC-modern-keymap-07
def test_ctrl_l_selects_the_line_and_delete_takes_it(tmp_path):
    assert _edit(tmp_path, "one\ntwo\n", [CTRL_L, "\x1b[3~"]) == "two\n"


# @scenario SC-modern-keymap-07
def test_ctrl_d_selects_the_word_and_typing_replaces_it(tmp_path):
    assert _edit(tmp_path, "hello world\n", [CTRL_D, "X"]) == "X world\n"


# @scenario SC-modern-keymap-07
def test_esc_drops_the_selection_and_is_used_up_by_it(tmp_path):
    assert _edit(tmp_path, "one\ntwo\n", [CTRL_A, "\x1b", "\x1b[H", "Z"], extra=MODERN) \
        == "Zone\ntwo\n"


# @scenario SC-modern-keymap-08
def test_ctrl_k_then_a_control_letter_is_a_chord_in_modern_and_a_letter_in_borland(tmp_path):
    """Borland reads Ctrl-K Ctrl-X as Ctrl-K X (mark all) and Ctrl-X cuts it;
    Modern keeps the chord apart from the letter, so nothing is marked."""
    assert _edit(tmp_path, "abc\n", [CTRL_K, CTRL_X, CTRL_X], extra=BORLAND) == "\n"
    other = tmp_path / "modern"
    other.mkdir()
    assert _edit(other, "abc\n", [CTRL_K, CTRL_X, CTRL_X], extra=MODERN) == "abc\n"


# @scenario SC-modern-keymap-09
def test_ctrl_p_moves_up_in_borland_and_opens_quick_open_in_modern(tmp_path):
    """Modern gives Ctrl-P to quick open: it moves nothing, and Esc leaves
    the cursor where it was."""
    assert _edit(tmp_path, "a\nb\n", [DOWN, CTRL_P, "X"], extra=BORLAND) == "Xa\nb\n"
    other = tmp_path / "modern"
    other.mkdir()
    with WpeSession(str(other), "a\nb\n", filename="t.txt", env_extra=MODERN) as w:
        w.key(DOWN, CTRL_P, delay=0.5)
        assert any("Quick open" in row for row in w.display(drain=0)), "\n".join(w.display())
        w.key("\x1b", "X", delay=0.4)
        w.save()
        assert w.text() == "a\nXb\n"


# @scenario SC-modern-keymap-09
def test_the_borland_control_letters_still_work_in_borland(tmp_path):
    """Ctrl-Z deletes to the end of the row and Ctrl-Y the line, as before."""
    assert _edit(tmp_path, "abc\ndef\n", [CTRL_Z], extra=BORLAND) == "\ndef\n"
    other = tmp_path / "line"
    other.mkdir()
    assert _edit(other, "abc\ndef\n", [CTRL_Y], extra=BORLAND) == "def\n"


# @scenario SC-modern-keymap-10
def test_ctrl_q_quits(tmp_path):
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", env_extra=MODERN) as w:
        w.key(CTRL_Q, delay=0.5)
        w.ended_within(QUIT_WAIT_S, what="Ctrl-Q to quit the editor")
        assert not w.alive(), "Ctrl-Q left the editor running"


# @scenario SC-modern-keymap-10
def test_f10_opens_the_menu_when_no_session_is_open(tmp_path):
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", env_extra=MODERN) as w:
        # F10 enters the menu bar at its first entry; Right then Enter opens File
        w.key("\x1b[21~", "\x1b[C", "\r", delay=0.6)
        assert "Save As" in "\n".join(w.display()), "\n".join(w.display())


# @scenario SC-modern-keymap-10
def test_the_borland_f2_still_saves(tmp_path):
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt", env_extra=BORLAND) as w:
        w.key("X", delay=0.5)
        assert w.saved_text("\x1bOQ") == "Xabc\n"


# The keys the first Modern pass left out: each row sends the key as a terminal
# does, and reads the text on disk or the screen.  The Borland twin of a row
# that shares its key holds the classic meaning in place.
LONG_TEXT = "".join("line%d\n" % n for n in range(1, 61))
CTRL_END, CTRL_HOME = "\x1b[1;5F", "\x1b[1;5H"
CTRL_SHIFT_END = "\x1b[1;6F"
CTRL_PGDN = "\x1b[6;5~"
CTRL_RIGHT = "\x1b[1;5C"
END = "\x1b[F"
CTRL_DEL, CTRL_BACKSPACE = "\x1b[3;5~", "\x1b[27;5;127~"
ALT_BACKSPACE = "\x1b\x7f"
CTRL_SHIFT_K = "\x1b[27;6;75~"
CTRL_SHIFT_S, CTRL_SHIFT_F = "\x1b[27;6;83~", "\x1b[27;6;70~"
CTRL_RBRACKET, CTRL_LBRACKET = "\x1b[27;5;93~", "\x1b[27;5;91~"
CTRL_BACKQUOTE = "\x1b[27;5;96~"
ALT_F5, F3, SHIFT_F3 = "\x1b[15;3~", "\x1bOR", "\x1b[1;2R"
CTRL_B, CTRL_F, CTRL_N, CTRL_W = chr(2), chr(6), chr(14), chr(23)
DELETE = "\x1b[3~"


def _text_after(tmp_path, seed, keys, extra):
    return _edit(tmp_path, seed, keys, extra=extra)


def _screen_after(tmp_path, seed, keys, extra, settle=0.8):
    with WpeSession(str(tmp_path), seed, filename="t.txt", env_extra=extra) as w:
        w.key(*keys, delay=settle)
        return "\n".join(w.display())


# @scenario SC-modern-keymap-13
def test_ctrl_end_and_ctrl_home_go_to_the_end_and_start_of_the_text_in_modern(tmp_path):
    got = _text_after(tmp_path, LONG_TEXT, [CTRL_END, "X", CTRL_HOME, "Y"], MODERN)
    assert got.startswith("Yline1\n") and got.endswith("line60X\n")


# @scenario SC-modern-keymap-13
def test_ctrl_home_and_ctrl_end_stay_the_window_corners_in_borland(tmp_path):
    """From the bottom of a long text, Ctrl-Home goes to the first row the
    window shows, which is not the first row of the text."""
    got = _text_after(tmp_path, LONG_TEXT, [CTRL_PGDN, CTRL_HOME, "X"], BORLAND)
    assert got.startswith("line1\n") and "X" in got


# @scenario SC-modern-keymap-13
@pytest.mark.parametrize("style, key", [(MODERN, CTRL_HOME), (BORLAND, "\x1b[5;5~")],
                         ids=["modern-ctrl-home", "borland-ctrl-page-up"])
def test_the_start_of_the_text_key_on_the_first_row_goes_to_the_first_column(tmp_path, style, key):
    """It did nothing on row 0 before; both styles now reach column 0.  The
    Modern style's key for the start of the text is Ctrl-Home: its Ctrl-Page-Up
    switches window (tests/test_line_commands.py)."""
    keys = [END, key, "X"]
    assert _text_after(tmp_path, "hello world\nsecond\n", keys, style) == "Xhello world\nsecond\n"


# @scenario SC-modern-keymap-13
def test_ctrl_shift_end_selects_to_the_end_of_the_text_in_modern(tmp_path):
    """The selection runs past the rows the window shows, to the last row."""
    assert _text_after(tmp_path, LONG_TEXT, [CTRL_SHIFT_END, DELETE], MODERN) == "\n"


# @scenario SC-modern-keymap-14
def test_ctrl_delete_deletes_the_word_to_the_right_in_modern(tmp_path):
    assert _text_after(tmp_path, "hello world\n", [CTRL_DEL], MODERN) == "world\n"


# @scenario SC-modern-keymap-14
def test_ctrl_delete_still_deletes_the_marked_block_in_borland(tmp_path):
    assert _text_after(tmp_path, "abc\n", [CTRL_K, "x", CTRL_DEL], BORLAND) == "\n"


# @scenario SC-modern-keymap-14
def test_ctrl_backspace_deletes_the_word_to_the_left_in_modern(tmp_path):
    assert _text_after(tmp_path, "hello world\n", [END, CTRL_BACKSPACE], MODERN) == "hello \n"


# @scenario SC-modern-keymap-14
def test_ctrl_backspace_still_erases_one_character_in_borland(tmp_path):
    assert _text_after(tmp_path, "hello world\n", [END, CTRL_BACKSPACE], BORLAND) == "hello worl\n"


# @scenario SC-modern-keymap-14
def test_alt_backspace_deletes_the_word_to_the_left_in_modern(tmp_path):
    assert _text_after(tmp_path, "hello world\n", [END, ALT_BACKSPACE], MODERN) == "hello \n"


# @scenario SC-modern-keymap-14
def test_alt_backspace_still_undoes_in_borland(tmp_path):
    assert _text_after(tmp_path, "hello world\n", ["X", ALT_BACKSPACE], BORLAND) == "hello world\n"


# @scenario SC-modern-keymap-14
def test_ctrl_shift_k_deletes_the_line_in_modern(tmp_path):
    assert _text_after(tmp_path, "one\ntwo\n", [CTRL_SHIFT_K], MODERN) == "two\n"


# @scenario SC-modern-keymap-15
def test_ctrl_k_ctrl_k_deletes_to_the_end_of_the_row_in_modern(tmp_path):
    assert _text_after(tmp_path, "hello world\n", [CTRL_RIGHT, CTRL_K, CTRL_K], MODERN) == "hello \n"


# @scenario SC-modern-keymap-15
def test_ctrl_k_ctrl_k_deletes_nothing_in_borland(tmp_path):
    assert _text_after(tmp_path, "hello world\n", [CTRL_RIGHT, CTRL_K, CTRL_K], BORLAND) \
        == "hello world\n"


# @scenario SC-modern-keymap-15
def test_ctrl_k_ctrl_w_closes_every_window_in_modern(tmp_path):
    screen = _screen_after(tmp_path, "abc\n", [CTRL_K, CTRL_W], MODERN)
    assert " t.txt " not in screen, screen


# @scenario SC-modern-keymap-15
def test_ctrl_k_ctrl_w_does_not_close_the_window_in_borland(tmp_path):
    """It is Ctrl-K W, the block write, which leaves the window open."""
    assert " t.txt " in _screen_after(tmp_path, "abc\n", [CTRL_K, CTRL_W], BORLAND)


# @scenario SC-modern-keymap-16
def test_ctrl_shift_s_opens_save_as_and_ctrl_n_a_new_window_in_modern(tmp_path):
    assert "File-Manager" in _screen_after(tmp_path, "abc\n", [CTRL_SHIFT_S], MODERN)
    other = tmp_path / "new"
    other.mkdir()
    assert "Noname" in _screen_after(other, "abc\n", [CTRL_N], MODERN)


# @scenario SC-modern-keymap-16
def test_ctrl_shift_f_opens_grep_in_modern(tmp_path):
    assert " Grep " in _screen_after(tmp_path, "abc\n", [CTRL_SHIFT_F], MODERN)


# @scenario SC-modern-keymap-16
def test_ctrl_n_and_ctrl_b_still_move_the_cursor_in_borland(tmp_path):
    assert _text_after(tmp_path, "a\nb\n", [CTRL_N, "X"], BORLAND) == "a\nXb\n"
    other = tmp_path / "left"
    other.mkdir()
    assert _text_after(other, "ab\n", [END, CTRL_B, "X"], BORLAND) == "aXb\n"


# @scenario SC-modern-keymap-16
def test_ctrl_b_shows_the_project_window_in_modern(tmp_path):
    assert "No project open" in _screen_after(tmp_path, "abc\n", [CTRL_B], MODERN)


# @scenario SC-modern-keymap-17
def test_ctrl_bracket_indents_and_unindents_the_selection_in_modern(tmp_path):
    assert _text_after(tmp_path, "abc\ndef\n", [CTRL_A, CTRL_RBRACKET], MODERN) \
        == "    abc\n    def\n"
    other = tmp_path / "back"
    other.mkdir()
    assert _text_after(other, "    abc\n    def\n", [CTRL_A, CTRL_LBRACKET], MODERN) \
        == "abc\ndef\n"


# @scenario SC-modern-keymap-17
def test_ctrl_bracket_does_nothing_in_borland(tmp_path):
    assert _text_after(tmp_path, "abc\n", [CTRL_A, CTRL_RBRACKET], BORLAND) == "abc\n"


# @scenario SC-modern-keymap-18
def test_shift_f3_finds_the_match_before_the_last_one_in_modern(tmp_path):
    keys = [CTRL_F, "xa", "\r", F3, F3, SHIFT_F3, "Q"]
    assert _text_after(tmp_path, "a xa xa xa\n", keys, MODERN) == "a xa Qxa xa\n"


# @scenario SC-modern-keymap-18
def test_f3_after_shift_f3_goes_on_forward_in_modern(tmp_path):
    keys = [CTRL_F, "xa", "\r", F3, F3, SHIFT_F3, F3, "Q"]
    assert _text_after(tmp_path, "a xa xa xa\n", keys, MODERN) == "a xa xa xaQ\n"


# @scenario SC-modern-keymap-19
def test_ctrl_backquote_shows_the_user_screen_as_alt_f5_does_in_modern(tmp_path):
    user_screen = _screen_after(tmp_path, "abc\n", [ALT_F5], MODERN)
    other = tmp_path / "bq"
    other.mkdir()
    assert "no program output yet" in user_screen
    assert _screen_after(other, "abc\n", [CTRL_BACKQUOTE], MODERN) == user_screen


# @scenario SC-modern-keymap-19
def test_the_nul_byte_is_ctrl_space_and_asks_for_completion_in_modern(tmp_path):
    """A legacy terminal sends NUL for Ctrl-Space; it is the key, not text."""
    trace = os.path.join(str(tmp_path), "trace.txt")
    extra = dict(MODERN, XWPE_UI_TRACE=trace)
    with WpeSession(str(tmp_path), SEED_C, filename="t.c", env_extra=extra, wait=1.0) as w:
        w.key("\x00", delay=0.6)
    assert (1134, "Complete") in _trace_actions(trace)


FIND_KEY = {"modern": CTRL_F, "borland": "\x1bOS"}
NO_KEY_FORMS = {"nul": "\x00", "mok-ctrl-space": "\x1b[27;5;32~",
                "mok-ctrl-shift-space": "\x1b[27;6;32~"}


# @scenario SC-modern-keymap-19
@pytest.mark.parametrize("style", ["modern", "borland"])
@pytest.mark.parametrize("form", sorted(NO_KEY_FORMS))
def test_ctrl_space_in_a_dialog_field_gives_no_key_in_both_styles(tmp_path, style, form):
    """A key the style binds to nothing in the box is no key: the text typed
    before and after it stays in the Find field, as a dropped NUL always left it."""
    screen = _screen_after(tmp_path, "abc\n", [FIND_KEY[style], "ab", NO_KEY_FORMS[form], "cd"],
                           {"XWPE_KEYS": style})
    assert "abcd" in screen, screen


# @scenario SC-modern-keymap-19
def test_the_nul_byte_types_nothing_in_borland(tmp_path):
    assert _text_after(tmp_path, "abc\n", ["\x00", "X"], BORLAND) == "Xabc\n"


# @scenario SC-modern-keymap-20
def test_the_cursor_block_moves_as_before_in_both_styles(tmp_path):
    for n, style in enumerate((MODERN, BORLAND)):
        here = tmp_path / ("s%d" % n)
        here.mkdir()
        keys = ["\x1b[B", END, "X", "\x1b[A", "\x1b[H", "Y"]
        assert _text_after(here, "abc\ndef\n", keys, style) == "Yabc\ndefX\n"
