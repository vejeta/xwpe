"""Positions that come from outside the editor's own keys stand on characters.

A compiler names a column, a click names a screen cell, a bracket match and a
reformatter name a byte, and each of them used to write the cursor straight
into the window.  On a row with an accented letter that put the cursor between
the two bytes of the letter, and the next key (a typed letter, Delete) cut it
in two.  Every one of these writers now goes through the buffer's owner, which
brings the position back onto a character.

Each row names the writer and the row of text it was given, then types a
letter at the cursor and reads the file back: a cursor inside a character
leaves bytes that are no UTF-8.
"""
import os
import subprocess
import time

import pytest

pytest.importorskip("pyte")

from build_config import requires  # noqa: E402
from edit_model import selfcheck  # noqa: E402
from edit_model.oracle import DOWN, HOME, RIGHT, EditSession, alt, ctrl  # noqa: E402
import gui_owner
from host_tools import require  # noqa: E402
from wpe_driver import (ALT, COMPILER_LINE_TAIL, WPE_BIN, WpeSession,  # noqa: E402
                        cols_for, wait_screen)

F9 = "\033[20~"
F6 = "\033[17~"           # next window: Messages, after a build
WIDE_AT_LEAST = 120       # the screen's width when gcc's row fits
NOTHING = "\x00"        # Ctrl-Space: a key that changes nothing, to get a dump
CO = ctrl("o")
POSITION_TRACES = ("position off a glyph", "position inside")


def _on_glyph(win, y, x):
    return 0 <= y < len(win.lines) and selfcheck._on_boundary(win.lines[y][1], x)


def _assert_no_position_trace(s):
    bad = [t for t in s.trace_since_last() if any(p in t for p in POSITION_TRACES)]
    assert bad == [], "the editor traced a position off a glyph: %s" % bad


def _need_gcc():
    require("gcc")


# The line a compiler blames, as gcc counts it: the third `é` ends at screen
# column 19, so the token that follows is at column 21 and byte 23.
STRING_THEN_TOKEN_C = ("int main(void)\n"
                       "{\n"
                       "    char *s = \"ééé\" undef_q;\n"
                       "    return 0;\n"
                       "}\n")
# The same for the rows that run the machine's own compiler: a name nobody
# declared is blamed at the name by gcc and by clang.  Of the line above clang
# says that a ';' is missing right behind the string.
UNDECLARED_AFTER_ACCENTS_C = STRING_THEN_TOKEN_C.replace('" undef_q', '"; s = undef_q')


def _wide_for_gcc_row(tmp_path):
    """The screen width that keeps gcc's whole row for t.c on one screen row,
    however long the test folder is, so the row's needle is never wrapped."""
    return cols_for(os.path.join(str(tmp_path), "t.c"), tail=COMPILER_LINE_TAIL,
                    at_least=WIDE_AT_LEAST)


# @scenario SC-edit-model-83
def test_the_compiler_column_after_accented_letters_lands_on_the_token(tmp_path):
    """gcc counts a screen column and clang a byte, so on a row with three `é`
    before the blamed token the two numbers are three apart.  F9 puts the cursor on
    the token; a letter typed there goes before it and the file stays UTF-8."""
    _need_gcc()
    with WpeSession(str(tmp_path), UNDECLARED_AFTER_ACCENTS_C, filename="t.c",
                    cols=_wide_for_gcc_row(tmp_path), rows=60) as w:
        w.key(F9, delay=4.0)
        assert wait_screen(w, "1 error", tmo=20), "\n".join(w.display())
        w.key("Z", delay=0.5)
        w.save()
        with open(w.path, "rb") as fh:
            data = fh.read()
    text = data.decode("utf-8")
    assert text.splitlines()[2] == '    char *s = "ééé"; s = Zundef_q;', text


ALT_K = "\033k"            # Run > Execute Make
BUILD_COUNT_WAIT_S = 30    # the build's count of its error shows within this
ERROR_ROW = "t.c:3:%d: error: unknown type name 'undef_q'"
SNIPPET = '    char *s = "ééé" undef_q;'
CARET = " " * 20 + "^~~~~~~"
GUTTER_SNIPPET = "    3 | " + SNIPPET[0:]
GUTTER_CARET = "      | " + CARET
DISPLAY_COLUMN = 21        # the token's column counted in screen columns
BYTE_COLUMN = 24           # the same token counted in bytes: three `é` of two
CLANG_END = "1 error generated."

# What a compiler prints for the line of STRING_THEN_TOKEN_C: its message row,
# the snippet and the caret when it draws them, and the row clang ends with.
# gcc 11 and later count screen columns, gcc before 11 and clang count bytes;
# the stand-in prints each one's real format, so no compiler of either kind
# has to be installed.
COMPILER_OUTPUTS = [
    pytest.param(DISPLAY_COLUMN, [GUTTER_SNIPPET, GUTTER_CARET], False,
                 id="gcc_11_screen_columns_with_a_caret"),
    pytest.param(BYTE_COLUMN, [GUTTER_SNIPPET, GUTTER_CARET], False,
                 id="gcc_10_bytes_with_a_caret"),
    pytest.param(BYTE_COLUMN, [GUTTER_SNIPPET, GUTTER_CARET], True,
                 id="clang_bytes_with_a_numbered_caret"),
    pytest.param(BYTE_COLUMN, [SNIPPET, CARET], True,
                 id="clang_bytes_with_a_plain_caret"),
    pytest.param(DISPLAY_COLUMN, [], False, id="gcc_screen_columns_without_a_caret"),
]


def _stand_in_build(tmp_path, column, drawn, clang):
    """A Makefile whose recipe prints what a compiler printed and fails."""
    rows = [ERROR_ROW % column] + drawn + ([CLANG_END] if clang else [])
    (tmp_path / "out.txt").write_text("\n".join(rows) + "\n", encoding="utf-8")
    (tmp_path / "Makefile").write_text("all:\n\t@cat out.txt\n\t@false\n")


# @scenario SC-edit-model-83
@pytest.mark.parametrize("column, drawn, clang", COMPILER_OUTPUTS)
def test_the_column_lands_on_the_token_in_the_unit_the_compiler_counted(
        tmp_path, column, drawn, clang):
    """The jump puts the cursor on `undef_q` whether the compiler counted
    screen columns or bytes, read from its own caret row and, when it draws
    none, from the row clang ends with; a letter typed there goes before the
    token and the file stays UTF-8."""
    _stand_in_build(tmp_path, column, drawn, clang)
    with WpeSession(str(tmp_path), STRING_THEN_TOKEN_C, filename="t.c",
                    cols=_wide_for_gcc_row(tmp_path), rows=60) as w:
        w.key(ALT_K, delay=4.0)
        assert wait_screen(w, "1 error", tmo=20), "\n".join(w.display())
        w.key("Z", delay=0.5)
        w.save()
        with open(w.path, "rb") as fh:
            data = fh.read()
    assert data.decode("utf-8").splitlines()[2] == '    char *s = "ééé" Zundef_q;'


TAB_SNIPPET = '\tchar *s = "éé" undef_q;'
TAB_SOURCE = "int main(void)\n{\n" + TAB_SNIPPET + "\n    return 0;\n}\n"
TAB_BYTE_COLUMN = 19      # a tab, 11 characters, two `é` of two bytes, then 2
TAB_CARET_COLUMN = 19     # clang's snippet draws the tab as 4 spaces: 0-based 19


# @scenario SC-edit-model-83
def test_a_tab_before_the_token_is_read_in_the_unit_of_the_compiler_that_built(tmp_path):
    """clang draws a tab as spaces of its own in the snippet, so its caret says
    nothing about bytes; the row it ends with does, and the cursor still lands
    on the token."""
    rows = [ERROR_ROW % TAB_BYTE_COLUMN, "    " + TAB_SNIPPET[1:],
            " " * TAB_CARET_COLUMN + "^~~~~~~~", CLANG_END]
    (tmp_path / "out.txt").write_text("\n".join(rows) + "\n", encoding="utf-8")
    (tmp_path / "Makefile").write_text("all:\n\t@cat out.txt\n\t@false\n")
    with WpeSession(str(tmp_path), TAB_SOURCE, filename="t.c",
                    cols=_wide_for_gcc_row(tmp_path), rows=60) as w:
        w.key(ALT_K, delay=4.0)
        assert wait_screen(w, "1 error", tmo=20), "\n".join(w.display())
        w.key("Z", delay=0.5)
        w.save()
        with open(w.path, "rb") as fh:
            data = fh.read()
    assert data.decode("utf-8").splitlines()[2] == '\tchar *s = "éé" Zundef_q;'


GCC_MESSAGE = [ERROR_ROW % DISPLAY_COLUMN, GUTTER_SNIPPET, GUTTER_CARET]
CLANG_MESSAGE = [ERROR_ROW % BYTE_COLUMN, GUTTER_SNIPPET, GUTTER_CARET, CLANG_END]
ALT_T = "\033t"            # Run > Next Error


# @scenario SC-edit-model-83
@pytest.mark.parametrize("first,second,reached_by_next", [
    pytest.param(GCC_MESSAGE, CLANG_MESSAGE, 0, id="gcc_then_clang_lands_on_gcc"),
    pytest.param(GCC_MESSAGE, CLANG_MESSAGE, 1, id="gcc_then_clang_lands_on_clang"),
    pytest.param(CLANG_MESSAGE, GCC_MESSAGE, 0, id="clang_then_gcc_lands_on_clang"),
    pytest.param(CLANG_MESSAGE, GCC_MESSAGE, 1, id="clang_then_gcc_lands_on_gcc"),
])
def test_one_build_that_runs_gcc_and_clang_reads_each_messages_own_unit(
        tmp_path, first, second, reached_by_next):
    """A make that runs both compilers has gcc's columns in screen columns and
    clang's in bytes in the same Messages: each message lands on the token,
    whichever compiler wrote it and in whichever order."""
    rows = first + second
    (tmp_path / "out.txt").write_text("\n".join(rows) + "\n", encoding="utf-8")
    (tmp_path / "Makefile").write_text("all:\n\t@cat out.txt\n\t@false\n")
    with WpeSession(str(tmp_path), STRING_THEN_TOKEN_C, filename="t.c",
                    cols=_wide_for_gcc_row(tmp_path), rows=60) as w:
        w.key(ALT_K, delay=4.0)
        assert wait_screen(w, "2 errors", tmo=20), "\n".join(w.display())
        if reached_by_next:
            w.key(ALT_T, delay=1.0)
        w.key("Z", delay=0.5)
        w.save()
        with open(w.path, "rb") as fh:
            data = fh.read()
    assert data.decode("utf-8").splitlines()[2] == '    char *s = "ééé" Zundef_q;'


def _typed_line_after_build(tmp_path, source, rows, nexts, errors):
    """Build with a stand-in that prints @rows, go to the @nexts-th error, type
    a Z there and give the third line of the file back."""
    (tmp_path / "out.txt").write_text("\n".join(rows) + "\n", encoding="utf-8")
    (tmp_path / "Makefile").write_text("all:\n\t@cat out.txt\n\t@false\n")
    with WpeSession(str(tmp_path), source, filename="t.c",
                    cols=_wide_for_gcc_row(tmp_path), rows=60) as w:
        w.key(ALT_K, delay=4.0)
        assert wait_screen(w, errors, tmo=20), "\n".join(w.display())
        for _ in range(nexts):
            w.key(ALT_T, delay=1.0)
        w.key("Z", delay=0.5)
        w.save()
        with open(w.path, "rb") as fh:
            data = fh.read()
    return data.decode("utf-8").splitlines()[2]


ASCII_TAB_CASES = [
    pytest.param("\tf(1, undef_q);", 7, "    f(1, undef_q);", 9, id="a_call"),
    pytest.param("\tint a = undef_q;", 10, "    int a = undef_q;", 12, id="a_declaration"),
]


# @scenario SC-edit-model-83
@pytest.mark.parametrize("closing", [CLANG_END, "1 warning and 1 error generated."],
                         ids=["one_error", "a_warning_and_an_error"])
@pytest.mark.parametrize("line,column,snippet,caret", ASCII_TAB_CASES)
def test_clang_on_a_tab_indented_line_without_an_accent_lands_on_the_token(
        tmp_path, line, column, snippet, caret, closing):
    """clang draws a tab as four spaces and counts it as one byte, so on a line
    with no accented letter the caret's column and the byte count still
    differ; the cursor lands on the token, whichever closing row clang wrote."""
    source = "int main(void)\n{\n" + line + "\n}\n"
    rows = [ERROR_ROW % column, snippet, " " * caret + "^~~~~~~", closing]
    got = _typed_line_after_build(tmp_path, source, rows, 0, "1 error")
    assert got == line.replace("undef_q", "Zundef_q"), got


# @scenario SC-edit-model-83
@pytest.mark.parametrize("rows,nexts,want", [
    pytest.param([ERROR_ROW % DISPLAY_COLUMN] + CLANG_MESSAGE, 0, "Zundef_q",
                 id="gcc_without_carets_then_clang_lands_on_gcc"),
    pytest.param([ERROR_ROW % DISPLAY_COLUMN] + CLANG_MESSAGE, 1, "Zundef_q",
                 id="gcc_without_carets_then_clang_lands_on_clang"),
    pytest.param(CLANG_MESSAGE + [ERROR_ROW % DISPLAY_COLUMN], 1, "Zundef_q",
                 id="clang_then_gcc_without_carets_lands_on_gcc"),
    # A message with no snippet must not read the caret of the next one: its
    # screen column 24 is the byte column of the message below it.
    pytest.param([ERROR_ROW % BYTE_COLUMN] + CLANG_MESSAGE, 0, "undZef_q",
                 id="a_message_without_a_snippet_does_not_read_the_next_ones_caret"),
])
def test_a_message_without_a_caret_is_not_clangs_and_reads_no_other_ones(
        tmp_path, rows, nexts, want):
    got = _typed_line_after_build(tmp_path, STRING_THEN_TOKEN_C, rows, nexts, "2 errors")
    assert got == '    char *s = "ééé" ' + want + ";", got


LATIN1_SOURCE = b"int main(void)\n{\n    char *s = \"\xe9\xe9\xe9\" undef_q;\n    return 0;\n}\n"


# @scenario SC-edit-model-83
def test_a_line_that_is_not_utf8_keeps_the_cursor_on_a_whole_place(tmp_path):
    """A clang column counts the bytes of a Latin-1 line too; the jump lands
    on the token and the letter typed there does not cut a character."""
    rows = [ERROR_ROW % 21, "    char *s = \"\xe9\xe9\xe9\" undef_q;", CARET, CLANG_END]
    (tmp_path / "out.txt").write_bytes("\n".join(rows).encode("latin-1") + b"\n")
    (tmp_path / "Makefile").write_text("all:\n\t@cat out.txt\n\t@false\n")
    with WpeSession(str(tmp_path), LATIN1_SOURCE, filename="t.c",
                    cols=_wide_for_gcc_row(tmp_path), rows=60) as w:
        w.key(ALT_K, delay=4.0)
        assert wait_screen(w, "1 error", tmo=20), "\n".join(w.display())
        w.key("Z", delay=0.5)
        w.save()
        with open(w.path, "rb") as fh:
            data = fh.read()
    assert data.splitlines()[2].endswith(b"Zundef_q;"), data


def _messages_row_of(s, row_mark, needle):
    """(screen row, screen column), 1-based, of the last `needle` on the first
    screen row that shows `row_mark`."""
    for i, row in enumerate(s.display()):
        if row_mark in row and needle in row:
            return i + 1, row.rfind(needle) + 1
    raise AssertionError("no %r on screen:\n%s" % (row_mark, "\n".join(s.display())))


def _click(s, col, row):
    """A left press and release at the 1-based screen cell (col, row), and the
    dump the editor writes once it has read both.  A mouse report is not
    counted as the keys it is made of, so the session takes the editor's own
    count after it."""
    for tail in ("M", "m"):
        os.write(s.master_fd, ("\x1b[<0;%d;%d%s" % (col, row, tail)).encode())
    s.read_quiet(1.5, 0.5)
    if s.reader.dumps:
        s.keys_sent = s.reader.dumps[-1].seq
    s.reader.dumps = []
    return s.send([NOTHING])


# @scenario SC-edit-model-83
def test_a_click_in_messages_after_quotes_lands_on_the_character_clicked(tmp_path):
    """gcc's rows in Messages carry typographic quotes of three bytes each.  A
    click on the `u` of `undef_q` puts the Messages cursor on that letter, not
    between the bytes of a quote before it."""
    _need_gcc()
    with EditSession(str(tmp_path), UNDECLARED_AFTER_ACCENTS_C, cols=_wide_for_gcc_row(tmp_path),
                     rows=60) as s:
        s.send([F9])
        time.sleep(5.0)
        s.send([F6])
        _click_on_undef_q(s)


def _click_on_undef_q(s):
    """Click the `undef_q` of the first error row of Messages and assert the
    Messages cursor stands on that word.  The compiler's own words before it
    differ (gcc: "expected ... before", clang: "unknown type name"), so the row
    is found by "error:".  The click waits for Messages to be the active window
    (F6 was read), seen in a dump, not for a text on the screen."""
    def messages_is_active():
        d = s.send([NOTHING])
        return d.win is not None and d.win.name == "Messages"
    gui_owner.wait_for(messages_is_active, "Messages to be the active window",
                       BUILD_COUNT_WAIT_S, state_fn=lambda: "\n".join(s.display()))
    row, col = _messages_row_of(s, "error:", "undef_q")
    d = _click(s, col, row)
    messages = [w for w in d.windows.values() if w.name == "Messages"]
    assert messages, "no Messages window: " + d.raw[:300]
    m = messages[0]
    assert m.pos == -1, "Messages cursor off a place: %r" % (m.cursor,)
    line = m.lines[m.y][1]
    assert line[m.x:m.x + 7] == b"undef_q", "cursor %r on %r" % (m.cursor, line)
    _assert_no_position_trace(s)


# @scenario SC-edit-model-83
def test_a_click_in_messages_on_clangs_text_lands_on_the_character_clicked(tmp_path):
    """clang's row reads "unknown type name 'undef_q'" with straight quotes
    and no gcc wording: the click lands on the word all the same, and the
    build's own text is the only difference from the gcc row above."""
    _stand_in_build(tmp_path, BYTE_COLUMN, [GUTTER_SNIPPET, GUTTER_CARET], True)
    with EditSession(str(tmp_path), STRING_THEN_TOKEN_C, cols=_wide_for_gcc_row(tmp_path),
                     rows=60) as s:
        s.send([ALT_K])
        gui_owner.wait_for(lambda: "1 error" in "\n".join(s.display()),
                           "the build's count of its error", BUILD_COUNT_WAIT_S)
        s.send([F6])
        _click_on_undef_q(s)


# @scenario SC-edit-model-83
def test_bracket_match_over_accented_letters_lands_on_the_bracket(tmp_path):
    """Ctrl-O K from a bracket goes to its partner; the partner of the `(` on
    a row that starts with accented letters is the `)` byte, a whole place."""
    with EditSession(str(tmp_path), "éé(éé) x\n") as s:
        s.send([RIGHT, RIGHT])
        w = s.send([CO, "k"]).win
        assert w.cursor == (0, 9), "cursor %r" % (w.cursor,)
        assert _on_glyph(w, w.y, w.x)
        _assert_no_position_trace(s)


BEAUTIFY_C = "int main(void)\n{\nx = 1; /* ééé */\n}\n"


# @scenario SC-edit-model-83
def test_the_reformatter_puts_the_cursor_back_on_a_character(tmp_path):
    """The reformatter indents `x = 1;` by three bytes, so the byte column the
    cursor had falls inside an `é` of the comment.  The cursor goes back on the
    letter's first byte, and the editor never held it between the two."""
    with EditSession(str(tmp_path), BEAUTIFY_C) as s:
        s.send([DOWN, DOWN, HOME] + [RIGHT] * 12)
        before = s.send([NOTHING]).win
        assert before.cursor == (2, 14), "cursor %r" % (before.cursor,)
        s.trace_since_last()
        w = s.send([CO, "b", alt("o")]).win
        assert w.lines[2][1].startswith(b"   x = 1;"), w.lines[2]
        assert (w.cursor, w.pos) == ((2, 13), -1), "cursor %r pos %d" % (w.cursor, w.pos)
        assert _on_glyph(w, w.y, w.x)
        _assert_no_position_trace(s)


AI_ORIG = "éé\nabc\n"
AI_REPLY = "€x\nabc\n"


# @scenario SC-edit-model-83
@requires("enable-ai")
def test_an_assistant_edit_that_covers_the_cursor_leaves_it_on_a_character(tmp_path):
    """The cursor stands after the first `é` (byte 2) when the assistant's
    reply makes the word another one, `€x`: the cursor goes to the end of the
    new word, as after a rename, so a letter typed next stands behind it and
    never inside the `€`."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": AI_REPLY,
           "XWPE_AI_TRACE": str(tmp_path / "e.trace")}
    with WpeSession(str(tmp_path), AI_ORIG, env_extra=env, filename="t.txt") as s:
        s._drain(0.6)
        s.key("\033[C", delay=0.3)
        s.key(ALT.AI)
        s.key("e")
        s._drain(0.5)
        s.key("change the first line")
        s.key("\r", delay=0.8)
        assert wait_screen(s, "Proposed change", tmo=12), "\n".join(s.display())
        s.key("y", delay=0.6)
        s._drain(0.8)
        s.key("Z", delay=0.4)
        s.save()
        with open(s.path, "rb") as fh:
            data = fh.read()
    assert data.decode("utf-8") == "€xZ\nabc\n", data
