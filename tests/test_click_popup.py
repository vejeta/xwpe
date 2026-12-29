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


def _pause(s, seconds):
    """Let `seconds` of the editor's own time pass while reading what it
    writes.  The pause between two clicks is part of what is tested (the
    double-click time is the editor's, not a deadline of the machine), so it
    does not follow the wait scale; only the waits for the editor do."""
    s._read_for(seconds, seconds + SETTLE)


def _click(s, x, y, gap=CLICK_GAP, button=0):
    """One click on the 0-based cell (x, y): the press and the release in two reads."""
    s.key(SGR_PRESS % (button, x + 1, y + 1), delay=0)
    _pause(s, PRESS_GAP)
    s.key("\033[<%d;%d;%dm" % (button, x + 1, y + 1), delay=0)
    _pause(s, gap)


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
            s.key((SGR_PRESS % (0, x + 1, 1)) + ("\033[<0;%d;%dm" % (x + 1, 1)), delay=0)
            _pause(s, gap)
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
    ("\033a", r"Permission policy"),   # the prefix dropdown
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


def _typed_as_one(s, cells):
    """Clicks on `cells` in one write: each press after the first is made while
    the screen still shows what the one before found there."""
    s.key("".join((SGR_PRESS % (0, x + 1, y + 1)) +
                  ("\033[<0;%d;%dm" % (x + 1, y + 1)) for x, y in cells),
          delay=SETTLE)
    s.key("", delay=SETTLE)


# The row of the list the first click chooses, as rows off the Containment
# row, and whether the later clicks are on the mark itself.
STILL_SHOWN = {
    "another column of the row": lambda left, x, y: [(left + 3, y), (x, y)],
    "another row": lambda left, x, y: [(left + 3, y - 1), (x, y)],
    "the fourth on the cell": lambda left, x, y: [(x, y)] * 4,
}


# @scenario SC-box-04
@pytest.mark.parametrize("where", sorted(STILL_SHOWN))
def test_a_press_on_a_list_still_shown_never_sets_what_it_covered(tmp_path, where):
    def clicks_on(s, x, y, frame):
        top, bottom, left, right = frame
        assert top < y - 1 < y < bottom and left + 4 < x < right, (frame, x, y)
        _typed_as_one(s, STILL_SHOWN[where](left, x, y))
    row = _list_and_containment(tmp_path, clicks_on)
    assert "(*) Standard" in row, "a press on the list changed the setting: " + row


# @scenario SC-box-04
def test_a_press_beside_a_list_still_shown_acts(tmp_path):
    """What the list did not cover looked the same before and after it: a press
    there made with the one that chose a row is taken."""
    seen = {}

    def clicks_on(s, x, y, frame):
        top, bottom, left, right = frame
        shown = s.display(drain=0.3)
        row = next(r for r, line in enumerate(shown) if "Web access" in line)
        col = shown[row].index("[ ] Web access") + 1
        assert row < top, (frame, row, col)
        _typed_as_one(s, [(left + 3, y), (col, row)])
        seen["after"] = s.display(drain=0.6)
    _list_and_containment(tmp_path, clicks_on)
    assert any("[X] Web access" in r for r in seen["after"]), \
        "the box above the list was not marked:\n" + "\n".join(seen["after"])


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


def _first_line_number(rows):
    """The number in the first text row of the window ("int line07 = ...")."""
    for r in rows[2:]:
        hit = re.search(r"int line(\d+)", r)
        if hit:
            return int(hit.group(1))
    raise AssertionError("no text row on the screen:\n" + "\n".join(rows[:8]))


# @scenario SC-box-04
@pytest.mark.parametrize("gap", [0.12, SLOW_GAP + 0.05])
def test_steady_clicks_after_a_popup_are_not_lost(tmp_path, gap):
    # About closed by a click on the text's down arrow, then eight clicks on
    # the arrow, a few tenths apart: the popup's click is forgotten after the
    # second click it dropped, so a triple click goes whole and the fourth acts.
    # (the arrow moves the cursor down a line a click)
    with WpeSession(str(tmp_path), SEED, rows=ROWS, cols=COLS, env_extra=ENV) as s:
        start = s.display(drain=0.3)
        before = s.screen.cursor.y
        y = max(i for i, r in enumerate(start) if len(r) >= COLS and r[COLS - 1] == "v")
        s.key("\033#", delay=0.6)
        s.key("\r", delay=0.8)                       # the first row, About
        assert wait_screen(s, "Kruse"), "About did not open"
        _clicks(s, COLS - 1, y, 9, gap)   # the first, off About, closes it
        s.display(drain=0.6)
        after = s.screen.cursor.y
    assert after - before >= 6, \
        "eight steady clicks on the arrow moved the cursor %d lines, not six or more" % (after - before)


# @scenario SC-box-04
@pytest.mark.parametrize("gap", [0.12, SLOW_GAP + 0.05])
def test_steady_clicks_on_a_menu_title_keep_acting(tmp_path, gap):
    with WpeSession(str(tmp_path), SEED, rows=ROWS, cols=COLS, env_extra=ENV) as s:
        bar = s.display(drain=0.3)[0]
        x = bar.index("File") + 1
        states = [s.display(drain=0)]
        for _ in range(8):
            _click(s, x, 0, gap)
            states.append(s.display(drain=0))
        s.key("", delay=0.5)
    changes = sum(1 for a, b in zip(states, states[1:]) if a != b)
    # opens on the first click, closes on the fourth, opens on the seventh
    assert changes >= 3, "eight steady clicks on File changed the screen %d times" % changes


# @scenario SC-ai-options-19
def test_a_double_click_on_the_model_field_leaves_its_list_open(tmp_path):
    # The first click opens the list under the field; the second, a moment
    # later on the same field, is part of the same double click and must not
    # close what the first opened.
    names = ["model-%02d" % i for i in range(10)]
    srv, port = _fake_ollama_server(names)
    try:
        with WpeSession(str(tmp_path), SEED, rows=ROWS, cols=COLS,
                        env_extra=_ollama_env("http://127.0.0.1:%d" % port, names[0])) as s:
            s.key("\033o", delay=0.5)
            s.key("i", delay=0.6)
            assert wait_screen(s, MODEL_FIELD_LABEL), "the AI settings dialog did not open"
            shown = s.display(drain=0.3)
            y = next(i for i, r in enumerate(shown) if MODEL_FIELD_LABEL in r)
            x = shown[y].index(names[0]) + 2          # on the button's caption
            _clicks(s, x, y, 2)
            listed = s.display(drain=0.6)
    finally:
        srv.shutdown()
    assert any(LIST_HINT in r for r in listed), \
        "a double click on the Model field left no list open:\n" + "\n".join(listed)


# @scenario SC-hold-title-01
@pytest.mark.parametrize("how", ["click", "tap"])
@pytest.mark.parametrize("opener", ["key", "click"])
def test_a_press_on_the_open_dropdowns_own_title_closes_it_for_good(tmp_path, how, opener):
    # As Turbo Vision does: the second press on File closes the dropdown, and it
    # stays closed (it was said to close and open again).
    with WpeSession(str(tmp_path), SEED, rows=ROWS, cols=COLS, env_extra=ENV) as s:
        bar = s.display(drain=0.3)[0]
        x = bar.index("File") + 1
        if opener == "key":
            s.key("\033f", delay=0.6)
        else:
            _click(s, x, 0, SETTLE)
        assert "File-Manager" in "\n".join(s.display(drain=0.4)), "the File menu did not open"
        if how == "tap":
            _tap(s, x, 0)
        else:
            _click(s, x, 0, SETTLE)
        assert wait_until(s, lambda: "File-Manager" not in "\n".join(s.display(drain=0))), \
            "the second press on File did not close the dropdown"
        later = s.display(drain=0.8)
    assert "File-Manager" not in "\n".join(later), "the File dropdown opened again"
