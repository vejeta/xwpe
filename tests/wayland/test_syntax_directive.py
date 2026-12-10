"""Preprocessor directives as the native Wayland editor draws them.

Twin of tests/x11/test_syntax_directive.py (see there for the method: the case
(A), a reference that must look the same up to a few glyphs (B), and a text
that must look different by a page of colour (C)).

* R9: `#define X "a /* b"` is a directive to its end; the rows below are code.
* R11: a comment opened in a directive and closed on the next row leaves that
  row a directive again, and a backslash carries the directive to the long
  row after it.
"""
from syntax_band import (
    ONE_GLYPH_PIXELS, PAGE_OF_TEXT_PIXELS, band_of, colour_changed,
)

FEW_GLYPHS_PIXELS = 12 * ONE_GLYPH_PIXELS   # the glyphs a reference differs by
LONG_ROW = "WWWW MMMM WWWW MMMM WWWW MMMM WWWW MMMM WWWW MMMM WWWW MMMM WWWW"


# @scenario SC-synrow-R9x
def test_string_in_a_directive_hides_the_comment_opener(
        xserver, gui_owner, request, tmp_path):
    case = band_of(gui_owner, xserver, request, tmp_path, "case",
                   '#define X "a /* b"\nint y;')
    code = band_of(gui_owner, xserver, request, tmp_path, "code",
                   '#define X "a /+ b"\nint y;')
    comment = band_of(gui_owner, xserver, request, tmp_path, "comment",
                      '#define X "a" /* b\nint y;')
    near = colour_changed(case, code)
    far = colour_changed(case, comment)
    apart = colour_changed(code, comment)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the open comment is drawn like code (%d changed pixels): the "
        "reference cannot tell a comment from code" % apart)
    assert near < FEW_GLYPHS_PIXELS, (
        "the rows below `#define X \"a /* b\"` are not drawn as code: %d "
        "pixels differ from the reference, %d from a comment" % (near, far))


# @scenario SC-synrow-R11x
def test_comment_in_a_directive_hands_the_directive_on(
        xserver, gui_owner, request, tmp_path):
    case = band_of(gui_owner, xserver, request, tmp_path, "case",
                   "#define X /* a\nb */ 1 \\\n" + LONG_ROW + "\nint z;")
    directive = band_of(gui_owner, xserver, request, tmp_path, "directive",
                        "#define X \\\nbb   1 \\\n" + LONG_ROW + "\nint z;")
    code = band_of(gui_owner, xserver, request, tmp_path, "code",
                   "#define X /* a\nb */ 1\n" + LONG_ROW + "\nint z;")
    near = colour_changed(case, directive)
    far = colour_changed(case, code)
    apart = colour_changed(directive, code)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the directive's long row is drawn like code (%d changed pixels): "
        "the reference cannot tell a directive from code" % apart)
    assert near < FEW_GLYPHS_PIXELS, (
        "the row after a comment closed in a directive is not a directive: "
        "%d pixels differ from the reference, %d from code" % (near, far))
