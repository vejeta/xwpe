"""Redo of a letter typed over another leaves the cursor behind it, where the key had left it and as for a letter put in.
It stood in front of the letter, so the next one typed went over the one just redone and that was lost."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD


def _windows(folder, text, keys, columns=250):
    """The window after each of @keys; one letter is typed, a name is that action's key."""
    with EditSession(str(folder), text, filename="t.txt", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        return [s.send(keymap.keys_for(STYLE, "type", k.encode()) if len(k) == 1 else keymap.keys_for(STYLE, k)).win
                for k in keys]


def _text(w):
    return b"".join(data + (b"\n" if end == "H" else b"") for end, data in w.lines).decode()


# @scenario SC-edit-model-26
@pytest.mark.parametrize("text", ["abcdef\n", "a\u00e9cdef\n", "a\u65e5cdef\n"], ids=["ascii", "two-bytes", "wide"])
def test_the_next_letter_goes_behind_an_overwritten_one_that_redo_brought(tmp_path, text):
    typed, undone, redone, on = _windows(tmp_path, text, ["insert_toggle", "right", "x", "undo", "redo", "y"])[2:]
    assert (_text(typed), typed.cursor) == ("axcdef\n", (0, 2))
    assert (_text(undone), undone.cursor) == (text, (0, 1))
    assert (_text(redone), redone.cursor) == ("axcdef\n", (0, 2)), "as the key left it"
    assert _text(on) == "axydef\n", "nothing of what Redo brought is lost"


# @scenario SC-edit-model-26
def test_two_letters_typed_over_two_come_back_one_behind_the_other(tmp_path):
    keys = ["insert_toggle", "right", "x", "y", "undo", "undo", "redo", "redo", "z"]
    seen = _windows(tmp_path, "abcdef\n", keys)
    assert [w.cursor for w in seen[-3:]] == [(0, 2), (0, 3), (0, 4)]
    assert _text(seen[-1]) == "axyzef\n"


# @scenario SC-edit-model-26
def test_an_overwritten_letter_at_the_end_of_a_wrapped_row(tmp_path):
    keys = ["insert_toggle"] + ["right"] * 11 + ["x", "undo", "redo", "y"]
    seen = _windows(tmp_path, "a" * 31 + "\n", keys, columns=12)
    assert _text(seen[-1]) == "a" * 11 + "xy" + "a" * 18 + "\n"
