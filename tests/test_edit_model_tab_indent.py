"""Tab with auto-indent as the manual says it (docs/chapters/editor.texi,
Automatic indentation): behind or before the first visible character, blanks
go in at the cursor up to the column where the nearest line above with text
starts; with the cursor already there, up to Auto Ind. Col. columns further;
the blanks behind the cursor are taken off; between visible characters, or
past that column, a tab is typed.  Columns are screen columns, so a tab in
the indent counts as the stops it covers, and the first row of the text is
a line above like any other.

Each case runs on the editor and on the model, with the same keys and the
same text, and both must give what the manual says.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import model  # noqa: E402
from edit_model.oracle import DOWN, EditSession, RIGHT, TAB  # noqa: E402

MODEL_WIDTH = 120            # Max. Columns of a window, the default

# name: (the text, rows to go down, bytes to go right, Tab presses, the row
# after, the text of the manual's sentence it shows)
CASES = {
    "first-row-is-the-line-above": (
        b"    foo();\n\n", 1, 0, 1, b"    ",
        "the column where the nearest line above with text starts"),
    "then-auto-ind-col-further": (
        b"    foo();\n\n", 1, 0, 2, b"       ",
        "if the cursor is already at that column, N columns further"),
    "then-a-tab": (
        b"    foo();\n\n", 1, 0, 3, b"       \t",
        "past that column, a literal tab"),
    "blank-line-between": (
        b"    foo();\n\n\n", 2, 0, 1, b"    ",
        "the nearest line above that has text, not the nearest line"),
    "tab-in-the-indent-counts-its-columns": (
        b"x\n    abc\n\t\n", 2, 1, 1, b"\t\t",
        "a cursor already past that column gets a tab, not three blanks"),
    "tail-blanks-go": (
        b"x\n    abc\na       \n", 2, 1, 1, b"a   ",
        "the blanks behind the cursor are taken off"),
}


def _model_row(text, down, right, presses):
    st = model.State()
    for line in text.split(b"\n")[:-1]:
        st.rows.append(model.Row(line, model.HARD, st.next_ident))
        st.next_ident += 1
    st.flg = model.FLG_AUTOINDENT
    st.width = MODEL_WIDTH
    st.y, st.x = down, right
    st.mb = st.me = (down, right)
    for _ in range(presses):
        st = model.apply(st, model.Action("tab"))
    return st.rows[down].data, (st.y, st.x)


@pytest.mark.parametrize("name", sorted(CASES))
def test_the_model_indents_by_the_manual(name):
    text, down, right, presses, want, _why = CASES[name]
    row, _cursor = _model_row(text, down, right, presses)
    assert row == want, name


# @scenario SC-edit-model-26
@pytest.mark.parametrize("name", sorted(CASES))
def test_the_editor_indents_by_the_manual(tmp_path, name):
    text, down, right, presses, want, why = CASES[name]
    with EditSession(str(tmp_path), text.decode(), filename="t.c") as s:
        s.send([DOWN] * down + [RIGHT] * right)
        d = s.send([TAB] * presses)
        got = d.win.lines[down][1]
    assert got == want, "%s: row %d is %r, the manual (%s) gives %r" % (name, down, got, why, want)
