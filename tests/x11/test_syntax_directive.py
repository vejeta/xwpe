"""Preprocessor directives as the X11 editor draws them.

The pyte sibling (tests/test_syntax_directive.py) reads the colour of each
cell the terminal paints.  This one proves the colour reaches the screen of
the graphical backend.  Method as tests/x11/test_syntax_row_owner.py: the case
(A), a reference that must look the same up to a few glyphs (B), and a text
that must look different by a page of colour (C).

* R9: `#define X "a /* b"` is a directive to its end; the rows below are code.
  B has no comment marker in the string (`/+`), C opens a real comment.
* R11: a comment opened in a directive and closed on the next row leaves that
  row a directive again, and a backslash carries the directive to the long
  row after it.  B continues the directive by backslashes only; C has no
  backslash, so the long row is code.
"""
from test_syntax_row_owner import (
    ONE_GLYPH_PIXELS, PAGE_OF_TEXT_PIXELS, _band_of, _colour_changed,
)

FEW_GLYPHS_PIXELS = 12 * ONE_GLYPH_PIXELS   # the glyphs a reference differs by
LONG_ROW = "WWWW MMMM WWWW MMMM WWWW MMMM WWWW MMMM WWWW MMMM WWWW MMMM WWWW"


# @scenario SC-synrow-R9x
def test_string_in_a_directive_hides_the_comment_opener(
        xserver, gui_owner, request, tmp_path):
    case = _band_of(gui_owner, request, tmp_path, "case",
                    '#define X "a /* b"\nint y;')
    code = _band_of(gui_owner, request, tmp_path, "code",
                    '#define X "a /+ b"\nint y;')
    comment = _band_of(gui_owner, request, tmp_path, "comment",
                       '#define X "a" /* b\nint y;')
    near = _colour_changed(case, code)
    far = _colour_changed(case, comment)
    apart = _colour_changed(code, comment)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the open comment is drawn like code (%d changed pixels): the "
        "reference cannot tell a comment from code" % apart)
    assert near < FEW_GLYPHS_PIXELS, (
        "the rows below `#define X \"a /* b\"` are not drawn as code: %d "
        "pixels differ from the reference, %d from a comment" % (near, far))


# @scenario SC-synrow-R11x
def test_comment_in_a_directive_hands_the_directive_on(
        xserver, gui_owner, request, tmp_path):
    case = _band_of(gui_owner, request, tmp_path, "case",
                    "#define X /* a\nb */ 1 \\\n" + LONG_ROW + "\nint z;")
    directive = _band_of(gui_owner, request, tmp_path, "directive",
                         "#define X \\\nbb   1 \\\n" + LONG_ROW + "\nint z;")
    code = _band_of(gui_owner, request, tmp_path, "code",
                    "#define X /* a\nb */ 1\n" + LONG_ROW + "\nint z;")
    near = _colour_changed(case, directive)
    far = _colour_changed(case, code)
    apart = _colour_changed(directive, code)
    assert apart > PAGE_OF_TEXT_PIXELS, (
        "the directive's long row is drawn like code (%d changed pixels): "
        "the reference cannot tell a directive from code" % apart)
    assert near < FEW_GLYPHS_PIXELS, (
        "the row after a comment closed in a directive is not a directive: "
        "%d pixels differ from the reference, %d from code" % (near, far))
