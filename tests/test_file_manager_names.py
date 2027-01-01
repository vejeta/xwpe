"""The File Manager draws a name by the cells it takes, not by its bytes.

A name written the way macOS writes it (a letter and its accent as two code
points), a Chinese one, one with a joiner and one that is not UTF-8 must be
drawn whole, and the size and the date after each name must stand in the same
columns as after every other name.  The row used to be padded to its name
column by bytes, so each byte beyond the first of a letter moved the columns
after it.

The directory tree draws the branch of each folder as lines and corners, and
the folder's name after it in the cells it takes.

Run: WPE_BIN=$PWD/wpe pytest tests/test_file_manager_names.py
"""
import os
import re
import unicodedata

import pytest

from mode_premise import name_is_taken, names_may_be_any_bytes
from wpe_driver import ALT, WpeSession, wait_until

DROP_WAIT_S = 10
SEED = "int main(void){return 0;}\n"
F3 = "\033OR"
ESC = "\033"
COLS, ROWS = 120, 30
ACCENT = "\u0301"
# The first cell of the Files list in a 120 column screen: the names and
# their columns are looked for from here to the right.
FILES_FROM = 50
NAMES = [
    "plain.txt",
    "cafe" + ACCENT + "_mac.txt",          # as macOS writes cafe + acute
    "caf\u00e9_nfc.txt",                   # the same letters precomposed
    "\u4e2d\u6587name.txt",                # two wide letters
    "j\u200dn.txt",                        # a zero-width joiner
    "vs\ufe0f_sel.txt",                    # a variation selector
]
LONG_NAMES = [
    "plain.txt",
    "longer_than_13.txt",                  # wider than the column's least width
    "c" * 50 + ".txt",                     # wider than the column's greatest
    "\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587.txt",   # eight wide cells
]
# What a folder of the tree is drawn after: a corner or tee and its lines.
BRANCHES = ("\u2514\u2500\u2500", "\u251c\u2500\u2500", "\u2514\u2500\u252c",
            "\u2514\u252c\u2500")
CUT_MARK = ["."] * 3                       # where the greatest width cuts a name
BAD_NAME = b"b\xe9d.txt"
SHOWN_BAD = "b\\xe9d.txt"                  # the dialogs' rule: \xnn per byte
EXTENSION = ["t", "x", "t"]
SIZE_DIGIT = re.compile(r"\d")


def _cells(w, y):
    """The cells of screen row @y, one entry per column: a letter with its
    marks is one entry, the second cell of a wide letter is empty."""
    return [w.screen.buffer[y][x].data for x in range(w.screen.columns)]


def _row_text(cells):
    """What a row's cells show, one cell after the other."""
    return "".join(cells)


def _size_column(cells):
    """The column of the first digit of a name's size, which is the first
    digit cell after the name's '.txt' or the mark that cut it; None for a row
    that is no such name."""
    last_txt = None
    for x in range(FILES_FROM, len(cells) - 2):
        if cells[x:x + 3] in (EXTENSION, CUT_MARK):
            last_txt = x + 2
    if last_txt is None:
        return None
    for x in range(last_txt + 1, len(cells)):
        if SIZE_DIGIT.fullmatch(cells[x] or " "):
            return x
    return None


def _populate(folder, names, bad=True):
    """The folder the rows list: @names, and one that is not UTF-8 where the
    file system takes such a name."""
    for name in names:
        with open(os.path.join(folder, name), "w") as fh:
            fh.write("x\n")
    if bad and name_is_taken(folder, BAD_NAME):
        fd = os.open(os.path.join(os.fsencode(folder), BAD_NAME),
                     os.O_CREAT | os.O_WRONLY)
        os.close(fd)


def _file_manager(tmp_path, names=None, bad=True):
    """The File Manager on @tmp_path's names: the screen rows' cells and
    text, read with the list on screen."""
    _populate(str(tmp_path), NAMES if names is None else names, bad)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        text = w.display()
        cells = {y: _cells(w, y) for y in range(ROWS)}
        w.key(ESC, delay=0.5)
    return text, cells


# @scenario SC-fm-names-01
def test_size_and_date_stand_in_one_column_whatever_the_names_are(tmp_path):
    """Every name listed is followed by its size in the same column, a letter
    and its accent being one cell and a wide letter two."""
    text, cells = _file_manager(tmp_path)
    found = _size_columns(cells)
    # The name that is not UTF-8 is there only where the file system takes it.
    expected = len(NAMES) + name_is_taken(str(tmp_path), b"probe_" + BAD_NAME)
    assert len(found) == expected, \
        "not every name is listed: %r\n%s" % (found, "\n".join(text))
    assert len(set(found.values())) == 1, \
        "the size is not in one column: %r\n%s" % (found, "\n".join(text))


def _size_columns(cells):
    """{the start of the row's name: the column of its size} for every row."""
    found = {}
    for y in range(ROWS):
        col = _size_column(cells[y])
        if col is not None:
            found[_row_text(cells[y][FILES_FROM:FILES_FROM + 24]).strip()] = col
    return found


# @scenario SC-fm-names-04
def test_the_name_column_is_as_wide_as_the_longest_name_up_to_a_limit(tmp_path):
    """A name wider than thirteen cells widens the column of every row, a
    name wider than the limit is cut with a mark of three dots, and the size
    stands in one column on every row."""
    text, cells = _file_manager(tmp_path, LONG_NAMES, bad=False)
    found = _size_columns(cells)
    assert len(found) == len(LONG_NAMES), \
        "not every name is listed: %r\n%s" % (found, "\n".join(text))
    assert len(set(found.values())) == 1, \
        "the size is not in one column: %r\n%s" % (found, "\n".join(text))
    # Not the status row: it says the whole name of the marked (cut) row.
    shown = "\n".join(_row_text(cells[y]) for y in range(ROWS - 1))
    assert "longer_than_13.txt" in shown, "the long name is cut:\n" + shown
    assert "c" * 50 not in shown and "c" * 10 + "..." in shown \
        and "cc.txt" in shown, \
        "the longest name is not cut in its middle with the mark:\n" + shown
    plain = next(y for y in range(ROWS) if "plain.txt" in _row_text(cells[y]))
    start = cells[plain].index("p", FILES_FROM)
    # name column, two blanks and the size's right-aligned digits: 13 cells
    # put the first digit 20 cells after the name's start, the widened column
    # (22 cells here) 29.
    assert found[next(iter(found))] - start >= 25, \
        "the column was not widened for the long names:\n" + shown


MOVED_NAMES = ["report_of_the_year_2025.txt", "zshort.txt"]
KEY_HINTS = "F1 Help"


# @scenario SC-fm-names-07
def test_the_status_row_never_keeps_the_name_of_a_row_no_longer_marked(tmp_path):
    """The whole name of a long name is on the status row while it is marked;
    moved to a short name the key hints come back, and the same when the
    list is emptied by a filter: never the name of the row left."""
    _populate(str(tmp_path), MOVED_NAMES, bad=False)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)                      # to the Files list: the long name is first
        said = w.display()[-1]
        w.key(DOWN, delay=0.5)                      # t.c, then the short name
        w.key(DOWN, delay=0.5)
        moved = w.display()[-1]
        w.key(ESC, delay=0.5)
    assert MOVED_NAMES[0] in said, "the long name is not said when marked: %r" % said
    assert MOVED_NAMES[0] not in moved and KEY_HINTS in moved, \
        "the status row keeps a name that is no longer marked: %r" % moved


# @scenario SC-fm-names-10
def test_the_name_leaves_the_status_row_when_a_filter_lists_nothing(tmp_path):
    """The long name said for the marked row is gone when the name field's
    pattern lists no file: the key hints are back, and no name of a row that
    is not there."""
    _populate(str(tmp_path), MOVED_NAMES, bad=False)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)                      # to the Files list
        said = w.display()[-1]
        w.key("\033n", delay=0.5)                   # to the name field
        w.key("*.nothing\r", delay=1.0)             # a pattern that lists no file
        after = w.display()[-1]
        w.key(ESC, delay=0.5)
    assert MOVED_NAMES[0] in said, "the long name is not said when marked: %r" % said
    assert MOVED_NAMES[0] not in after, \
        "the status row keeps the name of a row that is not listed: %r" % after


# @scenario SC-fm-names-11
def test_the_name_leaves_the_status_row_when_the_file_manager_closes(tmp_path):
    """Esc closes the File Manager and the name said for its marked row does
    not stay on the row of the window under it: the key hints are there."""
    _populate(str(tmp_path), MOVED_NAMES, bad=False)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)
        said = w.display()[-1]
        w.key(ESC, delay=0.8)
        after = w.display()[-1]
    assert MOVED_NAMES[0] in said, "the long name is not said when marked: %r" % said
    assert MOVED_NAMES[0] not in after and KEY_HINTS in after, \
        "the name stays on the status row after the File Manager closed: %r" % after


YEAR_NAMES = ["report_of_the_year_2025.txt", "report_of_the_year_2026.txt"]
DOWN = "\033[B"
TYPED_NAME = "report_of_the_year_2026"      # past the letters the column keeps


# @scenario SC-fm-names-05
def test_two_long_names_that_differ_behind_the_cut_are_told_apart(tmp_path):
    """Two names wider than the column, differing in their last digits, are
    cut in their middle so each keeps its end and its extension, and the whole
    name of the marked one is on the status row at every move."""
    _populate(str(tmp_path), YEAR_NAMES, bad=False)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)                      # to the Files list
        shown = w.display()
        said = {}
        for name in sorted(YEAR_NAMES):
            said[name] = w.display()[-1]
            w.key(DOWN, delay=0.5)
        w.key(ESC, delay=0.5)
    listed = "\n".join(shown)
    assert "25.txt" in listed and "26.txt" in listed, \
        "the cut names lost their ends:\n" + listed
    for name in YEAR_NAMES:
        assert name in said[name], \
            "the status row does not say %s when it is marked: %r" % (name, said[name])


# @scenario SC-fm-names-05
def test_typing_a_name_finds_it_by_the_real_name_behind_the_cut(tmp_path):
    """The letters typed in the Files list are compared with the files'
    names, not with the cut text drawn: typing the long name of the second
    file marks it."""
    _populate(str(tmp_path), YEAR_NAMES, bad=False)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)
        w.key(TYPED_NAME, delay=0.8)
        status = w.display()[-1]
        w.key(ESC, delay=0.5)
    assert YEAR_NAMES[1] in status, \
        "typing the name did not mark the second file: %r" % status


SGR_PRESS, SGR_MOVE, SGR_RELEASE = "\033[<0;%d;%dM", "\033[<32;%d;%dM", "\033[<0;%d;%dm"
F6 = "\033[17~"                             # the next window: the File Manager behind
ALT_N = "\033n"                             # to the Name field
ALT_F = "\033f"                             # to the Files list
RETURN = "\r"
DRAGGED_ROW_END = "26.txt"                  # how the list shows YEAR_NAMES[1]
DROP_X, DROP_Y = COLS - 7, 6                # a cell of the source window beside the File Manager
TITLE = "File-Manager"


def _mouse(w, form, x, y):
    """One mouse report at the 0-based cell (@x, @y), and the editor's paint."""
    w.key(form % (x + 1, y + 1), delay=0.3)


def _drag_marked_file_out(w):
    """Drag the marked file of the Files list onto the source window.  Only a
    press on the row that is already marked takes hold of its name; the
    pointer then has to move before the name follows it."""
    screen = w.display()
    y = next(i for i, row in enumerate(screen) if DRAGGED_ROW_END in row)
    x = screen[y].index(DRAGGED_ROW_END)
    _mouse(w, SGR_PRESS, x, y)
    _mouse(w, SGR_MOVE, x + 2, y + 1)
    _mouse(w, SGR_MOVE, DROP_X, DROP_Y)
    carried = "\n".join(w.display())
    _mouse(w, SGR_RELEASE, DROP_X, DROP_Y)
    return carried


# @scenario SC-fm-names-08
def test_after_a_file_is_dragged_out_the_list_still_has_the_files_names(tmp_path):
    """A file dropped on another window makes the list be built again.  Back
    in it, the status row says the marked file's name and typing a name marks
    that file: the names kept beside the rows are those of the new list.  The
    source window shows the same folder, so the drop says that the file is
    there already and moves nothing."""
    _populate(str(tmp_path), YEAR_NAMES + ["zz.txt"], bad=False)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)
        w.key(TYPED_NAME, delay=0.8)
        carried = _drag_marked_file_out(w)
        assert wait_until(w, lambda: "Message" in "\n".join(w.display()), DROP_WAIT_S,
                          what="the drop to be answered"), "\n".join(w.display())
        w.key(RETURN, delay=0.8)                    # the message; the source window is in front
        w.key(F6, delay=0.8)
        assert TITLE in "\n".join(w.display()), "\n".join(w.display())
        w.key(ALT_F, delay=0.5)
        back = w.display()[-1]
        w.key(TYPED_NAME, delay=0.8)
        typed = w.display()[-1]
        assert w.alive(), "the editor ended after the drop"
        w.key(ESC, delay=0.5)
    assert carried.count("report_of") > len(YEAR_NAMES), \
        "no name followed the pointer:\n" + carried
    assert YEAR_NAMES[0] in back, \
        "the status row does not say the marked file after the drop: %r" % back
    assert YEAR_NAMES[1] in typed, \
        "typing the name did not mark that file after the drop: %r" % typed
    assert sorted(n for n in os.listdir(str(tmp_path)) if n in YEAR_NAMES) == YEAR_NAMES


# @scenario SC-fm-names-12
@pytest.mark.parametrize("typed,key", [("deep", RETURN), ("deep/", RETURN), ("{full}", RETURN), ("{full}/", RETURN),
                                       ("deep/../deep", RETURN), ("deep", "\033e"), ("{full}", "\033e")])
def test_a_folder_typed_in_the_name_field_is_entered(tmp_path, typed, key):
    """Return or Edit on a folder's name lists its files, and a file typed next is the one in that folder."""
    (tmp_path / "deep").mkdir()
    (tmp_path / "deep" / "inside.txt").write_text("text of the deep file\n")
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.0)
        w.key(typed.format(full=tmp_path / "deep"), delay=0.6)
        w.key(key, delay=0.8)
        listed = "\n".join(row[FILES_FROM:] for row in w.display())
        w.key("inside.txt", delay=0.6)
        w.key(RETURN, delay=0.8)
        opened = "\n".join(w.display())
    assert "inside.txt" in listed and "Is a directory" not in listed, listed
    assert "text of the deep file" in opened, opened


# @scenario SC-fm-names-13
@pytest.mark.parametrize("typed", ["deep/inside.txt", "{full}/deep/inside.txt", "{full}/near.txt"])
def test_one_return_on_a_name_with_its_folder_opens_it(tmp_path, typed):
    (tmp_path / "deep").mkdir()
    for path in (tmp_path / "deep" / "inside.txt", tmp_path / "near.txt"):
        path.write_text("text of %s\n" % path.name)
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.0)
        w.key(typed.format(full=tmp_path), delay=0.6)
        w.key(RETURN, delay=1.0)
        opened = "\n".join(w.display())
    assert "text of %s" % os.path.basename(typed) in opened, opened


def _typed_in_the_wastebasket(tmp_path, typed):
    """What the screen shows after @typed and Return in the wastebasket's window.  A removed link there leads
    to one of his folders, and a removed folder holds a file."""
    his = tmp_path / "his"
    (his / "sub").mkdir(parents=True)
    for path in (his / "mine.txt", his / "sub" / "mine.txt"):
        path.write_text("HIS OWN FILE\n")
    basket = tmp_path / ".wastebasket"
    basket.mkdir(mode=0o700)
    (basket / "gone").mkdir()
    (basket / "gone" / "old.txt").write_text("A REMOVED FILE\n")
    os.symlink(str(his), str(basket / "link"))
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.menu(ALT.SYSTEM, "w")
        w.key(typed.format(basket=basket), delay=0.6)
        w.key(RETURN, delay=1.0)
        return "\n".join(w.display())


# @scenario SC-fm-names-14
@pytest.mark.parametrize("typed", ["link/mine.txt", "link//mine.txt", "link/./mine.txt", "./link/mine.txt",
                                   "link/sub/mine.txt", "gone/../link/mine.txt", "{basket}/link/mine.txt"])
def test_a_link_in_the_wastebasket_does_not_lead_out_of_it(tmp_path, typed):
    """However the way through the link is written, his file is not opened and the box names the link."""
    shown = _typed_in_the_wastebasket(tmp_path, typed)
    assert "HIS OWN FILE" not in shown, shown
    assert "a link out of the wastebasket" in shown, shown


# @scenario SC-fm-names-14
@pytest.mark.parametrize("typed", ["gone/old.txt", "gone//old.txt", "{basket}/gone/old.txt"])
def test_a_removed_folder_is_entered_in_the_wastebasket(tmp_path, typed):
    shown = _typed_in_the_wastebasket(tmp_path, typed)
    assert "A REMOVED FILE" in shown, shown


# @scenario SC-fm-names-13
@pytest.mark.parametrize("key", [RETURN, "\033s"], ids=["return", "alt_s"])
def test_save_as_with_a_folder_in_the_name_saves_there_at_once(tmp_path, key):
    (tmp_path / "deep").mkdir()
    saved = tmp_path / "deep" / "copy.c"
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(ALT_F, delay=0.5)
        w.key("a", delay=0.8)
        w.key(ALT_N, delay=0.4)
        w.key("deep/copy.c", delay=0.6)
        w.key(key, delay=0.5)
        assert wait_until(w, saved.exists, DROP_WAIT_S, what="the saved file"), "\n".join(w.display())
    assert saved.read_text() == SEED


# @scenario SC-fm-names-13
def test_a_name_in_a_folder_that_is_not_there_opens_nothing(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.0)
        w.key("nowhere/x.txt", delay=0.6)
        w.key(RETURN, delay=1.0)
        said = "\n".join(w.display())
        w.key(RETURN, delay=0.8)
        after = "\n".join(w.display())
    assert "Folder not found: nowhere" in said, said
    assert TITLE in after and not (tmp_path / "nowhere").exists(), after


# @scenario SC-fm-names-06
def test_typing_in_the_tree_finds_a_folder_by_the_name_after_its_branch(tmp_path):
    """The letters typed in the DirTree are compared with the folder's name,
    after the branch the row begins with: typing gam marks gamma, and Enter
    goes into it."""
    for name in ("alpha", "beta", "gamma"):
        (tmp_path / name).mkdir()
    # A screen without Unicode: the branch is +-- there, a name's first letters
    # an old scan for bytes above ASCII would take for part of it.
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS,
                    env_extra={"LC_ALL": "C", "LANG": "C"}) as w:
        w.key(F3, delay=1.5)
        for _ in range(3):                           # to the DirTree
            w.key("\t", delay=0.3)
        w.key("gam", delay=0.6)
        w.key("\r", delay=1.0)
        shown = "\n".join(w.display())
        w.key(ESC, delay=0.5)
    # Inside gamma the tree ends at it, and its brothers are no longer listed.
    assert "gamma" in shown and "alpha" not in shown and "beta" not in shown, \
        "typing gam did not go into gamma:\n" + shown


# @scenario SC-fm-remove-01
def test_alt_r_says_which_file_went_to_the_wastebasket(tmp_path):
    """Alt-R on the marked file acts at once, into the wastebasket, and the
    status row says which file and where, so a key pressed on the wrong row
    is seen."""
    (tmp_path / "victim.txt").write_text("x\n")
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)                       # to the Files list
        w.key("victim", delay=0.6)                   # mark it by typing
        w.key("\033r", delay=1.2)
        status = w.display()[-1]
        w.key(ESC, delay=0.5)
    assert "victim.txt moved to the wastebasket" in status, \
        "the status row does not say what Remove did: %r" % status
    assert not (tmp_path / "victim.txt").exists(), "the file was not removed"


# The File Manager's options: Remove deletes for good and asks first (options.h).
OPTIONS_REMOVE_ASKS = 0x1000 | 0x80
REMOVE_QUESTION = "Remove File:"


# @scenario SC-fm-remove-02
@pytest.mark.parametrize("answer,gone", [("n", False), ("y", True)], ids=["no", "yes"])
def test_alt_r_says_deleted_only_when_the_file_is_gone(tmp_path, answer, gone):
    """With the option that deletes for good after a question, the answer No
    leaves the file, and the status row must not say that it was deleted; the
    answer Yes deletes it and the row says so."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text(
        "[General]\nOptions1 : %d\nKeysNotice : 1\n" % OPTIONS_REMOVE_ASKS)
    (tmp_path / "victim.txt").write_text("x\n")
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        w.key("\t", delay=0.5)                       # to the Files list
        w.key("victim", delay=0.6)
        w.key("\033r", delay=1.0)
        asked = "\n".join(w.display())
        w.key(answer, delay=1.0)
        status = w.display()[-1]
        w.key(ESC, delay=0.5)
    assert REMOVE_QUESTION in asked, "no question before a removal for good:\n" + asked
    assert (tmp_path / "victim.txt").exists() is not gone
    assert ("victim.txt deleted" in status) is gone, \
        "the status row does not say what happened: %r" % status


# @scenario SC-fm-names-02
def test_a_name_that_is_not_utf8_is_drawn_by_the_dialogs_rule(tmp_path):
    """A name with a Latin-1 byte shows that byte as \\xe9, whole, as every
    dialog shows it, and the other names are listed as they are."""
    names_may_be_any_bytes(str(tmp_path), BAD_NAME)
    text, cells = _file_manager(tmp_path)
    # The terminal emulator reads a letter and its mark as the one precomposed
    # letter, so both spellings are looked for in that form.
    shown = unicodedata.normalize("NFC", "\n".join(
        _row_text(cells[y]) for y in range(ROWS)))
    assert SHOWN_BAD in shown, "the name is not shown as \\xe9:\n" + shown
    assert "caf\u00e9_nfc.txt" in shown, "the precomposed name is cut:\n" + shown
    assert "caf\u00e9_mac.txt" in shown, \
        "the name with the accent as a mark is cut:\n" + shown
    assert "\u4e2d\u6587name.txt" in shown, "the wide letters are cut:\n" + shown


# @scenario SC-fm-names-03
def test_the_directory_tree_draws_its_branches_not_their_codes(tmp_path):
    """The folders of the tree are drawn after lines and corners.  A branch
    shown as '^I^J^G' is the drawing's own code read as a control byte."""
    (tmp_path / "sub").mkdir()
    (tmp_path / ("cafe" + ACCENT + "dir")).mkdir()
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        text = w.display()
        w.key(ESC, delay=0.5)
    tree = [row[13:52] for row in text]
    assert any("sub" in row for row in tree), "the tree lacks sub:\n" + "\n".join(text)
    assert not any("^I" in row or "^N" in row or "^J" in row for row in tree), \
        "a branch is shown as control codes:\n" + "\n".join(text)
    for folder in ("sub", "caf\u00e9dir"):
        row = next(r for r in tree if folder in unicodedata.normalize("NFC", r))
        branch = unicodedata.normalize("NFC", row).split(folder)[0].rstrip()
        assert branch.endswith(BRANCHES), \
            "%s is not drawn after a line and a corner or tee:\n%s" \
            % (folder, "\n".join(text))
    assert any("caf\u00e9dir" in unicodedata.normalize("NFC", row)
               for row in tree), \
        "the folder's name is not whole:\n" + "\n".join(text)


def test_the_tree_shows_the_folder_he_is_in_however_deep_it_lies(tmp_path):
    """Fourteen folders down, more than the tree has rows: it opens on his
    folder and the folder in it, not on the rows next to Root."""
    deep = tmp_path.joinpath(*("d%d" % n for n in range(14)))
    (deep / "inmine").mkdir(parents=True)
    with WpeSession(str(deep), SEED, cols=COLS, rows=ROWS) as w:
        w.key(F3, delay=1.5)
        assert wait_until(w, lambda: any("inmine" in row[13:60] for row in w.display()), DROP_WAIT_S,
                          what="the tree to show the folder in his folder"), "\n".join(w.display())
        tree = [row[13:60] for row in w.display()]
        w.key(ESC, delay=0.5)
    assert any("d13" in row for row in tree), "\n".join(tree)
