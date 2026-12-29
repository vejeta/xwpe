"""The start question read in pages keeps its place and its Run it when the screen changes size.

A command that does not fit the screen is read page by page, and Run it stands on the last page only.  A new
size changes the rows a page holds, so the page is chosen again by the place in the text the user was
reading, not by its number, and Run it is judged again for the page he is on.
"""
import re

from test_startcmd import BOX_TITLE, BOX_WAIT, ESC, Folder, SEED, _screen
from test_startcmd_reflow import F9, LONG_ARGS
import gui_owner
from gui_owner import KEEP_ANSWER_SILENCE
from wpe_driver import WpeSession, wait_screen, wait_until

PGDN = "\033[6~"
PAGE = re.compile(r"(\d+)(?: of |/)(\d+)\b.*(?:Next|Back)")    # "Page 2 of 5", "2/5" where it is narrow
RUN_IT = re.compile(r"Run it\s{2,}")                          # the button, not "Run it on page 5"
FIRST_PAGE_SIZE = (50, 10)      # one row of text a page
LARGER_SIZE = (50, 13)          # four rows a page
SILENCE_S = 1.3


def _session(folder):
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), KEEP_ANSWER_SILENCE: "1"}
    return WpeSession(str(folder.ws), SEED, filename="t.c", env_extra=env)


def _folder(tmp_path):
    return Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc %s\n" % LONG_ARGS)


def _page(screen):
    """(page, pages) the box says it is on, or None."""
    found = PAGE.search(screen)
    return (int(found.group(1)), int(found.group(2))) if found else None


def _first_text_row(screen):
    """The words of the first row of text under the page row, without the frame."""
    rows = screen.splitlines()
    for at, row in enumerate(rows):
        if PAGE.search(row):
            return rows[at + 1][2:-6].strip()
    return None


def _open_paged(s, folder):
    s.key(F9, delay=0.8)
    assert wait_screen(s, BOX_TITLE, tmo=BOX_WAIT), _screen(s)
    s.resize(*FIRST_PAGE_SIZE)
    assert wait_until(s, lambda: _page(_screen(s)) is not None, 10, what="the pages"), _screen(s)
    gui_owner.hold_for(SILENCE_S, "a second in which no key is typed")


# @scenario SC-compile-28
def test_the_page_is_chosen_again_by_the_place_in_the_text(tmp_path):
    folder = _folder(tmp_path)
    with _session(folder) as s:
        _open_paged(s, folder)
        s.key(PGDN, delay=0.5)
        assert _page(_screen(s))[0] == 2, _screen(s)
        reading = _first_text_row(_screen(s))
        assert reading, _screen(s)
        s.resize(*LARGER_SIZE)
        assert wait_until(s, lambda: (_page(_screen(s)) or (0, 0))[1] < 21, 10, what="fewer, larger pages"), _screen(s)
        assert reading in _screen(s), "the row he was reading went off the page:\n" + _screen(s)
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()


# @scenario SC-compile-28
def test_run_it_stands_on_the_last_page_and_is_judged_again_for_a_new_size(tmp_path):
    folder = _folder(tmp_path)
    with _session(folder) as s:
        _open_paged(s, folder)
        assert not RUN_IT.search(_screen(s)), "Run it on the first page:\n" + _screen(s)
        s.resize(*LARGER_SIZE)
        assert wait_until(s, lambda: (_page(_screen(s)) or (0, 0))[1] < 21, 10, what="larger pages"), _screen(s)
        pages = _page(_screen(s))[1]
        for _ in range(pages - 1):
            s.key(PGDN, delay=0.3)
        assert wait_until(s, lambda: _page(_screen(s)) == (pages, pages), 10, what="the last page"), _screen(s)
        assert RUN_IT.search(_screen(s)), "no Run it on the last page:\n" + _screen(s)
        s.resize(*FIRST_PAGE_SIZE)                 # the place he reads is the end of the text: still the last page
        assert wait_until(s, lambda: (_page(_screen(s)) or (0, 0))[1] > pages, 10, what="smaller pages"), _screen(s)
        here = _page(_screen(s))
        assert here[0] == here[1], "he was at the end of the text and is not on the last page:\n" + _screen(s)
        assert "Run it" in _screen(s), "Run it was lost with the new size:\n" + _screen(s)
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()
