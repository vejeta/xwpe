"""Change All against its rule, over many small texts made at random.

The rule: Change All finds every hit in each line as the line stood before it,
from its start to its end, and changes those.  What a replacement put there is
never searched, and neither the width of the window nor the direction changes
which hits there are.  The rule is written out again below in Python (_hits), so
the editor is not compared with itself.  The texts come from a fixed seed: a row
that fails fails again, and its message holds the text.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_change_all_table.py
"""
import random
import re
import unicodedata

import pytest

from edit_model.oracle import EditSession
from test_change_all_long_line import (BACKWARD, CHANGE_ALL, ENTER, GLOBAL, NEW_TEXT, NO_PROMPT,
                                       REDO, REGEX, RIGHT, SHIFT_RIGHT, UNDO, WHOLE_WORDS, at)

CASE = "\033c"
SELECTED = "\033s"
SEED = 20261229
LINES = 24
ROUNDS = 3             # texts for each search and scope, each with another New Text
WIDTHS = (8, 200)      # nearly every line wraps, no line does
REPLACED_BY = ["", "Z", ".", "a", "aba", "<, >", "\u00e9", "\U0001f600", "x a"]

SMALL = ["a", "a", "b", "x", ",", " ", "_", "-"]
WIDE = ["a", "\u00e9", "\u4e2d", "\U0001f600", ",", " "]
MARKED = ["a", "e\u0301", "a\u0301", "b", ",", "e"]

R, W, RW = [REGEX], [WHOLE_WORDS], [REGEX, WHOLE_WORDS]
# (Find, options, what the lines are made of)
SEARCHES = [
    ("a", [], SMALL), ("aa", [], SMALL), ("a,", [], WIDE), ("\u4e2da", [], WIDE), ("e", [], MARKED),
    ("a", W, SMALL), ("-", W, SMALL), ("a", W, WIDE), ("a", W, MARKED), (",", W, WIDE),
    ("a|ab", RW, SMALL), ("a*", RW, SMALL),
    (r"\ba", R, SMALL), (r"a\b", R, SMALL), (r"\Ba", R, SMALL), (r"\<a", R, SMALL),
    (r"a\>", R, SMALL), (r"\b", R, SMALL), (r"\B", R, SMALL), (r"\ba", R, WIDE),
    ("^a", R, SMALL), ("^", R, SMALL), ("$", R, SMALL), ("a$", R, SMALL), ("^a|b", R, SMALL),
    ("^$", R, SMALL), ("a*", R, SMALL), ("x*", R, WIDE), ("a+", R, SMALL), ("a.*b", R, SMALL),
    ("(a|b)", R, SMALL), ("(a)(b)?", R, SMALL), ("[^a]+", R, WIDE), (".", R, MARKED),
    (".", R, WIDE), ("a", R, MARKED), ("b*", R, MARKED), ("\u00e9+", R, WIDE),
    (r"\bab|b", R, SMALL), (r"\Bb|a", R, SMALL), (r"a\b|b", R, SMALL), (r"a\B|\<b", R, SMALL),
    (r"(a)\1", R, SMALL), ("\\Ba|\u00e9", R, WIDE), (r"\b\B|a", R, SMALL), ("$|a", R, SMALL),
]
# The manual names no expression that looks beside a hit but \b, \B, \< and \>.
LOOKS_ASIDE = ["(?<=,)a", "(?<=x)b|a", "a(?=b)", "a(?!b)"]
SCOPES = ["from the start", "from the cursor", "back", "selected"]


def _engine(find, options):
    """The Find text as an expression of Python's, which reads the line as the editor's engine does."""
    word = r"[\w\u0300-\u036f]"
    if REGEX not in options:
        find = re.escape(find)
    find = find.replace(r"\<", r"(?<!\w)(?=\w)").replace(r"\>", r"(?<=\w)(?!\w)")
    if WHOLE_WORDS in options:
        find = "(?<!%s)(?:%s)(?!%s)" % (word, find, word)
    return re.compile(find)


def _place(line, x):
    """Does a letter with its accents start at @x, or the line end there?"""
    return x >= len(line) or not unicodedata.combining(line[x])


def _hits(line, engine, regex, start, end):
    """The hits of the line as it stands, in [start, end], by the rule the manual gives."""
    found, pos, behind = [], start, None
    while pos <= end:
        match = engine.search(line, pos)
        if match is None:
            break
        so, eo = match.span()
        if regex and so != eo:
            while not _place(line, so):
                so -= 1
            while not _place(line, eo):
                eo += 1
        if so > end:
            break
        fits = so >= pos and eo <= end and _place(line, so) and _place(line, eo)
        if fits and not (so == eo == behind):
            found.append((so, eo))
            pos = behind = eo
            continue
        pos = so + 1
        while not _place(line, pos):
            pos += 1
    return found


def _changed(text, engine, regex, new, start, end):
    """The text by the rule, how many hits, and where the first starts and the last ends in it."""
    out, base, count, first, last = [], 0, 0, None, None
    done = 0
    for line in text.split("\n")[:-1]:
        lo, hi = max(start - base, 0), min(end - base, len(line))
        hits = _hits(line, engine, regex, lo, hi) if lo <= hi else []
        copied, made = 0, ""
        for so, eo in hits:
            made += line[copied:so]
            first = done + len(made) if first is None else first
            made += new
            last = done + len(made)
            copied = eo
        made += line[copied:]
        count += len(hits)
        out.append(made + "\n")
        done += len(made) + 1
        base += len(line) + 1
    return "".join(out), count, first, last


def _text(rng, letters):
    """Lines of up to thirty letters, a few of them empty."""
    return "".join("".join(rng.choice(letters) for _ in range(rng.choice((0, 1, 3, 6, 12, 30)))) + "\n"
                   for _ in range(LINES))


def _chars(text, offset):
    """A byte offset of @text as a number of characters."""
    return len(text.encode()[:offset].decode())


def _where(win, text, mark):
    return _chars(text, at(win.lines, *mark))


def _run(folder, width, text, find, new, options, scope, steps):
    """Change All at one window width.  The result, what the rule asks for, and what the box said."""
    folder.mkdir()
    with EditSession(str(folder), text, xwperc="[General]\nMaxColumn : %d\n" % width) as s:
        start, end = 0, len(text)
        if scope in ("from the cursor", "selected"):
            for _ in range(steps[0]):
                s.send([RIGHT])
            start = _where(s.last.win, text, s.last.win.cursor) if steps[0] else 0
        if scope == "selected":
            for _ in range(steps[1]):
                s.send([SHIFT_RIGHT])
            start = _where(s.last.win, text, s.last.win.mb)
            end = _where(s.last.win, text, s.last.win.me)
        if scope == "back":
            for _ in range(sum(steps)):
                s.send([RIGHT])
            end = _where(s.last.win, text, s.last.win.cursor)
        s.send(["\033s"])
        s.send(["r"])
        chosen = {"from the start": [GLOBAL], "back": [BACKWARD], "selected": [SELECTED]}.get(scope, [])
        for key in list(find) + [NEW_TEXT] + list(new) + options + [CASE] + chosen + [NO_PROMPT]:
            s.send([key])
        s.send([CHANGE_ALL])
        said = [int(n) for n in re.findall(r"(?:Found|Changed|Replaced)\s+(\d+)",
                                           "\n".join(s.last.screen.values()))]
        win = s.send([ENTER]).win
        want, count, first, last = _changed(text, _engine(find, options), REGEX in options, new,
                                            start, end)
        got = win.disk().decode()
        assert got == want, "%d columns, from %d to %d:\n%r\ngave\n%r\nand not\n%r" % (
            width, start, end, text, got, want)
        assert set(said) == ({count} if count else set()), "%r for %d hits" % (said, count)
        if count:
            stands = _where(win, got, win.cursor)
            assert stands == (first if scope == "back" else last), "the cursor, in %r" % got
        if want != text:
            assert s.send([UNDO], replay="undo").win.disk().decode() == text, "one Ctrl-U"
            assert s.send([REDO], replay="redo").win.disk().decode() == want, "one Ctrl-R"


@pytest.mark.parametrize("scope", SCOPES)
@pytest.mark.parametrize("number", range(len(SEARCHES)),
                         ids=["%02d %s" % (i, ascii(s[0])) for i, s in enumerate(SEARCHES)])
def test_change_all_changes_the_hits_of_the_text_as_it_stood(tmp_path, number, scope):
    find, options, letters = SEARCHES[number]
    rng = random.Random("%d %d %s" % (SEED, number, scope))
    for new in rng.sample(REPLACED_BY, ROUNDS):
        text = _text(rng, letters)
        steps = (rng.randrange(12), rng.randrange(1, 40))
        for width in WIDTHS:
            folder = tmp_path / ("%d-%d" % (REPLACED_BY.index(new), width))
            _run(folder, width, text, find, new, options, scope, steps)


@pytest.mark.parametrize("find", LOOKS_ASIDE)
def test_an_expression_that_looks_beside_the_hit_is_refused(tmp_path, find):
    text = ",a xb ab\n"
    with EditSession(str(tmp_path), text) as s:
        s.send(["\033s"])
        s.send(["r"])
        for key in list(find) + [NEW_TEXT, "Z", REGEX, NO_PROMPT]:
            s.send([key])
        s.send([CHANGE_ALL])
        assert any("not supported" in row for row in s.last.screen.values())
        assert s.send([ENTER]).win.disk().decode() == text
