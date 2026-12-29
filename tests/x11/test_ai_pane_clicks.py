"""A click on the words of a question in the assistant's pane is its key, under X11/Xft (and
under native Wayland through the twin of this module).

The pane is pixels here, so the row reads from the editor's trace where the answers lie and
what the click came to.  Self-skips if the graphical harness or --enable-ai is missing.
"""
import re

import gui_owner
import pytest
from build_config import requires_gui
from conftest import wait_for
from edit_model.oracle import Dump
from test_ai_second_kinds import QUIET, SETTLED, _env, _start
from test_box_layout import CELL_H, CELL_W
from test_question_typeahead import Held, WAIT_S

CLICKED = "question answer clicked"
ARMED, UNARMED = "question armed", "question opens unarmed"
ANSWERS = "y = enable web access"
LONG = "".join("line %d of the answer\n" % i for i in range(60))      # more than the pane shows
REPLY_MS = 4000                    # he is in his file again before the question comes
LATE_WEB = dict(_env(LONG + "TOOL web_search what is new@@TURN@@ANSWER ok", "ask"), XWPE_TEST_STATE_DUMP=True,
                **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", REPLY_MS))


def _pixel(trace, key):
    """The middle of the first cell of @key as the pane drew it last."""
    row, col = re.findall(r"question answer in text: %s row=(\d+) col=(\d+)" % key, trace)[-1]
    return int(col) * CELL_W + CELL_W // 2, int(row) * CELL_H + CELL_H // 2


# @scenario SC-ai-pane-aim-14
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env("TOOL run_command touch ONE@@TURN@@DONE ok", "ask")],
                         indirect=True, ids=["command"])
def test_a_click_beside_and_a_drag_allow_nothing_and_a_click_on_the_words_does(xwpe):
    h = Held(xwpe)
    _start(xwpe, "g")
    wait_for(lambda: "question waits" in h.ai(), "the question", WAIT_S)
    xwpe.key("alt+a")
    xwpe.key("o")
    wait_for(lambda: SETTLED in h.ai(), "the question to be settled", WAIT_S)
    wait_for(lambda: QUIET in h.ai()[h.ai().rfind(SETTLED):], "its second to be over", WAIT_S)
    (x, y), (no_x, no_y) = _pixel(h.ai(), "y"), _pixel(h.ai(), "n")
    quiets = h.ai().count(QUIET)
    xwpe.click(x, y - CELL_H)
    xwpe.drag(no_x, no_y, x + CELL_W, y)
    xwpe.click(x, y, button=3)
    assert CLICKED not in h.ai() and not h.made("ONE"), h.ai()[-600:]
    wait_for(lambda: h.ai().count(QUIET) > quiets, "a second after that", WAIT_S)
    xwpe.click(x, y)
    wait_for(lambda: h.made("ONE"), "the command", WAIT_S)
    assert CLICKED + ": y" in h.ai(), h.ai()[-600:]


class Screen:
    """The rows of the screen as the editor last said them."""

    def __init__(self, xwpe):
        self.state = xwpe.owned.state
        self.state.keep_whole()
        self.text = ""

    def shows(self, words):
        self.state.pump()
        while self.state.whole:
            dump = Dump(self.state.whole.pop(0))
            self.text = "\n".join("".join(c for _x, c in dump.screen_cells(y)) for y in sorted(dump.screen))
        return words in self.text

    def wait(self, words):
        wait_for(lambda: self.shows(words), "%r on the screen" % words, WAIT_S, state_fn=lambda: self.text)

    def pixel(self, words):
        """The middle of the first cell of @words, in the lowest row that shows them."""
        rows = self.text.split("\n")
        y = max(n for n, row in enumerate(rows) if words in row)
        return rows[y].index(words) * CELL_W + CELL_W // 2, y * CELL_H + CELL_H // 2

    def bar_top(self):
        """The upper arrow of the pane's scroll bar: the last cell of the row under the pane's title."""
        rows = self.text.split("\n")
        y = max(n for n, row in enumerate(rows) if re.match(r"\W*AI\W*\d", row)) + 1
        col = max(len(row.rstrip()) for row in rows) - 1
        return col * CELL_W + CELL_W // 2, y * CELL_H + CELL_H // 2


COPIED = "Your query"               # words of the question's text


# @scenario SC-ai-question-mouse-05
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [LATE_WEB], indirect=True, ids=["web"])
def test_he_selects_words_of_the_question_and_pastes_them_into_his_file_and_scrolls(xwpe):
    """A drag over the question's words, the copy key, a click in his file and the middle button; then a letter
    is the file's, and the pane's scroll bar shows the rows above.  Nothing is answered."""
    h, screen = Held(xwpe), Screen(xwpe)
    _start(xwpe, "a")
    xwpe.key("alt+1")
    wait_for(lambda: UNARMED in h.ai() and SETTLED in h.ai(), "the question beside his file", WAIT_S)
    screen.wait(COPIED)
    x, y = screen.pixel(COPIED)
    xwpe.drag(x, y, x + len(COPIED) * CELL_W, y)
    wait_for(lambda: ARMED in h.ai(), "the way to it", WAIT_S)
    xwpe.key("ctrl+c")
    x, y = screen.pixel("int main")
    xwpe.click(x, y)
    xwpe.click(x, y, button=2)
    screen.wait(COPIED + "int main")
    xwpe.type_now("y")
    screen.wait(COPIED + "yint main")
    armed = h.ai().count(ARMED)
    xwpe.drag(x, y, *_pixel(h.ai(), "y"))            # from his file to the yes
    xwpe.type_now("n")
    screen.wait("}n")                                # at the end of his text, where the drag left the cursor
    assert CLICKED not in h.ai() and h.ai().count(ARMED) == armed, h.ai()[-600:]
    xwpe.key("alt+a")
    xwpe.key("o")
    screen.wait(ANSWERS)
    col, top = screen.bar_top()
    for _ in range(12):
        xwpe.click(col, top)
    wait_for(lambda: not screen.shows(ANSWERS), "the rows above", WAIT_S)
    assert CLICKED not in h.ai() and "web access enabled" not in h.ai(), h.ai()[-600:]


# @scenario SC-ai-question-in-view-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [LATE_WEB], indirect=True, ids=["web"])
def test_he_types_beside_a_question_goes_to_it_and_scrolls_and_only_a_click_on_it_answers(xwpe):
    """Each letter is in his file at once; his key shows the question under the long talk; the wheel shows the rows
    above; a drag from one answer to the other and the middle button answer nothing."""
    h, screen = Held(xwpe), Screen(xwpe)
    _start(xwpe, "a")
    xwpe.key("alt+1")
    wait_for(lambda: UNARMED in h.ai() and SETTLED in h.ai(), "the question beside his file", WAIT_S)
    for typed in ("a", "ab", "aby", "abyn"):
        xwpe.type_now(typed[-1])
        screen.wait(typed + "int main")
    xwpe.key("alt+a")
    xwpe.key("o")
    wait_for(lambda: ARMED in h.ai(), "the way to it", WAIT_S)
    screen.wait(ANSWERS)
    (x, y), (no_x, no_y) = _pixel(h.ai(), "y"), _pixel(h.ai(), "n")
    xwpe.wheel("up", px=x, py=y)
    wait_for(lambda: not screen.shows(ANSWERS), "the rows above", WAIT_S)
    xwpe.wheel("down", px=x, py=y)
    screen.wait(ANSWERS)
    wait_for(lambda: QUIET in h.ai()[h.ai().rfind(ARMED):], "its second to be over", WAIT_S)
    xwpe.drag(x, y, no_x, no_y)
    xwpe.click(x, y, button=2)
    assert CLICKED not in h.ai() and "web access enabled" not in h.ai() and screen.shows(ANSWERS), h.ai()[-600:]
    xwpe.click(x, y)
    wait_for(lambda: "chat web access enabled" in h.ai(), "the answer", WAIT_S)
