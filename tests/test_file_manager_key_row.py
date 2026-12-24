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

from wpe_driver import ALT, WpeSession, wait_screen

SEED = "int main(void){return 0;}\n"
CANCEL = "Esc:Cancel"
CHDIR = "Alt-C:ChDir"
WIDE = 50                 # the columns from which Cancel, ChDir and the action all fit
CANCEL_FROM = 40          # the columns from which Cancel fits beside the longest action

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


# @scenario SC-fm-keyrow-01
@pytest.mark.parametrize("name,menu,letter,action,extra", WINDOWS, ids=[w[0] for w in WINDOWS])
@pytest.mark.parametrize("size", SIZES, ids=["%dx%d" % s for s in SIZES])
def test_the_key_row_shows_what_fits_whole_and_keeps_cancel_and_the_action(tmp_path, name, menu, letter, action, extra, size):
    cols, rows = size
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=cols, rows=rows, wait=1.5) as s:
        s.menu(menu, letter)
        assert wait_screen(s, "Directory:", tmo=10), _screen(s)
        shown = _screen(s)
        assert "DirTree:" in shown and "Files:" in shown, "a label of the lists is cut:\n" + shown
        if cols >= CANCEL_FROM:
            assert CANCEL in shown, "no Cancel in the key row:\n" + shown
        if action is not None:
            assert action in shown, "the window's action is not in the key row:\n" + shown
        if cols >= WIDE:
            assert CHDIR in shown, "ChDir is not whole in the key row:\n" + shown
            if extra is not None:
                assert extra in shown, "%s is not in the key row:\n%s" % (extra, shown)
        assert "Alt-C:ChDi " not in shown and "Alt-C:ChDi\n" not in shown, "ChDir is cut:\n" + shown
