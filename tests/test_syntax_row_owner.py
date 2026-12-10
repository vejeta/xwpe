"""The colours of a source window, read by cell, against the one row owner.

The painter and the scan that hands a row's state to the row below are the
same walk (we_synrow.c).  These rows read what the terminal paints:

* R1-R6: a comment opened after a character constant or a `/` in a constant
  paints every row below as a comment.  They are guards for the painter
  moving onto the walk: the constant, the escaped constant and the slash must
  keep the comment's opener visible, so the rows below are painted from the
  state the first row really leaves.
* R21(b): after an edit (open a comment, close it, split a string) the
  colours of every cell equal the colours of a fresh open of the saved file,
  so the incremental recompute and the whole-text one agree.
* R20: opening an IDL and a SuperMongo file, and a C file with a comment
  open to the end, is clean under AddressSanitizer: under the ordinary build
  no report exists, under ``wpe-asan`` (WPE_BIN=.../wpe-asan) a bad read
  fails the row.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_syntax_row_owner.py
"""
import glob
import os

from wpe_driver import WpeSession, wait_screen

ASAN_PREFIX = "asan"
KEY_DOWN = "\033[B"
KEY_RIGHT = "\033[C"
KEY_DELETE = "\033[3~"
KEY_HOME = "\033[H"
ENTER = "\r"

# The rows of the comment cases: a first row that opens a comment after
# something that looks like a quote or a comment opener, then two rows below.
BELOW_ROWS = "below words here\nmore words\n"
PLAIN_ROW = "plain = 1;\n"
CASE_R1 = "char q = '\"'; /* opened"
CASE_R2 = "char q = '\"'; char *s = \"a\"; /* opened"
CASE_R3 = "char a = '\\''; /* opened"
CASE_R4 = "char b = '\\\\'; /* opened"
CASE_R5 = "int c = '/' * 2; /* opened"
CASE_R6 = "#error don't /* opened"

# A C file of rows that the edit rows change.
EDIT_SEED = ("int a = 1;\n"
             "char *s = \"text\";\n"
             "int b = 2;\n"
             "/* c1 */\n"
             "int c = 3;\n"
             "const char *t = \"x\";\n"
             "int d = 4;\n")
SPLIT_COLUMN = 13        # inside "text": after `char *s = "te`


def _asan_env(workdir):
    """ASan options that put a report in the row's own folder."""
    opts = "detect_leaks=0:abort_on_error=1:log_path=%s" % os.path.join(
        workdir, ASAN_PREFIX)
    return {"ASAN_OPTIONS": opts}


def _asan_report(workdir):
    """Text of the sanitizer report the editor wrote, or None."""
    found = glob.glob(os.path.join(workdir, ASAN_PREFIX + ".*"))
    if not found:
        return None
    with open(found[0]) as fh:
        return fh.read()


def _find(w, word):
    """(row, column) of the first WORD on screen."""
    for y, text in enumerate(w.display(drain=0)):
        x = text.find(word)
        if x >= 0:
            return y, x
    raise AssertionError("%r not on screen:\n%s" % (word, "\n".join(w.display())))


def _fg(w, word):
    """Foreground colour of the first cell of WORD."""
    y, x = _find(w, word)
    return w.screen.buffer[y][x].fg


def _open(tmp_path, name, seed):
    """A session on SEED saved as NAME, the sanitizer report in the row's folder."""
    return WpeSession(str(tmp_path), seed, filename=name, wait=2.0,
                      env_extra=_asan_env(str(tmp_path)))


def _comment_below(tmp_path, first_row):
    """The first row opens a comment; the rows below are painted as comment,
    the plain row above is not."""
    seed = PLAIN_ROW + first_row + "\n" + BELOW_ROWS
    with _open(tmp_path, "t.c", seed) as w:
        assert wait_screen(w, "more words"), "the file did not open"
        note = _fg(w, "opened")
        assert _fg(w, "plain") != note, "plain code painted as comment"
        assert _fg(w, "below") == note, "row below not painted as comment"
        assert _fg(w, "more words") == note, "second row below not a comment"
        assert _asan_report(str(tmp_path)) is None


# @scenario SC-synrow-R1
def test_comment_after_quote_in_char_constant(tmp_path):
    _comment_below(tmp_path, CASE_R1)


# @scenario SC-synrow-R2
def test_comment_after_char_and_string_constants(tmp_path):
    _comment_below(tmp_path, CASE_R2)


# @scenario SC-synrow-R3
def test_comment_after_escaped_quote_constant(tmp_path):
    _comment_below(tmp_path, CASE_R3)


# @scenario SC-synrow-R4
def test_comment_after_escaped_backslash_constant(tmp_path):
    _comment_below(tmp_path, CASE_R4)


# @scenario SC-synrow-R5
def test_comment_after_slash_in_char_constant(tmp_path):
    _comment_below(tmp_path, CASE_R5)


# @scenario SC-synrow-R6
def test_comment_after_apostrophe_in_directive(tmp_path):
    _comment_below(tmp_path, CASE_R6)


KEY_END = "\033[F"
VIEW_SHIFT_PAD = " " * 90          # puts a word right of the first view


# @scenario SC-synrow-R2
def test_scrolled_row_keeps_the_colours_of_the_bytes_left_of_the_view(tmp_path):
    """A comment that starts left of the view and ends inside it: the cells of
    the comment are comment, the code after it is code.  The painter steps
    every byte, the ones it does not draw too."""
    seed = ("start;" + VIEW_SHIFT_PAD + "plain;\n"
            "/* " + "c" * 80 + " */ int tail;\n"
            + VIEW_SHIFT_PAD + "/* note */\n")
    with _open(tmp_path, "t.c", seed) as w:
        assert wait_screen(w, "start"), "the file did not open"
        w.key(KEY_DOWN)
        w.key(KEY_END)
        assert wait_screen(w, "tail"), "the row did not scroll into view"
        code = _fg(w, "plain")
        note = _fg(w, "note")
        assert note != code, "comment and code are painted alike"
        assert _fg(w, "cccc") == note, "the comment left of the view lost its colour"
        assert _fg(w, "tail") == code, "code after the comment is still painted as comment"
        assert _asan_report(str(tmp_path)) is None


def _text_cells(w):
    """(character, foreground, background) of every cell of the source
    window's text area, row by row."""
    cells = []
    for y in w.source_rows(drain=0.5):
        row = w.screen.buffer[y]
        cells.append([(row[x].data, row[x].fg, row[x].bg)
                      for x in range(1, w.screen.columns - 1)])
    return cells


def _first_difference(edited, fresh):
    """A short description of the first cell that differs, or None."""
    if len(edited) != len(fresh):
        return "the windows show %d and %d rows" % (len(edited), len(fresh))
    for y, (a, b) in enumerate(zip(edited, fresh)):
        for x, (ca, cb) in enumerate(zip(a, b)):
            if ca != cb:
                return "row %d column %d: edited %r, fresh open %r" % (y, x, ca, cb)
    return None


def _fresh_cells(tmp_path, name, text, filename="t.c", last_word="int d"):
    """The cells of the saved text opened as a new file."""
    with WpeSession(str(tmp_path / ("fresh_" + name)), text, filename=filename,
                    wait=2.0) as w:
        assert wait_screen(w, last_word), "the saved file did not open"
        return _text_cells(w)


def _same_as_fresh_open(tmp_path, w, name, filename="t.c", last_word="int d"):
    """Save the edited file and compare every cell of its window with a fresh
    open of what was saved."""
    saved = w.saved_text()
    edited = _text_cells(w)
    fresh = _fresh_cells(tmp_path, name, saved, filename, last_word)
    why = _first_difference(edited, fresh)
    assert why is None, "after %s the colours are not those of a fresh open: %s" % (
        name, why)


# @scenario SC-synrow-R21b
def test_edited_rows_have_the_colours_of_a_fresh_open(tmp_path):
    """Insert a comment opener, delete it, split a string with Enter: after
    each the whole window is painted as a fresh open of the saved file."""
    (tmp_path / "fresh_open").mkdir()
    (tmp_path / "fresh_close").mkdir()
    (tmp_path / "fresh_split").mkdir()
    with _open(tmp_path, "t.c", EDIT_SEED) as w:
        assert wait_screen(w, "int d"), "the file did not open"
        w.key(KEY_DOWN)
        w.key("/", "*")
        _same_as_fresh_open(tmp_path, w, "open")
        w.key(KEY_HOME, KEY_DELETE, KEY_DELETE)
        _same_as_fresh_open(tmp_path, w, "close")
        w.key(KEY_HOME)
        w.key(*([KEY_RIGHT] * SPLIT_COLUMN))
        w.key(ENTER)
        _same_as_fresh_open(tmp_path, w, "split")


LONG_TEXT_ROWS = 80      # more rows than a window shows, so a comment runs off it
EDIT_ROW = 2             # the row the opener goes into
FIRST_WORD = "v0"        # on the first row of the long text


def _long_text():
    """Rows of code, then a row with a stray closer: a comment opened on
    EDIT_ROW runs to it, far below the last row the window shows."""
    rows = ["let v%d = %d;" % (n, n) for n in range(LONG_TEXT_ROWS)]
    rows[LONG_TEXT_ROWS - 10] = "end */ let tail = 1;"
    return "\n".join(rows) + "\n"


def _long_comment_edits(tmp_path, filename):
    """Open a comment on a row near the top and take it away again: after
    each the rows down the window, far below the edit and far above where
    the comment closes, are painted as a fresh open of the saved file."""
    for name in ("open", "gone"):
        (tmp_path / ("fresh_" + name)).mkdir()
    with _open(tmp_path, filename, _long_text()) as w:
        assert wait_screen(w, FIRST_WORD), "the file did not open"
        w.key(*([KEY_DOWN] * EDIT_ROW))
        w.key(KEY_HOME)
        w.key("/", "*")
        _same_as_fresh_open(tmp_path, w, "open", filename, FIRST_WORD)
        w.key(KEY_HOME, KEY_DELETE, KEY_DELETE)
        _same_as_fresh_open(tmp_path, w, "gone", filename, FIRST_WORD)


# @scenario SC-synrow-R21b
def test_comment_running_far_below_an_edit_is_painted_like_a_fresh_open_c(tmp_path):
    _long_comment_edits(tmp_path, "t.c")


# @scenario SC-synrow-R21b
def test_comment_running_far_below_an_edit_is_painted_like_a_fresh_open_rust(tmp_path):
    _long_comment_edits(tmp_path, "t.rs")


SLACK_ROWS = 2           # the row a read adds and drops again


# @scenario SC-synrow-Q4
def test_open_works_out_the_colours_of_the_text_once(tmp_path):
    """Opening a file walks each row for its colour state once, not once as
    the rows arrive and once more when the window is complete."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), _long_text(), filename="t.c", wait=2.0,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        assert wait_screen(w, FIRST_WORD), "the file did not open"
        walks = [line for line in trace.read_text().splitlines()
                 if line.startswith("syntax walk")]
    walked = sum(int(line.split("rows=")[1]) for line in walks)
    assert walked <= LONG_TEXT_ROWS + SLACK_ROWS, (
        "opening %d rows walked %d rows in %d passes: %s"
        % (LONG_TEXT_ROWS, walked, len(walks), walks))


def _open_clean(tmp_path, name, seed, last_word):
    """The file opens, the editor is alive and the sanitizer wrote nothing."""
    with _open(tmp_path, name, seed) as w:
        assert wait_screen(w, last_word), "%s did not open" % name
        assert w.alive(), "wpe died opening %s" % name
        report = _asan_report(str(tmp_path))
        assert report is None, "%s opened under ASan:\n%s" % (name, report[:1500])


# @scenario SC-synrow-R20
def test_idl_and_supermongo_files_open_clean(tmp_path):
    (tmp_path / "pro").mkdir()
    (tmp_path / "sm").mkdir()
    _open_clean(tmp_path / "pro", "t.pro", "a(X) :- b(X). ; comment\n", "comment")
    _open_clean(tmp_path / "sm", "t.sm", "x = 1 # comment\n", "comment")


# @scenario SC-synrow-R20
def test_c_file_with_a_comment_open_to_the_end_opens_clean(tmp_path):
    seed = "int a;\n/* never closed\n  still here\n"
    _open_clean(tmp_path, "t.c", seed, "still here")


KEY_CTRL_Y = "\x19"
KEY_CTRL_W = "\x17"
OPEN_THEN_CODE = "/* a\n bee */ int x;\nint d = 4;\n"


# @scenario SC-synrow-R21b
def test_row_delete_paints_the_row_that_moves_up_like_a_fresh_open(tmp_path):
    """Ctrl-Y on the first row of `/* a` / ` bee */ int x;`: the row that
    moves up no longer follows an open comment, so it is painted as code,
    as the saved file is painted when it is opened."""
    (tmp_path / "fresh_delete").mkdir()
    with _open(tmp_path, "t.c", OPEN_THEN_CODE) as w:
        assert wait_screen(w, "int d"), "the file did not open"
        w.key(KEY_CTRL_Y)
        _same_as_fresh_open(tmp_path, w, "delete")


# @scenario SC-synrow-R21b
def test_recovered_window_is_painted_like_a_fresh_open(tmp_path):
    """`wpe -r` brings back t.c from its .ESV.  The colours of its rows are
    worked out for the recovered text, so a comment opened on one row is
    still a comment on the next."""
    (tmp_path / "t.c").write_text("int x;\n")
    (tmp_path / "t.c.ESV").write_text(OPEN_THEN_CODE)
    with WpeSession(str(tmp_path), "other\n", filename="other.txt",
                    args=("-r",), wait=2.0) as w:
        w.key(KEY_CTRL_W, delay=0.8)
        assert wait_screen(w, "int d"), "t.c was not recovered"
        note = _fg(w, "/* a")
        assert _fg(w, "bee") == note, \
            "the row after the opener of the recovered text is not a comment"
        assert _fg(w, "x;") != note, "the comment ran past its closer"
        assert _fg(w, "int d") == _fg(w, "int x;")
