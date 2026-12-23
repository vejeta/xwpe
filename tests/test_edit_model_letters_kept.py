"""The letters of a text are the same before and after a block move, a block
copy and a block delete with its Undo, over many blocks, targets and widths.

A text that comes out in another order, or with a letter lost or doubled, is a
loss for the user whatever the rows look like afterwards.  A move keeps the
multiset of the bytes of the file; a copy adds the block's; a delete takes the
block's away and its Undo gives the file back.  The text is read as the file
holds it (soft rows joined), so a line that wraps another way is no change.
"""
import collections

import pytest

pytest.importorskip("pyte")

from edit_model.oracle import DOWN, EditSession, ESC, HOME, RIGHT, ctrl  # noqa: E402

WORDS = " ".join("w%03d" % i for i in range(40))
SEED = ("head\n" + WORDS + "\nmid one\n  mid two\n" + WORDS[::-1] + "\ntail end\nlast\n")
WIDTHS = (40, 60, 118)
# (row, column) of the block's begin and end, as the window shows rows
BLOCKS = (((0, 0), (2, 3)), ((1, 5), (2, 4)), ((1, 0), (3, 0)), ((2, 2), (2, 7)),
          ((3, 2), (5, 3)), ((4, 0), (6, 2)))
TARGETS = ((0, 2), (1, 10), (2, 0), (3, 3), (4, 30), (5, 1), (6, 0), (7, 2))
TOP_OF_TEXT = ESC + ctrl("a")


def _goto(row, col):
    return [TOP_OF_TEXT] + [DOWN] * row + [HOME] + [RIGHT] * col


def _file_bytes(win):
    return b"".join(data + (b"\n" if end == "H" else b"") for end, data in win.lines)


def _letters(data):
    return collections.Counter(data)


# One row starts 6 blocks x 8 targets x 3 commands = 144 editors, about 0.05 s
# each on an idle machine (6 s a row) and 1.5 s each on a busy one: 144 x 1.5 s.
ROW_BUDGET_S = 216


@pytest.mark.wpe_row_budget(ROW_BUDGET_S)
@pytest.mark.parametrize("width", WIDTHS)
def test_a_move_a_copy_and_a_delete_keep_the_letters(tmp_path, width):
    rc = "[General]\nMaxColumn : %d\n" % width
    failures = []
    for begin, end in BLOCKS:
        for target in TARGETS:
            for what in ("move", "copy", "delete"):
                with EditSession(str(tmp_path), SEED, filename="t.txt", xwperc=rc) as s:
                    before = _file_bytes(s.last.win)
                    s.send(_goto(*begin) + [ctrl("k"), "b"] + _goto(*end) + [ctrl("k"), "k"])
                    marked = s.last.win
                    if marked.mb == marked.me:
                        continue
                    block = _block_bytes(marked)
                    if what == "delete":
                        after = _file_bytes(s.send([ctrl("k"), "y"]).win)
                        want = _letters(before) - _letters(block)
                        back = _file_bytes(s.send([ctrl("u")], replay="undo").win)
                        if back != before:
                            # the text Ctrl-U left, and whether it is the one the delete
                            # left (a Ctrl-U that never arrived) or a third one
                            failures.append((what, begin, end, "undo gave another text",
                                             "the same as after the delete" if back == after
                                             else "a third text", marked.mb, marked.me))
                    else:
                        after = _file_bytes(s.send(_goto(*target)
                                                   + [ctrl("k"), "v" if what == "move" else "c"]).win)
                        want = _letters(before) + (_letters(block) if what == "copy" else _letters(b""))
                        if after == before:
                            continue        # a drop inside the block itself is refused
                    if _letters(after) != want:
                        failures.append((what, begin, end, target, "letters differ"))
    assert failures == [], failures[:5]


def _block_bytes(win):
    """The bytes the window's block marks, from the dump's rows."""
    (by, bx), (ey, ex) = win.mb, win.me
    out = bytearray()
    for y in range(by, ey + 1):
        end, data = win.lines[y]
        lo = bx if y == by else 0
        hi = ex if y == ey else len(data)
        out += data[lo:hi]
        if y != ey and end == "H":
            out += b"\n"
    return bytes(out)
