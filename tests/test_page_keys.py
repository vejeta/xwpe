"""PgUp and PgDn in a file window: every page step moves the view by the
window's rows less one, so the line at the edge the view leaves stays on
screen and no line of the text is skipped between two pages.

Before, a page step that took the cursor off the screen re-centred the view
on it: from the first row of the view PgUp moved the text by more than a
window, and the lines between the two pages were never shown.  The assistant
pane is paged the same way once its session has ended; there the line lost
was the first row of a refusal ("Cannot write ").

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_page_keys.py
"""
import re

from wpe_driver import WpeSession

PGUP = "\033[5~"
PGDN = "\033[6~"
CTRL_PGDN = "\033[6;5~"        # Borland keys: the end of the text
CTRL_HOME = "\033[1;5H"        # Borland keys: the cursor to the first row of the window
LINES = 200
LABEL = re.compile(r"^xL(\d{3})\s")     # a text row: the frame's left border, then the line
STEPS = 4                      # page steps per row: more than one re-centred view
KEY_DELAY = 0.6


def _text():
    return "".join("L%03d\n" % (i + 1) for i in range(LINES))


def _shown(session):
    """The line numbers the file window shows, top to bottom."""
    numbers = []
    for row in session.display():
        found = LABEL.search(row)
        if found:
            numbers.append(int(found.group(1)))
    assert numbers, "no line of the file is on screen:\n" + "\n".join(session.display())
    return numbers


def _contiguous(numbers):
    return numbers == list(range(numbers[0], numbers[0] + len(numbers)))


def test_page_down_keeps_the_last_line_of_the_view_on_screen(tmp_path):
    """From the first line of a 200-line file, each PgDn shows next the line
    that was the view's last at the top: the first step used to leave the view
    where it was, and the second to re-centre it on the cursor and skip half a
    window of lines."""
    with WpeSession(str(tmp_path), _text(), filename="page.txt") as s:
        before = _shown(s)
        assert before[0] == 1, before
        for step in range(STEPS):
            s.key(PGDN, delay=KEY_DELAY)
            after = _shown(s)
            assert _contiguous(after), after
            assert after[0] == before[-1], (
                "PgDn %d did not move a page: the view showed %d-%d and now %d-%d"
                % (step + 1, before[0], before[-1], after[0], after[-1]))
            before = after


def test_page_up_keeps_the_first_line_of_the_view_on_screen(tmp_path):
    """From the end of the file, with the cursor on the view's first row, each
    PgUp shows next the line that was the view's first at the bottom: PgUp
    used to re-centre the view on the cursor it had taken off the screen, and
    the lines between two pages were never shown."""
    with WpeSession(str(tmp_path), _text(), filename="page.txt") as s:
        s.key(CTRL_PGDN, delay=KEY_DELAY)
        s.key(CTRL_HOME, delay=KEY_DELAY)
        before = _shown(s)
        assert before[-1] >= LINES - 1, before
        for step in range(STEPS):
            s.key(PGUP, delay=KEY_DELAY)
            after = _shown(s)
            assert _contiguous(after), after
            assert after[-1] == before[0], (
                "PgUp %d did not move a page: the view showed %d-%d and now %d-%d"
                % (step + 1, before[0], before[-1], after[0], after[-1]))
            before = after
