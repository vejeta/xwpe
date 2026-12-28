"""One list at a time in a File Manager too narrow for two.

Side by side on a narrow screen the two lists show too few letters of a name.  Under 40 columns the list the
keys are in takes the whole window, the other is away with its field, and the window says which key goes to it.
A screen made wider shows both again, with what was typed and the chosen entry kept.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_file_manager_one_list.py
"""
import pytest

from wpe_driver import WpeSession, ALT, wait_until

SEED = "int a;\n"
LONG = "a_long_file_name.c"           # 18 cells: more than one of two lists has under 40 columns
FILES, TREE = "Files:", "DirTree:"
ESC, ENTER, TAB, DOWN = "\033", "\r", "\t", "\033[B"
ALT_T, ALT_F = "\033t", "\033f"
TITLED_FROM = 12          # the rows from which the fields have their titles (tests/test_file_manager_low.py)
WAIT = 10


def _screen(s):
    return "\n".join(s.display())


def _folder(tmp_path):
    (tmp_path / "sub").mkdir()
    (tmp_path / LONG).write_text("int in_the_long_one;\n")
    (tmp_path / "zz.c").write_text("int in_zz;\n")


def _open_manager(s):
    s.menu(ALT.FILE, "m", delay=1.0)


def _click(s, x, y):
    s.key("\033[<0;%d;%dM" % (x + 1, y + 1), delay=0.1)
    s.key("\033[<0;%d;%dm" % (x + 1, y + 1), delay=0.8)


def _shows(s, label, other):
    text = _screen(s)
    assert label in text and other not in text, "%r alone expected:\n%s" % (label, text)


@pytest.mark.parametrize("cols,rows", [(39, 24), (30, 24), (30, 15), (30, 10)])
def test_a_narrow_manager_shows_one_list_and_names_the_key_of_the_other(tmp_path, cols, rows):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        _open_manager(s)
        _shows(s, FILES, TREE)
        assert LONG in _screen(s), "the name is not whole:\n" + _screen(s)
        assert "Alt-T:Tree" in _screen(s), _screen(s)
        s.key(ALT_T, delay=0.8)
        _shows(s, TREE, FILES)
        assert "Alt-F:Files" in _screen(s) and "Name:" not in _screen(s), _screen(s)
        assert ("Directory:" in _screen(s)) == (rows >= TITLED_FROM), _screen(s)    # lower, no title row
        s.key(ALT_F, delay=0.8)
        _shows(s, FILES, TREE)


@pytest.mark.parametrize("cols,rows", [(30, 6), (30, 7), (36, 6), (36, 7)])
def test_the_field_of_a_manager_without_labels_ends_before_the_other_lists_word(tmp_path, cols, rows):
    """Too low for a row of labels, the word for the other list stands on the field's row: it stays whole."""
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        _open_manager(s)
        assert "Alt-T:Tree" in _screen(s), "the field covers the word for the other list:\n" + _screen(s)


def _row_with(s, word):
    return next((row.rstrip() for row in s.display() if word in row), "")


def test_the_bottom_row_names_both_keys_inside_the_frame(tmp_path):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=30, rows=24) as s:
        _open_manager(s)
        for key, word in ((None, "Alt-T:Tree"), (ALT_T, "Alt-F:Files"), (ALT_F, "Alt-T:Tree")):
            if key:
                s.key(key, delay=0.8)
            row = _row_with(s, "Esc:Cancel")
            assert word in row and row.endswith("x"), "%r not on the row of keys, inside the frame:\n%s" % (
                word, _screen(s))


def test_two_lists_stand_side_by_side_at_forty_columns(tmp_path):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=40, rows=24) as s:
        _open_manager(s)
        text = _screen(s)
        assert FILES in text and TREE in text and "Alt-T:Tree" not in text, text


def test_tab_walks_from_the_files_to_the_tree_and_back(tmp_path):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=30, rows=24) as s:
        _open_manager(s)
        s.key(TAB, delay=0.6)            # from the name to the list of files
        _shows(s, FILES, TREE)
        s.key(TAB, delay=0.8)            # on to the folder's field
        _shows(s, TREE, FILES)
        s.key(TAB, delay=0.6)            # the tree
        _shows(s, TREE, FILES)
        s.key(TAB, delay=0.8)            # round to the name
        _shows(s, FILES, TREE)


@pytest.mark.parametrize("rows", [24, 10])
def test_a_click_on_the_named_key_goes_to_the_other_list(tmp_path, rows):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=30, rows=rows) as s:
        _open_manager(s)
        for y, row in enumerate(s.display()):
            if "Alt-T:Tree" in row:
                _click(s, row.index("Alt-T:Tree"), y)
                break
        _shows(s, TREE, FILES)


@pytest.mark.parametrize("key", [None, ALT_T])
def test_the_list_that_is_away_leaves_no_mark(tmp_path, key):
    """The two columns left of the shown list's rows are the frame and a blank."""
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=30, rows=24) as s:
        _open_manager(s)
        if key:
            s.key(key, delay=0.8)
        shown = s.display()
        top = next(n for n, row in enumerate(shown) if FILES in row or TREE in row)
        keys = next(n for n, row in enumerate(shown) if "Esc:Cancel" in row)
        for row in shown[top + 1:keys - 3]:
            assert row.startswith("xx  "), "a mark beside the list: %r\n%s" % (row, _screen(s))


@pytest.mark.parametrize("way", ["key", "click"])
def test_a_list_with_no_files_is_still_shown_when_asked_for(tmp_path, way):
    """Open Project in a folder with no project file: from the tree back to the empty list of files."""
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=30, rows=24) as s:
        s.menu(ALT.PROJECT, "p", delay=1.0)
        s.key(ALT_T, delay=0.8)
        _shows(s, TREE, FILES)
        if way == "key":
            s.key(ALT_F, delay=0.8)
        else:
            y, row = next((n, r) for n, r in enumerate(s.display()) if "Alt-F:Files" in r)
            _click(s, row.index("Alt-F:Files"), y)
        _shows(s, FILES, TREE)


def test_a_name_typed_stays_over_the_change_of_layout(tmp_path):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _open_manager(s)
        s.key("qqname", delay=0.6)
        s.resize(30, 24)
        assert wait_until(s, lambda: TREE not in _screen(s), WAIT, what="one list"), _screen(s)
        assert "qqname" in _screen(s), _screen(s)
        s.key("x", delay=0.6)
        assert "qqnamex" in _screen(s), "the keys are no longer in the name:\n" + _screen(s)
        s.resize(80, 24)
        assert wait_until(s, lambda: TREE in _screen(s), WAIT, what="two lists"), _screen(s)
        assert "qqnamex" in _screen(s) and FILES in _screen(s), _screen(s)


def test_the_tree_stays_the_shown_list_over_a_resize(tmp_path):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _open_manager(s)
        s.key(ALT_T, delay=0.8)
        s.resize(30, 24)
        assert wait_until(s, lambda: FILES not in _screen(s), WAIT, what="the tree alone"), _screen(s)
        assert TREE in _screen(s), _screen(s)


def test_the_chosen_file_stays_chosen_over_a_resize(tmp_path):
    _folder(tmp_path)
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _open_manager(s)
        s.key(ALT_F, delay=0.8)
        for _ in range(3):               # zz.c comes after the long one, t.c and the program's log
            s.key(DOWN, delay=0.6)
        s.resize(30, 24)
        assert wait_until(s, lambda: TREE not in _screen(s), WAIT, what="one list"), _screen(s)
        s.key(ENTER, delay=1.0)
        assert wait_until(s, lambda: "int in_zz;" in _screen(s), WAIT, what="the chosen file open"), _screen(s)
