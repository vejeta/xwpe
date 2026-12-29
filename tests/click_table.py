"""What becomes of a click made on a screen that changed before it was read.

One table for the three displays: tests/test_click_table.py plays it in the
terminal, tests/x11/test_click_table_gui.py on X11 and its twin on Wayland.
A case drives the editor through a Hand, says at which cell the user pressed,
and names what he expects: the click acts where he made it, or does nothing.

`with hand.held():` is the editor busy: what is typed and pressed in it was
done while the screen still showed what it showed before.
"""
import os
import re

import gui_owner

ACTS = "the click sets the cursor"
DROPPED = "the cursor stays home"
BOX_STAYS = "the box is still there"
BOX_ANSWERED = "the box is gone"

TEXT_TOP, TEXT_LEFT = 2, 1     # the screen's cell of the text's first cell
TEXT = "".join("L%02d %s\n" % (i, "a" * 70) for i in range(60))
WIDE_TEXT = "".join("L%02d %s\n" % (i, "a" * 300) for i in range(60))
ROWS_CUT = 3
# a Save of this many rows takes some seconds under the save-slow seam
SLOW_TEXT = "".join("L%04d %s\n" % (i, "a" * 60) for i in range(1000))
SLOW_SAVE = {"XWPE_TEST_FAULT": "save-slow:300"}
SLOW_SAVE_S = 7
SLOW_KEYS = {"XWPE_TEST_FAULT": "key-slow:300"}
AWAY = (60, 20)                # a cell of the text, under no menu
BESIDE = (5, 20)               # a cell of the text no box covers
SAVE_ROW = (8, 5)              # Save in the File menu
CANCEL = (36, 14)              # a cell of Cancel, from the corner of the Grep box
MOVE_RIGHT, MOVE_DOWN = 6, 2   # what the Grep box is moved by
MENUS_PAST_THE_RECORD = 14     # each opened and closed: more screens than are kept
PRESS_GAP_S = 0.25             # shorter than the editor takes for a key
SMALLER = (110, 36)            # columns and rows after the resize
SHELL_S = 4
COMPILER_CANCEL = (38, 19)     # a cell of Cancel, from the corner of that box
SAYS_FIFO = "says.fifo"        # in the editor's own folder, made before it starts
# a notice from a callback, said when the row writes to the fifo
NOTICE = {"XWPE_UI_HOLD": "callback-says-quiet=" + SAYS_FIFO,
          "XWPE_TEST_FAULT": "callback-says:1@1"}
PLACED = r"layout placed %s at (\d+),(\d+) "
DEPTH = re.compile(r"modal (?:enter|leave) depth=(\d+)")

CASES = []


def case(name, expects, text=TEXT, env=None):
    """Put a case in the table: its name, what the user expects, the text and
    the editor's own seams."""
    def add(play):
        CASES.append((name, expects, text, env or {}, play))
        return play
    return add


def box_corner(hand, what):
    """The left column and top row the editor gave the last box called @what."""
    return tuple(int(v) for v in re.findall(PLACED % what, gui_owner.trace_text(hand.trace))[-1])


def ask_the_notice(folder):
    """Write to the fifo: the editor's callback says its piece."""
    fd = os.open(os.path.join(folder, SAYS_FIFO), os.O_RDWR)
    try:
        os.write(fd, b"x")
    finally:
        os.close(fd)


def boxes_open(hand):
    """How many boxes the screen's owner has open."""
    depths = DEPTH.findall(gui_owner.trace_text(hand.trace))
    return int(depths[-1]) if depths else 0


def _off(cell, columns, rows):
    return cell[0] + columns, cell[1] + rows


def _grep(hand):
    """Open File > Grep; the cell of its Cancel."""
    hand.key("alt+f", "g")
    hand.settle()
    return _off(box_corner(hand, "a dialog"), *CANCEL)


def _about(hand):
    """Open the About box; a cell inside it."""
    hand.key("alt+f", "Left", "a")
    hand.settle()
    return _off(box_corner(hand, "the About box"), 5, 4)


def _move_box(hand):
    hand.key("alt+F2")
    hand.key(*["Right"] * MOVE_RIGHT)
    hand.key(*["Down"] * MOVE_DOWN)
    hand.key("Return")


@case("a box moved", BOX_STAYS)
def _box_moved(hand):
    at = _off(_grep(hand), MOVE_RIGHT, MOVE_DOWN)
    with hand.held():
        _move_box(hand)
        hand.click(at)                  # on the frame then, on Cancel now


@case("a box seen where it was moved to", BOX_ANSWERED)
def _box_moved_and_seen(hand):
    at = _off(_grep(hand), MOVE_RIGHT, MOVE_DOWN)
    _move_box(hand)
    hand.settle()
    hand.click(at)


def _cancel_when_smaller(hand):
    """Grep open at the first size; where its Cancel stands at the smaller."""
    first = _grep(hand)
    hand.resize(*SMALLER)
    hand.settle()
    smaller = _off(box_corner(hand, "a dialog"), *CANCEL)
    assert smaller != first, "the resize did not move the box"
    return smaller


@case("a box laid out again by a resize", BOX_STAYS)
def _box_resized(hand):
    at = _cancel_when_smaller(hand)
    hand.resize(*hand.size)
    hand.settle()
    with hand.held():
        hand.resize(*SMALLER)
        hand.click(at)


@case("a box seen after a resize", BOX_ANSWERED)
def _box_resized_and_seen(hand):
    hand.click(_cancel_when_smaller(hand))


@case("a menu closed and opened again", BOX_STAYS)
def _menu_again(hand):
    hand.key("alt+f")
    hand.settle()
    with hand.held():
        hand.key("Escape", "alt+f")
        hand.click(SAVE_ROW)


@case("a box closed over a menu's place", DROPPED)
def _about_closed(hand):
    at = _about(hand)
    with hand.held():
        hand.key("Escape")
        hand.click(at)


@case("a box opened after a press beside it", BOX_STAYS)
def _box_opened(hand):
    with hand.held():
        hand.key("alt+f", "Left", "a")
        hand.click(BESIDE)


@case("a menu opened after a press beside it", BOX_STAYS)
def _menu_opened(hand):
    """A menu closes on a click beside it, but not on one made before it."""
    with hand.held():
        hand.key("alt+f")
        hand.click(AWAY)


@case("boxes that came and went", ACTS)
def _came_and_went(hand):
    with hand.held():
        hand.key(*["alt+f", "Escape"] * 3)
        hand.click(AWAY)
    return AWAY


@case("Ctrl-L before the click", BOX_STAYS)
def _search_again(hand):
    """Ctrl-L searches again; with nothing searched yet it says so in a box,
    which a click made before it does not answer."""
    with hand.held():
        hand.key("ctrl+l")
        hand.click(BESIDE)


@case("a drag of a press that was dropped", DROPPED)
def _dropped_drag(hand):
    at = _about(hand)
    with hand.held():
        hand.key("Escape")
        hand.drag(at, _off(at, 6, 3))


@case("a click after a press that was dropped", ACTS)
def _after_a_dropped_one(hand):
    _dropped_drag(hand)
    hand.settle()
    hand.click(AWAY)
    return AWAY


@case("keys typed ahead in a slow Save", ACTS, SLOW_TEXT, SLOW_SAVE)
def _slow_save(hand):
    hand.type("x")
    hand.settle()
    hand.key("alt+f")
    hand.settle()
    with hand.held():
        hand.click(SAVE_ROW)
        hand.key(*["Down"] * 5)
    hand.settle()                       # the menu is gone, the file being written
    hand.click(AWAY)
    hand.settle(SLOW_SAVE_S)
    return AWAY


@case("more screens than are kept", DROPPED, env=SLOW_KEYS)
def _many_screens(hand):
    at = _about(hand)
    with hand.held():
        hand.key("Escape", *["alt+f", "Escape"] * MENUS_PAST_THE_RECORD)
        hand.click(at)
        hand.type("Q")                  # where the click left the cursor
    for _ in range(2 * MENUS_PAST_THE_RECORD + 4):
        hand.click(AWAY)                # a press before each new screen
        hand.settle(PRESS_GAP_S)
    hand.settle(4 * MENUS_PAST_THE_RECORD * PRESS_GAP_S)
    return None


@case("the close mark of a window that has closed", DROPPED)
def _window_closed(hand):
    hand.key("F5", "alt+f", "n")        # both windows as large as the screen
    hand.settle()
    hand.key("F5")
    hand.settle()
    mark = (hand.size[0] - 2, 1)
    with hand.held():
        hand.click(mark)
        hand.click(mark)


@case("the text of a window that has closed", DROPPED)
def _window_text(hand):
    hand.key("alt+f", "n")
    hand.settle()
    with hand.held():
        hand.key("ctrl+w")
        hand.click(AWAY)


@case("two clicks into one window", ACTS)
def _one_window(hand):
    with hand.held():
        hand.click((20, 10))
        hand.click(AWAY)
    return AWAY


@case("a paste before the click", ACTS)
def _pasted(hand):
    hand.key("shift+Down", "ctrl+Insert")      # the first line, copied
    hand.settle()
    with hand.held():
        hand.key("shift+Insert")
        hand.click(AWAY)
    hand.settle()
    hand.save()
    assert hand.text().count("L00 ") == 2, "nothing was pasted"
    return AWAY


@case("a notice that opens after a press beside it", ACTS, env=NOTICE)
def _notice(hand):
    """A notice waits until what was typed before it is done, so the click
    is the text's: it moves the cursor there, and the notice stays."""
    with hand.held():
        hand.ask()
        hand.click(BESIDE)
    hand.settle()
    assert boxes_open(hand) > 0, "the click closed the notice"
    hand.key("Escape")
    hand.settle()
    return BESIDE


@case("a shell and back", ACTS, env={"SHELL": "/bin/true"})
def _shell(hand):
    hand.key("alt+f", "h")
    hand.settle(SHELL_S)
    hand.leave_the_shell()
    hand.click(AWAY)
    return AWAY


def _cut_the_window(hand):
    """Take some rows off the bottom of the one window, as Messages and the
    assistant do when they open under it."""
    hand.key("alt+F2", *["shift+Up"] * ROWS_CUT)
    hand.key("Return")


@case("the text of a window cut at its bottom", ACTS)
def _window_cut(hand):
    with hand.held():
        _cut_the_window(hand)
        hand.click(AWAY)
    return AWAY


@case("a row of the text that is the frame now", DROPPED, WIDE_TEXT)
def _text_now_frame(hand):
    """The window's lower frame holds a scrollbar, which would take the click."""
    frame = 2 * hand.size[1] // 3 - ROWS_CUT
    with hand.held():
        _cut_the_window(hand)
        hand.click((AWAY[0], frame))


@case("a box in a box, not there when its button was pressed", BOX_STAYS)
def _box_in_box(hand):
    def compiler_list():
        hand.key("alt+o", "c")
        hand.settle()

    compiler_list()
    hand.key("Return")                  # the first compiler's own box
    hand.settle()
    cancel = _off(box_corner(hand, "a dialog"), *COMPILER_CANCEL)
    hand.key("Escape")
    hand.settle()
    compiler_list()
    with hand.held():
        hand.key("Return")
        hand.click(cancel)


def play(hand, expects, steps):
    """Drive one case and hold what became of the click against @expects."""
    at = steps(hand)
    hand.settle()
    if expects in (BOX_STAYS, BOX_ANSWERED):
        open_now = boxes_open(hand)
        assert (open_now > 0) == (expects == BOX_STAYS), "%d boxes open" % open_now
        return
    assert boxes_open(hand) == 0, "a box is open"
    hand.type("Q")
    hand.save()
    marks = [(line.index("Q") + TEXT_LEFT, i + TEXT_TOP)
             for i, line in enumerate(hand.text().split("\n")) if "Q" in line]
    want = at if expects == ACTS else (TEXT_LEFT, TEXT_TOP)
    assert want in marks, "%s, but the letters stand at %s" % (expects, marks)
