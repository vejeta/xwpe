"""The Metals Doctor window shows its status icons as marks a user can read.

A language server pushes the Doctor as HTML whose icons are character
entities (&#10060; &#9989; &#9888;&#65039;).  The window shows each one as the
icon on a UTF-8 terminal and as a word ([x], [ok], [!]) on one that is not,
and never as the entity text, nor a character that reorders the line.  A wide
icon takes its two cells, and one that meets the window's right edge is not
drawn over the scroll bar.  The server here is a stand-in that pushes the
report once it has the file; the rows read the computed cells and their
colours off the screen.
"""
import pytest
from wcwidth import wcswidth

from test_window_kind import (ALT_Q, DOCTOR_SENT, DOCTOR_SETTLE_S,
                              DOCTOR_TITLE, MAIN_C, OPEN_WAIT_S, SOURCE,
                              install_doctor_server, screen_text, session_in)
from wpe_driver import wait_until

UTF8_ENV = {"LC_ALL": "C.UTF-8", "LANG": "C.UTF-8"}
DOCTOR_WINDOW_KEY = "\0333"   # Alt-3: the Doctor is the third window
C_ENV = {"LC_ALL": "C", "LANG": "C", "LC_CTYPE": "C"}

REPORT = ("Doctor</h1><p>&#10060; bad</p><p>&#9989; good</p>"
          "<p>&#9888;&#65039; warn</p><p>q&#8238;r &amp; s</p><p>t&#27;u")

# Per locale: the icon of each report line, the cells that follow it.
UTF8_ROWS = (("\u274c", " bad"), ("\u2705", " good"), ("\u26a0", " warn"))
C_ROWS = (("[x]", " bad"), ("[ok]", " good"), ("[!]", " warn"))
OVERRIDE_ROW = "q\\u202er & s"
CONTROL_ROW = "t&#27;u"

# The Doctor window's text starts in this column; its scroll bar is the
# terminal's last column.
DOCTOR_TEXT_X = 2
EMOJI = "\U0001F600"
EDGE_FILL = "A"     # the line whose emoji lands on the last text column
FIT_FILL = "B"      # the line whose emoji ends on the last text column


def doctor_screen(tmp_path, env, report=REPORT, cols=None):
    """The editor's pyte buffer once the stand-in server's Doctor is up."""
    server_env = install_doctor_server(tmp_path, report)
    server_env.update(env)
    size = {}
    if cols is not None:
        size["cols"] = cols
    return session_in(tmp_path, filename=MAIN_C, seed=SOURCE,
                      env_extra=server_env, **size)


def find_text(w, needle):
    """(row, column) of the first cell of @needle, read cell by cell so a
    wide glyph's empty second cell does not shift the column."""
    buf = w.screen.buffer
    for y in range(w.screen.lines):
        cells = "".join(buf[y][x].data or "" for x in range(w.screen.columns))
        if needle in cells:
            for x in range(w.screen.columns):
                run = ""
                for k in range(x, w.screen.columns):
                    run += buf[y][k].data or ""
                    if len(run) >= len(needle):
                        break
                if run == needle:
                    return y, x
    raise AssertionError("%r not on screen:\n%s" % (needle, screen_text(w)))


def push_the_doctor(w, tmp_path):
    w.key(ALT_Q, "e", delay=2.0)
    assert wait_until(w, lambda: (tmp_path / DOCTOR_SENT).exists(),
                      tmo=OPEN_WAIT_S, what="the server to push its report"), \
        screen_text(w)
    w.display(drain=DOCTOR_SETTLE_S)
    w.key(DOCTOR_WINDOW_KEY, delay=0.8)
    assert wait_until(w, lambda: "=== %s ===" % DOCTOR_TITLE in screen_text(w),
                      tmo=OPEN_WAIT_S, what="the Doctor window"), \
        screen_text(w)


def assert_marks(w, marks):
    """Each icon and the text after it is on one row; a wide icon has its
    second cell empty, as one glyph drawn in two cells; and the icon's cell
    has the colours of the text next to it (drawn as text, not as a box)."""
    buf = w.screen.buffer
    for icon, rest in marks:
        y, x = find_text(w, icon + rest)
        icon_cells = wcswidth(icon)
        if icon_cells == 2:
            assert buf[y][x + 1].data == "", \
                "the icon %r is not one glyph in two cells" % icon
        text_x = x + icon_cells + 1
        assert buf[y][text_x].data == rest[1], (icon, buf[y][text_x].data)
        icon_cell, text_cell = buf[y][x], buf[y][text_x]
        assert (icon_cell.fg, icon_cell.bg) == (text_cell.fg, text_cell.bg), \
            "the icon %r has other colours than its text: %r vs %r" \
            % (icon, (icon_cell.fg, icon_cell.bg),
               (text_cell.fg, text_cell.bg))
        assert icon_cell.bg != "red", "the icon cell is painted as an error"


def assert_no_raw_entity(w):
    shown = screen_text(w)
    for raw in ("&#10060;", "&#9989;", "&#9888;", "&#65039;", "&#8238;",
                "&amp;"):
        assert raw not in shown, "%r reached the window:\n%s" % (raw, shown)
    assert "\u202e" not in shown, "a reordering character reached the screen"
    assert "\x1b" not in shown, "an escape reached the screen"


@pytest.mark.parametrize("env,marks", [
    pytest.param(UTF8_ENV, UTF8_ROWS, id="utf8-terminal-shows-the-icons"),
    pytest.param(C_ENV, C_ROWS, id="plain-terminal-shows-words"),
])
def test_the_doctor_shows_its_icons_as_marks(tmp_path, env, marks):
    with doctor_screen(tmp_path, env) as w:
        push_the_doctor(w, tmp_path)
        assert w.alive(), "the editor died on the pushed report"
        assert_marks(w, marks)
        assert_no_raw_entity(w)
        find_text(w, OVERRIDE_ROW)
        find_text(w, CONTROL_ROW)


def edge_report(cols):
    """Two lines: an emoji on the last text column of a Doctor window
    @cols wide, and one that ends there."""
    last_text_x = cols - 2
    edge = EDGE_FILL * (last_text_x - DOCTOR_TEXT_X)
    fit = FIT_FILL * (last_text_x - 1 - DOCTOR_TEXT_X)
    return ("Doctor</h1><p>%s&#x1F600;Z</p><p>%s&#x1F600;Z</p><p>end"
            % (edge, fit))


@pytest.mark.parametrize("cols", [
    pytest.param(80, id="full-width"),
    pytest.param(41, id="narrow"),
])
def test_a_wide_emoji_at_the_right_edge_stays_inside_the_window(tmp_path,
                                                                cols):
    """An emoji that would start on the window's last text column has no
    second cell there: it is not drawn, half of it is never shown, and the
    scroll bar keeps its column.  One cell further left it is drawn whole."""
    with doctor_screen(tmp_path, UTF8_ENV, edge_report(cols), cols) as w:
        push_the_doctor(w, tmp_path)
        buf = w.screen.buffer
        bar_x, last_text_x = cols - 1, cols - 2
        edge_y, _ = find_text(w, EDGE_FILL * 8)
        fit_y, _ = find_text(w, FIT_FILL * 8)
        below = buf[edge_y + 3][bar_x]
        for y in (edge_y, fit_y):
            bar = buf[y][bar_x]
            assert bar.data and bar.data == below.data, \
                "the scroll bar lost its cell on row %d:\n%s" \
                % (y, screen_text(w))
            assert (bar.fg, bar.bg) == (below.fg, below.bg), \
                "the scroll bar cell changed colour on row %d" % y
        assert buf[edge_y][last_text_x].data == " ", \
            "the edge cell holds %r:\n%s" % (buf[edge_y][last_text_x].data,
                                             screen_text(w))
        assert buf[fit_y][last_text_x - 1].data == EMOJI, screen_text(w)
        assert buf[fit_y][last_text_x].data == "", screen_text(w)
