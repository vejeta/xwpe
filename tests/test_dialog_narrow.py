"""A dialog is never dead on a small screen: the field that has the focus is on the screen.

With one column or one row less than its size a dialog used to take no key, say nothing and lose what was
typed.  Now it shows the part of itself that holds the focus.  Every box here is opened at every size of the
evidence table; what is typed is on the screen, Esc closes the box, and a screen made bigger shows the text
that was typed.
"""
import pytest
from wpe_driver import WpeSession, ALT

ESC = "\033"
SEED = "int main(void){return 0;}\n" * 30
TYPED = "QXJ"
SIZES = [(c, r) for c in (80, 60, 50, 40, 30) for r in (24, 15, 10)]
BIG = (80, 24)


def _open_find(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("f", delay=0.6)


def _open_goto_line(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("g", delay=0.6)


BOXES = {"find": _open_find, "goto": _open_goto_line}
# Go to Line takes digits only
TEXT = {"find": TYPED, "goto": "7391"}


def _screen(s):
    return "\n".join(s.display())


def _typed_row(s, box):
    """The row that shows what was typed, or None."""
    for i, row in enumerate(s.display()):
        if TEXT[box] in row:
            return i
    return None


@pytest.mark.parametrize("box", sorted(BOXES))
@pytest.mark.parametrize("cols,rows", SIZES)
def test_what_is_typed_in_a_box_is_on_the_screen_and_esc_closes_it(tmp_path, box, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        BOXES[box](s)
        s.key(TEXT[box], delay=0.4)
        shown = _typed_row(s, box)
        assert shown is not None, "the box takes the letters and shows none of them:\n" + _screen(s)
        cursor = s.screen.cursor
        assert cursor.y == shown, "the cursor is not on the row of the typed text (%d, %d):\n%s" % (
            cursor.x, cursor.y, _screen(s))
        s.key(ESC, delay=0.6)
        assert _typed_row(s, box) is None, "Esc did not close the box:\n" + _screen(s)
        assert "int main" in _screen(s), _screen(s)


@pytest.mark.parametrize("box", sorted(BOXES))
@pytest.mark.parametrize("cols,rows", [(40, 24), (60, 24), (80, 10), (30, 15)])
def test_what_was_typed_in_a_small_box_is_there_when_the_screen_grows(tmp_path, box, cols, rows):
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=rows) as s:
        BOXES[box](s)
        s.key(TEXT[box], delay=0.4)
        s.resize(*BIG)
        assert _typed_row(s, box) is not None, "the typed text is gone after the resize:\n" + _screen(s)
        s.key(ESC, delay=0.6)
        assert _typed_row(s, box) is None, _screen(s)
