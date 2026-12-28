"""The File Manager windows name their keys at every size: what fits is shown whole, and the rest goes by rank.

The File Manager, Save As, Execute, Read Block, New Project and Open Project are one window with one row of key
words under the lists: Esc:Cancel, Alt-C:ChDir and the window's own action (Alt-S:Save, Alt-E:Exec, ...), and for
the File Manager itself MKdir and Attributes.  On a screen of 17 rows or fewer the row had no place and went
away with its Cancel and its action; at 80 columns the ChDir was cut by the MKdir that stood at its end.  A hint
is shown whole or not at all, the window's action and Cancel are the last to go, and the keys work whether the
words are shown or not.  F1 and the bottom row say the rest.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_file_manager_key_row.py
"""
import pytest

from wpe_driver import ALT, WpeSession, wait_screen, wait_until

SEED = "int main(void){return 0;}\n"
CANCEL = "Esc:Cancel"
CHDIR = "Alt-C:ChDir"
WIDE = 50                 # the columns from which Cancel, ChDir and the action all fit
CANCEL_FROM = 40          # the columns from which Cancel fits beside the longest action
TWO_LISTS_FROM = 40       # under it one list shows at a time (tests/test_file_manager_one_list.py)

WINDOWS = [
    ("file-manager", ALT.FILE, "m", None, "MKdir"),
    ("save-as", ALT.FILE, "a", "Alt-S:Save", None),
    ("execute", ALT.FILE, "e", "Alt-E:Exec", None),
    ("new-project", ALT.PROJECT, "n", "Enter:Create", None),
    ("open-project", ALT.PROJECT, "p", "Enter:Select File", None),
]
SIZES = [(80, 24), (80, 15), (50, 15), (40, 24), (40, 15), (30, 24), (30, 15)]


def _screen(s):
    return "\n".join(s.display())


def _click_on(s, word, at=None):
    """Press and release the left button on a letter of @word (the middle unless @at is given), wherever the
    screen shows it."""
    for y, line in enumerate(s.display()):
        x = line.find(word)
        if x >= 0:
            col, row = x + (len(word) // 2 if at is None else at), y
            s.key("\033[<0;%d;%dM" % (col + 1, row + 1), delay=0.2)
            s.key("\033[<0;%d;%dm" % (col + 1, row + 1), delay=0.5)
            return
    raise AssertionError("%r is not on the screen:\n%s" % (word, _screen(s)))


# @scenario SC-fm-keyrow-03
@pytest.mark.parametrize("size", [(80, 24), (80, 15), (40, 15)], ids=["80x24", "80x15", "40x15"])
def test_a_click_on_the_cancel_word_closes_the_window_wherever_it_stands(tmp_path, size):
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=size[0], rows=size[1], wait=1.5) as s:
        s.menu(ALT.FILE, "e")
        assert wait_screen(s, "Directory:", tmo=10), _screen(s)
        _click_on(s, CANCEL)
        assert wait_until(s, lambda: "Directory:" not in _screen(s), 10, what="the window to close"), _screen(s)


# @scenario SC-fm-keyrow-03
@pytest.mark.parametrize("where", ["first", "middle", "last"])
@pytest.mark.parametrize("size", [(80, 24), (80, 15), (40, 24)], ids=["80x24", "80x15", "40x24"])
def test_a_click_on_any_letter_of_the_save_word_saves(tmp_path, size, where):
    word = "Alt-S:Save"
    at = {"first": 0, "middle": len(word) // 2, "last": len(word) - 1}[where]
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=size[0], rows=size[1], wait=1.5) as s:
        s.menu(ALT.FILE, "a")
        assert wait_screen(s, "Directory:", tmo=10), _screen(s)
        s.key("new.c", delay=0.5)
        _click_on(s, word, at)
        assert wait_until(s, lambda: (tmp_path / "new.c").exists(), 10, what="new.c to be saved"), _screen(s)


# @scenario SC-fm-keyrow-03
@pytest.mark.parametrize("size", [(80, 24), (40, 24)], ids=["80x24", "40x24"])
def test_a_click_on_the_mkdir_word_makes_the_folder(tmp_path, size):
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=size[0], rows=size[1], wait=1.5) as s:
        s.menu(ALT.FILE, "m")
        assert wait_screen(s, "Directory:", tmo=10), _screen(s)
        _click_on(s, "MKdir")
        assert wait_until(s, lambda: (tmp_path / "new.dir").is_dir(), 10, what="the folder new.dir"), _screen(s)


# @scenario SC-fm-keyrow-01
@pytest.mark.parametrize("name,menu,letter,action,extra", WINDOWS, ids=[w[0] for w in WINDOWS])
@pytest.mark.parametrize("size", SIZES, ids=["%dx%d" % s for s in SIZES])
def test_the_key_row_shows_what_fits_whole_and_keeps_cancel_and_the_action(tmp_path, name, menu, letter, action, extra, size):
    cols, rows = size
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows, wait=1.5) as s:
        s.menu(menu, letter)
        two = cols >= TWO_LISTS_FROM
        assert wait_screen(s, "Directory:" if two else "Name:", tmo=10), _screen(s)
        shown = _screen(s)
        assert "Files:" in shown and ("DirTree:" in shown) == two, "a label of the lists is cut:\n" + shown
        if cols >= CANCEL_FROM:
            assert CANCEL in shown, "no Cancel in the key row:\n" + shown
        if action is not None:
            assert action in shown, "the window's action is not in the key row:\n" + shown
        if cols >= WIDE:
            assert CHDIR in shown, "ChDir is not whole in the key row:\n" + shown
            if extra is not None:
                assert extra in shown, "%s is not in the key row:\n%s" % (extra, shown)
        assert "Alt-C:ChDi " not in shown and "Alt-C:ChDi\n" not in shown, "ChDir is cut:\n" + shown


F1 = "\033OP"
PAGE_DOWN = "\033[6~"
TOO_LOW = (30, 12)         # a window with no room for its key row: its list rows stay (a decision of 2026-12-25)
HELP_PAGES = 4


# @scenario SC-fm-keyrow-04
def test_a_window_too_low_for_its_key_row_is_named_by_the_bottom_bar_and_by_f1(tmp_path):
    """Save As on 30x12 has no key row: the bottom bar names Help, the window's own key (Save) and Quit, and F1
    opens the file-manager's help, which names the window's keys (Alt-N, Alt-F, ...) a page or two down."""
    cols, rows = TOO_LOW
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows, wait=1.5) as s:
        s.menu(ALT.FILE, "a")
        assert wait_screen(s, "Name:", tmo=10), _screen(s)       # 30 columns: the files' side alone
        assert CANCEL not in _screen(s), "the window has a key row after all:\n" + _screen(s)
        bar = s.display()[-1]
        assert "F1 Help" in bar and "Save" in bar and "Quit" in bar, repr(bar)
        s.key(F1, delay=0.8)
        assert wait_screen(s, "file-manager", tmo=10), _screen(s)
        for _ in range(HELP_PAGES):
            if "Alt-N" in _screen(s):
                break
            s.key(PAGE_DOWN, delay=0.4)
        assert "Alt-N" in _screen(s), "the help does not name the window's keys:\n" + _screen(s)
