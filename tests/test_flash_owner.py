"""The assistant's one-line flash on the bar goes through the screen owner.

A callback may ask the flash while a box is open (a reply or a task's end
that wants to say a line on the bar).  What the user sees when it holds: the
box and the bar stay whole while it is up, the words come once after the box
is closed, and the next key takes them away.  The callback is the desk-work
seam's (XWPE_TEST_FAULT=desk-work:7): the row writes to its fifo once the box
is open, so no clock decides the moment.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_flash_owner.py
"""
import pytest

from build_config import requires
from test_desk_work import (ESC, LOOK_S, editor, open_box, shown, use_box)
from wpe_driver import wait_screen

FLASH = 7
WORDS = "desk work flash"
TYPED = "Z"


def bar(s):
    """The bottom row of the screen."""
    return "\n".join(s.display(drain=0)).splitlines()[-1]


@requires("enable-ai")
@pytest.mark.parametrize("kind", ["find-dialog", "open-dropdown"])
def test_a_flash_asked_under_a_box_comes_after_it(tmp_path, kind):
    """The flash asked while a box is open is not drawn over it: the bar keeps
    its key hints until the box is closed, then the words show once."""
    with editor(tmp_path, FLASH) as (s, desk):
        open_box(s, kind)
        hints = bar(s)
        desk.ask()
        under = "\n".join(s.display(drain=LOOK_S))
        assert WORDS not in under, "the flash was drawn over the box:\n" + under
        assert bar(s) == hints, bar(s)
        if kind == "find-dialog":
            use_box(s, kind)
        s.key(ESC)
        assert wait_screen(s, WORDS), "the flash did not come after the box:\n" + shown(s)
        assert shown(s).count(WORDS) == 1, shown(s)


@requires("enable-ai")
def test_the_next_key_takes_the_flash_away(tmp_path):
    """Once shown after the box, the flash goes with the next key, as one
    asked from the user's own key does."""
    with editor(tmp_path, FLASH) as (s, desk):
        open_box(s, "find-dialog")
        desk.ask()
        s.key(ESC)
        assert wait_screen(s, WORDS), shown(s)
        s.key(TYPED)
        assert WORDS not in shown(s), shown(s)
