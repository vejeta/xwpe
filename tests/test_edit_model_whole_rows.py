"""A block that is whole rows of one line, moved and copied to every place of
that line and of the lines beside it.

Every run of the line's rows, from one to all, ended at the last row's end
and at the start of the row below, goes to the start, the middle and the end
of each row of the line and of the line above and below.  The text after it
is the one byte arithmetic gives: the block's bytes go in at the cursor, a
move takes them from where they were, and no other byte changes.  No model of
the editor is asked.  Ctrl-U gives the rows back each time, so one session
runs them all.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

STYLE = keymap.STYLE_OLD
XWPERC = "[General]\nMaxColumn : 20\n"
WORDS = "one two three four five six seven eight nine ten eleven twelve"
# name: (the text, how many rows the line in the middle has)
TEXTS = {
    "words": ("above\n%s\nbelow\n" % WORDS, 4),
    "full-rows": ("above\n%s\nbelow\n" % ("abcdefghijklmnopqrstuvwxy" * 2), 3),
    "one-row": ("above\none two\nbelow\n", 1),
    "beside-wrapped-lines": ("%s\naa bb cc dd ee ff gg hh\n%s\n" % (WORDS[:33], WORDS[:33]), 2),
    "two-byte-letters": ("above\n%s\nbelow\n" % ("é ü ñ " * 8), 4),
}


def _text(lines):
    return b"".join(d + (b"\n" if e == "H" else b"") for e, d in lines)


def _offset(lines, y, x):
    return len(_text(lines[:y])) + x


def _middle(row):
    """A column inside the row, between two characters."""
    return len(bytes(row)[:len(row) // 2].decode("utf-8", errors="ignore").encode())


def _cases(lines, first, n):
    """(begin, end, place), each a row and a column."""
    for a in range(first, first + n):
        for b in range(a, first + n):
            for end in ((b, len(lines[b][1])), (b + 1, 0)):
                for y in range(max(0, first - 1), first + n + 1):
                    for x in sorted({0, _middle(lines[y][1]), len(lines[y][1])}):
                        yield (a, 0), end, (y, x)


def _go(session, lines, y, x):
    row = lines[y][1]
    names = ["file_start"] + ["down"] * y
    if x == len(row):
        names.append("end")
    else:
        names += ["home"] + ["right"] * len(row[:x].decode())
    for name in names:
        win = session.send(keymap.keys_for(STYLE, name)).win
    assert win.cursor == (y, x), "the cursor is not at %r but at %r" % ((y, x), win.cursor)


def _want(text, begin, end, at, move):
    """The text a move or a copy of its bytes [begin, end) to @at gives; a
    place inside the block, and for a move one at its ends, changes nothing."""
    if begin < at < end or (move and begin <= at <= end):
        return text
    block = text[begin:end]
    if not move:
        return text[:at] + block + text[at:]
    if at <= begin:
        return text[:at] + block + text[at:begin] + text[end:]
    return text[:begin] + text[end:at] + block + text[at:]


@pytest.mark.parametrize("command", ["block_move", "block_copy"])
@pytest.mark.parametrize("name", sorted(TEXTS))
# @scenario SC-edit-model-26
def test_whole_rows_of_a_line_go_to_every_place_of_it_and_beside_it_with_no_byte_lost(tmp_path, name, command):
    body, n = TEXTS[name]
    wrong, ran = [], 0
    with EditSession(str(tmp_path), body, filename="t.txt", xwperc=XWPERC) as s:
        lines = s.send(keymap.keys_for(STYLE, "file_start")).win.lines
        first = next(y for y in range(1, len(lines)) if lines[y - 1][0] == "H")
        assert [e for e, _d in lines[first:first + n]] == ["S"] * (n - 1) + ["H"], lines
        text = _text(lines)
        for begin, end, place in _cases(lines, first, n):
            _go(s, lines, *begin)
            s.send(keymap.keys_for(STYLE, "block_begin"))
            _go(s, lines, *end)
            s.send(keymap.keys_for(STYLE, "block_end"))
            _go(s, lines, *place)
            before = s.last.win.ud
            win = s.send(keymap.keys_for(STYLE, command)).win
            ran += 1
            want = _want(text, _offset(lines, *begin), _offset(lines, *end), _offset(lines, *place),
                         command == "block_move")
            if place == begin or (place[0] == end[0] - 1 and lines[place[0]][0] == "S" and place[1] > 0
                                  and _offset(lines, *place) == _offset(lines, *end)):
                want = text         # the cursor shows on the block, at its first character or at the end of its
                #                     last wrapped row: refused, a copy too
            if _text(win.lines) != want:
                wrong.append("%r to %r at %r: %r" % (begin, end, place, win.lines))
            if win.ud != before:
                win = s.send(keymap.keys_for(STYLE, "undo")).win
            if win.lines != lines:
                wrong.append("%r to %r at %r, after Ctrl-U: %r" % (begin, end, place, win.lines))
                break
    assert ran, "no case ran"
    assert not wrong, "%d of %d wrong; the first: %s" % (len(wrong), ran, wrong[0])
