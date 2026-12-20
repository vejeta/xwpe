"""A word of a syntax_def longer than the editor can hold is refused, in a box.

The editor read every word of the user's ~/.xwpe/syntax_def (extensions,
keywords, operators) with a scan that put no limit on the word into a
4096-byte buffer, so a word of 5000 bytes wrote past it.  The file is the
user's own, but it is also what a copied dotfiles folder or a shared home
brings in, and the editor must not die at start on it.

Each row starts the editor with such a file and asserts that it is alive, that
no sanitizer report is on the screen, and that the box names the problem.
The row is red on a plain build only when the damage is loud; under the
sanitizer build (WPE_BIN=$PWD/wpe-asan, ASAN_OPTIONS=detect_leaks=0:
abort_on_error=1) it is red on the unfixed tree for the stack overflow.

A word of 4000 bytes, which fits, is the control: it is read, so no box.
"""
import os
import re

import pytest

import wpe_driver as drv
from wpe_driver import WpeSession, cols_for

SANITIZER = "AddressSanitizer"
TOO_LONG_WORD = 5000       # past the 4096 bytes of the editor's word buffer
FITTING_WORD = 4000        # inside it
WORD_BOX = "word of the personal syntax_def is too long"
READ_BOX = "Error reading syntax_def"
ENTER = "\r"
COLS = 100
WIDE_COLS = 200            # the least width of the row that names a path whole
# The box shows its sentence then the path, and keeps WPE_SYNTAX_BOX_MARGIN
# columns for its frame (WeSyntax.c): the screen holds both and the path.
BOX_HEAD = "A word of the %s syntax_def is too long: "
BOX_SENTENCE_COLS = len(BOX_HEAD % "personal")
BOX_MARGIN_COLS = 12
BOX_TEXT_ROW = 2           # rows from the error box's top frame to its text
ASAN_ENV = {"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1"}
# A language the editor reads whole: .zz files, one keyword.  The tail is the
# six characters and three numbers every entry ends with.
GOOD_LANGUAGE = ".zz\n1 begin\n0\n~ /* */ NULL NULL \"'#\\\\  -1 -1 1000\n"
KEYWORD = "begin"
PLAIN = "x end"            # its first cell is the plain identifier x


def _raw(w):
    return bytes(w.raw).decode("utf-8", "replace")


def _screen_text(w):
    return "\n".join(w.display())


def _start_with(tmp_path, syntax_text, name, seed="int x;\n", filename="t.c",
                cols=COLS):
    """The editor started with @syntax_text as the personal syntax_def."""
    home = tmp_path / name
    (home / ".xwpe").mkdir(parents=True)
    (home / ".xwpe" / "syntax_def").write_text(syntax_text)
    return WpeSession(str(home), seed, filename=filename, wait=2.0,
                      cols=cols, new_profile=True, env_extra=dict(ASAN_ENV))


def _fg_at(w, text):
    """The foreground pyte holds for the first cell of @text, or None."""
    for y, row in enumerate(w.screen.display):
        x = row.find(text)
        if x >= 0:
            return w.screen.buffer[y][x].fg
    return None


@pytest.mark.parametrize("where", ["first", "keyword", "operator"])
def test_a_word_longer_than_the_buffer_is_refused(tmp_path, where):
    big = "a" * TOO_LONG_WORD
    text = {
        "first": big + " 0 0 NULL NULL NULL NULL\n",
        "keyword": "1 .c 1 " + big + " 0 NULL NULL NULL\n",
        "operator": "1 .c 0 1 " + big + " NULL NULL NULL\n",
    }[where]
    with _start_with(tmp_path, text, where) as w:
        assert w.alive(), "the editor died reading a long word (%s)" % where
        assert SANITIZER not in _raw(w), \
            "sanitizer report (%s):\n%s" % (where, _raw(w)[-1500:])
        assert WORD_BOX in _screen_text(w), \
            "no box names the long word (%s):\n%s" % (where, _screen_text(w))
        w.key(ENTER, delay=0.8)
        assert w.alive(), "the editor died after the box (%s)" % where


def test_a_word_that_fits_is_read(tmp_path):
    text = "1 .c 1 " + "a" * FITTING_WORD + " 0 NULL NULL NULL\n"
    with _start_with(tmp_path, text, "fits") as w:
        assert w.alive()
        assert SANITIZER not in _raw(w)
        assert WORD_BOX not in _screen_text(w)


def _box_row(w, which="personal"):
    """The screen row that holds the too-long box's sentence of the @which
    file ("personal" or "installed"), or None."""
    for row in w.display():
        if (BOX_HEAD % which)[2:-2] in row:
            return row
    return None


def _cells(w, y):
    """The characters of screen row @y one per cell: a wide character is in
    its first cell, the cell after it holds nothing."""
    return [w.screen.buffer[y][x].data for x in range(COLS)]


def _box_sentence(row):
    """The sentence of the too-long box on its screen @row: what stands
    between the box's blanks and its right frame line."""
    found = re.search(r"(A word of the .*?)\s*x\s*$", row)
    assert found, "no sentence between the box's frame lines: %r" % row
    return found.group(1)


def _box_sentence_wanted(path, which, cols, home=None):
    """What the fit owner makes of the box's sentence on a screen of @cols
    cells: the words stay, the path gives way.  @which is "personal" or
    "installed"; @home is the editor's HOME, which the fit writes as ~."""
    head = BOX_HEAD % which
    if home is not None:
        drv.fit_set_home(os.path.realpath(str(home)))
    try:
        return drv.fit_line(cols - BOX_MARGIN_COLS,
                            [(drv.FIT_KEEP, head, 0),
                             (drv.FIT_PATH, os.path.realpath(str(path)), 0)])
    finally:
        drv.fit_set_home(None)


def _installed_lib(tmp_path, folder):
    """A library folder named @folder that holds a syntax_def with a word too
    long, outside the editor's HOME: the file the editor reads when the user
    has none of his own.  Returns the folder."""
    lib = tmp_path / folder
    lib.mkdir(parents=True)
    (lib / "syntax_def").write_text("a" * TOO_LONG_WORD + " 0 0 NULL NULL NULL NULL\n")
    return lib


def _start_installed(tmp_path, lib):
    """The editor started with no personal syntax_def and @lib as its
    library folder."""
    home = tmp_path / "home"
    home.mkdir()
    return WpeSession(str(home), "int x;\n", filename="t.c", wait=2.0, cols=COLS,
                      new_profile=True,
                      env_extra=dict(ASAN_ENV, XWPE_LIB=str(lib)))


def test_the_box_names_the_file_within_its_width(tmp_path):
    """The personal file's folder is deep enough that its path cannot fit a
    100 column box: the box writes the home folder as ~, keeps the words of
    the sentence and the file's own name, and the sentence is what the fit
    owner makes of them for the cells the screen leaves the box."""
    deep = "d" * 120
    text = "a" * TOO_LONG_WORD + " 0 0 NULL NULL NULL NULL\n"
    with _start_with(tmp_path, text, deep) as w:
        assert w.alive()
        row = _box_row(w)
        assert row is not None, "no box:\n%s" % _screen_text(w)
        path = tmp_path / deep / ".xwpe" / "syntax_def"
        want = _box_sentence_wanted(path, "personal", COLS, home=tmp_path / deep)
        assert len(str(path)) > COLS - BOX_MARGIN_COLS - BOX_SENTENCE_COLS, \
            "the premise: the whole path fits the box"
        sentence = _box_sentence(row)
        assert sentence.endswith("syntax_def"), \
            "the file's own name is not on the row: %r" % row
        assert sentence == want.text, \
            "the box says %r, the fit gives %r" % (sentence, want.text)
        # The whole box: its frame on both sides of the sentence, inside the
        # screen.  A screen row is always COLS wide, so its length says nothing.
        assert re.search(r"^\s*\S\s+A word .*\.xwpe/syntax_def\s+\S\s*$", row), \
            "the box's two edges are not both on the screen: %r" % row


def test_the_box_names_the_installed_file_within_its_width(tmp_path):
    """The installed file's folder is deep and outside the home folder: the
    folders in front are left out ("..."), the file name stays, and the
    sentence is the fit's.  Red when the path is cut to the room without the
    file's name kept first."""
    lib = _installed_lib(tmp_path, "d" * 120 + "/lib")
    with _start_installed(tmp_path, lib) as w:
        assert w.alive()
        row = _box_row(w, "installed")
        assert row is not None, "no box:\n%s" % _screen_text(w)
        want = _box_sentence_wanted(lib / "syntax_def", "installed", COLS)
        assert want.cut, "the premise: the path fits, there is nothing to cut"
        sentence = _box_sentence(row)
        assert "..." in sentence and sentence.endswith("syntax_def"), sentence
        assert sentence == want.text, \
            "the box says %r, the fit gives %r" % (sentence, want.text)


@pytest.mark.parametrize("letter,count", [("ñ", 80), ("日", 40)])
def test_the_box_names_a_utf8_path_by_cells(tmp_path, letter, count):
    """A library folder named with two-byte or wide letters: the path takes
    the cells the fit computes, so the file name is on the row.  Red when the
    row counts bytes for cells: the path is then cut short, or the letters are
    cut apart."""
    lib = _installed_lib(tmp_path, letter * count + "/lib")
    with _start_installed(tmp_path, lib) as w:
        assert w.alive()
        row = _box_row(w, "installed")
        assert row is not None, "no box:\n%s" % _screen_text(w)
        want = _box_sentence_wanted(lib / "syntax_def", "installed", COLS)
        assert want.cut, "the premise: the path fits, there is nothing to cut"
        sentence = _box_sentence(row)
        assert sentence == want.text, \
            "the box says %r, the fit gives %r" % (sentence, want.text)
        assert sentence.endswith("syntax_def"), sentence


@pytest.mark.parametrize("letter,count", [("ñ", 20), ("日", 10)])
def test_the_error_box_draws_a_utf8_path_inside_its_frame(tmp_path, letter, count):
    """The box is as wide as its sentence in cells, and the sentence, with
    its accented or wide letters, is drawn inside it: the frame's two line
    pieces are where the box's corners are, and every letter is whole.  Red
    when the box counts the sentence in bytes and draws a byte a cell."""
    lib = _installed_lib(tmp_path, letter * count)
    with _start_installed(tmp_path, lib) as w:
        assert w.alive()
        rows = w.display()
        at = next((i for i, r in enumerate(rows)
                   if (BOX_HEAD % "installed")[2:-2] in r), None)
        assert at is not None, "no box:\n%s" % _screen_text(w)
        top = _cells(w, at - BOX_TEXT_ROW)
        assert "l" in top and "k" in top, "no frame above the text:\n%s" % _screen_text(w)
        left, right = top.index("l"), len(top) - 1 - top[::-1].index("k")
        text_row = _cells(w, at)
        assert text_row[left] == "x" and text_row[right] == "x", \
            "the sentence's row does not stand between the corners (%d, %d): %r" \
            % (left, right, rows[at])
        inside = "".join(text_row[left + 1:right])
        assert letter in inside, "the letters are not drawn whole: %r" % inside
        assert "Ã" not in inside and "�" not in inside, \
            "a letter was drawn a byte at a time: %r" % inside


def test_the_box_names_a_path_that_fits_whole(tmp_path):
    text = "a" * TOO_LONG_WORD + " 0 0 NULL NULL NULL NULL\n"
    named = str(tmp_path / "h" / ".xwpe" / "syntax_def")
    cols = cols_for(named, tail=BOX_SENTENCE_COLS + BOX_MARGIN_COLS,
                    at_least=WIDE_COLS)
    with _start_with(tmp_path, text, "h", cols=cols) as w:
        row = _box_row(w)
        assert row is not None, "no box:\n%s" % _screen_text(w)
        assert named in row, \
            "the box does not name the file: %r" % row
        assert "..." not in row


def test_the_languages_read_before_a_long_word_stay(tmp_path):
    """A good language, then one with a word too long: the box is shown, and
    the first language still colours its files.  Red if the parser ever keeps
    nothing of a file it could not read to the end."""
    big = "a" * TOO_LONG_WORD
    text = (GOOD_LANGUAGE + "\n.yy\n1 " + big +
            "\n0\n~ /* */ NULL NULL NULL \"'#\\\\  -1 -1 1000\n")
    with _start_with(tmp_path, text, "stay", seed="begin x end\n",
                     filename="t.zz") as w:
        assert w.alive()
        assert WORD_BOX in _screen_text(w), \
            "no box for the second language:\n%s" % _screen_text(w)
        w.key(ENTER, delay=1.0)
        assert KEYWORD in _screen_text(w), "the file did not open"
        keyword = _fg_at(w, KEYWORD)
        plain = _fg_at(w, PLAIN)
        assert keyword != plain, \
            "'%s' is not coloured (%s): the language read before the long " \
            "word was dropped" % (KEYWORD, keyword)


def test_a_file_of_good_languages_colours(tmp_path):
    """The control of the row above: the same first language alone."""
    with _start_with(tmp_path, GOOD_LANGUAGE, "alone", seed="begin x end\n",
                     filename="t.zz") as w:
        assert w.alive()
        assert WORD_BOX not in _screen_text(w)
        assert _fg_at(w, KEYWORD) != _fg_at(w, PLAIN), \
            "the control language does not colour its keyword"
