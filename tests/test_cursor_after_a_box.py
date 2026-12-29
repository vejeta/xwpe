"""The cursor stands in the text again when a box is closed (terminal).

The graphical twin reads the cells' colours (tests/x11/test_cursor_block_left.py).
"""
import pytest

from wpe_driver import WpeSession

SEED = "int main(void) { return 0; }\n"
SETTLE_S = 1.5


# @scenario SC-box-04
@pytest.mark.parametrize("opened", ["\033fm", "\033fo", "\033fg", "\033sf"],
                         ids=["the File Manager", "Open", "Grep", "Find"])
def test_a_closed_box_gives_the_cursor_back_to_the_text(tmp_path, opened):
    with WpeSession(str(tmp_path), SEED) as session:
        session.key("", delay=SETTLE_S)
        before = (session.screen.cursor.x, session.screen.cursor.y)
        session.key(opened, delay=SETTLE_S)
        session.key("\033\033", delay=SETTLE_S)
        assert (session.screen.cursor.x, session.screen.cursor.y) == before
