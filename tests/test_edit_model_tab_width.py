"""A new Tabstops number redraws the windows at once.

A tab is drawn as many columns as Options > Editor > Tabstops says.  When the
user sets a new number every open window shows its indents at the new width
as soon as the box closes, not only on the lines edited afterwards.  Found
by the lockstep walk of the covering row r016 (seed 9): the editor kept the
old indents on screen after the option change.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap, lockstep  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

TAB_WIDTH_ONE = 1
SEED_LINE = "if (a) {"


def _indent_of(display, text):
    """The columns before @text on the first screen row that shows it."""
    for row in display:
        at = row.find(text)
        if at >= 0:
            return at - 1       # the frame's left edge is column 0
    raise AssertionError("row %r is not on the screen" % text)


# @scenario SC-edit-model-69
def test_a_new_tab_width_redraws_every_row_without_another_key(tmp_path):
    """After Alt-O E Tabstops 1 and Enter the tab before `if (a) {` is one
    column wide on the screen, before any other key is pressed."""
    with EditSession(str(tmp_path), lockstep.SEED, filename="t.c") as s:
        s.send([" "])
        wide = _indent_of(s.display(), SEED_LINE)
        keys = keymap.keys_for(keymap.STYLE_OLD, "option_set", ("tabn", TAB_WIDTH_ONE))
        s.send(keys)
        narrow = _indent_of(s.display(), SEED_LINE)
        assert narrow < wide, "the indent stayed %d columns after the new tab width" % wide
