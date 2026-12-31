"""A search backward finds the hits a search forward finds, the last one first.

Backward, `a+` on "aaaa" used to find one letter and `\\s+` one blank of three.
Replace with a prompt, going back from the cursor, then lost the rest: an
earlier hit ran into the text just put in and was dropped.  The hits are now
those Change All takes, from the line's start, none over another.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_search_backward_same_hits.py
"""
import pytest

pytest.importorskip("pyte")

from edit_model.oracle import ENTER, RIGHT, EditSession, alt, ctrl  # noqa: E402

REGEX, BACKWARD, SELECTED = alt("r"), alt("b"), alt("s")
NEW_TEXT, PROMPT, CHANGE_ALL = alt("n"), alt("p"), alt("a")
SHIFT_RIGHT, F3, FIND_PREVIOUS = "\033[1;2C", "\033OR", "\033[1;2R"
MODERN = "[General]\nOptions2 : 25\nKeysNotice : 1\n"      # Shift-F3 is a key of the Modern style alone
AGAIN = ctrl("l")
QUESTION = "Replace this occurrence"
ASKS_AT_MOST = 12


def _find(text, *options):
    return [ctrl("o"), "f"] + list(text) + list(options) + [ENTER]


def _column(d):
    """Where the cursor stands: in front of the hit going back, behind it going forward."""
    return d.win.cursor[1]


# name: (the line, Text to Find, options, how far right the cursor goes, where each hit going back starts)
GOING_BACK = {
    "a run is one hit": ("aaaa", "a+", [REGEX], 4, [0]),
    "blanks": ("x   y", r"\s+", [REGEX], 5, [1]),
    "two runs": ("aaaa bb aaa", "a+", [REGEX], 11, [8, 0]),
    "a plain text over itself": ("aaaaa", "aa", [], 5, [2, 0]),
    "the longer side of a choice": ("foobar", "foobar|bar", [REGEX], 6, [0]),
    "an empty hit behind a run": ("aab", "a*", [REGEX], 3, [3, 0]),
    "the cursor in the middle of a hit": ("aaaa aaaa", "a+", [REGEX], 7, [0]),
}


# @scenario SC-edit-model-90
@pytest.mark.parametrize("name", sorted(GOING_BACK))
def test_find_backward_takes_the_hits_of_a_look_forward(tmp_path, name):
    line, find, options, right, want = GOING_BACK[name]
    with EditSession(str(tmp_path), line + "\n") as s:
        s.send([RIGHT] * right)
        got = [_column(s.send(_find(find, BACKWARD, *options)))]
        for _ in want[1:]:
            got.append(_column(s.send([AGAIN])))
        assert got == want


# @scenario SC-edit-model-90
def test_find_previous_goes_back_over_the_hits_find_showed(tmp_path):
    with EditSession(str(tmp_path), "aaa b aaaa b aa\n", xwperc=MODERN) as s:
        there = [_column(s.send([ctrl("f")] + list("a+") + [REGEX, ENTER]))]
        there += [_column(s.send([F3])) for _ in range(2)]
        back = [_column(s.send([FIND_PREVIOUS])) for _ in range(2)]
        assert there == [3, 10, 15]
        assert back == [6, 0]


# name: (the lines, Text to Find, where the hits start, where they end); an empty hit has one place for both
TURNS = {
    "the start of a line": ("ab\ncd\nef\n", "^", [(0, 0), (1, 0), (2, 0)], [(0, 0), (1, 0), (2, 0)]),
    "the end of a line": ("ab\ncd\nef\n", "$", [(0, 2), (1, 2), (2, 2)], [(0, 2), (1, 2), (2, 2)]),
    "the edges of words": ("ab cd\n", r"\b", [(0, 0), (0, 2), (0, 3), (0, 5)], [(0, 0), (0, 2), (0, 3), (0, 5)]),
    "a letter at the end of its line": ("ab\ncb\nb\n", "b|$", [(0, 1), (1, 1), (2, 0)], [(0, 2), (1, 2), (2, 1)]),
}


# @scenario SC-edit-model-90
@pytest.mark.parametrize("name", sorted(TURNS))
def test_a_search_that_turns_round_leaves_the_hit_it_stands_on(tmp_path, name):
    """Find to the last hit, Find Previous to the first and Find Next to the last again:
    each key goes to another hit, also where the hit has no letters in it."""
    text, find, starts, ends = TURNS[name]
    with EditSession(str(tmp_path), text, xwperc=MODERN) as s:
        there = [s.send([ctrl("f")] + list(find) + [REGEX, ENTER]).win.cursor]
        there += [s.send([F3]).win.cursor for _ in ends[1:]]
        back = [s.send([FIND_PREVIOUS]).win.cursor for _ in starts[1:]]
        again = [s.send([F3]).win.cursor for _ in ends[1:]]
        assert there == ends
        assert back == starts[-2::-1]
        assert again == ends[1:]


# @scenario SC-edit-model-90
def test_find_previous_in_a_selection_takes_the_hits_inside_it(tmp_path):
    """`cababX` reaches out of the block, so it is no hit in either direction and
    does not hide the two letters inside."""
    with EditSession(str(tmp_path), "cababX\n", xwperc=MODERN) as s:
        s.send([SHIFT_RIGHT] * 5)
        there = [_column(s.send([ctrl("f")] + list("cababX|a") + [REGEX, SELECTED, alt("e"), ENTER]))]
        there.append(_column(s.send([F3])))
        assert there == [2, 4]
        assert _column(s.send([FIND_PREVIOUS])) == 1


def _replace_back(s, line, find, new, asking):
    """Replace back from the end of @line; stops at the first question or the report."""
    s.send([RIGHT] * len(line))
    s.send([alt("s"), "r"] + list(find) + [NEW_TEXT] + list(new) + [REGEX, BACKWARD])
    if not asking:
        s.send([PROMPT])
    s.send([CHANGE_ALL])


def _answer(s, answers):
    """Give @answers and then yes until Replace stops asking; how often it asked."""
    asked = 0
    while any(QUESTION in row for row in s.last.screen.values()):
        assert asked < ASKS_AT_MOST, "Replace never stopped asking"
        s.send([answers[asked] if asked < len(answers) else "y"])
        asked += 1
    return asked


def _text(s):
    return s.send([ENTER]).win.disk().decode()


# name: (the line, Text to Find, New Text, the line after, the questions)
CHANGES = {
    "one long run": ("a" * 200, "(a+)", "$1$1", "a" * 400, 1),
    "three runs": ("aaa b aaaa b aa", "(a+)", "$1$1", "aaaaaa b aaaaaaaa b aaaa", 3),
    "what goes in would lengthen the hit before it": ("aab", "ab?", "b", "bb", 2),
    "the same with a group": ("aab", "(a)(b?)", "b$1", "baba", 2),
    "a hit that looks at the text behind it": ("b-b-", r"b\>|-", "x", "xxxx", 4),
    "a hit behind an empty one": ("ab", "^|(a)", "<$1>", "<><a>b", 2),
    "a line of several rows": ("ab" * 700 + " b" * 3, "( b)|(ab)+", "ab$1", "ab" + "ab b" * 3, 4),
}


# @scenario SC-edit-model-91
@pytest.mark.parametrize("asking", [False, True], ids=["at once", "asking"])
@pytest.mark.parametrize("name", sorted(CHANGES))
def test_change_all_backward_takes_every_hit_once(tmp_path, name, asking):
    line, find, new, want, questions = CHANGES[name]
    with EditSession(str(tmp_path), line + "\n") as s:
        _replace_back(s, line, find, new, asking)
        if asking:
            assert _answer(s, []) == questions
        assert _text(s) == want + "\n"


# @scenario SC-edit-model-91
@pytest.mark.parametrize("answers,want", [
    ("yny", "aaaaaa b aaaa b aaaa"),
    ("nyy", "aaaaaa b aaaaaaaa b aa"),
    ("yyn", "aaa b aaaaaaaa b aaaa"),
])
def test_an_occurrence_left_alone_does_not_stop_the_rest(tmp_path, answers, want):
    line = "aaa b aaaa b aa"
    with EditSession(str(tmp_path), line + "\n") as s:
        _replace_back(s, line, "(a+)", "$1$1", True)
        assert _answer(s, answers) == len(answers)
        assert _text(s) == want + "\n"


# @scenario SC-edit-model-91
@pytest.mark.parametrize("asking", [False, True], ids=["at once", "asking"])
def test_a_hit_the_cursor_stands_in_is_not_taken_in_part(tmp_path, asking):
    """The cursor stands in `abXc`: that hit is left, and so is the `b` inside it."""
    with EditSession(str(tmp_path), "b abXc\n") as s:
        s.send([RIGHT] * 4)
        s.send([alt("s"), "r"] + list("abXc|b") + [NEW_TEXT, "Z", REGEX, BACKWARD])
        if not asking:
            s.send([PROMPT])
        s.send([CHANGE_ALL])
        if asking:
            assert _answer(s, []) == 1
        assert _text(s) == "Z abXc\n"
