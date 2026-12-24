"""The ten markers and Undo: a marker follows its text through a change, comes
back with the text an Undo or Redo brings back, and a marker the user set
since is not moved by it."""
import pytest
from test_editing_commands import (CTRL_K, CTRL_O, CTRL_U, CTRL_Y, CTRL_R, DOWN, UP, HOME,
                                   RIGHT, ENTER, BACKSPACE, F2, SHIFT_RIGHT)
from wpe_driver import WpeSession

SEED = "".join("%s%s%s\n" % (c * 3, "-", chr(ord(c) - 32) * 3) for c in "abcdefgh")
# aaa-AAA / bbb-BBB / ...
DELETE = "\033[3~"
SHIFT_DOWN = "\033[1;2B"


def typing_replaces(tmp_path, columns=None):
    """Options2 1177 makes a typed key replace the selection; @columns is
    Max. Columns."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True, exist_ok=True)
    text = "[General]\nOptions2 : 1177\n"
    if columns:
        text += "MaxColumn : %d\n" % columns
    (config / "xwperc").write_text(text)


def goto(s, y, x):
    s.key(CTRL_K, "9", delay=0.1)
    for _ in range(9):
        s.key(UP, delay=0.04)
    s.key(HOME, delay=0.05)
    for _ in range(y):
        s.key(DOWN, delay=0.04)
    for _ in range(x):
        s.key(RIGHT, delay=0.04)


def mark(s, n, y, x):
    goto(s, y, x)
    s.key(CTRL_K, str(n), delay=0.1)


def where(s, n, base):
    """The offset in the text @base where marker n stands (Z typed there, then undone)."""
    s.key(CTRL_K, "h", delay=0.2)        # no block: a typed Z must not replace a selection
    s.key(CTRL_O, str(n), delay=0.3)
    s.key("Z", delay=0.3)
    t = s.saved_text(F2)
    s.key(CTRL_U, delay=0.4)
    assert t.replace("Z", "", 1) == base, (t, base)
    return t.index("Z")


def off(text, y, x):
    return sum(len(r) for r in text.splitlines(True)[:y]) + x


def block(s, y1, x1, y2, x2):
    goto(s, y1, x1)
    s.key(CTRL_K, "b", delay=0.1)
    goto(s, y2, x2)
    s.key(CTRL_K, "k", delay=0.1)


# @scenario SC-markers-follow-02
@pytest.mark.parametrize("name,blk,m", [
    ("in-row", (2, 1, 2, 6), (2, 4)),
    ("first-row-of-partial", (1, 2, 3, 2), (1, 5)),
    ("middle-row", (1, 2, 3, 2), (2, 4)),
    ("last-row-of-partial", (1, 2, 3, 2), (3, 1)),
    ("tail-kept", (1, 2, 3, 2), (3, 5)),
    ("whole-rows", (1, 0, 3, 0), (2, 4)),
])
def test_block_delete_undo_puts_a_marker_back_on_its_character(tmp_path, name, blk, m):
    with WpeSession(str(tmp_path), SEED) as s:
        mark(s, 1, *m)
        block(s, *blk)
        s.key(CTRL_K, "y", delay=0.4)
        cut = SEED[:off(SEED, *blk[:2])] + SEED[off(SEED, *blk[2:]):]
        assert s.saved_text(F2) == cut
        s.key(CTRL_U, delay=0.5)
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        want = off(SEED, *m)
        assert got == want, "after Undo %d, wanted %d" % (got, want)


# @scenario SC-markers-follow-02
@pytest.mark.parametrize("name,blk,m", [
    ("first-row-of-partial", (1, 2, 3, 2), (1, 5)),
    ("middle-row", (1, 2, 3, 2), (2, 4)),
    ("whole-rows", (1, 0, 3, 0), (2, 4)),
])
def test_block_delete_undo_redo_undo_keeps_the_marker(tmp_path, name, blk, m):
    with WpeSession(str(tmp_path), SEED) as s:
        mark(s, 1, *m)
        block(s, *blk)
        s.key(CTRL_K, "y", delay=0.4)
        s.key(CTRL_U, delay=0.4)
        s.key(CTRL_R, delay=0.4)
        s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        assert got == off(SEED, *m), (got, off(SEED, *m))


# @scenario SC-markers-follow-02
def test_a_marker_set_anew_after_the_delete_is_not_taken_back(tmp_path):
    with WpeSession(str(tmp_path), SEED) as s:
        mark(s, 1, 4, 2)
        goto(s, 4, 0)
        s.key(CTRL_Y, delay=0.3)
        mark(s, 1, 0, 3)
        s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        assert got == off(SEED, 0, 3), (got, "old place is", off(SEED, 4, 2))


# @scenario SC-markers-follow-02
def test_a_marker_set_anew_after_a_deletion_in_a_row_is_not_taken_back(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.txt") as s:
        mark(s, 1, 2, 3)
        goto(s, 2, 1)
        for _ in range(4):
            s.key(DELETE, delay=0.15)
        mark(s, 1, 0, 2)
        for _ in range(4):
            if s.saved_text(F2) == SEED:
                break
            s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        assert got == off(SEED, 0, 2), (got, "old place is", off(SEED, 2, 3))


# @scenario SC-markers-follow-01
def test_row_with_a_marker_among_equal_rows_deleted_above(tmp_path):
    text = "x\nx\nx\nx\ny\nx\n"
    with WpeSession(str(tmp_path), text) as s:
        mark(s, 1, 3, 1)
        goto(s, 1, 0)
        s.key(CTRL_Y, delay=0.3)
        after = "x\nx\nx\ny\nx\n"
        assert where(s, 1, after) == off(after, 2, 1)


# @scenario SC-markers-follow-02
def test_backspaced_character_comes_back_under_its_marker(tmp_path):
    with WpeSession(str(tmp_path), SEED) as s:
        mark(s, 1, 2, 2)
        goto(s, 2, 5)
        s.key(BACKSPACE, BACKSPACE, BACKSPACE, BACKSPACE, delay=0.2)
        for _ in range(4):
            s.key(CTRL_U, delay=0.4)
            if s.saved_text(F2) == SEED:
                break
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        assert got == off(SEED, 2, 2), (got, off(SEED, 2, 2))


# @scenario SC-markers-follow-02
def test_a_word_deleted_with_a_marker_in_it_and_undone(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.txt") as s:
        mark(s, 1, 2, 3)
        goto(s, 2, 1)
        for _ in range(4):
            s.key(DELETE, delay=0.15)
        for _ in range(4):
            if s.saved_text(F2) == SEED:
                break
            s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        assert got == off(SEED, 2, 3), got - off(SEED, 2, 3)


# @scenario SC-markers-follow-02
@pytest.mark.parametrize("key", ["k", "\t", "zz"])
def test_replaced_selection_undone_puts_the_marker_back(tmp_path, key):
    typing_replaces(tmp_path)
    with WpeSession(str(tmp_path), SEED, filename="t.txt") as s:
        mark(s, 1, 2, 2)
        goto(s, 2, 2)
        s.key(SHIFT_RIGHT, SHIFT_RIGHT, delay=0.1)
        s.key(key, delay=0.3)
        assert s.saved_text(F2) != SEED, "the key replaced nothing"
        s.key(CTRL_U, delay=0.4)
        for _ in range(3):
            if s.saved_text(F2) == SEED:
                break
            s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == SEED
        got = where(s, 1, SEED)
        assert got == off(SEED, 2, 2), ("after undo", got - off(SEED, 2, 2))


# @scenario SC-markers-follow-01
def test_enter_on_the_empty_last_row_leaves_a_marker_at_the_end_above(tmp_path):
    text = "one\nx{\n\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        mark(s, 1, 1, 2)
        goto(s, 2, 0)
        s.key(ENTER, delay=0.3)
        after = s.saved_text(F2)
        got = where(s, 1, after)
        assert got == off(text, 1, 2), (after, got)


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("name", ["t.txt", "t.c"])
def test_enter_over_a_selected_line_break_keeps_the_marker_on_its_first_byte(tmp_path, name):
    text = "one\nx{\n\n"
    typing_replaces(tmp_path)
    with WpeSession(str(tmp_path), text, filename=name) as s:
        mark(s, 1, 1, 2)
        goto(s, 1, 2)
        s.key(SHIFT_RIGHT, delay=0.1)
        s.key(ENTER, delay=0.3)
        after = s.saved_text(F2)
        got = where(s, 1, after)
        assert got == off(text, 1, 2), (after, got)


# @scenario SC-markers-follow-01
def test_enter_on_an_empty_middle_row_leaves_a_marker_at_the_end_above(tmp_path):
    text = "one\nx{\n\nlast\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        mark(s, 1, 1, 2)
        goto(s, 2, 0)
        s.key(ENTER, delay=0.3)
        after = s.saved_text(F2)
        got = where(s, 1, after)
        assert got == off(text, 1, 2), (after, got)


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("key", ["k", "\t"], ids=["k", "tab"])
@pytest.mark.parametrize("row,count", [("xy", 1), ("xyz", 2), ("x\u00e9", 1), ("x\u00e9w", 1)],
                         ids=["ascii-end", "two-end", "wide-end", "wide-mid"])
def test_a_selection_typed_over_keeps_the_marker_on_its_first_byte(tmp_path, row, count, key):
    seed = "one\n%s\nlast\n" % row
    typing_replaces(tmp_path)
    with WpeSession(str(tmp_path), seed, filename="t.txt") as s:
        mark(s, 1, 1, 1)
        goto(s, 1, 1)
        for _ in range(count):
            s.key(SHIFT_RIGHT, delay=0.1)
        s.key(key, delay=0.3)
        text = s.saved_text(F2)
        assert text != seed, "the key replaced nothing"
        s.key(CTRL_O, "1", delay=0.3)
        s.key("Z", delay=0.3)
        t = s.saved_text(F2)
        assert t.index("Z") - off(text, 1, 1) == 0, (text, t)


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("key", ["k", ENTER], ids=["k", "enter"])
@pytest.mark.parametrize("rows", [1, 2], ids=["one-row", "two-rows"])
def test_rows_selected_and_typed_over_keep_the_marker_on_their_first_byte(tmp_path, rows, key):
    seed = "aaa\nbbb\nccc\nddd\n"
    typing_replaces(tmp_path)
    with WpeSession(str(tmp_path), seed, filename="t.txt") as s:
        mark(s, 1, 1, 0)
        goto(s, 1, 0)
        for _ in range(rows):
            s.key(SHIFT_DOWN, delay=0.1)
        s.key(key, delay=0.3)
        text = s.saved_text(F2)
        assert text != seed, "the key replaced nothing"
        s.key(CTRL_O, "1", delay=0.3)
        s.key("Z", delay=0.3)
        t = s.saved_text(F2)
        assert t.index("Z") - off(text, 1, 0) == 0, (text, t)


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("over", [0, 1], ids=["insert", "overwrite"])
@pytest.mark.parametrize("key", ["k", "\t"], ids=["k", "tab"])
@pytest.mark.parametrize("row", ["xy", "x\u00e9"], ids=["ascii", "wide"])
def test_a_selection_typed_over_in_each_mode_keeps_the_marker(tmp_path, row, key, over):
    typing_replaces(tmp_path)
    seed = "one\n%s\nlast\n" % row
    with WpeSession(str(tmp_path), seed, filename="t.txt") as s:
        mark(s, 1, 1, 1)
        goto(s, 1, 1)
        s.key(SHIFT_RIGHT, delay=0.1)
        if over:
            s.key("\033[2~", delay=0.2)
        s.key(key, delay=0.3)
        text = s.saved_text(F2)
        if over:
            s.key("\033[2~", delay=0.2)
        s.key(CTRL_O, "1", delay=0.3)
        s.key("Z", delay=0.3)
        t = s.saved_text(F2)
        assert t.index("Z") - off(text, 1, 1) == 0, (text, t)


CTRL_T = "\x14"


# @scenario SC-markers-follow-02
def test_the_last_deleted_line_gets_its_markers_back(tmp_path):
    text = "ab\ncd\nef\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        for n, x in ((1, 0), (2, 1), (3, 2)):
            mark(s, n, 2, x)
        goto(s, 2, 0)
        s.key(CTRL_Y, delay=0.3)
        s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == text
        for n, x in ((1, 0), (2, 1), (3, 2)):
            assert where(s, n, text) == off(text, 2, x), n


# @scenario SC-markers-follow-02
def test_undo_of_a_removed_break_beside_an_empty_row_keeps_the_markers(tmp_path):
    text = "a\n\n\nb\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        mark(s, 1, 2, 0)
        goto(s, 1, 0)
        s.key(DELETE, delay=0.3)
        s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == text
        assert where(s, 1, text) == off(text, 2, 0)


# @scenario SC-markers-follow-02
def test_redo_of_enter_pushes_on_the_marker_the_enter_pushed(tmp_path):
    text = "a\n\n\nb\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        mark(s, 1, 0, 1)
        goto(s, 0, 1)
        s.key(ENTER, delay=0.3)
        after = s.saved_text(F2)
        want = where(s, 1, after)
        s.key(CTRL_U, delay=0.4)
        s.key(CTRL_R, delay=0.4)
        assert s.saved_text(F2) == after
        assert where(s, 1, after) == want


# @scenario SC-markers-follow-02
def test_a_marker_set_at_the_place_a_deletion_left_is_the_users(tmp_path):
    text = "abcdef\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        mark(s, 1, 0, 3)
        goto(s, 0, 1)
        for _ in range(3):
            s.key(DELETE, delay=0.15)
        s.key(CTRL_K, "1", delay=0.2)
        for _ in range(3):
            s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == text
        assert where(s, 1, text) == 1


# @scenario SC-markers-follow-02
def test_undo_of_a_deleted_word_before_an_empty_row_keeps_the_marker(tmp_path):
    text = "ab\n\ncd\n"
    with WpeSession(str(tmp_path), text, filename="t.txt") as s:
        mark(s, 1, 0, 0)
        goto(s, 0, 0)
        s.key(CTRL_T, delay=0.3)
        s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == text
        assert where(s, 1, text) == 0


SHIFT_LEFT = "\033[1;2D"
WRAPPED = "aa bbbb cccc dddd eeee\n"


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("key", ["k", "\u00e9"], ids=["k", "e-acute"])
def test_a_typed_key_that_wraps_the_row_leaves_the_marker_on_its_first_byte(tmp_path, key):
    typing_replaces(tmp_path, columns=20)
    with WpeSession(str(tmp_path), WRAPPED, filename="t.txt") as s:
        mark(s, 1, 0, 15)
        goto(s, 0, 15)
        for _ in range(4):
            s.key(SHIFT_RIGHT, delay=0.1)
        s.key(key, delay=0.3)
        after = s.saved_text(F2)
        assert after != WRAPPED, "the key replaced nothing"
        assert where(s, 1, after) == 15
        s.key(CTRL_U, delay=0.4)
        assert s.saved_text(F2) == WRAPPED
        assert where(s, 1, WRAPPED) == 15


# @scenario SC-markers-follow-01
def test_typing_over_a_selection_that_starts_at_the_end_of_a_soft_row_goes_on(tmp_path):
    typing_replaces(tmp_path, columns=20)
    with WpeSession(str(tmp_path), WRAPPED, filename="t.txt") as s:
        goto(s, 0, 18)
        for _ in range(5):          # the first only crosses from the end of the row to the next
            s.key(SHIFT_RIGHT, delay=0.1)
        s.key("k", delay=0.3)
        assert s.saved_text(F2) == WRAPPED[:18] + "k" + WRAPPED[22:]


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("m,want", [((3, 2), (1, 2)), ((3, 5), (1, 5)), ((2, 4), (1, 2)), ((4, 1), (2, 1))],
                         ids=["at-the-end", "behind-the-end", "inside", "below"])
def test_a_block_over_rows_deleted_takes_the_marker_behind_it_up_with_its_text(tmp_path, m, want):
    """The block from (1, 2) to (3, 2) goes: what stood behind it on its last row comes up to the first, and a marker
    there with it, not to the start of the line below; one inside stands where the block was."""
    after = SEED[:off(SEED, 1, 2)] + SEED[off(SEED, 3, 2):]
    with WpeSession(str(tmp_path), SEED, filename="t.txt") as s:
        mark(s, 1, *m)
        block(s, 1, 2, 3, 2)
        s.key(CTRL_K, "y", delay=0.4)
        assert s.saved_text(F2) == after
        assert where(s, 1, after) == off(after, *want)


# @scenario SC-markers-follow-01
@pytest.mark.parametrize("key", ["k", ENTER], ids=["k", "enter"])
def test_a_selection_made_backwards_and_typed_over_keeps_the_marker(tmp_path, key):
    seed = "abcdef\n"
    typing_replaces(tmp_path)
    with WpeSession(str(tmp_path), seed, filename="t.txt") as s:
        mark(s, 1, 0, 3)
        goto(s, 0, 5)
        for _ in range(3):
            s.key(SHIFT_LEFT, delay=0.1)
        s.key(key, delay=0.3)
        after = s.saved_text(F2)
        assert after != seed, "the key replaced nothing"
        assert where(s, 1, after) == 2
