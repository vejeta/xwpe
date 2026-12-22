"""The second click of a double click that closed a popup, on the terminal.

A click belongs to the popup from its press to its release: press, drags and
release of the second click are dropped together, so the cursor does not jump
to the text under the popup, and a row that opens a dialog counts as well.
Only the second click on the place the first one closed is dropped: clicks
along the menu bar, a list row and another thing on the same screen row, and
any click after the double-click time act at once.

Each row sends the clicks as separate reads (press, then release), as a hand
does; curses folds a press and a release that come in one read.
"""
import re
import pytest
from wpe_driver import WpeSession, wait_screen, wait_until
from test_ai_options import (_fake_ollama_server, _ollama_env, _open_model_box,
                             _box_frame, LIST_HINT, SGR_PRESS, SGR_RELEASE,
                             MODEL_FIELD_LABEL)

SEED = "".join("int line%02d = one + two + three + four;\n" % i for i in range(60))
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "OPENAI_API_KEY": ""}
COLS, ROWS = 100, 34
PRESS_GAP = 0.06       # the pause between a press and its release
CLICK_GAP = 0.12       # the pause between two clicks of a double click
SLOW_GAP = 0.25
SETTLE = 1.0


def _click(s, x, y, gap=CLICK_GAP, button=0):
    """One click on the 0-based cell (x, y): the press and the release in two reads."""
    s.key(SGR_PRESS % (button, x + 1, y + 1), delay=PRESS_GAP)
    s.key("\033[<%d;%d;%dm" % (button, x + 1, y + 1), delay=gap)


def _clicks(s, x, y, n, gap=CLICK_GAP):
    for _ in range(n):
        _click(s, x, y, gap)
    s.key("", delay=SETTLE)


def _shown(s, tag):
    """The screen with the session's folder name out of it, and the cursor."""
    rows = [r.replace(tag, "T" * len(tag)).rstrip() for r in s.display(drain=0.6)]
    return rows, (s.screen.cursor.x, s.screen.cursor.y)


def _differences(a, b):
    return [(i, p, q) for i, (p, q) in enumerate(zip(a[0], b[0])) if p != q]


# What each menu row shows in the dropdown, the menu's Alt letter, and the row
# that one click runs.  The menus are the ones of the editor's own bar.
MENU_ROWS = [
    ("#", r"About WE"),
    ("w", r"Zoom"),
    ("w", r"Tile"),
    ("f", r"Save +F2"),
    ("o", r"ProGramming"),
    ("o", r"File-"),
    ("o", r"Compi"),
]


def _open_menu_and_find(s, letter, pattern):
    """Open the menu with its Alt letter; the cell inside its row `pattern`."""
    before = s.display(drain=0.3)
    s.key("\033" + letter, delay=0.6)
    shown = s.display(drain=0.3)
    for y in range(2, len(shown)):
        hit = re.search(pattern, shown[y])
        if hit and shown[y] != before[y]:
            return hit.start() + 1, y
    raise AssertionError("no row %r in the menu:\n%s" % (pattern, "\n".join(shown[:16])))


def _after(tmp_path, tag, letter, pattern, n):
    folder = tmp_path / tag
    folder.mkdir()
    with WpeSession(str(folder), SEED, rows=ROWS, cols=COLS, env_extra=ENV) as s:
        x, y = _open_menu_and_find(s, letter, pattern)
        _clicks(s, x, y, n)
        return _shown(s, tag)


# @scenario SC-box-04
@pytest.mark.parametrize("letter,pattern", MENU_ROWS)
def test_the_second_click_on_a_menu_row_does_nothing(tmp_path, letter, pattern):
    one = _after(tmp_path, "single", letter, pattern, 1)
    two = _after(tmp_path, "double", letter, pattern, 2)
    assert not _differences(one, two), \
        "the second click changed the screen: %r" % _differences(one, two)[:4]
    assert one[1] == two[1], "the second click moved the cursor %r to %r" % (one[1], two[1])


# @scenario SC-box-04
@pytest.mark.parametrize("gap", [0.12, 0.25])
def test_quick_clicks_along_the_menu_bar_all_act(tmp_path, gap):
    # Six entries of the bar clicked one after the other, a click each, so
    # fast that two are inside the double-click time: none is lost.
    with WpeSession(str(tmp_path), SEED, rows=ROWS, cols=COLS, env_extra=ENV) as s:
        bar = s.display(drain=0.3)[0]
        lost = []
        previous = None
        for title in ("File", "Edit", "Search", "Block", "Options", "Window"):
            x = bar.index(title) + 1
            s.key((SGR_PRESS % (0, x + 1, 1)) + ("\033[<0;%d;%dm" % (x + 1, 1)), delay=gap)
            now = s.display(drain=0)
            if previous is not None and now == previous:
                lost.append(title)
            previous = now
        s.key("", delay=0.5)
    assert not lost, "clicks along the bar were dropped: %r" % lost


def _list_and_containment(tmp_path, clicks_on):
    """The model list open over the Containment row; `clicks_on(s, x, y, frame)`
    clicks; returns the Containment row afterwards."""
    names = ["model-%02d" % i for i in range(30)]
    srv, port = _fake_ollama_server(names)
    try:
        with WpeSession(str(tmp_path), SEED, rows=40, cols=COLS,
                        env_extra=_ollama_env("http://127.0.0.1:%d" % port, names[0])) as s:
            opened, listed = _open_model_box(s, "PgUp/PgDn")
            frame = _box_frame(listed, "Model (30)", LIST_HINT)
            y = next(i for i, r in enumerate(opened) if "Containment:" in r)
            x = opened[y].index(") Off") - 1
            clicks_on(s, x, y, frame)
            return s.display(drain=0.6)[y]
    finally:
        srv.shutdown()


def _tap(s, x, y):
    """A tap: the press and the release in one read."""
    s.key((SGR_PRESS % (0, x + 1, y + 1)) + ("\033[<0;%d;%dm" % (x + 1, y + 1)), delay=SETTLE)


def _slow_click(s, x, y):
    """The same click as two reads, the press held a moment."""
    _click(s, x, y, gap=SETTLE)


def _after_row_click(tmp_path, tag, opener, pattern, click):
    folder = tmp_path / tag
    folder.mkdir()
    with WpeSession(str(folder), SEED, rows=ROWS, cols=COLS, env_extra=ENV) as s:
        before = s.display(drain=0.3)
        s.key(opener, delay=0.6)
        shown = s.display(drain=0.3)
        for y in range(2, len(shown)):
            hit = re.search(pattern, shown[y])
            if hit and shown[y] != before[y]:
                click(s, hit.start() + 1, y)
                return _shown(s, tag)
    raise AssertionError("no row %r in the menu" % pattern)


# What each shape of dropdown has: the bar's own menus, and the dropdown that
# hangs from a prefix key (the assistant's Alt-A menu) and has no bar entry.
TAP_ROWS = [
    ("\033f", r"Save As"),          # a bar dropdown, a row that opens a dialog
    ("\033o", r"AI "),              # a bar dropdown, a row below the first
    ("\033w", r"Tile"),             # a bar dropdown, a row that acts at once
    ("\033a", r"Permissions"),      # the prefix dropdown
]


# @scenario SC-box-04
@pytest.mark.parametrize("opener,pattern", TAP_ROWS)
def test_a_tap_on_a_dropdown_row_runs_the_row_pressed(tmp_path, opener, pattern):
    # Press and release in one read left no step of the held button to name
    # the row, and the first row of the menu ran instead.
    tapped = _after_row_click(tmp_path, "tapped", opener, pattern, _tap)
    slow = _after_row_click(tmp_path, "slowly", opener, pattern, _slow_click)
    assert not _differences(tapped, slow), \
        "a tap ran another row than a slow click: %r" % _differences(tapped, slow)[:4]


# @scenario SC-box-04
def test_the_third_click_over_containment_goes_with_the_second(tmp_path):
    row = _list_and_containment(tmp_path, lambda s, x, y, fr: _clicks(s, x, y, 3))
    assert "(*) Standard" in row, "three clicks changed the safety setting: " + row


# @scenario SC-box-04
@pytest.mark.parametrize("gap", [0.12, 0.3])
def test_a_list_row_and_the_mark_beside_it_both_act(tmp_path, gap):
    # A list row chosen, then the Off mark on the same screen row, farther
    # along than a hand's double click: both are deliberate and act.
    def clicks_on(s, x, y, frame):
        assert x - (frame[2] + 3) > 8, "the mark is not apart from the list row"
        _click(s, frame[2] + 3, y, gap)
        _click(s, x, y, 0.8)
    row = _list_and_containment(tmp_path, clicks_on)
    assert "(*) Off" in row, "the click on the Off mark was lost: " + row
