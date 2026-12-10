"""What opens a string, and what a row hands to the next one, by cell colour.

* R13: a quote taken by a quoting character opens no string (shell `echo \\"hi`,
  TeX `\\"a`), so the comment after it is a comment.
* R14, R15: a `/*` inside a PHP or SQL string literal opens no comment.
* R17: Fortran, a string continued on the next card by a mark in column 6.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_syntax_quotes.py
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


def _session(tmp_path, name, rows):
    """An editor on a file of the plain row, ROWS and the rows below."""
    return WpeSession(str(tmp_path), PLAIN_ROW + rows + BELOW_ROWS,
                      filename=name, wait=2.0, cols=100)


# @scenario SC-synrow-R13
def test_shell_escaped_quote_opens_no_string(tmp_path):
    with _session(tmp_path, "t.sh", 'echo \\"hi # c\n') as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "hi") == _fg(w, "plain"), "the escaped quote opened a string"
        assert _fg(w, "# c") != _fg(w, "hi"), "the # is no comment"
        assert _fg(w, "below") == _fg(w, "plain")


# @scenario SC-synrow-R13
def test_shell_escaped_apostrophe_opens_no_constant(tmp_path):
    """`don\\'t # c`: the apostrophe is the shell's own character, so the
    comment starts at the hash and the row below is code."""
    with _session(tmp_path, "t.sh", "echo don\\'t # c\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "t #", 0) == _fg(w, "plain"), "the apostrophe opened a constant"
        assert _fg(w, "# c") != _fg(w, "plain"), "the # is no comment"
        assert _fg(w, "below") == _fg(w, "plain")


# @scenario SC-synrow-R13
def test_tex_escaped_quote_opens_no_string(tmp_path):
    with _session(tmp_path, "t.tex", '\\"a % c\n% known\n') as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "% c") == _fg(w, "% known"), "the % is no comment"


# @scenario SC-synrow-R14
def test_php_string_hides_a_comment_opener(tmp_path):
    with _session(tmp_path, "t.php", "$s = 'a /* b';\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "below") == _fg(w, "plain"), "the /* in the string opened a comment"


# @scenario SC-synrow-R15
def test_sql_string_hides_a_comment_opener(tmp_path):
    with _session(tmp_path, "t.sql", "select '/*' from t;\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        assert _fg(w, "below") == _fg(w, "plain"), "the /* in the string opened a comment"


# @scenario SC-synrow-R17
def test_fortran_string_continues_on_the_next_card(tmp_path):
    with _session(tmp_path, "t.f", "100   X = 'abc\n     &def'\n") as w:
        assert wait_screen(w, "more words"), "the file did not open"
        string = _fg(w, "abc")
        assert string != _fg(w, "plain")
        assert _fg(w, "def") == string, "the second card does not start in the string"
