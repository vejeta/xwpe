"""Preprocessor directives in a source window, read by cell colour.

A directive knows strings and character constants as the compiler reads them,
hands its state on to the next row (a comment or string opened in it, and a
trailing backslash), and opens only as the first thing on a row.

* R9: `#define X "a /* b"` is a directive to its end; the `/*` inside the
  string opens no comment, so the row below is code.
* R10: `#define Q '"' /* opened` has a constant that hides its quote; the
  comment after it opens and the rows below are comment.
* R11: a comment opened in a directive and closed on the next row leaves that
  row a directive again; a trailing backslash goes on to the next one.
* R12: a `#` in the middle of a row (Scala `A#B`) paints no directive.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_syntax_directive.py
"""
from wpe_driver import WpeSession, wait_screen

PLAIN_ROW = "plain = 1;\n"
BELOW_ROWS = "below words here\nmore words\n"


def _find(w, word):
    """(row, column) of the first WORD on screen."""
    for y, text in enumerate(w.display(drain=0)):
        x = text.find(word)
        if x >= 0:
            return y, x
    raise AssertionError("%r not on screen:\n%s" % (word, "\n".join(w.display())))


def _fg(w, word, offset=0):
    """Foreground colour of the cell OFFSET after the first cell of WORD."""
    y, x = _find(w, word)
    return w.screen.buffer[y][x + offset].fg


def _colours(w, word):
    """The set of foreground colours of the cells of WORD."""
    return {_fg(w, word, i) for i in range(len(word))}


def _session(tmp_path, name, rows):
    """An editor on a file of the plain row, ROWS and the rows below."""
    return WpeSession(str(tmp_path), PLAIN_ROW + rows + BELOW_ROWS,
                      filename=name, wait=2.0, cols=100)


# @scenario SC-synrow-R9
def test_string_in_a_directive_hides_the_comment_opener(tmp_path):
    with _session(tmp_path, "t.c", '#define X "a /* b"\nint y;\n') as w:
        assert wait_screen(w, "more words"), "the file did not open"
        directive = _fg(w, "#define")
        assert directive != _fg(w, "plain"), "the directive is plain text"
        assert _colours(w, '"a /* b"') == {directive}, \
            "the string of the directive is not painted as the directive"
        assert _fg(w, "int y") != directive, "the row below is a directive"
        assert _fg(w, "below") == _fg(w, "plain"), \
            "the /* in the string opened a comment"


# @scenario SC-synrow-R10
def test_quote_constant_in_a_directive_keeps_the_comment_after_it(tmp_path):
    with _session(tmp_path, "t.c", "#define Q '\"' /* opened\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        note = _fg(w, "opened")
        assert note != _fg(w, "#define"), "the comment is painted as directive"
        assert _fg(w, "below") == note, "row below not painted as comment"
        assert _fg(w, "more words") == note


# @scenario SC-synrow-R11
def test_comment_in_a_directive_closes_into_the_directive(tmp_path):
    rows = "#define X /* a\nb */ 1 \\\n+ 2\nint z;\n"
    with _session(tmp_path, "t.c", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        directive = _fg(w, "#define")
        note = _fg(w, "/* a")
        assert note != directive
        assert _fg(w, "b */") == note, "the second row does not start in the comment"
        assert _fg(w, "1 \\") == directive, \
            "after the comment closes the row is not a directive again"
        assert _fg(w, "+ 2") == directive, \
            "the backslash did not carry the directive to the next row"
        assert _fg(w, "int z") != directive, "the row after it is a directive"
        assert _fg(w, "below") == _fg(w, "plain")


# @scenario SC-synrow-R12
def test_hash_in_a_scala_name_is_no_directive(tmp_path):
    with _session(tmp_path, "t.scala", "val x: A#B = 1 // c\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "A#B") == _fg(w, "A#B", 1) == _fg(w, "A#B", 2), \
            "the # painted the rest of the row differently"
        assert _fg(w, "// c") != _fg(w, "A#B"), "the comment is not a comment"


# @scenario SC-synrow-R12
def test_directive_after_a_comment_on_the_same_row_is_a_directive(tmp_path):
    """The compiler drops a comment before it looks for a directive, so
    `/* c */ #define X 42` defines X and the rows after it are code."""
    rows = "/* c */ #define X 42\nint after;\n"
    with _session(tmp_path, "t.c", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        note = _fg(w, "/* c */")
        directive = _fg(w, "#define")
        assert directive not in (note, _fg(w, "plain")), \
            "the # after the comment painted no directive"
        assert _colours(w, "#define X 42") == {directive}, \
            "the directive is not painted to the end of its row"
        assert _fg(w, "int after") != directive, "the row after is a directive"
        assert _fg(w, "below") == _fg(w, "plain")


# @scenario SC-synrow-R12
def test_directive_on_the_row_a_comment_closes_is_a_directive(tmp_path):
    rows = "/* open\n   b */ #define Y 7\nint after;\n"
    with _session(tmp_path, "t.c", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        directive = _fg(w, "#define")
        assert directive != _fg(w, "b */"), "the row painted no directive"
        assert _colours(w, "#define Y 7") == {directive}
        assert _fg(w, "int after") != directive, "the row after is a directive"
        assert _fg(w, "below") == _fg(w, "plain")


# @scenario SC-synrow-F1
def test_hash_after_a_comment_opened_after_code_is_no_directive(tmp_path):
    """gcc reads a # after a block comment as a directive only when no token
    came before it on the row the comment opened on: after `int c0; /* open`
    the row `*/ #define C1 1` is code."""
    rows = "int c0; /* open\n*/ #define C1 1\nint after;\n"
    with _session(tmp_path, "t.c", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "#define") == _fg(w, "plain"), \
            "the # after a comment opened after code painted a directive"
        assert _fg(w, "/* open") != _fg(w, "plain")


# @scenario SC-synrow-F1
def test_the_after_code_mark_rides_across_several_comment_rows(tmp_path):
    rows = "int p0; /* open\n */ /* still\n */ #define P1 1\nint after;\n"
    with _session(tmp_path, "t.c", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "#define") == _fg(w, "plain"), \
            "the mark of the opening row was lost on the way"


# @scenario SC-synrow-F8
def test_backslash_splices_a_cpp_line_comment_onto_the_next_row(tmp_path):
    """The compiler joins `// c \\` and the row below before it reads
    comments, so the #define is part of the comment and defines nothing."""
    rows = "// c \\\n#define G2 1\nint after;\n"
    with _session(tmp_path, "t.cpp", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        note = _fg(w, "// c")
        assert note != _fg(w, "plain")
        assert _colours(w, "#define G2 1") == {note}, \
            "the row spliced onto the comment is not painted as comment"
        assert _fg(w, "after") != note, "the comment ran past the splice"


# @scenario SC-synrow-F8
def test_backslash_ends_a_java_line_comment_with_the_row(tmp_path):
    rows = "// c \\\nint jx;\n"
    with _session(tmp_path, "t.java", rows) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "jx") != _fg(w, "// c"), \
            "a language that does not splice carried the comment on"


# @scenario SC-synrow-R12
def test_hash_after_code_and_a_comment_is_no_directive(tmp_path):
    with _session(tmp_path, "t.c", "a = 1; /* c */ # x /* opened\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "# x") == _fg(w, "plain"), "the # painted a directive"
        assert _fg(w, "below") == _fg(w, "opened"), \
            "the comment after the # did not open"


# @scenario SC-synrow-R12
def test_hash_in_the_middle_of_a_c_row_is_no_directive(tmp_path):
    with _session(tmp_path, "t.c", "int a = 1; # b /* opened\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        note = _fg(w, "opened")
        assert _fg(w, "# b") == _fg(w, "plain"), "the # painted a directive"
        assert _fg(w, "below") == note, "the comment after the # did not open"
