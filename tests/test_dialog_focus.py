"""A dialog's focus stays where the user left it across a resize.

After a resize the dialog is drawn again.  The focus used to go to the first
widget, so a question whose default is Cancel or No answered the first button
to the Enter that followed, and a key meant for the widget the user had
reached went to the first one.  The focus now stays on the widget it was on,
in every dialog.

Run: tests/.venv/bin/python -m pytest -q tests/test_dialog_focus.py
"""
import pytest

pytest.importorskip("pyte")

from wpe_driver import ALT, WpeSession  # noqa: E402

TAB = "\t"
SPACE = " "
WIDER = 100
ROWS = 30
CASE_ROW = "Case sensitive"
WHOLE_ROW = "Whole words only"


def _mark_of(s, words):
    """The check mark of the row of the Find dialog that holds @words."""
    for row in s.display(drain=0.3):
        if words in row:
            return row[row.index("[") + 1]
    return None


# @scenario SC-editor-end-23
def test_the_focus_stays_on_its_widget_after_a_resize(tmp_path):
    """Search > Find, Tab twice to "Whole words only", the screen widened, then
    Space: that check box toggles.  With the focus thrown back to the first
    widget the Space went into the text field and nothing toggled."""
    with WpeSession(str(tmp_path), "alpha\n", wait=1.5) as s:
        s.key(ALT.SEARCH, delay=0.4)
        s.key("f", delay=0.8)
        s.key(TAB, delay=0.4)
        s.key(TAB, delay=0.4)
        s.resize(WIDER, ROWS)
        s.key(SPACE, delay=0.6)
        assert _mark_of(s, WHOLE_ROW) == "X", "\n".join(s.display(drain=0))
        assert _mark_of(s, CASE_ROW) == " ", "\n".join(s.display(drain=0))
