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


def _pages(folder):
    return [(int(a), int(b), bool(c)) for a, b, c in PAGE.findall(_trace(folder))]


def _asked(folder, times):
    """The box of page number @times is drawn and reads keys."""
    return _wait(lambda: _trace(folder).count("ask Command from") >= times, ASK_WAIT_S)


def _seconds_over(folder):
    """How many times the question has had its second with no key."""
    return _trace(folder).count(gui_owner.QUESTION_READS_KEYS)


def _alt_r_too_early(folder, xwpe):
    """Alt-R where Run it is not offered: it runs nothing, and the question takes its second anew."""
    assert _wait(lambda: _seconds_over(folder) > 0, ASK_WAIT_S), _trace(folder)
    had = _seconds_over(folder)
    xwpe.key("alt+r", delay=0.5)
    assert _wait(lambda: _seconds_over(folder) > had, ASK_WAIT_S), _trace(folder)
    assert RUN not in _trace(folder), "Alt-R ran what was not read to its end"


# @scenario SC-start-whole-05
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [LONG_SESSION], indirect=True)
def test_the_pages_of_a_question_are_turned_and_run_it_is_on_the_last(tmp_path, xwpe):
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    xwpe.key("ctrl+g", "r", delay=0.3)
    assert _asked(tmp_path, 1), _trace(tmp_path)
    pages = _pages(tmp_path)[-1][1]
    assert pages > 1, "it fits, so the row proves nothing: " + _trace(tmp_path)
    _alt_r_too_early(tmp_path, xwpe)
    for page in range(2, pages + 1):
        xwpe.key("Page_Down", delay=0.2)
        assert _asked(tmp_path, page), _trace(tmp_path)
        assert _pages(tmp_path)[-1] == (page, pages, page == pages), _trace(tmp_path)
    xwpe.key("alt+r", delay=0.5)
    assert _wait(lambda: RUN in _trace(tmp_path), ASK_WAIT_S), _trace(tmp_path)
