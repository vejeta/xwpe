"""The rows below a comment opened after a C++ digit separator, as the native
Wayland editor draws them.

Twin of tests/x11/test_syntax_apostrophe.py (see there for the method).  A walk
that took the separator of `1'0/*2'0` for the start of a character constant
would hide the comment opener and draw the rows below as code.
"""
from syntax_band import (
    ONE_GLYPH_PIXELS, PAGE_OF_TEXT_PIXELS, band_of, colour_changed,
)

TWO_GLYPHS_PIXELS = 2 * ONE_GLYPH_PIXELS   # the two apostrophes of the case


# @scenario SC-synrow-R7x
def test_rows_below_a_comment_after_a_digit_separator_are_comment(
        xserver, gui_owner, request, tmp_path):
    case = band_of(gui_owner, xserver, request, tmp_path, "case",
                   "int x = 1'0/*2'0 opened")
    comment = band_of(gui_owner, xserver, request, tmp_path, "comment",
                      "int x = 1_0/*2_0 opened")
    code = band_of(gui_owner, xserver, request, tmp_path, "code",
                   "int x = 1'0/*2'0 opened */")
    near = colour_changed(case, comment)
    far = colour_changed(case, code)
    apart = colour_changed(comment, code)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the closed comment is drawn like the open one (%d changed pixels): "
        "the reference cannot tell a comment from code" % apart)
    assert near < TWO_GLYPHS_PIXELS, (
        "the rows below `int x = 1'0/*2'0 opened` are not drawn as a "
        "comment: %d pixels differ from the reference, %d from code"
        % (near, far))
