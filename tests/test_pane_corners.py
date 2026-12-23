"""wpe_driver.pane_corners reads the left edge of a pane from the corner of its own, also when the pane stands
beside the review's Messages window and its corner is followed by the gear icon (the title row of both windows
is one line of the screen)."""
import wpe_driver

# The title row of the review's Messages window and the assistant's pane side by side, as the editor draws it.
MESSAGES_ROW = "lq⚙qqqqqqqqqqqqqqqq Messages qqqqqqqqqqqq3q □ ✕qk"
PANE_ROW = "lq⚙qqqqqqqqqqqqqqqq Messages qqqqqqqqqqqq3q □ ✕qklq⚙qqqqqqqqqqqqqqqqq AI qqqqqqqqqqqqqqq2qqqqqqk"


def test_the_pane_beside_messages_takes_its_own_corner_not_the_neighbours():
    left, right = wpe_driver.pane_corners(PANE_ROW, "AI")
    assert PANE_ROW[left:left + 3] == "lq⚙", PANE_ROW[left:left + 3]
    assert left == PANE_ROW.index("klq") + 1
    assert right == len(PANE_ROW) - 1


def test_messages_keeps_the_first_corner():
    left, right = wpe_driver.pane_corners(PANE_ROW, "Messages")
    assert left == 0
    assert right == PANE_ROW.index("k")
    assert wpe_driver.pane_corners(MESSAGES_ROW, "Messages") == (0, len(MESSAGES_ROW) - 1)


def test_a_pane_whose_own_corner_is_missing_has_no_left_edge():
    cut = PANE_ROW[PANE_ROW.index("klq") + 1:]       # the pane's own corner is gone: only the neighbour's k stays before it
    left, _right = wpe_driver.pane_corners("k" + cut[1:], "AI")
    assert left == -1
