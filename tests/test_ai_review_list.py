"""Assistant: the list of a review that is longer than its window.

The review of a run that changed many files stood at its end in Messages, and nothing scrolled it: he
could not read the first files before he answered.  It stands at its first row now.  PgUp, PgDn, the
arrows, Home and End scroll it, right behind a key the review does not know too, and the wheel scrolls
the window under the pointer.  The bottom row names the keys that answer, whose rows are out of view.
When all of the list is in view the keys scroll the assistant's pane, as before.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_review_list.py
"""
import re

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_review_kept import OwnWaySession, Ws
from wpe_driver import ALT, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(150)]

FILES = 60
MANY = "TOOL run_command for i in $(seq 101 %d); do echo x > many$i.txt; done@@TURN@@DONE ok" % (100 + FILES)
FEW = "TOOL run_command echo x > many101.txt@@TURN@@DONE ok"
PGUP, PGDN, UP, DOWN, HOME, END = "\033[5~", "\033[6~", "\033[A", "\033[B", "\033[1~", "\033[4~"
CTRL_T = "\x14"                    # says nothing to the review
SIZES = [(80, 24), (40, 12)]
PAGES = {80: 12, 40: 2 * FILES + 12}   # more than the list has; on the low screen a page is a row, a file's row two
NAMES_ITS_KEYS = {80: "a = keep all, r = REVERT all", 40: "a keep, r revert"}


class Review:
    """The run is over and its review is open."""

    def __init__(self, tmp_path, reply, size):
        self.ws = Ws(tmp_path, builtin=reply)
        self.ws.ai, self.ws.ui = tmp_path / "ai1.trace", tmp_path / "ui1.trace"
        env = dict(self.ws.env, XWPE_AI_TRACE=str(self.ws.ai), XWPE_UI_TRACE=str(self.ws.ui))
        self.ws.s = self.s = OwnWaySession(str(self.ws.dir), "".join("line %d\n" % i for i in range(90)), env_extra=env,
                                           filename="t.c", cols=size[0], rows=size[1])

    def opened(self):
        self.ws.ask()
        self.ws.owed()
        self.s.key(ALT.AI, delay=0.3)
        self.s.key("o", delay=0.3)
        assert wait_until(self.s, lambda: gui_owner.REVIEW_SETTLED in self.ws.trace(), 40, what="the review"), shown(self.s)
        self.s._drain(0.6)

    def files(self):
        """The numbers of the files whose rows are in view."""
        return [int(n) for n in re.findall(r"many(\d+)", shown(self.s))]

    def answered(self):
        return "changeset keep all" in self.ws.trace() or "changeset revert" in self.ws.trace()


# @scenario SC-ai-review-list-01
@pytest.mark.parametrize("before", ["", CTRL_T], ids=["alone", "behind-a-key"])
@pytest.mark.parametrize("size", SIZES, ids=lambda z: "%dx%d" % z)
def test_the_keys_go_through_a_long_list(tmp_path, size, before):
    """First file, page by page to the last, back to the first; every file was in view, and nothing was answered."""
    r = Review(tmp_path, MANY, size)
    with r.s as s:
        r.opened()
        assert "AI changeset" in shown(s), "the list does not begin at its head:\n" + shown(s)
        assert NAMES_ITS_KEYS[size[0]] in shown(s).split("\n")[-1], shown(s)

        def press(key):
            if before:
                s.key(before, delay=0.05)
            s.key(key, delay=0.15)

        seen = set(r.files())
        for _ in range(PAGES[size[0]]):
            press(PGDN)
            seen |= set(r.files())
        assert seen == set(range(101, 101 + FILES)), sorted(set(range(101, 101 + FILES)) - seen)
        assert NAMES_ITS_KEYS[size[0]] in shown(s).split("\n")[-1], shown(s)
        press(HOME)
        assert "AI changeset" in shown(s), shown(s)
        press(END)
        end = shown(s)
        assert "Esc = later" in end, end
        press(UP)
        assert shown(s) != end, "Up did not scroll the list:\n" + end
        press(DOWN)
        assert shown(s).split("\n")[:-1] == end.split("\n")[:-1], shown(s)
        press(PGUP)
        assert shown(s).split("\n")[:-1] != end.split("\n")[:-1], "PgUp did not scroll the list:\n" + end
        assert not r.answered(), r.ws.trace()[-800:]
        s._drain(1.2)
        s.key("a", delay=0.5)
        assert wait_until(s, r.answered, 20, what="his a"), r.ws.trace()[-800:]


# @scenario SC-ai-review-list-02
def test_the_wheel_scrolls_the_window_under_the_pointer(tmp_path):
    """Over the list the list, over his file the file, whose caret stays; over the pane the pane."""
    r = Review(tmp_path, MANY, (80, 24))
    with r.s as s:
        r.opened()
        down, up = "\033[<65;%d;%dM", "\033[<64;%d;%dM"
        rows = shown(s).split("\n")
        title = next(y for y, row in enumerate(rows) if "Messages" in row)
        middle = rows[title].index("k", rows[title].index("Messages"))
        first = r.files()
        s.key(down % (5, title + 4), delay=0.3)
        assert r.files() != first and "line 0 " in shown(s) + " ", "the wheel over the list:\n" + shown(s)
        s.key(up % (5, title + 4), delay=0.3)
        assert r.files() == first, shown(s)
        s.key(down % (5, 5), delay=0.3)
        assert r.files() == first and "line 3" in shown(s).split("\n")[2], "the wheel over his file:\n" + shown(s)
        pane = [row[middle + 1:] for row in shown(s).split("\n")[title:]]
        s.key(up % (middle + 8, title + 4), delay=0.3)
        assert [row[middle + 1:] for row in shown(s).split("\n")[title:]] != pane, "the wheel over the pane:\n" + shown(s)
        assert r.files() == first, shown(s)
        assert not r.answered(), r.ws.trace()[-800:]


# @scenario SC-ai-review-list-03
def test_a_list_all_in_view_leaves_the_keys_to_the_pane(tmp_path):
    r = Review(tmp_path, FEW, (80, 30))
    with r.s as s:
        r.opened()
        assert r.files() and "Esc = later" in shown(s), shown(s)
        had = shown(s)
        s.key(PGUP, delay=0.4)
        rows = [(a, b) for a, b in zip(had.split("\n"), shown(s).split("\n")) if a != b]
        assert rows, "PgUp scrolled nothing:\n" + had
        assert all(a[:30] == b[:30] for a, b in rows[:-1]), "the list moved:\n" + shown(s)
        assert not r.answered()
