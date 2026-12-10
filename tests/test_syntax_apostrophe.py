"""What an apostrophe is in a source window, read by cell colour.

A language says in its syntax_def entry how long a character constant can
be (``char-span=N``) and whether a digit separator exists
(``number-separator=C``).  The walk that paints the rows reads those words,
so an apostrophe that is not a constant (C++ ``1'000``, Rust ``&'a str``,
Scala ``'sym``) cannot swallow the comment opened after it, and the rows
below that comment are painted as comment.

* R7: C and C++ digit separator.
* R8: Rust lifetime.
* R16: Scala symbol.
* R19: the real parser reads a personal syntax_def with option words, an
  entry without them, and an unknown option word (a box names it, the editor
  lives, the rest of the file loads).
* Personal syntax_def written for an older release (no option words): the
  entry of the same language of the installed file fills what it leaves out,
  so ``1'000; /* opened`` keeps the comment colour below.  A personal
  ``char-span=0`` stays the unbounded reading.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_syntax_apostrophe.py
"""
import os

from wpe_driver import WPE_BIN, WpeSession, wait_screen

ENTER = "\r"
BELOW_ROWS = "below words here\nmore words\n"
PLAIN_ROW = "plain = 1;\n"
OPTIONS = " char-span=4 number-separator=' line-splice=1"
C_OPTIONS_SPAN_ZERO = " char-span=0"
SHIPPED = os.path.join(os.path.dirname(os.path.abspath(WPE_BIN)), "syntax_def")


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


def _shipped_text():
    with open(SHIPPED) as fh:
        return fh.read()


def _personal(tmp_path, text):
    """Put TEXT where the editor reads the user's own syntax_def."""
    folder = tmp_path / ".xwpe"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "syntax_def").write_text(text)


def _comment_below(w, first_marker="opened"):
    """Whether the rows below the row with FIRST_MARKER are comment-coloured."""
    assert wait_screen(w, "more words"), "the file did not open"
    note = _fg(w, first_marker)
    assert _fg(w, "plain") != note, "plain code painted as comment"
    return _fg(w, "below") == note and _fg(w, "more words") == note


def _session(tmp_path, name, first_row, personal=None):
    """An editor on a file of the plain row, FIRST_ROW and two rows below.
    PERSONAL is the text of a personal syntax_def, or None for the shipped
    one the driver puts in place."""
    seed = PLAIN_ROW + first_row + "\n" + BELOW_ROWS
    if personal is not None:
        _personal(tmp_path, personal)
    return WpeSession(str(tmp_path), seed, filename=name, wait=2.0, cols=100,
                      new_profile=personal is not None)


# The separator row: without the separator the apostrophe pair 'X/*2' looks
# like a constant and hides the comment opener inside it.
SEPARATOR_ROW = "int x = 1'0/*2'0 opened"


# @scenario SC-synrow-R7
def test_c_digit_separator_keeps_the_comment_after_it(tmp_path):
    with _session(tmp_path, "t.c", "int x = 1'000; /* opened") as w:
        assert _comment_below(w), "rows below not painted as comment"
        number = {_fg(w, "1'000", i) for i in range(5)}
        assert len(number) == 1, "1'000 is not one number: %s" % number
        assert _fg(w, "1'000") != _fg(w, "plain"), "the number is plain text"


# @scenario SC-synrow-R7
def test_c_digit_separator_does_not_hide_a_comment_opener(tmp_path):
    with _session(tmp_path, "t.c", SEPARATOR_ROW) as w:
        assert _comment_below(w), "the separator swallowed the comment opener"
        assert len({_fg(w, "1'0", i) for i in range(3)}) == 1


# @scenario SC-synrow-R7
def test_cpp_digit_separator_keeps_the_comment_after_it(tmp_path):
    with _session(tmp_path, "t.cpp", "auto n = 0x1F'F/*2'0 opened") as w:
        assert _comment_below(w), "rows below not painted as comment"
        assert len({_fg(w, "0x1F'F", i) for i in range(6)}) == 1


# @scenario SC-synrow-R8
def test_rust_lifetime_is_no_constant(tmp_path):
    with _session(tmp_path, "t.rs", "fn f(x: &'a str) { /* opened") as w:
        assert _comment_below(w), "the lifetime swallowed the comment"
        note = _fg(w, "opened")
        assert _fg(w, "&'a", 1) == _fg(w, "&'a", 2), \
            "the apostrophe is not coloured like the name after it"
        assert _fg(w, "&'a", 1) != note


# @scenario SC-synrow-R8
def test_rust_shipped_span_reads_apostrophes_two_apart_as_lifetimes(tmp_path):
    """The apostrophes of `&'/*'b` have the two characters of the comment
    opener between them.  With the span the shipped Rust entry gives (1) they
    are two lifetimes and the comment between them opens; a span of 2 or more
    would read the constant `'/*'` and hide the opener."""
    with _session(tmp_path, "t.rs", "let x: &'/*'b opened") as w:
        assert _comment_below(w), \
            "the shipped span reads a constant where Rust has lifetimes"


# @scenario SC-synrow-R8
def test_rust_character_is_a_constant(tmp_path):
    with _session(tmp_path, "t.rs", "let c = 'x'; /* opened") as w:
        assert _comment_below(w)
        assert len({_fg(w, "'x'", i) for i in range(3)}) == 1, \
            "'x' is not one constant"


# @scenario SC-synrow-R16
def test_scala_symbol_is_no_constant(tmp_path):
    with _session(tmp_path, "t.scala", "val s = 'sym; /* opened") as w:
        assert _comment_below(w), "the symbol swallowed the comment"


def _c_entry_options(text, options):
    """The shipped syntax_def with the option words of its C and C++
    entries replaced by OPTIONS."""
    assert OPTIONS in text, "the shipped syntax_def has no option words"
    return text.replace(OPTIONS, options)


# @scenario SC-synrow-R7
def test_personal_file_without_option_words_gets_the_installed_ones(tmp_path):
    personal = _c_entry_options(_shipped_text(), "")
    with _session(tmp_path, "t.c", "int x = 1'000; /* opened", personal) as w:
        assert _comment_below(w), \
            "a personal syntax_def with no option words lost the comment"


# @scenario SC-synrow-R7
def test_personal_file_without_option_words_gets_the_separator(tmp_path):
    personal = _c_entry_options(_shipped_text(), "")
    with _session(tmp_path, "t.c", SEPARATOR_ROW, personal) as w:
        assert _comment_below(w), \
            "the installed number-separator did not reach the personal entry"


# @scenario SC-synrow-R7
def test_personal_char_span_zero_is_the_unbounded_reading(tmp_path):
    personal = _c_entry_options(_shipped_text(), C_OPTIONS_SPAN_ZERO)
    with _session(tmp_path, "t.c", "int c = 'ab; /* opened", personal) as w:
        assert wait_screen(w, "more words")
        assert _fg(w, "below") != _fg(w, "opened"), \
            "char-span=0 did not keep the unbounded reading"


# @scenario SC-synrow-R7
def test_personal_file_without_option_words_bounds_a_stray_apostrophe(tmp_path):
    personal = _c_entry_options(_shipped_text(), "")
    with _session(tmp_path, "t.c", "int c = 'ab; /* opened", personal) as w:
        assert _comment_below(w), \
            "the installed char-span did not reach the personal entry"


PERSONAL_ENTRIES = (
    ".c\n1\nint\n0\n"
    "~^()[]{}<>+-/*%=|&!.?:,; /* */ NULL NULL \"'#\\\\  -1 -1 1000"
    " char-span=4 number-separator='\n\n"
    ".zz\n0\n0\n"
    "~^()[]{}<>+-/*%=|&!.?:,; /* */ NULL NULL \"'#\\\\  -1 -1 1000\n\n"
    ".yy\n0\n0\n"
    "~^()[]{}<>+-/*%=|&!.?:,; /* */ NULL NULL \"'#\\\\  -1 -1 1000"
    " bogus=1 char-span=99\n\n"
    ".ww\n1\nbegin\n0\n"
    "~^()[]{}<>+-/*%=|&!.?:,; /* */ NULL NULL \"'#\\\\  -1 -1 1000\n")


# @scenario SC-synrow-R19
def test_parser_reads_options_and_refuses_an_unknown_word(tmp_path):
    with _session(tmp_path, "t.ww", "begin xx", PERSONAL_ENTRIES) as w:
        assert w.alive(), "the editor died on the personal syntax_def"
        screen = "\n".join(w.display())
        assert "bogus=1" in screen, "the box does not name the word:\n" + screen
        w.key(ENTER)
        screen = "\n".join(w.display())
        assert "char-span=99" in screen, \
            "the out-of-range value is not refused:\n" + screen
        w.key(ENTER)
        assert wait_screen(w, "more words"), "the file did not open"
        assert w.alive()
        assert _fg(w, "begin") != _fg(w, "xx"), \
            "the entry after the refused word did not load"


# @scenario SC-synrow-R19
def test_parser_entry_with_options_and_entry_without(tmp_path):
    with _session(tmp_path, "t.c", SEPARATOR_ROW, PERSONAL_ENTRIES) as w:
        assert w.alive()
        w.key(ENTER)
        w.key(ENTER)
        assert _comment_below(w), "the options of the .c entry were not read"
