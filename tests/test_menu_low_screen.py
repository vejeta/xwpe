"""A menu taller than the screen: every row of it can be reached.

A tmux pane or a small terminal has fewer rows than a menu.  The menu shows what fits, scrolls with the
highlight, and a ^ or a v in its frame says that there is more above or below.  The letter of a row runs it
whether the row is in view or not, and a click on the ^ or the v and the wheel scroll.  The review of the
assistant is opened by Alt-A O, a row of such a menu, so it has to work on any terminal.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_menu_low_screen.py
"""
import pytest

import gui_owner
from build_config import requires
from wpe_driver import ALT, WpeSession, wait_until

DOWN, UP, HOME, END = "\033[B", "\033[A", "\033[1~", "\033[4~"
LOW = [(80, 12), (80, 15), (40, 12)]
MENUS = {"file": ALT.FILE, "edit": ALT.EDIT, "search": ALT.SEARCH, "window": ALT.WINDOW, "block": ALT.BLOCK}
STEPS_MAX = 26
RUN = "TOOL run_command echo x > made.txt@@TURN@@DONE ok"


def _size(size):
    return "%dx%d" % size


class Menu:
    """The dropdown on the screen: found by what the key that opened it changed."""

    def __init__(self, s, *keys, last_row=None):
        self.s = s
        before = s.display()
        for key in keys:
            s.key(key, delay=0.8)
        after = s.display()
        low = len(after) - 1 if last_row is None else last_row
        rows = [y for y in range(1, low) if before[y] != after[y]]
        assert rows, "no menu:\n" + "\n".join(after)
        self.top, self.bottom = rows[0], rows[-1]
        cells = [x for y in rows for x in range(len(after[y])) if before[y][x:x + 1] != after[y][x:x + 1]]
        self.left, self.right = min(cells), max(cells)

    def rows(self):
        """The labels in view: what stands between the menu's two borders, its marks left out."""
        shown = self.s.display()[self.top + 1:self.bottom]
        return [" ".join(r[self.left:self.right + 1].split()).strip("x^v ").strip() for r in shown]

    def text(self):
        return "\n".join(self.s.display())


def _labels_going_down(menu):
    """Every label that comes into view on the way down, in their order."""
    seen = []
    for _ in range(STEPS_MAX):
        for label in menu.rows():
            if label and label not in seen:
                seen.append(label)
        menu.s.key(DOWN, delay=0.05)
    return seen


# @scenario SC-menu-low-01
@pytest.mark.parametrize("size", LOW, ids=_size)
@pytest.mark.parametrize("name", sorted(MENUS))
def test_every_row_of_a_menu_of_the_bar_comes_into_view(tmp_path, name, size):
    """The rows of the menu on a tall screen are the rows of it on a low one."""
    (tmp_path / "tall").mkdir()
    (tmp_path / "low").mkdir()
    with WpeSession(str(tmp_path / "tall"), "int x;\n", filename="t.c", cols=size[0], rows=40) as s:
        want = [r for r in Menu(s, MENUS[name]).rows() if r]
    with WpeSession(str(tmp_path / "low"), "int x;\n", filename="t.c", cols=size[0], rows=size[1]) as s:
        menu = Menu(s, MENUS[name])
        fits = len(want) <= len(menu.rows())
        assert _labels_going_down(menu) == want, menu.text()
        s.key(HOME, delay=0.3)
        first = menu.rows()
        assert first[0] == want[0], menu.text()
        s.key(END, delay=0.3)
        assert menu.rows()[-1] == want[-1], menu.text()
        s.key("\033", delay=0.5)
        assert want[1] not in menu.text(), "the menu left something behind:\n" + menu.text()
    assert fits or size[1] < len(want) + 3


# @scenario SC-menu-low-01
@pytest.mark.parametrize("rows", [12, 15])
def test_every_row_of_the_language_servers_menu_comes_into_view(tmp_path, rows):
    """It hangs from no title of the bar: a click on its name in the bottom row opens it, upward."""
    def opened(folder, height):
        folder.mkdir()
        s = WpeSession(str(folder), "object T\n", filename="T.scala", cols=80, rows=height)
        at = "%d;%d" % (s.display()[-1].index("Metals") + 2, height)
        return s, "\033[<0;%sM\033[<0;%sm" % (at, at)

    s, click = opened(tmp_path / "tall", 45)
    with s:
        want = [r for r in Menu(s, click).rows() if r]
    s, click = opened(tmp_path / "low", rows)
    with s:
        menu = Menu(s, click)
        assert len(menu.rows()) < len(want), "it fits, so the row proves nothing:\n" + menu.text()
        assert _labels_going_down(menu) == want, menu.text()


def _marks(menu):
    """The characters in the frame beside the first and the last row in view."""
    shown = menu.s.display()
    side = shown[menu.top].rindex("k", 0, menu.right + 1)
    return shown[menu.top + 1][side], shown[menu.bottom - 1][side], side


# @scenario SC-menu-low-02
@pytest.mark.parametrize("size", LOW, ids=_size)
def test_the_marks_say_where_more_is_and_a_click_or_the_wheel_goes_there(tmp_path, size):
    """The File menu on a low screen: v at the bottom, ^ at the top once it scrolled."""
    with WpeSession(str(tmp_path), "int x;\n", filename="t.c", cols=size[0], rows=size[1]) as s:
        menu = Menu(s, ALT.FILE)
        first = menu.rows()
        top, bottom, side = _marks(menu)
        assert (top, bottom) == ("x", "v"), menu.text()
        at = "%d;%d" % (side + 1, menu.bottom)
        s.key("\033[<0;%sM\033[<0;%sm" % (at, at), delay=0.5)       # a click on the v
        assert menu.rows() != first and menu.rows()[:-1] == first[1:], menu.text()
        assert _marks(menu)[0] == "^", menu.text()
        inside = "%d;%d" % (menu.left + 4, menu.top + 3)
        for _ in range(STEPS_MAX):
            s.key("\033[<65;%sM" % inside, delay=0.03)
        assert _marks(menu)[:2] == ("^", "x"), "the wheel did not reach the end:\n" + menu.text()
        for _ in range(STEPS_MAX):
            s.key("\033[<64;%sM" % inside, delay=0.03)
        assert menu.rows() == first and _marks(menu)[:2] == ("x", "v"), menu.text()


# @scenario SC-menu-low-03
@pytest.mark.parametrize("size", LOW, ids=_size)
def test_a_click_on_a_row_after_scrolling_runs_that_row(tmp_path, size):
    """End, then a click on the last row of the File menu: Quit, not the row that stood there before."""
    with WpeSession(str(tmp_path), "int x;\n", filename="t.c", cols=size[0], rows=size[1]) as s:
        menu = Menu(s, ALT.FILE)
        s.key(END, delay=0.4)
        assert "Quit" in menu.rows()[-1], menu.text()
        at = "%d;%d" % (menu.left + 5, menu.bottom)
        s.key("\033[<0;%sM\033[<0;%sm" % (at, at), delay=0.2)
        assert s.ended_within(15) == 0


# @scenario SC-menu-low-04
@pytest.mark.parametrize("size", LOW, ids=_size)
def test_the_letter_of_a_row_out_of_view_runs_it(tmp_path, size):
    """Q in the File menu, whose Quit is below the screen."""
    with WpeSession(str(tmp_path), "int x;\n", filename="t.c", cols=size[0], rows=size[1]) as s:
        menu = Menu(s, ALT.FILE)
        assert not any("Quit" in row for row in menu.rows()), menu.text()
        s.key("q", delay=0.2)
        assert s.ended_within(15) == 0


# @scenario SC-menu-low-05
@requires("enable-ai")
@pytest.mark.wpe_row_budget(150)
@pytest.mark.parametrize("pause", [0.05, 0.8], ids=["quick", "slow"])
@pytest.mark.parametrize("size", LOW + [(80, 16)], ids=_size)
def test_the_key_of_the_review_opens_it_on_any_height(tmp_path, size, pause):
    """The bottom row names Alt-A O, whose row is at the end of the assistant's menu."""
    from test_ai_review_kept import OwnWaySession, Ws
    ws = Ws(tmp_path, builtin=RUN)
    ws.ai, ws.ui = tmp_path / "ai1.trace", tmp_path / "ui1.trace"
    env = dict(ws.env, XWPE_AI_TRACE=str(ws.ai), XWPE_UI_TRACE=str(ws.ui))
    ws.s = OwnWaySession(str(ws.dir), "int x;\n", env_extra=env, filename="t.c", cols=size[0], rows=size[1])
    with ws.s as s:
        ws.ask()
        ws.owed()
        s.key(ALT.AI, delay=pause)
        s.key("o", delay=0.5)
        assert wait_until(s, lambda: gui_owner.REVIEW_SETTLED in ws.trace(), 30, what="the review"), \
            "\n".join(s.display())
