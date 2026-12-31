"""A click on a shown menu acts, whatever was typed ahead of it (terminal).

The terminal gives no time of a press, so the editor places it among the bytes
it was sent.  Keys and old mouse reports that curses hands out folded, and
bytes another program read, must not leave a later click placed before the
screen it was made on: that click would be dropped.
"""
import pytest
from test_callback_says import Says
from wpe_driver import WpeSession, wait_screen, wait_until

ROWS, COLS = 44, 120
TEXT = "".join("L%02d %s\n" % (i, "a" * 90) for i in range(60))
SLOW_TEXT = "".join("L%04d %s\n" % (i, "a" * 60) for i in range(1000))
SLOW_SAVE = {"XWPE_TEST_FAULT": "save-slow:300"}
SLOW_SAVE_S = 6.0              # longer than such a save of SLOW_TEXT takes
TRACE, TRACE_TAIL = "ui.trace", 60
SGR, X10 = "SGR reports", "old reports"
DOWN = "\033OB"
DRAG = "\033[<%d;%d;%d%s"      # button, column, row (1-based), M or m
BOX_WORD = "Kruse"             # in the About box
SETTLE = 1.0

each_report = pytest.mark.parametrize("report", [SGR, X10])


def _click(col, row, report=SGR):
    """One click on the 0-based cell, press and release."""
    if report == X10:
        at = chr(33 + col) + chr(33 + row)
        return "\033[M " + at + "\033[M#" + at
    at = "%d;%d" % (col + 1, row + 1)
    return "\033[<0;%sM\033[<0;%sm" % (at, at)


def _session(tmp_path, report=SGR, text=TEXT, **env):
    if report == X10:
        env["TERM"] = "rxvt"            # its description names the old report
    return WpeSession(str(tmp_path), text, rows=ROWS, cols=COLS, env_extra=env)


def _shown(s):
    return "\n".join(s.display(drain=0.4))


def _find(s, needle):
    """The (column, row) of the first place `needle` stands on the screen."""
    assert wait_screen(s, needle), "no %r on the screen:\n%s" % (needle, _shown(s))
    shown = s.display(drain=0.4)
    row = next(i for i, line in enumerate(shown) if needle in line)
    return shown[row].index(needle), row


def _typed_and_saved(s):
    """Type a letter, save, and return the file."""
    s.key("Q", delay=SETTLE)
    s.save()
    return s.text()


def _marks_in(text):
    """At which cells of the screen the typed letters of a file's text stand."""
    return [(line.index("Q") + 1, i + 2)
            for i, line in enumerate(text.split("\n")) if "Q" in line]


def _marks(s):
    """Type a letter and say at which cells of the screen the letters stand."""
    return _marks_in(_typed_and_saved(s))


def _account(s, tmp_path, read, before):
    """What a lost click looks like: whether the letter went elsewhere, nowhere,
    or the file was read before the editor had written it (@read, against what
    it holds once a slow save is over), the screen @before the letter, the
    screen now and what the editor's trace says of each click."""
    now = "\n".join(s.display(drain=SLOW_SAVE_S))
    whole = s.text()
    trace = (tmp_path / TRACE).read_text(errors="replace").split("\n")
    return ("the click was lost: %d bytes read, the letter at %s; %d bytes after the save, the letter at %s\n"
            "--- before the letter\n%s\n--- now\n%s\n--- trace\n%s"
            % (len(read), _marks_in(read), len(whole), _marks_in(whole), before, now, "\n".join(trace[-TRACE_TAIL:])))


@each_report
def test_a_click_on_a_menu_acts_after_arrows_typed_ahead(tmp_path, report):
    """Alt-F and thirty Downs come in one read; a click on Grep a second later."""
    with _session(tmp_path, report) as s:
        s.key("\033f" + DOWN * 30, delay=SETTLE)
        col, row = _find(s, "Grep")
        s.key(_click(col, row, report), delay=SETTLE)
        assert "Cancel" in _shown(s), "the click on the menu's row was lost"


@each_report
@pytest.mark.parametrize("ahead", ["arrows", "a second click"])
def test_a_click_where_a_menu_was_acts_after_what_was_typed_with_save(tmp_path, report, ahead):
    """Something waits behind the click on Save while the file is written; a
    click under it, made after the menu had gone, acts."""
    with _session(tmp_path, report, SLOW_TEXT, XWPE_UI_TRACE=str(tmp_path / TRACE), **SLOW_SAVE) as s:
        s.key("x", delay=SETTLE)
        s.key("\033f", delay=SETTLE)
        col, row = _find(s, "Save")
        save = _click(col, row, report)
        s.key(save + (DOWN * 10 if ahead == "arrows" else save), delay=1.5)
        at = (col + 3, row + 4)
        s.key(_click(*at, report), delay=6.0)
        before = _shown(s)
        text = _typed_and_saved(s)
        assert _marks_in(text) == [at], _account(s, tmp_path, text, before)


@pytest.mark.parametrize("cut", [3, 5])
def test_an_old_report_cut_in_two_answers_the_box(tmp_path, cut):
    """The first bytes of a click come alone, the rest a little later."""
    with _session(tmp_path, X10) as s:
        s.key("\033#", delay=0.5)
        s.key("\r", delay=0.6)
        click = _click(*_find(s, BOX_WORD), X10)
        s.key(click[:cut], delay=0.2)
        s.key(click[cut:], delay=SETTLE)
        assert BOX_WORD not in _shown(s), "the click on the box was lost"


def test_a_click_where_a_menu_was_acts_after_a_shell_read_what_was_typed(tmp_path):
    """File > Shell from the menu with the shell's own line typed ahead: the
    shell reads it, not the editor."""
    with _session(tmp_path, SHELL="/bin/sh") as s:
        s.key("\033f", delay=0.6)
        col, row = _find(s, "SHell")
        s.key(_click(col, row) + "echo %s\nexit\n" % ("w" * 200), delay=2.0)
        assert wait_until(s, lambda: "L00" in _shown(s)), _shown(s)
        s.key(_click(col + 3, row), delay=SETTLE)
        assert _marks(s) == [(col + 3, row)], "the click was lost"


def test_a_click_on_a_new_screen_the_editor_still_sends_acts(tmp_path):
    """The box is off the screen and the editor, on a slow line, still busy
    with that: a click made in between was made on the text."""
    with _session(tmp_path, XWPE_TEST_FAULT="frame-slow:1500") as s:
        s.key("\033#", delay=4.0)
        s.key("\r", delay=4.0)
        col, row = _find(s, BOX_WORD)
        s.key("\033", delay=0)
        assert wait_until(s, lambda: BOX_WORD not in "\n".join(s.display(drain=0.05)))
        s.key(_click(col + 2, row), delay=4.0)
        assert _marks(s) == [(col + 2, row)], "the click was dropped"


NOTICE = "said by a callback"
TEXT_CELL = (6, 2)             # the first line's sixth letter


@pytest.fixture
def beside_a_notice(tmp_path):
    """A window of numbered lines with a box nobody asked for on the screen."""
    desk = Says(tmp_path)
    with _session(tmp_path, **desk.env("callback-says:1@1")) as s:
        desk.ask()
        assert wait_screen(s, NOTICE), _shown(s)
        yield s


@pytest.mark.parametrize("clicks", [1, 2])
def test_each_click_on_the_arrow_beside_a_notice_acts(beside_a_notice, clicks):
    """The first closes the box and goes on; the second of a double click too."""
    s = beside_a_notice
    shown = s.display(drain=0.4)
    row = max(i for i, line in enumerate(shown) if line.rstrip().endswith("v"))
    col = len(shown[row].rstrip()) - 1
    s.key(_click(col, row) * clicks, delay=SETTLE)
    s.key("Q", delay=SETTLE)
    s.save()
    lines = [i for i, line in enumerate(s.text().split("\n")) if "Q" in line]
    assert lines == [clicks], "%d clicks moved the cursor to %s" % (clicks, lines)


@pytest.mark.parametrize("gap", [0, 0.2])
def test_a_drag_that_begins_beside_a_notice_marks_the_text(beside_a_notice, gap):
    s = beside_a_notice
    col, row = TEXT_CELL
    s.key(DRAG % (0, col + 1, row + 1, "M"), delay=gap)
    s.key(DRAG % (32, col + 4, row + 1, "M"), delay=gap)
    s.key(DRAG % (0, col + 5, row + 1, "m"), delay=SETTLE)
    s.key("\030", delay=0.5)               # Ctrl-X cuts what is marked
    s.save()
    assert s.text().split("\n")[0] == "L00 " + "a" * 86, "nothing was marked"
