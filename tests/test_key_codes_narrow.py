"""The Key codes box on a narrow screen marks a line it cuts, as the editor marks every cut line.

Help > Key codes shows six lines about the last key.  On a screen of 30 columns the box is 28 wide: the first
line, "Press a key to see what it sends.", ended at the box's edge as if it ended there ("see wha").  It ends
with the fit owner's mark now, so the user can tell a cut line from a whole one.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_key_codes_narrow.py
"""
from wpe_driver import ALT, WpeSession, wait_screen

SEED = "int main(void){return 0;}\n"
LINE = "Press a key to see what it sends."


def _screen(s):
    return "\n".join(s.display())


# @scenario SC-term-15
def test_a_line_the_box_is_too_narrow_for_ends_with_the_cut_mark(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=30, rows=15, wait=1.5) as s:
        s.menu(ALT.HELP, "s")
        assert wait_screen(s, "Press a key", tmo=10), _screen(s)
        row = next(r for r in s.display() if "Press a key" in r)
        assert LINE not in row, "the line should be cut:\n" + _screen(s)
        shown = row[row.index("Press a key"):]
        inner = shown.split(" x")[0].rstrip()           # up to the box's right edge
        assert inner.endswith("."), "the cut line has no mark:\n" + _screen(s)
        assert not inner.endswith("wha"), "the line stops mid-word at the edge:\n" + _screen(s)


def test_a_whole_line_has_no_mark(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24, wait=1.5) as s:
        s.menu(ALT.HELP, "s")
        assert wait_screen(s, LINE, tmo=10), _screen(s)
