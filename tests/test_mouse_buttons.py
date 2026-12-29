"""The middle and the right mouse button in a terminal do what they do in a window of X11.

In a file the right button copies the marked text and the middle button pastes it.  On an entry of an
open menu and in a list they choose nothing, and letting one of them go is never a click.  The same
steps are played on X11 in tests/x11/test_mouse_buttons.py.

Each row is played with the reports curses reads itself (xterm) and with those the editor reads
(vt220, whose terminfo knows no mouse), the press and the release in one write and in two.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_mouse_buttons.py
"""
import pytest

from build_config import requires
from test_ai_options import LIST_HINT, _fake_ollama_server, _ollama_env, _open_model_box
from wpe_driver import WpeSession, wait_screen, wait_until

ROWS, COLS = 24, 80
TEXT_LEFT, TEXT_TOP = 1, 2      # the screen cell of the file's first character
SEED = "one two\nthree\nfour\n"
LEFT, MIDDLE, RIGHT = 0, 1, 2   # the button's number in a report
WITH_SHIFT = 4                  # what a report adds for the Shift key
DRAGGED = 32                    # and for a pointer that moves with a button down
MENU_ENTRY = "Save As"          # only the open File menu shows it
QUIT_ENTRY = "Quit"
SEARCH_ENTRY = "Replace"        # and this one the open Search menu
FIND_FIELD = "Text to Find:"
STEP_S = 0.4

terminals = pytest.mark.parametrize("term", ["xterm-256color", "vt220"])
writes = pytest.mark.parametrize("together", [True, False], ids=["one-write", "two-writes"])


def report(button, at, end="M"):
    return "\033[<%d;%d;%d%s" % (button, at[0] + 1, at[1] + 1, end)


def click(s, button, at, together=False):
    down, up = report(button, at), report(button, at, "m")
    if together:
        s.key(down + up, delay=STEP_S)
    else:
        s.key(down, delay=STEP_S)
        s.key(up, delay=STEP_S)


def text_cell(line, col):
    return TEXT_LEFT + col, TEXT_TOP + line


def drag(s, begin, end):
    s.key(report(LEFT, begin), delay=STEP_S)
    s.key(report(LEFT + DRAGGED, end), delay=STEP_S)
    s.key(report(LEFT, end, "m"), delay=STEP_S)


def cell_of(s, words):
    for y, row in enumerate(s.display()):
        if words in row:
            return row.index(words), y
    raise AssertionError("%r is not on the screen:\n%s" % (words, "\n".join(s.display())))


def session(tmp_path, term, seed=SEED):
    return WpeSession(str(tmp_path), seed, rows=ROWS, cols=COLS, env_extra={"TERM": term})


# @scenario SC-term-key-reader-40
@terminals
@writes
def test_the_right_button_copies_the_marked_text_and_the_middle_one_pastes_it(tmp_path, term, together):
    """`one` is marked with a drag.  The right button on another line copies it and moves nothing; the
    middle button puts it before `three`, once."""
    with session(tmp_path, term) as s:
        drag(s, text_cell(0, 0), text_cell(0, 3))
        click(s, RIGHT, text_cell(2, 2), together)
        click(s, MIDDLE, text_cell(1, 0), together)
        assert wait_screen(s, "onethree"), "\n".join(s.display())
        assert s.saved_text() == "one two\nonethree\nfour\n"


# @scenario SC-term-key-reader-41
@terminals
@writes
def test_the_right_button_leaves_the_caret_where_it_is(tmp_path, term, together):
    """Neither its press nor its release is a left click: the letter typed next is where he was."""
    with session(tmp_path, term) as s:
        click(s, LEFT, text_cell(1, 2))
        click(s, RIGHT, text_cell(2, 3), together)
        s.key("Q", delay=STEP_S)
        assert s.saved_text() == "one two\nthQree\nfour\n"


# @scenario SC-term-key-reader-42
@terminals
def test_with_shift_the_left_button_extends_the_mark_and_the_right_one_cuts_it(tmp_path, term):
    """`one` is marked; a left click with Shift behind `two` makes it `one two`, a right click with Shift takes
    that away, and the middle button puts it before `three`."""
    with session(tmp_path, term) as s:
        drag(s, text_cell(0, 0), text_cell(0, 3))
        click(s, LEFT + WITH_SHIFT, text_cell(0, 7))
        click(s, RIGHT + WITH_SHIFT, text_cell(0, 1))
        click(s, MIDDLE, text_cell(1, 0))
        assert s.saved_text() == "\none twothree\nfour\n"


# @scenario SC-term-key-reader-43
@terminals
@writes
@pytest.mark.parametrize("button", [MIDDLE, RIGHT], ids=["middle", "right"])
def test_on_an_entry_of_an_open_menu_they_choose_nothing(tmp_path, term, together, button):
    with session(tmp_path, term) as s:
        click(s, LEFT, cell_of(s, "File"))
        assert wait_screen(s, MENU_ENTRY), "\n".join(s.display())
        click(s, button, cell_of(s, QUIT_ENTRY), together)
        assert s.alive(), "the button chose Quit"
        assert MENU_ENTRY in "\n".join(s.display()), "the menu went:\n" + "\n".join(s.display())
        click(s, LEFT, cell_of(s, QUIT_ENTRY))
        s.ended_within(6, what="the left button to choose Quit")


# @scenario SC-term-key-reader-44
@terminals
def test_a_right_click_during_a_drag_does_not_end_it(tmp_path, term):
    """The left button is still down when the right one is let go, so the mark goes on to where the left one
    comes up."""
    with session(tmp_path, term) as s:
        s.key(report(LEFT, text_cell(0, 0)), delay=STEP_S)
        s.key(report(LEFT + DRAGGED, text_cell(0, 2)), delay=STEP_S)
        click(s, RIGHT, text_cell(0, 2))
        s.key(report(LEFT + DRAGGED, text_cell(0, 7)), delay=STEP_S)
        s.key(report(LEFT, text_cell(0, 7), "m"), delay=STEP_S)
        click(s, RIGHT, text_cell(0, 1))
        click(s, MIDDLE, text_cell(1, 0))
        assert s.saved_text() == "one two\none twothree\nfour\n"


# @scenario SC-term-key-reader-45
@terminals
def test_a_left_click_behind_an_unused_middle_click_acts(tmp_path, term):
    """A middle click on an entry of a menu does nothing; the left click on another menu that comes with it in one
    write opens that menu."""
    with session(tmp_path, term) as s:
        click(s, LEFT, cell_of(s, "File"))
        assert wait_screen(s, MENU_ENTRY), "\n".join(s.display())
        unused, other = cell_of(s, QUIT_ENTRY), cell_of(s, "Search")
        s.key(report(MIDDLE, unused) + report(MIDDLE, unused, "m") + report(LEFT, other) + report(LEFT, other, "m"),
              delay=STEP_S)
        assert wait_screen(s, SEARCH_ENTRY), "\n".join(s.display())
        assert MENU_ENTRY not in "\n".join(s.display())


# @scenario SC-term-key-reader-50
@terminals
@pytest.mark.parametrize("button", [LEFT, MIDDLE, RIGHT], ids=["left", "middle", "right"])
def test_a_click_after_a_release_that_never_came_is_a_click(tmp_path, term, button):
    """`one` is copied, then a button goes down on `three` and is let go where the terminal does not say it (another
    pane of tmux).  The left click on `four` sets the caret there: it is not eaten, and it marks nothing.  A middle
    button pastes where it went down."""
    three = "onethree" if button == MIDDLE else "three"
    with session(tmp_path, term) as s:
        drag(s, text_cell(0, 0), text_cell(0, 3))
        click(s, RIGHT, text_cell(0, 1))
        s.key(report(button, text_cell(1, 0)), delay=STEP_S)
        click(s, LEFT, text_cell(2, 2))
        click(s, RIGHT, text_cell(2, 2))        # copies what is marked: a mark up to here would be pasted below
        s.key("Q", delay=STEP_S)
        click(s, MIDDLE, text_cell(2, 5))
        assert s.saved_text() == "one two\n%s\nfoQurone\n" % three


def open_with(*keys):
    def opened(s):
        for key in keys:
            s.key(key, delay=STEP_S)
    return opened


FILES, EDITOR_BOX = open_with("\033f", "\r"), open_with("\033o", "e")
COLOURS, PICKER = open_with("\033o", "a"), open_with("\033o", "a", "e")
ONE_COLOUR = open_with("\033o", "a", "e", "\r")
CLOSED = None                   # what the left button leads to: the box is gone

QUIET_PLACES = [                # a name, how to open the box, the words clicked on, the cell in them, what the left does
    ("check-box", EDITOR_BOX, "[ ] Show Endmark", 1, "[X] Show Endmark"),
    ("radio", EDITOR_BOX, "( ) Modern", 1, "(*) Modern"),
    ("box-cancel", EDITOR_BOX, "Cancel", 1, CLOSED),
    ("files-button", FILES, "MKdir", 1, "new.dir"),
    ("files-cancel", FILES, "Esc:Cancel", 5, CLOSED),
    ("colours-entry", COLOURS, "Desk Colors", 1, CLOSED),
    ("picker-name", PICKER, "Scrollbar", 1, "Adjust Colors"),
    ("picker-colour", PICKER, "Txt Mrk.1", -15, "Adjust Colors"),
    ("one-colour", ONE_COLOUR, "Txt Mrk.1", -15, "Adjust Colors"),
]


# @scenario SC-term-key-reader-51
@terminals
@pytest.mark.parametrize("place", QUIET_PLACES, ids=lambda p: p[0])
def test_on_these_places_only_the_left_button_acts(tmp_path, term, place):
    """The middle button, the right one and the right one with Shift change no cell of the screen and close
    nothing; the left button on the same cell acts."""
    _name, opened, words, col, outcome = place
    with session(tmp_path, term) as s:
        opened(s)
        assert wait_screen(s, words), "\n".join(s.display())
        x, y = cell_of(s, words)
        before = s.display()
        for button in (MIDDLE, RIGHT, RIGHT + WITH_SHIFT):
            click(s, button, (x + col, y))
            assert s.display() == before, "button %d changed the screen:\n%s" % (button, "\n".join(s.display()))
        click(s, LEFT, (x + col, y))
        if outcome is not CLOSED:
            assert wait_screen(s, outcome), "\n".join(s.display())
        else:
            assert wait_until(s, lambda: words not in "\n".join(s.display()), 6, what="the box to go")


# @scenario SC-term-key-reader-46
@terminals
def test_in_a_box_the_middle_button_pastes_into_the_field_and_the_right_one_does_not(tmp_path, term):
    """`one` is copied, and Find opens with an empty field: the right button in it changes nothing, the middle one
    puts `one` there."""
    with session(tmp_path, term) as s:
        s.key("\033[F", delay=STEP_S)
        drag(s, text_cell(0, 0), text_cell(0, 3))
        click(s, RIGHT, text_cell(0, 1))
        click(s, LEFT, text_cell(2, 4))
        s.key("\033s", delay=STEP_S)
        s.key("f", delay=STEP_S)
        assert wait_screen(s, FIND_FIELD), "\n".join(s.display())
        col, row = cell_of(s, FIND_FIELD)
        field = (col + len(FIND_FIELD) + 4, row)
        before = s.display()[row]
        click(s, RIGHT, field)
        assert s.display()[row] == before
        click(s, MIDDLE, field)
        assert wait_until(s, lambda: "one" in s.display()[row], 6, what="the paste"), "\n".join(s.display())
        assert s.display()[row].count("one") == 1


# @scenario SC-term-key-reader-47
@requires("enable-ai")
@pytest.mark.parametrize("button", [MIDDLE, RIGHT], ids=["middle", "right"])
def test_in_a_list_they_choose_nothing(tmp_path, button):
    """The list of models stays open under a middle or right click on a row; the left button chooses it."""
    names = ["model-%02d" % i for i in range(10)]
    srv, port = _fake_ollama_server(names)
    try:
        with WpeSession(str(tmp_path), SEED,
                        env_extra=_ollama_env("http://127.0.0.1:%d" % port, names[0])) as s:
            _, listed = _open_model_box(s, "PgUp/PgDn")
            at = next((r.index("model-04"), y) for y, r in enumerate(listed) if "model-04" in r)
            click(s, button, at)
            assert any(LIST_HINT in r for r in s.display()), "the list went:\n" + "\n".join(s.display())
            click(s, LEFT, at)
            assert wait_until(s, lambda: not any(LIST_HINT in r for r in s.display()), 6, what="the choice")
            assert wait_screen(s, "model-04"), "\n".join(s.display())
    finally:
        srv.shutdown()
