"""The start question read in pages: what a new size, a key too soon and a narrow box leave on the screen.

A box made wider or taller while its pages were read went on from the same row number of a text that had been
cut anew, so rows were skipped and Run it could be pressed with them unseen.  In a narrow box the page number
went from page 10 on, a row could end inside an escape (\\u0301) so that it read as a doubled backslash, and
the box with no row to read on blamed the rows when the width held Run it back.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_start_question_mends.py
"""
import re

import pytest

from test_start_question_low import BOX_ROW, BOX_WAIT, ESC, PAGE_DOWN, _ask, _read_all, _session
from test_startcmd import Folder, _screen, _wait

WORDS = ["w%02d" % n for n in range(60)]
MANY = "[Programming]\nArguments : %s\n" % " ".join(WORDS)
MARK = "\\"
CUT_ESCAPE = re.compile(r"(?<!\\)\\(u[0-9a-f]{0,3}|x[0-9a-f]?)?$")     # a row's end inside an escape


def _words_on(pages):
    return set(re.findall(r"\bw\d\d\b", "\n".join(pages)))


@pytest.mark.parametrize("cols,rows,turns,new_cols,new_rows", [
    (30, 8, 12, 30, 14), (30, 8, 12, 80, 8), (30, 10, 10, 80, 10), (30, 8, 5, 80, 24), (30, 8, 9, 30, 24),
    (40, 12, 3, 30, 8), (30, 8, 8, 30, 13)])
def test_no_row_is_skipped_when_the_size_changes_in_the_middle_of_the_pages(tmp_path, cols, rows, turns,
                                                                           new_cols, new_rows):
    folder = Folder(tmp_path, MANY)
    with _session(folder, cols, rows) as s:
        _ask(folder, s)
        seen = [_screen(s)]
        for _ in range(turns):
            if "Next" not in seen[-1]:
                break
            s.key(PAGE_DOWN, delay=0.4)
            seen.append(_screen(s))
        read = _words_on(seen)
        s.resize(new_cols, new_rows)
        s.key("", delay=1.0)
        here = _words_on([_screen(s)])
        if read and here:
            next_unread = "w%02d" % (int(max(read)[1:]) + 1)
            assert min(here) <= next_unread, "the box went on past words not read:\n" + _screen(s)
        seen += _read_all(s)
        missing = sorted(set(WORDS) - _words_on(seen))
        assert not missing, "never on the screen before Run it: %s\n%s" % (missing, seen[-1])


def test_a_text_that_fits_its_row_is_not_cut_at_its_last_blank(tmp_path):
    folder = Folder(tmp_path, "[Programming]\nArguments : one two three\n")
    with _session(folder, 80, 24) as s:
        _ask(folder, s)
        assert any("one two three" in row for row in s.display()), "the last word is on a row of its own:\n" + _screen(s)
        s.key(ESC, delay=0.6)


@pytest.mark.parametrize("cols,rows", [(40, 8), (80, 8)])
def test_a_key_too_soon_on_a_low_screen_is_said_above_the_buttons(tmp_path, cols, rows):
    folder = Folder(tmp_path, MANY)
    with _session(folder, cols, rows) as s:
        _ask(folder, s)
        s.key("q", delay=0.1)          # a key that answers nothing starts the quiet second again
        s.key("u", delay=0.3)          # so this answer comes too soon on a slow machine too
        shown = s.display()
        buttons = next(n for n, row in enumerate(shown) if "Cancel" in row and "Use mine" in row)
        assert "Wait a second" in shown[buttons - 1], "not on the row above the buttons:\n" + _screen(s)
        s.key(ESC, delay=0.6)


@pytest.mark.parametrize("cols", [20, 26])
def test_the_box_with_no_row_to_read_on_gives_the_reason_the_width_makes(tmp_path, cols):
    folder = Folder(tmp_path, MANY)
    with _session(folder, cols, 6) as s:
        s.key("\033[20;5~", delay=0.0)
        assert _wait(s, lambda: "Use mine" in _screen(s), BOX_WAIT), _screen(s)     # under 30 columns Cancel is off
        shown = _screen(s)
        assert "needs 8 rows" not in shown and "Run it is" in shown, "the rows are blamed:\n" + shown
        s.key(ESC, delay=0.6)


@pytest.mark.parametrize("rows", [8, 9])
def test_a_narrow_box_says_the_number_of_a_page_past_the_ninth(tmp_path, rows):
    folder = Folder(tmp_path, MANY)
    with _session(folder, 30, rows) as s:
        _ask(folder, s)
        for page in range(2, 13 if rows == 8 else 11):
            s.key(PAGE_DOWN, delay=0.4)
            number = r"(\b%d/\d+|Page %d of)" % (page, page)
            row = next((r for r in s.display() if re.search(number, r)), None)
            assert row, "page %d unnumbered:\n%s" % (page, _screen(s))
            assert BOX_ROW.match(row), "the number wipes the box's frame:\n" + _screen(s)
        s.key(ESC, delay=0.6)


@pytest.mark.parametrize("cols", [30, 31, 33, 35, 40])
def test_no_row_ends_inside_an_escape(tmp_path, cols):
    folder = Folder(tmp_path, "[Programming]\nArguments : %s\n" % ("e\u0301" * 40))
    with _session(folder, cols, 24) as s:
        _ask(folder, s)
        for page in _read_all(s):
            for line in page.split("\n"):
                inner = BOX_ROW.match(line)
                body = inner.group(1).rstrip() if inner else ""
                if body.endswith(MARK):
                    assert not CUT_ESCAPE.search(body[:-1]), "a row ends inside an escape: %r\n%s" % (body, page)
        s.key(ESC, delay=0.6)
        assert _wait(s, lambda: "Cancel" not in _screen(s), BOX_WAIT), _screen(s)
