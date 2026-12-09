"""The palette's '@' mode: the symbols of the file in front, on the terminal.

Ctrl-P and '@' list the functions, types and macros of the window on top, in
file order, with their kind and line on the right; the letters typed after
the '@' narrow the list and Enter puts the cursor on the name.  No language
server is needed: the editor reads the text in the window with the language
rule the window is highlighted by.  Alt-Q O and Ctrl-Shift-O open the same
box at once and never start a server.

Each row sends only what a terminal sends and reads an effect: the screen's
rows, and the file on disk after a letter typed where the cursor landed (the
cursor itself is never read).  The graphical twins are
tests/x11/test_palette_symbols.py and tests/wayland/test_palette_symbols.py.
"""
import os

import pytest

import wpe_driver
from wpe_driver import WpeSession

MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}
CTRL_P, CTRL_S = "\x10", "\x13"
CTRL_SHIFT_O = "\x1b[27;6;79~"       # modifyOtherKeys, a terminal's Ctrl-Shift-O
ALT_Q = "\033q"
ALT_0 = "\x1b0"                      # the window list
ENTER, ESC, DOWN = "\r", "\x1b", "\x1b[B"

# The row of gamma_fn starts with a tab and holds a two-byte letter before the
# name: a jump by display column would land on the wrong byte of it.
GAMMA_ROW = "\t/* é */ int gamma_fn(void) { return 3; }\n"
C_SEED = ("int alpha(void)\n{\n\treturn 1;\n}\n\n"
          "static int beta_one(int x)\n{\n\treturn x;\n}\n\n"
          + GAMMA_ROW + "\n"
          "int delta(void)\n{\n\treturn 4;\n}\n")
PY_SEED = ("import os\n\n"
           "class Widget(Base):\n"
           "    def paint(self):\n"
           "        return 1\n\n"
           "def helper(x):\n"
           "    return x\n")
NAMES_OF_C = ["alpha", "beta_one", "gamma_fn", "delta"]


def expect_screen(w, needle):
    """Wait for @needle on the screen and fail with the screen when it never comes."""
    assert wpe_driver.wait_screen(w, needle), \
        "%r never appeared:\n%s" % (needle, "\n".join(w.display()))


def expect_until(w, ready, what):
    """Wait until @ready() is true and fail naming @what when it never is."""
    assert wpe_driver.wait_until(w, ready, what=what), \
        "%s never happened:\n%s" % (what, "\n".join(w.display()))


def _screen(w):
    return "\n".join(w.display())


def _row_with(w, *needles):
    """The screen row that holds every needle, or None."""
    for row in w.display(drain=0):
        if all(n in row for n in needles):
            return row
    return None


def _row_index_with(w, *needles):
    """The index of the screen row that holds every needle, or None."""
    for y, row in enumerate(w.display(drain=0)):
        if all(n in row for n in needles):
            return y
    return None


def _session(tmp_path, seed, filename="t.c", extra=MODERN, cols=80):
    return WpeSession(str(tmp_path), seed, filename=filename, env_extra=extra, cols=cols)


def _disk(tmp_path, name="t.c"):
    with open(os.path.join(str(tmp_path), name), encoding="utf-8") as fh:
        return fh.read()


def _open_symbols(w):
    """Ctrl-P, then '@': the box on the symbols of the file in front."""
    w.key(CTRL_P, delay=0.5)
    w.key("@", delay=0.6)
    expect_screen(w, "Symbols")


def _type_and_save(w, tmp_path, letter, name="t.c"):
    """Type @letter where the cursor is and save: the file shows where it was."""
    w.key(letter, CTRL_S, delay=0.8)
    expect_until(w, lambda: letter in _disk(tmp_path, name),
                 what="the typed letter on disk")


def _symbol_rows(w, names):
    """The screen row index of each of @names (its kind sits beside it)."""
    return [_row_index_with(w, n, "function") for n in names]


# @scenario SC-palsym-01
def test_at_lists_the_functions_in_file_order_filters_and_jumps_by_byte(tmp_path):
    """'@' lists the file's functions in file order with their kind and line;
    typed letters narrow the list; Enter puts the cursor on the name, by its
    byte in a row that starts with a tab and holds a two-byte letter."""
    with _session(tmp_path, C_SEED) as w:
        _open_symbols(w)
        rows = _symbol_rows(w, NAMES_OF_C)
        assert None not in rows and rows == sorted(rows), \
            "the four functions should be listed in file order:\n%s" % _screen(w)
        assert _row_with(w, "gamma_fn", "function  11") is not None, _screen(w)
        w.key("gam", delay=0.6)
        assert _row_with(w, "alpha", "function") is None, \
            "the filter should leave only gamma_fn:\n%s" % _screen(w)
        assert _row_with(w, "gamma_fn", "function") is not None, _screen(w)
        w.key(ENTER, delay=0.8)
        _type_and_save(w, tmp_path, "Z")
        assert "int Zgamma_fn(void)" in _disk(tmp_path), _disk(tmp_path)
        assert _disk(tmp_path).count("Z") == 1


# @scenario SC-palsym-02
def test_at_lists_the_def_and_class_names_of_a_python_file(tmp_path):
    with _session(tmp_path, PY_SEED, filename="t.py") as w:
        _open_symbols(w)
        for name in ("Widget", "paint", "helper"):
            assert _row_with(w, name) is not None, "%s missing:\n%s" % (name, _screen(w))
        assert _row_with(w, "Widget", "class") is not None, _screen(w)
        w.key("help", ENTER, delay=0.8)
        _type_and_save(w, tmp_path, "Z", name="t.py")
        assert "def Zhelper(x):" in _disk(tmp_path, "t.py"), _disk(tmp_path, "t.py")


# @scenario SC-palsym-03
def test_a_kind_of_file_with_no_definitions_says_so_and_enter_does_nothing(tmp_path):
    """A text file has no language rule: the box says the editor lists nothing
    for this kind of file, and Enter leaves the cursor where it was.  A C file
    with no definition says so in its own words."""
    with _session(tmp_path, "abc\n", filename="t.txt") as w:
        _open_symbols(w)
        expect_screen(w, "finds no definitions in this kind of file")
        w.key(ENTER, delay=0.6)
        _type_and_save(w, tmp_path, "Z", name="t.txt")
        assert _disk(tmp_path, "t.txt") == "Zabc\n"
    with _session(tmp_path, "/* nothing here */\n", filename="u.c") as w:
        _open_symbols(w)
        expect_screen(w, "No definitions found in this file")


# @scenario SC-palsym-10
def test_with_a_window_list_in_front_the_box_says_there_is_no_text_window(tmp_path):
    """The window list holds no text: '@' lists nothing and says why, and
    Enter closes the box without a word."""
    with _session(tmp_path, C_SEED) as w:
        w.key(ALT_0, delay=0.8)
        w.key(CTRL_P, delay=0.5)
        w.key("@", delay=0.6)
        expect_screen(w, "No text window in front")
        w.key(ENTER, delay=0.6)
        assert w.alive(), "the editor ended"


# @scenario SC-palsym-11
def test_enter_on_a_qualified_name_lands_on_its_start(tmp_path):
    """The list shows `Box::put`; Enter puts the cursor on the B of Box, not on
    the put at the end of the name."""
    seed = "struct Box { void put(int); };\n\nvoid Box::put(int a)\n{\n}\n"
    with _session(tmp_path, seed, filename="t.cpp") as w:
        _open_symbols(w)
        assert _row_with(w, "Box::put", "function") is not None, _screen(w)
        w.key("put", ENTER, delay=0.8)
        _type_and_save(w, tmp_path, "Z", name="t.cpp")
        assert "void ZBox::put(int a)" in _disk(tmp_path, "t.cpp"), _disk(tmp_path, "t.cpp")


# @scenario SC-palsym-04
def test_escape_closes_the_symbols_and_the_cursor_does_not_move(tmp_path):
    with _session(tmp_path, C_SEED) as w:
        _open_symbols(w)
        w.key(DOWN, DOWN, delay=0.4)
        w.key(ESC, delay=0.6)
        assert _row_with(w, "Symbols") is None, "the box should be gone:\n%s" % _screen(w)
        _type_and_save(w, tmp_path, "Q")
        assert _disk(tmp_path) == "Q" + C_SEED


def _inner_rows_keep_both_borders(w, names):
    """Every listed row ends in the frame's own vertical line on both sides."""
    for name in names:
        row = _row_with(w, name, "function")
        assert row is not None, "%s missing:\n%s" % (name, _screen(w))
        left, right = row.index("x "), row.rindex("x")
        assert left < row.index(name) < right, row


def _highlighted_row(w, names):
    """The listed name whose row has a background the other listed rows lack."""
    seen = {}
    for name in names:
        y = _row_index_with(w, name, "function")
        x = w.display(drain=0)[y].index(name)
        seen[name] = w.cell_bg(y, x)
    odd = [n for n, bg in seen.items() if list(seen.values()).count(bg) == 1]
    return odd[0] if len(odd) == 1 else None


# @scenario SC-palsym-05
def test_a_resize_keeps_the_list_whole_and_the_same_symbol_highlighted(tmp_path):
    with _session(tmp_path, C_SEED) as w:
        _open_symbols(w)
        w.key(DOWN, DOWN, delay=0.4)
        assert _highlighted_row(w, NAMES_OF_C) == "gamma_fn", _screen(w)
        w.resize(100, 34)
        expect_screen(w, "Symbols")
        _inner_rows_keep_both_borders(w, NAMES_OF_C)
        assert _highlighted_row(w, NAMES_OF_C) == "gamma_fn", _screen(w)
        w.resize(60, 24)
        _inner_rows_keep_both_borders(w, NAMES_OF_C)
        assert _highlighted_row(w, NAMES_OF_C) == "gamma_fn", _screen(w)
        w.key(ENTER, delay=0.8)
        _type_and_save(w, tmp_path, "Z")
        assert "int Zgamma_fn(void)" in _disk(tmp_path), _disk(tmp_path)


# @scenario SC-palsym-06
def test_a_file_over_the_cap_says_the_list_was_cut(tmp_path):
    seed = "".join("int f%d(void) { return 0; }\n" % n for n in range(1, 2002))
    with _session(tmp_path, seed) as w:
        _open_symbols(w)
        expect_screen(w, "Symbols (list cut)")
        w.key("f7", delay=0.6)
        assert _row_with(w, "f7", "function") is not None, _screen(w)
        w.key(ESC, delay=0.4)
    with _session(tmp_path, C_SEED, filename="v.c") as w:
        _open_symbols(w)
        assert _row_with(w, "list cut") is None, _screen(w)


BOX_WIDTH, BOX_MARGIN, BOX_HEIGHT = 66, 4, 13


def _box_corners(w, cols):
    """(top row, left cell, right cell, bottom row) of the box on the screen,
    from its input row ('@_' two cells inside the left border) and the box's
    width and height."""
    first = _row_index_with(w, "@_")
    left = w.display(drain=0)[first].index("@_") - 2
    width = min(BOX_WIDTH, cols - BOX_MARGIN)
    return first - 1, left, left + width - 1, first - 1 + BOX_HEIGHT - 1


# @scenario SC-palsym-07
@pytest.mark.parametrize("cols", [80, 40, 32])
def test_the_legend_lies_between_the_two_corners_at_every_width(tmp_path, cols):
    """At 80 columns the legend names the four modes; at a narrow width modes
    go from the right, then the legend; the bottom row's two corners are
    always the frame's own."""
    with _session(tmp_path, C_SEED, cols=cols) as w:
        _open_symbols(w)
        top, left, right, bottom = _box_corners(w, cols)
        row = w.display(drain=0)[bottom]
        assert row[left] == "m" and row[right] == "j", \
            "the bottom corners should be the frame's own:\n%s" % _screen(w)
        inner = row[left + 1:right]
        assert "Enter" in inner, "the keys should show:\n%s" % _screen(w)
        modes = ["> commands", "@ symbols", ": line", "# windows"]
        shown = [m for m in modes if m in inner]
        if cols == 80:
            assert shown == modes, inner
        assert shown == modes[:len(shown)], "modes go from the right: %r" % inner


# @scenario SC-palsym-08
def test_alt_q_o_opens_the_symbols_and_starts_no_server(tmp_path):
    """Alt-Q O lists the file's symbols at once, in Borland and in Modern,
    and says nothing of a language server."""
    for extra in (MODERN, BORLAND):
        with _session(tmp_path, C_SEED, extra=extra) as w:
            w.key(ALT_Q, delay=0.4)
            w.key("o", delay=0.8)
            expect_screen(w, "Symbols")
            assert None not in _symbol_rows(w, NAMES_OF_C), _screen(w)
            assert "anguage server" not in _screen(w), _screen(w)
            w.key(ESC, delay=0.4)


# @scenario SC-palsym-09
def test_ctrl_shift_o_opens_the_symbols_in_modern(tmp_path):
    with _session(tmp_path, C_SEED) as w:
        w.key(CTRL_SHIFT_O, delay=0.8)
        expect_screen(w, "Symbols")
        assert None not in _symbol_rows(w, NAMES_OF_C), _screen(w)
        w.key("delt", ENTER, delay=0.8)
        _type_and_save(w, tmp_path, "Z")
        assert "int Zdelta(void)" in _disk(tmp_path), _disk(tmp_path)
