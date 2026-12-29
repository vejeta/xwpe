"""A start question that does not fit is read in pages, on X11.

A folder's Arguments are longer than the window: PgDn turns the pages, Alt-R
before the last one starts nothing, and on the last one it does.  The Wayland
twin runs this same body; every question and every kind of text is in
tests/test_start_whole.py.
"""
import re

import pytest

import gui_owner
from host_tools import needs
from test_startplan_debug import ASK_WAIT_S, SESSION, SETTLE_S, _trace, _wait

LONG = " ".join("w%03d" % i for i in range(700))     # more rows than any test window has
RUN = "startcmd answer debug/gdb run"
PAGE = re.compile(r"startcmd page (\d+)/(\d+)( run)?")


def _long_arguments(folder):
    (folder / "xwperc").write_text("[Programming]\nArguments : %s\n" % LONG)
    return {}


LONG_SESSION = dict(SESSION, XWPE_TEST_ENV_FOR=_long_arguments)


def _long_jdb_ini(folder):
    (folder / "jdb.ini").write_text("version\n" * 200)     # about 2,000 characters of the question
    home = folder / "home"                                 # apart: a jdb.ini in HOME is the user's own
    home.mkdir()
    return {"HOME": str(home)}


JDB_SESSION = dict(SESSION, XWPE_TEST_FILE="P.java", XWPE_TEST_ENV_FOR=_long_jdb_ini,
                   XWPE_TEST_SOURCE="public class P {\n public static void main(String[] a) {\n }\n}\n")
WORDS = re.compile(r"startcmd page words (.*)")


def _pages(folder):
    return [(int(a), int(b), bool(c)) for a, b, c in PAGE.findall(_trace(folder))]


def _asked(folder, times):
    """The box of page number @times is drawn and reads keys."""
    return _wait(lambda: _trace(folder).count("ask Command from") >= times, ASK_WAIT_S)


# @scenario SC-start-whole-05
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [LONG_SESSION], indirect=True)
def test_the_pages_of_a_question_are_turned_and_run_it_is_on_the_last(tmp_path, xwpe):
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    xwpe.key("ctrl+g", "r", delay=0.3)
    assert _asked(tmp_path, 1), _trace(tmp_path)
    pages = _pages(tmp_path)[-1][1]
    assert pages > 1, "it fits, so the row proves nothing: " + _trace(tmp_path)
    xwpe.key("alt+r", delay=0.5)
    assert RUN not in _trace(tmp_path), "Alt-R ran what was not read to its end"
    for page in range(2, pages + 1):
        xwpe.key("Page_Down", delay=0.2)
        assert _asked(tmp_path, page), _trace(tmp_path)
        assert _pages(tmp_path)[-1] == (page, pages, page == pages), _trace(tmp_path)
    xwpe.key("alt+r", delay=0.5)
    assert _wait(lambda: RUN in _trace(tmp_path), ASK_WAIT_S), _trace(tmp_path)


# @scenario SC-start-whole-13
@needs("javac", "jdb")
@pytest.mark.parametrize("xwpe", [JDB_SESSION], indirect=True)
def test_the_first_page_of_a_jdb_question_says_where_run_it_comes(tmp_path, xwpe):
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    xwpe.key("ctrl+g", "r", delay=0.3)
    assert _asked(tmp_path, 1), _trace(tmp_path)
    pages = _pages(tmp_path)[-1][1]
    assert pages > 1, "it fits, so the row proves nothing: " + _trace(tmp_path)
    said = WORDS.findall(_trace(tmp_path))
    assert said and said[-1] == "Page 1 of %d: Run it comes on the last page" % pages, _trace(tmp_path)
    for page in range(2, pages + 1):
        xwpe.key("Page_Down", delay=0.2)
        assert _asked(tmp_path, page), _trace(tmp_path)
    assert WORDS.findall(_trace(tmp_path))[-1] == "Page %d of %d" % (pages, pages), _trace(tmp_path)
    xwpe.key("Escape", delay=0.5)
