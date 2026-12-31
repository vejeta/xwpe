"""A New Text takes the groups of the regular expression.

`$1` to `$9` and `\\1` to `\\9` are what that group took, `$0` is the hit and
`$$` a dollar.  They used to be typed into the text as they stand.  Without
"Regular expression", and for a group the expression does not have, they still
are.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_replace_groups.py
"""
import pytest

pytest.importorskip("pyte")

from edit_model.oracle import END, ENTER, F2, RIGHT, EditSession, alt  # noqa: E402

REGEX, BACKWARD, SELECTED = alt("r"), alt("b"), alt("s")
NEW_TEXT, PROMPT, CHANGE_ALL = alt("n"), alt("p"), alt("a")
WHOLE_WORDS = alt("w")
UNDO, REDO = "\x15", "\x12"
DOWN, SHIFT_RIGHT = "\033[B", "\033[1;2C"
QUESTION = "Replace this occurrence"


def _fill(find, new, *options):
    """The keys that open Replace and fill it; the button is the caller's."""
    return [alt("s"), "r"] + list(find) + [NEW_TEXT] + list(new) + list(options)


def _change_all(s, find, new, *options):
    """Change All without a prompt, its report read; the text of the window."""
    d = s.send(_fill(find, new, PROMPT, *options) + [CHANGE_ALL])
    assert d.ctx == "message", "no report box after Change All: ctx=%s" % d.ctx
    return s.send([ENTER]).win.disk().decode()


# name: (the text, Text to Find, New Text, the text after)
WITH_GROUPS = {
    "two hits on a line": ("ab cd\n", "([a-z])([a-z])", "$2$1", "ba dc\n"),
    "written as in sed": ("ab cd\n", r"([a-z])([a-z])", r"\2\1", "ba dc\n"),
    "the whole hit": ("ab cd\n", "[a-z]+", "<$0>", "<ab> <cd>\n"),
    "a dollar": ("5 7\n", "([0-9])", "$$$1", "$5 $7\n"),
    "a group the expression has not": ("ab\n", "(a)", r"$2\3$1", "$2\\3ab\n"),
    "a backslash written as two": ("ab\n", "(a)", r"\\1", "\\1b\n"),
    "a backslash and then a group": ("ab\n", "(a)", r"\\\1\\$1", "\\a\\ab\n"),
    "a second hit where the first was, at the line's start": ("aab\n", "^(a)|(a)", "$2", "ab\n"),
    "other letters behind the signs": ("ab\n", "(a)", r"$x\n\0$", "$x\\n\\0$b\n"),
    "ten is one and a nought": ("ab\n", "(a)", "$10", "a0b\n"),
    "a group with no part": ("ab\n", "(a)|(b)", "<$1$2>", "<a><b>\n"),
    "a group inside a group": ("a1 b2\n", "(([a-z])([0-9]))", "$3$2$1", "1aa1 2bb2\n"),
    "a repeated group": ("abc;\n", "([a-z])+", "$1", "c;\n"),
    "a class of wide and narrow letters": ("я-a\n", "([aя一])-(.)", "$2-$1", "a-я\n"),
    "letters of several bytes": ("ñandú\n", "(ñ)(.*)(ú)", "$3$2$1", "úandñ\n"),
    "a letter with its accent typed after it": ("e\u0301x\n", "(.)x", "$1$1", "e\u0301e\u0301\n"),
}


# @scenario SC-edit-model-89
@pytest.mark.parametrize("name", sorted(WITH_GROUPS))
def test_change_all_fills_in_the_groups(tmp_path, name):
    seed, find, new, want = WITH_GROUPS[name]
    with EditSession(str(tmp_path), seed) as s:
        assert _change_all(s, find, new, REGEX) == want


# @scenario SC-edit-model-89
@pytest.mark.parametrize("name", sorted(WITH_GROUPS))
def test_replace_asked_at_each_hit_fills_in_the_groups(tmp_path, name):
    """The same texts by the other way: a question at each hit, and a yes."""
    seed, find, new, want = WITH_GROUPS[name]
    with EditSession(str(tmp_path), seed) as s:
        d = s.send(_fill(find, new, REGEX) + [CHANGE_ALL])
        yes = 0
        while any(QUESTION in row for row in d.screen.values()):
            yes += 1
            assert yes < 10, "Replace never stopped asking"
            d = s.send(["y"])
        assert yes, "Replace asked nothing"
        assert s.send([ENTER]).win.disk().decode() == want


# @scenario SC-edit-model-89
def test_ok_replaces_one_hit_and_undo_and_redo_go_with_it(tmp_path):
    with EditSession(str(tmp_path), "ab cd\n") as s:
        s.send(_fill("([a-z])([a-z])", "$2$1", REGEX, PROMPT) + [ENTER])
        assert s.send([ENTER]).win.disk() == b"ba cd\n"
        assert s.send([UNDO], replay="undo").win.disk() == b"ab cd\n"
        assert s.send([REDO], replay="redo").win.disk() == b"ba cd\n"
        s.send([F2])
        assert s.disk() == b"ba cd\n"


# @scenario SC-edit-model-89
def test_change_all_is_one_undo(tmp_path):
    with EditSession(str(tmp_path), "ab cd\nef\n") as s:
        assert _change_all(s, "([a-z])([a-z])", "$2-$1", REGEX) == "b-a d-c\nf-e\n"
        assert s.send([UNDO], replay="undo").win.disk() == b"ab cd\nef\n"
        assert s.send([REDO], replay="redo").win.disk() == b"b-a d-c\nf-e\n"


# @scenario SC-edit-model-89
def test_without_a_regular_expression_the_new_text_is_as_typed(tmp_path):
    with EditSession(str(tmp_path), "a b a\n") as s:
        assert _change_all(s, "a", r"$1\1$$$0") == "$1\\1$$$0 b $1\\1$$$0\n"


# @scenario SC-edit-model-89
def test_whole_words_do_not_move_the_numbers(tmp_path):
    with EditSession(str(tmp_path), "ab abc ab\n") as s:
        assert _change_all(s, "(a)(b)", "$2$1", REGEX, WHOLE_WORDS) == "ba abc ba\n"


# @scenario SC-edit-model-89
def test_back_from_cursor_fills_in_each_hits_own_groups(tmp_path):
    with EditSession(str(tmp_path), "a1 b2 c3\n") as s:
        s.send([END])
        assert _change_all(s, "([a-z])([0-9])", "$2$1", REGEX, BACKWARD) == "1a 2b 3c\n"


# @scenario SC-edit-model-89
def test_a_selection_is_the_scope(tmp_path):
    with EditSession(str(tmp_path), "a1 b2 c3\n") as s:
        s.send([RIGHT] * 3 + [SHIFT_RIGHT] * 2)
        s.send(_fill("([a-z])([0-9])", "$2$1", REGEX, PROMPT))
        d = s.send([SELECTED, CHANGE_ALL])
        assert d.ctx == "message", "no report box: ctx=%s" % d.ctx
        assert s.send([ENTER]).win.disk() == b"a1 2b c3\n"


# @scenario SC-edit-model-89
@pytest.mark.parametrize("asking", [False, True], ids=["change-all", "one"])
def test_groups_longer_than_a_row_fill_the_rows_below(tmp_path, asking):
    """A line of several rows, its two halves changed over: the hit, the groups
    and what goes in are each longer than a row, and it is still one line."""
    left, right = "l" * 700, "r" * 900
    with EditSession(str(tmp_path), "%s=%s;\nend\n" % (left, right)) as s:
        s.send(_fill("(l+)=(r+)", "$2=$1=$2", REGEX, PROMPT))
        s.send([ENTER if asking else CHANGE_ALL])
        want = "%s=%s=%s;\nend\n" % (right, left, right)
        assert s.send([ENTER]).win.disk().decode() == want
        undone = s.send([UNDO], replay="undo").win.disk().decode()
        assert undone == "%s=%s;\nend\n" % (left, right)
