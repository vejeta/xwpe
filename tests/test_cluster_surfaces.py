"""A letter and its accent take one cell wherever a column is counted.

test_beautify_lays_out_accents_as_it_lays_out_letters
test_more_accented_letters_than_the_screen_can_hold_are_told_of_once

Run: WPE_BIN=$PWD/wpe pytest tests/test_cluster_surfaces.py
"""
import pytest

from edit_model.oracle import alt
from wpe_driver import WpeSession

BEAUTIFY = ["\x0f", "b", alt("g"), alt("e"), alt("o")]   # Run > Beautify
SAVE = ["\033OQ"]                                        # F2
NFD_E = "e\u0301"
# Text behind which a line's later columns are counted; %s is `e` or NFD_E.
SHAPES = {
    "brace_after_text": "f(){\nif (\"%s%s%s\") { x = 1;\ny = 2;\n}\n}\n",
    "label_and_brace": "f(){\nswitch (c) {\ncase '%s': { z(\"%s%s\"); {\n"
                       "w = 1;\n}\n}\n}\n}\n",
    "two_braces": "f(){\nint %s%s%s[] = { { 1,\n2 },\n{ 3 } };\n}\n",
}


def _beautified(tmp_path, text):
    with WpeSession(str(tmp_path), text, filename="t.c") as w:
        w.key(*BEAUTIFY, delay=0.6)
        w.key(*SAVE, delay=0.6)
        assert w.alive(), "\n".join(w.display())
        with open(tmp_path / "t.c", "rb") as fh:
            return fh.read().decode("utf-8")


@pytest.mark.parametrize("shape", sorted(SHAPES))
def test_beautify_lays_out_accents_as_it_lays_out_letters(tmp_path, shape):
    """Beautify gives a file with accents typed after their letters the
    layout it gives the same file with plain letters."""
    made = {}
    for name, letter in (("plain", "e"), ("accented", NFD_E)):
        folder = tmp_path / name
        folder.mkdir()
        made[name] = _beautified(folder, SHAPES[shape].replace("%s", letter))
    got = made["accented"].replace(NFD_E, "e").split("\n")
    assert got == made["plain"].split("\n"), got


# More different letters with two marks than the screen's store holds (65536),
# in lines and a terminal large enough to show them in a few pages.
STORE_HOLDS = 65536
LETTERS_A_LINE = 100
TALL_COLS, TALL_ROWS = 110, 60
LINES = STORE_HOLDS // LETTERS_A_LINE + 2 * TALL_ROWS
FIRST_MARK, MARKS = 0x300, 64
PAGE_DOWN = "\033[6~"
MARKS_LOST = "show without accents now"
TRACE_NAME = "ui.trace"


def _nth_letter(n):
    """The n-th of many different letters: a base and two marks."""
    return (chr(ord("a") + n // (MARKS * MARKS))
            + chr(FIRST_MARK + n // MARKS % MARKS)
            + chr(FIRST_MARK + n % MARKS))


def test_more_accented_letters_than_the_screen_can_hold_are_told_of_once(tmp_path):
    """Past its store the screen shows a new letter without its accents.  The
    user is told so in a box, once, and the file he saves has them all."""
    text = "".join(
        "".join(_nth_letter(line * LETTERS_A_LINE + i)
                for i in range(LETTERS_A_LINE)) + "\n"
        for line in range(LINES))
    trace = tmp_path / TRACE_NAME
    with WpeSession(str(tmp_path), text, filename="t.txt",
                    cols=TALL_COLS, rows=TALL_ROWS,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        assert not any(MARKS_LOST in row for row in w.display()), \
            "told before anything was lost"
        for _ in range(LINES // (TALL_ROWS // 2)):
            w.key(PAGE_DOWN, delay=0.1)
            if any(MARKS_LOST in row for row in w.display()):
                break
        assert any(MARKS_LOST in row for row in w.display()), \
            "\n".join(w.display())
        w.key("\r", delay=0.5)
        for _ in range(3):
            w.key(PAGE_DOWN, delay=0.2)
        assert not any(MARKS_LOST in row for row in w.display()), \
            "\n".join(w.display())
        w.key("Z", delay=0.3)
        w.key(*SAVE, delay=0.6)
        assert w.alive()
    saved = (tmp_path / "t.txt").read_text(encoding="utf-8")
    assert "Z" in saved
    assert saved.replace("Z", "", 1) == text
    assert trace.read_text(errors="replace").count(MARKS_LOST) == 1
