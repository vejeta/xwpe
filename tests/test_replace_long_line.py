"""Change All in a long line: as quick as the line, and the same as one by one.

A line of many rows is rewritten once.  The reference for what the text must
then hold is the editor's own slow way, Change All with "Prompt on Replace",
which replaces one occurrence at a time and searches the text as it is by
then; each case runs both and compares.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_replace_long_line.py
"""
import re

import pytest

from wpe_driver import ALT, WpeSession, wait_trace

CTRL_U = "\x15"
CTRL_R = "\x12"
END = "\033[F"
ENTER = "\r"
QUESTION = "Replace this occurrence"
ANSWERS_MAX = 80

# Longer than any row, and nothing below is found in it.
FILLER = "## " * 70
# An expression that finds an empty occurrence finds one at every character it
# does not match: these cases take a filler it matches whole.
OWN_FILLER = {"empty-matches": "x" * 210, "empty-to-nothing": "b" * 210}

REGEX = "r"
WORDS = "w"
BACK = "b"
CASE = "c"
SELECTED = "s"

CTRL_K = "\x0b"
RIGHT = "\033[C"
LEFT = "\033[D"
DOWN = "\033[B"

# (name, the text at both ends of the line, Find, New Text, options)
CASES = [
    ("words-same-kind", "foo foofoo foo_ foo. afoo foo", "foo", "ZZZ", WORDS),
    ("words-to-nothing", "foo foo  foo,foo foofoo", "foo", "", WORDS),
    ("words-new-neighbour-is-a-letter", "--- - x- -", "-", "a", WORDS),
    ("words-new-neighbour-is-no-letter", "foo.foo.foo", "foo", "+", WORDS),
    ("words-two-byte-letter", "--- -", "-", "\u00e9", WORDS),
    ("boundary-after-a-sign", "xxx xx", "\\bx", ".", REGEX),
    ("boundary-after-a-letter", "xxx xx", "\\bx", "y", REGEX),
    ("boundary-after-two-byte-letter", "xxx xx", "\\bx", "\u00e9", REGEX),
    ("boundary-after-a-dash", "xxx xx", "\\bx", "\u2014", REGEX),
    ("boundary-after-an-emoji", "xxx xx", "\\bx", "\U0001f600", REGEX),
    ("boundary-ignoring-case", "XxX xX", "\\bx", ".", REGEX),
    ("boundary-case-sensitive", "xXx xx", "\\bx", ".", REGEX + CASE),
    ("boundary-to-nothing", "xxx a.xx", "\\bx", "", REGEX),
    ("no-boundary", "xxxx xxx", "\\Bx", ".", REGEX),
    ("word-start", "aaa aa", "\\<a", "", REGEX),
    ("word-end", "aaa aa", "a\\>", ".", REGEX),
    ("line-start", "aaab aab", "^a", "", REGEX),
    ("line-start-empty", "abc", "^", ">", REGEX),
    ("line-end-empty", "abc", "$", ";", REGEX),
    ("line-end", "baaa", "a$", "", REGEX),
    ("empty-matches", "axxb aa", "x*", "-", REGEX),
    ("empty-to-nothing", "axxb aa", "b*", "", REGEX),
    ("lengths-that-differ", "fo foo fooo ofo", "fo+", "Q", REGEX),
    ("longer", "o oo ooo", "o+", "<o>", REGEX),
    ("utf8", "\u00e9\u00e9 a\u00e9 \u4e00\u00e9", "\u00e9+", "e", REGEX),
    ("back-words", "- --- -x -", "-", "a", WORDS + BACK),
    ("back-words-no-letter", "foo.foo.foo", "foo", "+", WORDS + BACK),
    ("back-boundary", "xxx xx", "x\\b", ".", REGEX + BACK),
    ("back-boundary-letter", "xxx xx", "x\\b", "y", REGEX + BACK),
    ("back-line-end", "baaa", "a$", "", REGEX + BACK),
    ("back-line-end-empty", "abc", "$", ";", REGEX + BACK),
    ("selected-regex", "xxx xx", "\\bx", ".", REGEX + SELECTED),
    ("selected-words", "--- - x- -", "-", "a", WORDS + SELECTED),
]


def _mark_block(s):
    """A block from the second byte of the line to a byte short of its last row's end."""
    for key in (RIGHT, CTRL_K + "b", DOWN * 6, END, LEFT, CTRL_K + "k"):
        s.key(key)


def _dialog(s, find, repl, options, prompt):
    """Fill Search > Replace and press Change All."""
    s.menu(ALT.SEARCH, "r")
    s.key(find)
    s.key("\033n")
    s.key(repl)
    for option in options:
        s.key({REGEX: "\033r", WORDS: "\033w", BACK: "\033b", CASE: "\033c",
               SELECTED: "\033s"}[option])
    if not prompt:
        s.key("\033p")
    s.key("\033a")


def _replaced(tmp_path, line, find, repl, options, prompt):
    """The file after Change All, the count the box says, and after Ctrl-U and Ctrl-R."""
    with WpeSession(str(tmp_path), line) as s:
        if BACK in options:
            s.key(END)
        if SELECTED in options:
            _mark_block(s)
        _dialog(s, find, repl, options, prompt)
        answers = 0
        while QUESTION in "\n".join(s.display()):
            answers += 1
            assert answers <= ANSWERS_MAX, "the question never ends"
            s.key("y")
        shown = "\n".join(s.display())
        counts = re.findall(r"(?:Found|Changed|Replaced)\s+\d+", shown)
        assert counts, shown
        s.key(ENTER)
        text = s.saved_text(lands=False)
        undone = None
        if not prompt:
            s.key(CTRL_U)
            back = s.saved_text(lands=False)
            s.key(CTRL_R)
            undone = (back, s.saved_text(lands=False))
        return text, counts, undone


@pytest.mark.parametrize("name,core,find,repl,options", CASES, ids=[c[0] for c in CASES])
def test_change_all_in_a_long_line_is_as_one_by_one(tmp_path, name, core, find, repl,
                                                    options):
    line = core + " " + OWN_FILLER.get(name, FILLER) + core + "\n"
    for part in ("fast", "slow"):
        (tmp_path / part).mkdir()
    fast, said, undone = _replaced(tmp_path / "fast", line, find, repl, options, False)
    slow, said_slow, _ = _replaced(tmp_path / "slow", line, find, repl, options, True)
    assert fast == slow
    assert said == said_slow
    assert undone == (line, fast), "one Ctrl-U takes it all back, one Ctrl-R puts it again"


HITS = 30000
LINE_BYTES = 1 << 20
BOUND_S = 25.0          # a second or so; one occurrence at a time took a minute


@pytest.mark.parametrize("find,options", [("foo", WORDS), ("fo+", REGEX), ("foo", "")],
                         ids=["whole-words", "regex", "plain"])
def test_change_all_of_many_hits_in_one_line_answers_at_once(tmp_path, find, options):
    unit = ("foo " + "x" * (LINE_BYTES // HITS))[: LINE_BYTES // HITS - 1] + " "
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    with WpeSession(str(tmp_path), unit * HITS + "\n",
                    env_extra={"XWPE_UI_TRACE": trace}) as s:
        _dialog(s, find, "ZZZ", options, False)
        assert wait_trace(s, trace, "work end Change All stopped=0", tmo=BOUND_S), \
            "no answer in %.0f s" % BOUND_S
        s.key(ENTER)
        assert s.saved_text(lands=False) == (unit * HITS).replace("foo", "ZZZ") + "\n"
