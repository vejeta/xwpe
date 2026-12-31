"""One owner finds an occurrence on a row: whole characters, inside the scope,
on the line's own rows, and a zero-width hit is a position found once.

Find, Search Again, Replace, Change All and Grep ask one owner (we_rowfind.c)
where the Find text occurs on a row.  With or without "Regular expression",
the same rules hold: "Case sensitive" off is the engine's own folding (so
`\\w` stays `\\w`), a block is a range a hit must lie in (a `\\b` at its edge
sees the text beside it), `^` and `$` are the ends of a line and not of a row
the line wrapped into, a word includes `_` and the letters beyond ASCII, a
hit is whole characters in every locale, an empty Find text finds nothing, a
Find text that is no expression says why, and an expression that matches empty
text (`^`, `$`, `x*`) is a position: the cursor goes there, Replace writes
there, and no place is found twice.
"""
import time

import pytest

pytest.importorskip("pyte")

from edit_model.oracle import (DOWN, END, ENTER, F2, RIGHT, SHIFT_RIGHT, UP,  # noqa: E402
                               EditSession, alt, ctrl)
from wpe_driver import ALT, WpeSession  # noqa: E402
import gui_owner  # noqa: E402

ALT_R = alt("r")     # Regular expression
ALT_B = alt("b")     # Backward
ALT_N = alt("n")     # New Text of the Replace dialog
ALT_P = alt("p")     # Prompt on Replace
ALT_A = alt("a")     # Change All
ALT_C = alt("c")     # Case sensitive
ALT_W = alt("w")     # Whole words only
ALT_S = alt("s")     # Selected Text
ALT_E = alt("e")     # Entire Scope
NOT_FOUND = "NOT found"
NARROW_RC = "[General]\nMaxColumn : 40\n"
EIGHT_BIT = "en_US.iso885915"


def _find(s, text, *extra):
    """Search > Find for @text with the dialog's @extra keys."""
    return s.send([ctrl("o"), "f"] + list(text) + list(extra) + [ENTER]).win


def _change_all(s, text, new, *extra, prompt=False):
    """Search > Replace, Change All of @text by @new; the file as saved."""
    keys = [alt("s"), "r"] + list(text) + list(extra) + [ALT_N] + list(new)
    if not prompt:
        keys.append(ALT_P)
    s.send(keys + [ALT_A])
    if prompt:
        while "Replace this occurrence" in "\n".join(s.display()):
            s.send(["Y"])
    s.send([ENTER, F2])
    return s.disk()


def _screen(s):
    return "\n".join(s.display())


# ---- what the engine sees: the whole row, the case of the text ----

# @scenario SC-edit-model-56
def test_w_survives_a_case_insensitive_search(tmp_path):
    """`\\w+` with Case sensitive off is still a word: it used to turn into
    `\\W+` and find the space."""
    with EditSession(str(tmp_path), "ab cd\n") as s:
        w = _find(s, "\\w+", ALT_R)
        assert w.cursor == (0, 2), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-56
def test_a_word_boundary_sees_the_text_before_where_the_search_starts(tmp_path):
    """The cursor is in the middle of "xab": `\\ba` has no word start at it."""
    with EditSession(str(tmp_path), "xab\n") as s:
        s.send([RIGHT])
        w = _find(s, "\\ba", ALT_R, ALT_C)
        assert w.cursor == (0, 1), "cursor %s" % (w.cursor,)
        assert NOT_FOUND in _screen(s)


# @scenario SC-edit-model-56
def test_a_non_boundary_is_found_at_the_place_the_search_starts(tmp_path):
    """The other direction: with the cursor between the letters of "ab",
    `\\Bb` is a hit at the cursor, one an engine that forgets the text before
    the start would miss."""
    with EditSession(str(tmp_path), "ab\n") as s:
        s.send([RIGHT])
        w = _find(s, "\\Bb", ALT_R, ALT_C)
        assert w.cursor == (0, 2), "cursor %s" % (w.cursor,)
        assert NOT_FOUND not in _screen(s)


# @scenario SC-edit-model-56
@pytest.mark.parametrize("pattern,cursor", [("b\\b", (0, 0)), ("b", (0, 2)), ("c", (0, 0))],
                         ids=["boundary-past-the-block", "control-in", "control-out"])
def test_the_block_is_a_range_not_a_cut_of_the_row(tmp_path, pattern, cursor):
    """The block holds "ab" of "abc": `b\\b` does not match at its end (the
    `c` is beside it); `b` is in the block, `c` is outside."""
    with EditSession(str(tmp_path), "abc\n") as s:
        s.send([SHIFT_RIGHT, SHIFT_RIGHT])
        w = _find(s, pattern, ALT_R, ALT_C, ALT_S, ALT_E)
        assert w.cursor == cursor, "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-56
@pytest.mark.parametrize("plain", [False, True], ids=["regular", "plain"])
def test_a_case_insensitive_search_folds_letters_beyond_ascii(tmp_path, plain):
    with EditSession(str(tmp_path), "xÉ\n") as s:
        extra = [] if plain else [ALT_R]
        w = _find(s, "é", *extra)
        assert w.cursor == (0, 3), "cursor %s" % (w.cursor,)


# ---- zero-width hits are positions ----

# @scenario SC-edit-model-85
def test_a_line_start_is_a_place_to_find(tmp_path):
    with EditSession(str(tmp_path), "abc\nxyz\n") as s:
        s.send([RIGHT])
        w = _find(s, "^", ALT_R)
        assert w.cursor == (1, 0), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-85
def test_search_again_goes_from_line_start_to_line_start(tmp_path):
    with EditSession(str(tmp_path), "abc\nxyz\nqrs\n") as s:
        s.send([RIGHT])
        w = _find(s, "^", ALT_R)
        assert w.cursor == (1, 0), "cursor %s" % (w.cursor,)
        w = s.send([ctrl("l")]).win
        assert w.cursor == (2, 0), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-85
def test_an_empty_hit_is_found_once_per_place_and_the_cursor_may_come_back(tmp_path):
    """Find `^` at the start of the text finds it there; Search Again moves
    on; back at that place, Search Again finds it there once more."""
    with EditSession(str(tmp_path), "abc\nxyz\n") as s:
        w = _find(s, "^", ALT_R)
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        steps = [(ctrl("l"), (1, 0)), (UP, (0, 0)), (ctrl("l"), (0, 0)), (ctrl("l"), (1, 0))]
        for key, cursor in steps:
            w = s.send([key]).win
            assert w.cursor == cursor, "after %r: cursor %s" % (key, w.cursor)


# @scenario SC-edit-model-85
def test_a_cursor_that_left_an_empty_hit_finds_it_again_when_it_comes_back(tmp_path):
    """Find `^` stays at the start of the text.  The user moves down and
    back up, and Search Again finds the line start there once more, as a
    first search would, not the next one."""
    with EditSession(str(tmp_path), "abc\nxyz\n") as s:
        w = _find(s, "^", ALT_R)
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        s.send([DOWN])
        s.send([UP])
        w = s.send([ctrl("l")]).win
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-85
def test_a_find_confirmed_again_in_its_dialog_starts_afresh(tmp_path):
    """Find `^` stays at the start of the text.  The Find dialog opened again
    and confirmed with the same text is a new search, so it finds that place
    again; only Search Again goes on to the next line start."""
    with EditSession(str(tmp_path), "abc\nxyz\n") as s:
        w = _find(s, "^", ALT_R)
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        w = s.send([ctrl("o"), "f", ENTER]).win
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        w = s.send([ctrl("l")]).win
        assert w.cursor == (1, 0), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-86
def test_a_change_all_after_a_find_starts_at_the_cursor(tmp_path):
    """Find `^` stays at the start of the text; a Change All from the
    Replace dialog is a new search and writes at that line start too.  The
    dialog keeps "Regular expression" checked from the Find."""
    with EditSession(str(tmp_path), "ab\ncd\n") as s:
        w = _find(s, "^", ALT_R)
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        assert _change_all(s, "^", "// ") == b"// ab\n// cd\n"


# @scenario SC-edit-model-86
@pytest.mark.parametrize("seed,pattern,new,disk", [
    ("ab\ncd\n", "^", "// ", b"// ab\n// cd\n"),
    ("ab\ncd\n", "$", "Z", b"abZ\ncdZ\n"),
    ("ab\ncd\n", "x*", "Z", b"ZaZbZ\nZcZdZ\n"),
    ("ab\n\ncd\n", "^", "Z", b"Zab\nZ\nZcd\n"),
    ("ab\n\ncd\n", "$", "Z", b"abZ\nZ\ncdZ\n"),
], ids=["bol", "eol", "empty", "bol-with-an-empty-row", "eol-with-an-empty-row"])
def test_change_all_writes_at_every_place_an_expression_matches_empty(tmp_path, seed, pattern,
                                                                     new, disk):
    with EditSession(str(tmp_path), seed) as s:
        assert _change_all(s, pattern, new, ALT_R) == disk


# @scenario SC-edit-model-86
@pytest.mark.parametrize("pattern,disk", [("^a", b"ab\n"), ("^.", b"ab\n")],
                         ids=["anchored-letter", "anchored-dot"])
def test_change_all_takes_a_line_start_once(tmp_path, pattern, disk):
    """`^a` by nothing on "aab" takes the first `a` only, as sed and Vim do:
    the line starts once, even when the replacement leaves the cursor at
    column 0."""
    with EditSession(str(tmp_path), "aab\n") as s:
        assert _change_all(s, pattern, "", ALT_R) == disk


# @scenario SC-edit-model-86
def test_change_all_backward_writes_at_every_line_start(tmp_path):
    with EditSession(str(tmp_path), "ab\ncd\n") as s:
        s.send([DOWN, END])
        assert _change_all(s, "^", "Z", ALT_R, ALT_B) == b"Zab\nZcd\n"


# @scenario SC-edit-model-86
@pytest.mark.parametrize("seed,pattern", [("ab\ncd\n", "^"), ("ab\ncd", "$")],
                         ids=["bol", "eol-of-a-last-row-without-a-line-break"])
def test_an_empty_hit_replaced_by_nothing_changes_nothing(tmp_path, seed, pattern):
    """No text is touched, so the file is not modified and has no undo."""
    with EditSession(str(tmp_path), seed) as s:
        before = s.last.win
        d = s.send([alt("s"), "r"] + list(pattern) + [ALT_R, ALT_N, ALT_P, ALT_A])
        assert d.ctx == "message", "no report box after Change All: ctx=%s" % d.ctx
        s.send([ENTER])
        w = s.last.win
        assert w.lines == before.lines, w.lines
        assert (w.save, w.ud) == (before.save, before.ud), (w.save, w.ud)


# @scenario SC-edit-model-86
@pytest.mark.parametrize("prompt", [False, True], ids=["whole", "with-prompt"])
def test_one_undo_takes_back_a_change_all_of_an_empty_hit(tmp_path, prompt):
    with EditSession(str(tmp_path), "ab\ncd\n") as s:
        assert _change_all(s, "^", "// ", ALT_R, prompt=prompt) == b"// ab\n// cd\n"
        w = s.send([ctrl("u")]).win
        assert w.lines == [("H", b"ab"), ("H", b"cd")], w.lines


# @scenario SC-edit-model-86
def test_change_all_reads_the_text_as_it_stood(tmp_path):
    """Change All finds its hits before it replaces any, as VS Code, Vim and
    sed do: only the first `a` started a word, so `\\<a` takes that one."""
    with EditSession(str(tmp_path), "aaa b\n") as s:
        assert _change_all(s, "\\<a", "", ALT_R, ALT_C) == b"aa b\n"


# ---- a row is not a line ----

WRAPPED = "a " + "y" * 39 + " b\n"


# @scenario SC-edit-model-85
@pytest.mark.parametrize("pattern,cursor", [
    ("^y", (0, 0)), ("y $", (0, 0)), ("^a", (0, 1)), ("b$", (2, 1)),
], ids=["no-start-at-a-wrap", "no-end-at-a-wrap", "control-start", "control-end"])
def test_a_wrapped_row_has_no_line_start_or_end_inside_the_line(tmp_path, pattern, cursor):
    with EditSession(str(tmp_path), WRAPPED, xwperc=NARROW_RC) as s:
        assert [e for e, _ in s.last.win.lines] == ["S", "S", "H"], s.last.win.lines
        w = _find(s, pattern, ALT_R)
        assert w.cursor == cursor, "cursor %s" % (w.cursor,)


def _each_line(lines, make):
    return "".join(make(line) + "\n" for line in lines).encode()


# @scenario SC-edit-model-86
@pytest.mark.parametrize("pattern,new,make", [
    ("^", "// ", lambda line: "// " + line),
    ("$", "Z", lambda line: line + "Z"),
    ("x*", "Z", lambda line: "Z" + "Z".join(line) + "Z"),
], ids=["bol", "eol", "empty"])
def test_change_all_on_wrapped_lines_writes_at_the_line_ends_only(tmp_path, pattern, new, make):
    lines = [WRAPPED.rstrip("\n"), "cd"]
    with EditSession(str(tmp_path), "\n".join(lines) + "\n", xwperc=NARROW_RC) as s:
        assert _change_all(s, pattern, new, ALT_R) == _each_line(lines, make)


# @scenario SC-edit-model-86
def test_change_all_of_a_wrap_width_of_text_goes_in_once_per_line(tmp_path):
    lines = [WRAPPED.rstrip("\n"), "cd"]
    new = "Q" * 40
    with EditSession(str(tmp_path), "\n".join(lines) + "\n", xwperc=NARROW_RC) as s:
        assert _change_all(s, "^", new, ALT_R) == _each_line(lines, lambda line: new + line)


# ---- a word, a character, an empty text, a bad expression ----

# @scenario SC-edit-model-56
@pytest.mark.parametrize("seed,text,cursor", [
    ("a_foo foo\n", "foo", (0, 9)),
    ("café\n", "caf", (0, 0)),
    ("caf é\n", "caf", (0, 3)),
    ("dijo «casa»\n", "casa", (0, 11)),
    ("дома, дом.\n", "дом", (0, 16)),
], ids=["underscore", "accented-letter-after", "accented-letter-apart", "in-angle-quotes", "cyrillic"])
def test_whole_words_takes_underscore_and_letters_beyond_ascii_as_word_letters(
        tmp_path, seed, text, cursor):
    with EditSession(str(tmp_path), seed) as s:
        w = _find(s, text, ALT_W)
        assert w.cursor == cursor, "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-56
@pytest.mark.parametrize("locale", ["C", EIGHT_BIT, "en_US.UTF-8"])
def test_a_dot_takes_a_whole_character_in_every_locale(tmp_path, locale):
    with EditSession(str(tmp_path), "éa\n", env_extra={"LC_ALL": locale}) as s:
        assert _change_all(s, ".", "Z", ALT_R, ALT_C) == b"ZZ\n"


# @scenario SC-edit-model-56
@pytest.mark.parametrize("locale", ["C", EIGHT_BIT, "en_US.UTF-8"])
def test_a_set_never_matches_a_part_of_another_character(tmp_path, locale):
    """`[é]` is the two bytes C3 A9; the bytes of "Ã" are C3 83.  No
    byte of one character is a hit on the other.  In the one-byte locale
    the driver types the letter as the terminal sends it (the one byte E9)
    and the editor holds it as `é` all the same.  The `é` beside the
    `Ã` is the control: the set does hit it, so a set that hits nothing
    does not pass."""
    with EditSession(str(tmp_path), "Ãé\n", env_extra={"LC_ALL": locale}) as s:
        assert _change_all(s, "[é]", "Z", ALT_R, ALT_C) == b"\xc3\x83Z\n"


# @scenario SC-edit-model-56
@pytest.mark.parametrize("locale", ["C", EIGHT_BIT])
def test_case_folding_does_not_read_utf8_bytes_as_latin1(tmp_path, locale):
    """U+3A40 is E3 A9 80: its middle byte is the second byte of `é`, and
    a Latin-1 fold of the first byte makes the two look alike.  In the
    one-byte locale the letter is typed as the byte E9, as a terminal
    there sends it.  The `é` after the U+3A40 is the control: Find does
    reach it, and the cursor stands at the end of that `é` (a byte
    column), not inside or after U+3A40."""
    with EditSession(str(tmp_path), "㩀\n", env_extra={"LC_ALL": locale}) as s:
        w = _find(s, "é")
        assert w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        assert NOT_FOUND in _screen(s)
    with EditSession(str(tmp_path), "㩀é\n", env_extra={"LC_ALL": locale}) as s:
        w = _find(s, "é")
        assert w.cursor == (0, len("㩀é".encode("utf-8"))), \
            "cursor %s" % (w.cursor,)
        assert NOT_FOUND not in _screen(s)


# @scenario SC-edit-model-56
def test_a_latin1_byte_in_a_row_does_not_hide_the_text_beside_it(tmp_path):
    with EditSession(str(tmp_path), b"caf\xe9 a\n") as s:
        w = _find(s, "a")
        assert w.cursor == (0, 2), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-56
def test_a_latin1_byte_taken_into_the_find_text_is_found(tmp_path):
    """The byte is selected and Find takes it as its text."""
    with EditSession(str(tmp_path), b"caf\xe9 a\n") as s:
        s.send([RIGHT, RIGHT, RIGHT, SHIFT_RIGHT])
        w = s.send([ctrl("o"), "f", ALT_E, ENTER]).win
        assert w.cursor == (0, 4), "cursor %s" % (w.cursor,)


# @scenario SC-edit-model-87
def test_an_empty_find_text_finds_nothing(tmp_path):
    with EditSession(str(tmp_path), "abc\n") as s:
        s.send([RIGHT])
        w = s.send([ctrl("o"), "f", ENTER]).win
        assert w.cursor == (0, 1), "cursor %s" % (w.cursor,)
        assert NOT_FOUND in _screen(s)


# @scenario SC-edit-model-87
def test_change_all_of_an_empty_find_text_ends(tmp_path):
    """It used to run for ever: the editor stopped answering."""
    with EditSession(str(tmp_path), "abc\n") as s:
        s.send([alt("s"), "r", ALT_N, "Z", ALT_P, ALT_A])
        assert NOT_FOUND in _screen(s)
        s.send([ENTER, F2])
        assert s.alive()
        assert s.disk() == b"abc\n"


# @scenario SC-edit-model-87
def test_a_text_that_is_no_expression_says_why(tmp_path):
    with EditSession(str(tmp_path), "abc\n") as s:
        _find(s, "(", ALT_R)
        screen = _screen(s)
        assert "Message" in screen and NOT_FOUND not in screen, screen


# ---- a row the search refuses: a sentence, never "not found" ----

# The message box wraps the sentence ("... search" and "stopped" on two lines),
# so the rows look for the part that stays on one line.
REFUSED_STEPS = "expression needs too many steps on this line"
LONG_COLUMNS_RC = "[General]\nMaxColumn : 9999\n"
RUNAWAY = "a+a+b"          # two runs of a before a b: a long row of a's with no b runs for minutes
RUNAWAY_ROW = "a" * 9997 + "cb"


# @scenario SC-edit-model-87
def test_find_says_a_row_needs_too_many_steps_and_does_not_say_not_found(tmp_path):
    with EditSession(str(tmp_path), RUNAWAY_ROW + "\n", xwperc=LONG_COLUMNS_RC) as s:
        _find(s, RUNAWAY, ALT_R, ALT_C)
        screen = _screen(s)
        assert REFUSED_STEPS in screen and NOT_FOUND not in screen, screen


# @scenario SC-edit-model-87
def test_change_all_keeps_what_it_changed_and_says_it_stopped_at_a_refused_row(tmp_path):
    """The first row has a hit and the second needs too many steps: the first
    is replaced, and the second is not taken for a row with no occurrence."""
    seed = "xaab\n" + RUNAWAY_ROW + "\n"
    with EditSession(str(tmp_path), seed, xwperc=LONG_COLUMNS_RC) as s:
        s.send([alt("s"), "r"] + list(RUNAWAY) + [ALT_R, ALT_C, ALT_N, "Z", ALT_P, ALT_A], timeout=60)
        assert REFUSED_STEPS not in _screen(s), "the report comes first"
        s.send([ENTER], timeout=60)
        screen = _screen(s)
        assert REFUSED_STEPS in screen, screen
        s.send([ENTER, F2])
        assert s.disk() == b"xZ\n" + RUNAWAY_ROW.encode() + b"\n"


# @scenario SC-edit-model-87
@pytest.mark.parametrize("button, looks_on", [(ALT_A, True), (ENTER, False)], ids=["change-all", "ok"])
def test_replace_with_prompt_says_it_stopped_at_a_refused_row(tmp_path, button, looks_on):
    """Replace with Prompt on: Y on the first hit replaces it, the next row
    needs too many steps.  Change All looks on, so after the summary the
    sentence says the work stopped there instead of letting the rest read as
    having no occurrence.  OK is over after its one hit and has not looked at
    the next row, so it says nothing of it; the next Replace does."""
    seed = "xaab\n" + RUNAWAY_ROW + "\n"
    replace = [alt("s"), "r"] + list(RUNAWAY) + [ALT_R, ALT_C, ALT_N, "Z", button]
    with EditSession(str(tmp_path), seed, xwperc=LONG_COLUMNS_RC) as s:
        s.send(replace, timeout=60)
        assert "Replace this occurrence" in _screen(s), _screen(s)
        s.send(["Y"], timeout=60)
        assert REFUSED_STEPS not in _screen(s), "the report comes first"
        s.send([ENTER], timeout=60)
        screen = _screen(s)
        assert (REFUSED_STEPS in screen) == looks_on, screen
        if not looks_on:
            s.send([alt("s"), "r", ENTER], timeout=60)
            screen = _screen(s)
            assert REFUSED_STEPS in screen and "Found 0" not in screen, screen
        s.send([ENTER, F2])
        assert s.disk() == b"xZ\n" + RUNAWAY_ROW.encode() + b"\n"


# @scenario SC-edit-model-87
def test_find_of_an_interval_after_an_empty_group_back_reference_answers(tmp_path):
    """The C library's engine died on `()\\1{1,2}+` after eleven seconds, and
    took the editor with it."""
    with EditSession(str(tmp_path), "ab\n") as s:
        w = _find(s, "()\\1{1,2}+", ALT_R, ALT_C)
        assert s.alive() and w.cursor == (0, 0), "cursor %s" % (w.cursor,)
        w = _find(s, "b", ALT_R, ALT_C)
        assert s.alive() and w.cursor == (0, 2), "cursor %s" % (w.cursor,)


# ---- Grep ----

def _grep(tmp_path, seed, text, *opts):
    """File > Grep for @text with the dialog's @opts; the screen after the
    Enter that runs it, and whether the list holds the file.  A file in the
    list is a line with its path (the only text of the screen with a slash);
    a search that found nothing, or was refused, leaves the list without one,
    and a box that says why.  No second Enter: it would close that box."""
    with WpeSession(str(tmp_path), seed, filename="t.c", wait=2.0) as w:
        w.key(ALT.FILE, "g", delay=1.2)
        w.key(text, delay=0.8)
        for o in opts:
            w.key(o, delay=0.3)
        w.key("\r", delay=1.5)
        lines = w.display()
        screen = "\n".join(lines)
        assert w.alive(), "Grep ended the editor"
        return screen, any("/" in line for line in lines)


# @scenario SC-edit-model-56
@pytest.mark.parametrize("seed,text,opts,listed", [
    ("abcd\n", "\\w+", ["\033r"], True),
    ("abcd\n", "", [], False),
    ("foox foo\n", "foo", ["\033w"], True),
    ("foox foo\n", "zzq", [], False),
], ids=["case-insensitive-w", "empty-text", "later-whole-word", "control-absent"])
def test_grep_lists_a_file_by_the_rules_of_find(tmp_path, seed, text, opts, listed):
    screen, found = _grep(tmp_path, seed, text, *opts)
    assert found == listed, screen


# @scenario SC-edit-model-87
def test_grep_of_a_text_that_is_no_expression_says_why(tmp_path):
    with WpeSession(str(tmp_path), "ab\n", filename="t.c", wait=2.0) as w:
        w.key(ALT.FILE, "g", delay=1.2)
        w.key("(", delay=0.8)
        w.key("\033r", delay=0.3)
        w.key("\r", delay=1.5)
        screen = "\n".join(w.display())
        assert "Message" in screen, screen


# @scenario SC-edit-model-87
def test_grep_says_a_line_needed_too_many_steps_and_the_file_was_left_out(tmp_path):
    """A file whose line the search refuses is not taken for a file with no
    occurrence: the list is empty and the sentence says why."""
    with WpeSession(str(tmp_path), RUNAWAY_ROW + "\n", filename="t.c", wait=2.0) as w:
        w.key(ALT.FILE, "g", delay=1.2)
        w.key(RUNAWAY, delay=0.8)
        w.key("\033r", delay=0.3)
        w.key("\033c", delay=0.3)
        w.key("\r", delay=4.0)
        screen = "\n".join(w.display())
        assert w.alive(), "Grep ended the editor"
        assert REFUSED_STEPS in screen, screen


# @scenario SC-edit-model-87
def test_grep_lists_a_file_whose_line_is_a_megabyte_long(tmp_path):
    """The longest line an honest search needs is a hit, not a refusal: a
    megabyte of `ab` repeated, ended by `by`, is found by `(a|b)*y`."""
    seed = "ab" * ((1 << 19) - 1) + "by\n"
    screen, found = _grep(tmp_path, seed, "(a|b)*y", "\033r", "\033c")
    assert found, screen
    assert REFUSED_STEPS not in screen and "too much memory" not in screen, screen


# @scenario SC-edit-model-87
def test_grep_whole_words_lists_a_file_whose_line_has_a_long_run_before_the_word(tmp_path):
    """60000 letters that touch a `b`, then the word `a`: Whole Words is
    decided in one search, so the line is a hit and not "too many steps"."""
    seed = "a" * 60000 + "b a\n"
    screen, found = _grep(tmp_path, seed, "a+", "\033r", "\033c", "\033w")
    assert found, screen
    assert REFUSED_STEPS not in screen, screen


# @scenario SC-edit-model-56
@pytest.mark.parametrize("locale", ["C", "en_US.UTF-8"])
def test_a_range_is_by_character_number_in_every_locale(tmp_path, locale):
    """`[а-ж]` holds ж and not Б, whatever the locale's collation says.  The
    range ends at ж and not at я because the editor folds a typed U+044C to
    U+0479 into keys it does not take as characters (a fault of the editor's
    key table, not of the driver).  The range goes back to `[а-я]` when that
    fault is closed."""
    with EditSession(str(tmp_path), "Бж\n", env_extra={"LC_ALL": locale}) as s:
        assert _change_all(s, "[а-ж]", "Z", ALT_R, ALT_C) == "БZ\n".encode()


# ---- speed ----

# Change All over this many rows of 80 bytes, and the seconds it may take on
# an idle machine (the owner stretches them by XWPE_TEST_WAIT_SCALE).
CHANGE_ALL_ROWS = 100000
CHANGE_ALL_LIMIT_S = 60


# @scenario SC-edit-model-86
def test_change_all_over_a_hundred_thousand_rows_ends_soon(tmp_path):
    """The search is a few percent of the command: Change All "foo" by "bar"
    over 100000 rows of 80 bytes takes seconds, not minutes."""
    rows = ["x" * 36 + " foo " + "y" * 39 for _ in range(CHANGE_ALL_ROWS)]
    seed = "\n".join(rows) + "\n"
    with EditSession(str(tmp_path), seed) as s:
        start = time.monotonic()
        s.send([alt("s"), "r", "f", "o", "o", ALT_N, "b", "a", "r", ALT_P, ALT_A], timeout=120)
        elapsed = time.monotonic() - start
        s.send([ENTER, F2], timeout=120)
        assert s.disk().count(b"bar") == CHANGE_ALL_ROWS
        assert elapsed < gui_owner.scaled(CHANGE_ALL_LIMIT_S), \
            "Change All took %.1f s" % elapsed
