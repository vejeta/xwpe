"""The rows below a comment opened after a C++ digit separator, as the X11
editor draws them.

The pyte sibling (tests/test_syntax_apostrophe.py) reads the colour of each
cell the terminal paints.  This one proves the colour reaches the screen of
the graphical backend: `int x = 1'0/*2'0 opened` opens the comment after the
number `1'0`, so every row below it is painted as comment.

Method as tests/x11/test_syntax_row_owner.py: the case (A), a reference that
differs by the two apostrophes and opens the same comment (B, `_` for `'`),
and a row that closes the comment (C).  A must equal B up to the two glyphs
and differ from C by a whole page of text.  A walk that took the separator
for the start of a character constant (`'0/*2'`) would hide the comment
opener and make A look like C.
"""
from gui_owner import wait_for  # noqa: F401  (fixtures come from conftest)
from test_syntax_row_owner import (
    ONE_GLYPH_PIXELS, PAGE_OF_TEXT_PIXELS, _band_of, _colour_changed,
)

TWO_GLYPHS_PIXELS = 2 * ONE_GLYPH_PIXELS   # the two apostrophes of the case


# @scenario SC-synrow-R7x
def test_rows_below_a_comment_after_a_digit_separator_are_comment(
        xserver, gui_owner, request, tmp_path):
    case = _band_of(gui_owner, request, tmp_path, "case",
                    "int x = 1'0/*2'0 opened")
    comment = _band_of(gui_owner, request, tmp_path, "comment",
                       "int x = 1_0/*2_0 opened")
    code = _band_of(gui_owner, request, tmp_path, "code",
                    "int x = 1'0/*2'0 opened */")
    near = _colour_changed(case, comment)
    far = _colour_changed(case, code)
    apart = _colour_changed(comment, code)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the closed comment is drawn like the open one (%d changed pixels): "
        "the reference cannot tell a comment from code" % apart)
    assert near < TWO_GLYPHS_PIXELS, (
        "the rows below `int x = 1'0/*2'0 opened` are not drawn as a "
        "comment: %d pixels differ from the reference, %d from code"
        % (near, far))
