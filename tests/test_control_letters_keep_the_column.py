"""Ctrl-P and Ctrl-N of the Borland keys are Up and Down: a trip through a short line and back ends in the column it started
from.  They forgot it, so the cursor stayed at the short line's end."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession, alt, ctrl  # noqa: E402

STYLE = keymap.STYLE_OLD
TEXT = "alpha beta\n\ngamma delta\n"


# @scenario SC-edit-model-88
@pytest.mark.parametrize("down,up", [(ctrl("n"), ctrl("p")), keymap.keys_for(STYLE, "down") + keymap.keys_for(STYLE, "up")],
                         ids=["control letters", "arrows"])
def test_a_trip_through_a_short_line_ends_in_the_column_it_started_from(tmp_path, down, up):
    with EditSession(str(tmp_path), TEXT, filename="t.txt") as s:
        for _ in range(7):
            s.send(keymap.keys_for(STYLE, "right"))
        seen = [s.send([key]).win.cursor for key in (down, down, up, up)]
    assert seen == [(1, 0), (2, 7), (1, 0), (0, 7)]


# @scenario SC-edit-model-88
def test_a_control_letter_typed_into_the_text_makes_its_column_the_one_to_keep(tmp_path):
    """In Alt-J's mode Ctrl-N is a character, so Down goes on from behind it."""
    with EditSession(str(tmp_path), TEXT, filename="t.txt") as s:
        for keys in ([alt("j")], [ctrl("n")], [alt("j")]):
            w = s.send(keys).win
        assert w.cursor == (0, 1)
        s.send(keymap.keys_for(STYLE, "down"))
        x = s.send(keymap.keys_for(STYLE, "down")).win.cursor
    assert x[0] == 2 and x[1] > 0
