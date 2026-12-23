"""Beautify of a text with a long run of wide letters that wraps: the record of
its changes is kept, Undo is not emptied, and Ctrl-U gives the text back."""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import DOWN, RIGHT, EditSession, alt  # noqa: E402

WIDE = "\u65e5\u672c\u8a9e"
RC = "[General]\nMaxColumn : 40\nTab : 8\n"
BODY = "for(;;){\ns = \"" + WIDE * 4 + WIDE[:2] + "\";\nint a;\n"
BEAUTIFY = ["\x0f", "b", alt("g"), alt("e"), alt("o")]


def _window(s):
    return [w for w in s.last.windows.values() if w.name == "t.c"][0]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("typed", [[], [DOWN, DOWN] + [RIGHT] * 3 + ["q"]],
                         ids=["as opened", "a letter typed inside"])
def test_beautify_of_wrapped_wide_letters_keeps_its_record(tmp_path, typed):
    """Max. Columns 40, a string of wide letters that wraps, a letter typed
    inside it or not: Beautify says nothing about memory, adds a step to Undo
    and Ctrl-U gives the text back."""
    with EditSession(str(tmp_path), BODY, filename="t.c", xwperc=RC) as s:
        if typed:
            s.send(typed)
        before = _window(s)
        text, steps = list(before.lines), before.ud
        s.send(BEAUTIFY)
        after = _window(s)
        says = "\n".join(s.display()[-2:])
        assert "Undo emptied" not in says and "memory" not in says, says
        assert list(after.lines) != text, "Beautify laid nothing out"
        assert after.ud > steps, "Beautify left no step to undo"
        s.send(keymap.keys_for(keymap.STYLE_OLD, "undo"))
        assert list(_window(s).lines) == text
