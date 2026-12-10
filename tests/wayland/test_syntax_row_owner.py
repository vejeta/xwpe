"""The rows below a comment opened after a character constant, as the native
Wayland editor draws them.

Twin of tests/x11/test_syntax_row_owner.py (see there for the method: the case,
a reference that differs by one glyph, a text that closes the comment).  The
pictures are the frames the Wayland backend dumps, so this proves the colour
reaches the surface of that backend too.
"""
from syntax_band import (
    ONE_GLYPH_PIXELS, PAGE_OF_TEXT_PIXELS, band_of, colour_changed,
)


# @scenario SC-synrow-R1x
def test_rows_below_a_comment_after_a_quote_constant_are_comment(
        xserver, gui_owner, request, tmp_path):
    case = band_of(gui_owner, xserver, request, tmp_path, "case",
                   "char q = '\"'; /* opened")
    comment = band_of(gui_owner, xserver, request, tmp_path, "comment",
                      "char q = '1'; /* opened")
    code = band_of(gui_owner, xserver, request, tmp_path, "code",
                   "char q = '\"'; /* opened */")
    near = colour_changed(case, comment)
    far = colour_changed(case, code)
    apart = colour_changed(comment, code)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the closed comment is drawn like the open one (%d changed pixels): "
        "the reference cannot tell a comment from code" % apart)
    assert near < ONE_GLYPH_PIXELS, (
        "the rows below `char q = '\"'; /* opened` are not drawn as a "
        "comment: %d pixels differ from the reference, %d from code"
        % (near, far))
