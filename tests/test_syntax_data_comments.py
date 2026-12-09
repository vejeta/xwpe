"""Comment and string data of the shipped syntax_def, read by cell colour.

IDL (.pro) and SuperMongo (.sm) mean "comment to end of line" by their `;`
and `#`.  The data used to declare that marker as an opening comment with no
closing marker, which made opening either file read one byte before a
buffer (a heap-buffer-overflow under AddressSanitizer) and let a comment
run on into the next row.  Free-form Fortran and COBOL carry nothing from a
row to the next by a column rule.

Each row opens a small file, reads the colours the terminal paints and also
asks AddressSanitizer for its report: under the ordinary build the report is
never written, under ``wpe-asan`` (WPE_BIN=.../wpe-asan) a bad read fails the
row.  Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_syntax_data_comments.py
"""
import glob
import os

from wpe_driver import WpeSession, wait_screen

ASAN_PREFIX = "asan"


def _asan_env(workdir):
    """ASan options that put a report in the row's own folder, where the
    row can read it even though the editor owns the terminal."""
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
    """A session on SEED saved as NAME, with the sanitizer report going to
    the row's folder."""
    return WpeSession(str(tmp_path), seed, filename=name, wait=2.0,
                      env_extra=_asan_env(str(tmp_path)))


def _check_clean(tmp_path, w, name, last_word):
    """The file is open (its LAST_WORD is painted), the editor is alive and
    the sanitizer wrote nothing."""
    assert wait_screen(w, last_word), "%s did not open" % name
    assert w.alive(), "wpe died opening %s" % name
    report = _asan_report(str(tmp_path))
    assert report is None, "%s opened under ASan:\n%s" % (name, report[:1500])


def _line_comment_row(tmp_path, name, seed, row2_word):
    """A comment to the end of its row, the next row plain code."""
    with _open(tmp_path, name, seed) as w:
        _check_clean(tmp_path, w, name, row2_word)
        code = _fg(w, "alpha")
        note = _fg(w, "note")
        tail = _fg(w, "tail")
        assert note != code, "comment cells painted as code in %s" % name
        assert tail == note, "comment ended before the row end in %s" % name
        nxt = _fg(w, row2_word)
        assert nxt == code, "next row of %s still painted as comment" % name


def test_idl_semicolon_comment_ends_at_row_end(tmp_path):
    seed = "alpha = 1 ; note tail\nbeta = 2\n"
    _line_comment_row(tmp_path, "t.pro", seed, "beta")


def test_idl_prolog_like_row_opens_clean(tmp_path):
    """The shape that crashed a checking build: code, then a `;` comment."""
    with _open(tmp_path, "t.pro", "a(X) :- b(X). ; comment\n") as w:
        _check_clean(tmp_path, w, "t.pro", "comment")


def test_supermongo_hash_comment_ends_at_row_end(tmp_path):
    seed = "alpha = 1 # note tail\nbeta = 2\n"
    _line_comment_row(tmp_path, "t.sm", seed, "beta")


def test_supermongo_row_opens_clean(tmp_path):
    with _open(tmp_path, "t.sm", "x = 1 # comment\n") as w:
        _check_clean(tmp_path, w, "t.sm", "comment")


def test_fortran90_open_quote_is_not_carried_to_column_zero(tmp_path):
    """Free-form Fortran continues with a trailing `&`, not by column 0."""
    seed = "  alpha = 1\n  s = 'abc\nbeta = 2\n"
    with _open(tmp_path, "t.f90", seed) as w:
        _check_clean(tmp_path, w, "t.f90", "beta")
        assert _fg(w, "beta") == _fg(w, "alpha"), "string carried into the next row"


def test_fortran90_bang_comment_ends_at_row_end(tmp_path):
    seed = "alpha = 1 ! note tail\nbeta = 2\n"
    _line_comment_row(tmp_path, "t.f90", seed, "beta")


def test_cobol_open_literal_is_not_carried_to_the_next_row(tmp_path):
    """Nothing is carried from a COBOL row to the next: a sequence number
    in column 0 must not start the row inside a literal."""
    seed = ("000100 DISPLAY \"abc\n"
            "000200 MOVE 1 TO xx.\n"
            "000300 STOP RUN.\n")
    with _open(tmp_path, "t.cob", seed) as w:
        _check_clean(tmp_path, w, "t.cob", "STOP")
        move = _fg(w, "MOVE")
        stop = _fg(w, "STOP")
        assert move == stop, "literal carried into the next row"
        assert move != _fg(w, "abc"), "open literal not painted as a literal"
