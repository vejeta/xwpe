"""Find Previous goes back over the hits Find showed, under a real X server.

Twin of tests/test_search_backward_same_hits.py; what is typed after the
search shows on disk where the cursor stood.
"""
import pytest

import gui_owner

MODERN = {"XWPE_KEYS": "modern"}
WAIT_S = 8
LINES = ("aaa b aaaa", "b aa")


def _seed_and_find(xwpe, find):
    """The two lines at the top of the file, and Find for @find from its start."""
    xwpe.key("ctrl+Home")
    for line in LINES:
        xwpe.type(line)
        xwpe.key("Return")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+f")
    xwpe.type(find)
    xwpe.key("alt+r")
    xwpe.key("Return")


# @scenario SC-edit-model-90
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
@pytest.mark.parametrize("find,want", [
    ("a+", "aaa b Zaaaa\nb aa\n"),       # the run whole, and not its last letter
    ("^", "aaa b aaaa\nZb aa\n"),        # an empty hit is left at the first key
], ids=["a run", "the start of a line"])
def test_find_previous_goes_to_the_hit_before(xwpe, find, want):
    _seed_and_find(xwpe, find)
    xwpe.key("F3")
    xwpe.key("F3")
    xwpe.key("shift+F3")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    assert gui_owner.wait_for(lambda: xwpe.saved_text().startswith(want),
                              "the saved file to start with %r" % want, WAIT_S)
