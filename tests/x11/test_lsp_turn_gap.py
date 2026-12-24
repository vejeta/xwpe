"""The language client's answers at the key loop's turn, on the graphical
display (X11 and, through its twin, native Wayland).

The terminal rows are in tests/test_lsp_turn_gap.py; this is their twin for
the graphical editor.  A graphical row cannot read the screen, so what the
terminal rows read from it is read here from the editor's two traces:
XWPE_UI_TRACE says when a box took the screen and what ran at the key loop's
turn, and XWPE_LSP_TRACE (the editor's wire trace) says when a message of the
server was read.  The stand-in `clangd` and its release pipe are the
terminal file's own (tests/test_lsp_on_the_loop.py), imported and not copied.

Every row of this file is also judged by the stray guard of that file: the
trace has no "modal under a callback" and no "modal under a paint replay"
line when the row ends (T0 of the design).

A key typed "in the gap" is typed while the editor is stopped (gui_owner.held)
and the editor is continued once its display socket holds the keys, so the
editor meets the keys and the answer it has read in one go, as it does when a
user types fast: the one gap the keys' own timing cannot make twice.
"""
import re

import pytest
from conftest import wait_for
import gui_owner
import test_lsp_on_the_loop as L
from gui_owner import holds_within
from test_lsp_on_the_loop import lsp_modal_stray_guard  # noqa: F401 (autouse: every row)

REFS = "textDocument/references"
HOVER = "textDocument/hover"
WIRE = "lsp-wire.trace"
UI = "ui.trace"
TOOLTIP_ENTER = re.compile(r"modal enter depth=\d+ the language-server tooltip")
TURN_LINE = "paint turn a language server's answer"
KEPT_FOR_TURN = "paint at turn kept a language server's answer"
REFS_LISTED = "lsp show kind=6 n=2"   # the references list took its two rows
MODAL_LEAVE = "modal leave depth="
PREFIX_CLOSER = "e"               # Alt-Q E with the server up: no box, no text
PLAIN_KEYS = ("z", "q")           # typed after it: they reach the file
PLAIN_MARK = "zq"
LONG_SEED = L.SEED + "".join("int filler_%d;\n" % n for n in range(120))
WHEEL_AT = (300, 300)             # a place in the editor's window
TEXT_ROW_TOP_PX = 36              # the first text row of the view, inside its cell
TEXT_ROW_BOTTOM_PX = 49           # (menu bar and frame above, 17 px cells)
TEXT_ROW_LEFT_PX = 8
TEXT_ROW_RIGHT_PX = 800
TEXT_CELL_PX = 17                 # the height of one text row
SCROLLBAR_STRIP_PX = 24           # the right edge: the scrollbar's thumb
SCROLLBAR_TRIM_PX = 60            # top and bottom rows the strip leaves out
THUMB_COLUMN_FROM_RIGHT = 5       # a pixel column inside the bar, from the right edge
THUMB_SCAN_FROM = 51              # the track's first pixel row (below the up arrow)
THUMB_SCAN_TO = 400               # the thumb is well above this
THUMB_RGB = (211, 211, 211)       # the focused window's thumb colour (palette 7)
WHEEL_STEP_LINES = 3              # WPE_WHEEL_LINES in keys.h: one step's lines
WHEEL_KEYS = 1                    # the closer's bytes; the wheel step's follow
TIP_S = 15
WIRE_S = 15
SAVED_S = 20


class Rig:
    """What a row needs from its own folder before the editor starts: the
    stand-in server on PATH (holding @hold) and both traces in the folder."""

    def __init__(self, hold):
        self.hold = hold

    def __call__(self, tmp_path):
        env = L._server_env(tmp_path, self.hold)
        env["XWPE_LSP_TRACE"] = str(tmp_path / WIRE)
        env["XWPE_UI_TRACE"] = str(tmp_path / UI)
        return env


def _param(hold, source=L.SEED):
    return {"XWPE_TEST_ENV_FOR": Rig(hold), "XWPE_TEST_SOURCE": source,
            "XWPE_TEST_FILE": "a.c"}


def _ui(tmp_path):
    return L._read(str(tmp_path / UI))


def _wire(tmp_path):
    return L._read(str(tmp_path / WIRE))


def _tooltips(tmp_path):
    """How many times the language server's tooltip took the screen."""
    return len(TOOLTIP_ENTER.findall(_ui(tmp_path)))


def _state(tmp_path):
    """What a wait that ran out reports: the tails of both traces."""
    return lambda: "ui trace:\n%s\nwire trace:\n%s\nstub log:\n%s" % (
        _ui(tmp_path)[-1500:], _wire(tmp_path)[-800:], L._stub_log(tmp_path)[-600:])


def _wait(tmp_path, what, event, timeout=L.SAID_S):
    wait_for(event, what, timeout, state_fn=_state(tmp_path))


def _id_of(tmp_path, method):
    """The id the editor gave its request for `method`, or None."""
    found = re.search(r"SEND id=(\d+)\] %s " % re.escape(method), _wire(tmp_path))
    return int(found.group(1)) if found else None


def _response_read(tmp_path, method):
    """Has the editor read the server's response to its `method` request?"""
    ident = _id_of(tmp_path, method)
    if ident is None:
        return False
    return re.search(r"id=%d method=-" % ident, _wire(tmp_path)) is not None


def _started(xwpe, tmp_path):
    """Alt-Q E starts the server; wait until it has the document."""
    xwpe.key("alt+q", delay=0.3)
    xwpe.key("e", delay=0.1)
    _wait(tmp_path, "the stand-in to have the document",
          lambda: "NOTE textDocument/didOpen" in L._stub_log(tmp_path), L.STARTED_S)


def _ask(xwpe, tmp_path, letter, method):
    """Alt-Q <letter>; wait until the stand-in has the request."""
    xwpe.key("alt+q", delay=0.3)
    xwpe.key(letter, delay=0.1)
    _wait(tmp_path, "the stand-in to have the %s request" % method,
          lambda: ("REQ %s" % method) in L._stub_log(tmp_path))


def _answered(tmp_path, method):
    """The stand-in has answered `method` (it was released)."""
    _wait(tmp_path, "the stand-in to answer %s" % method,
          lambda: ("ANSWERED %s" % method) in L._stub_log(tmp_path))


def _hover_read_behind_the_prefix(xwpe, tmp_path):
    """The hover is held and the Alt-Q prefix is up, waiting for its letter;
    the hover is released and the editor has read the answer.  The prefix is
    the box the answer waits behind."""
    _started(xwpe, tmp_path)
    _ask(xwpe, tmp_path, "h", HOVER)
    xwpe.key("alt+q", delay=0.3)
    L._release_the_stub(tmp_path)
    _answered(tmp_path, HOVER)
    _wait(tmp_path, "the editor to read the hover's answer under the prefix",
          lambda: _response_read(tmp_path, HOVER), WIRE_S)
    assert _tooltips(tmp_path) == 0, \
        "the answer must wait behind the prefix:\n%s" % _ui(tmp_path)


def _save_and_read(xwpe, tmp_path, mark):
    """Save with the menu's keys, which the editor takes after everything
    typed before them, and wait until the file holds @mark."""
    xwpe.save()
    _wait(tmp_path, "the saved file to hold %r" % mark,
          lambda: mark in xwpe.saved_text(), SAVED_S)
    return xwpe.saved_text()


def _typed_in_the_gap(xwpe, keys, send_after_closer):
    """Close the prefix and type @send_after_closer behind it while the
    editor is stopped, then let it run: it meets the closing key, the keys and
    the answer it has already read in one go."""
    with gui_owner.held(xwpe, keys=keys):
        xwpe.key_now(PREFIX_CLOSER)
        send_after_closer()


def _scrollbar_strip(image):
    """The right edge of a screenshot, where the window's pixel scrollbar is
    (both graphical displays paint it, the chrome owner's drawing)."""
    width, height = image.size
    return image.crop((width - SCROLLBAR_STRIP_PX, SCROLLBAR_TRIM_PX,
                       width, height - SCROLLBAR_TRIM_PX))


def _thumb_top(image):
    """The first pixel row of the pixel scrollbar's thumb in the bar's column:
    the first row, from the track's start down, painted in the thumb's colour
    (the focused window's light grey).  A display with no pixel thumb has no
    such row in the track and the row fails here."""
    pixels = image.load()
    column = image.size[0] - THUMB_COLUMN_FROM_RIGHT
    for y in range(THUMB_SCAN_FROM, THUMB_SCAN_TO):
        if pixels[column, y][:3] == THUMB_RGB:
            return y
    raise AssertionError("no pixel thumb in the scrollbar's column")


def _text_row(image, row):
    """Text row @row (0 is the view's first) of a screenshot: what both
    displays paint."""
    shift = row * TEXT_CELL_PX
    return image.crop((TEXT_ROW_LEFT_PX, TEXT_ROW_TOP_PX + shift,
                       TEXT_ROW_RIGHT_PX, TEXT_ROW_BOTTOM_PX + shift))


def _mark_line(text, mark):
    """The 0-based line of the saved file that holds @mark, or None."""
    for number, line in enumerate(text.split("\n")):
        if mark in line:
            return number
    return None


def _changed(image_a, image_b):
    """How many pixels of the two images differ by more than a shade."""
    import conftest
    return conftest.changed_pixels(image_a, image_b)


# @scenario SC-lsp-turn-01
@pytest.mark.parametrize("xwpe", [_param([])], indirect=True)
def test_an_answer_for_an_idle_editor_is_shown_at_the_turn(xwpe, tmp_path):
    """The hover is answered while the editor is idle: its tooltip opens with
    no key pressed, and the trace says the key loop's turn showed it, before
    the tooltip.  Red on the tree where the reader shows it: there is no
    turn line."""
    _started(xwpe, tmp_path)
    _ask(xwpe, tmp_path, "h", HOVER)
    _wait(tmp_path, "the tooltip to open with no key", lambda: _tooltips(tmp_path) == 1,
          TIP_S)
    ui = _ui(tmp_path)
    assert TURN_LINE in ui, "the key loop's turn should show the answer:\n%s" % ui
    assert ui.index(TURN_LINE) < TOOLTIP_ENTER.search(ui).start(), \
        "the turn runs before the tooltip takes the screen:\n%s" % ui


# @scenario SC-lsp-turn-01
@pytest.mark.parametrize("xwpe", [_param([HOVER])], indirect=True)
def test_an_answer_waits_behind_a_box_and_opens_when_it_closes(xwpe, tmp_path):
    """The hover's answer is read while the Alt-Q prefix is up: no tooltip is
    drawn over the prefix.  Closing the prefix with no key behind it opens the
    tooltip, by the turn."""
    _hover_read_behind_the_prefix(xwpe, tmp_path)
    xwpe.key(PREFIX_CLOSER, delay=0.3)
    _wait(tmp_path, "the tooltip to open once the prefix closed",
          lambda: _tooltips(tmp_path) == 1, TIP_S)
    assert TURN_LINE in _ui(tmp_path), \
        "the key loop's turn should show the answer:\n%s" % _ui(tmp_path)


# @scenario SC-lsp-turn-02
@pytest.mark.parametrize("xwpe", [_param([REFS])], indirect=True)
def test_the_server_is_read_while_a_tooltip_is_up(xwpe, tmp_path):
    """References are held, the hover is answered and its tooltip is up; the
    references are released.  The editor reads the server's answer while the
    tooltip is up (the wire trace shows the response read, the trace shows the
    answer kept for the turn, the tooltip has not closed), and the list opens
    once the tooltip is closed.  Red on the tree that reads nothing until the
    tooltip closes."""
    _started(xwpe, tmp_path)
    _ask(xwpe, tmp_path, "r", REFS)
    _ask(xwpe, tmp_path, "h", HOVER)
    _wait(tmp_path, "the hover's tooltip to be up", lambda: _tooltips(tmp_path) == 1, TIP_S)
    left_before = _ui(tmp_path).count(MODAL_LEAVE)
    L._release_the_stub(tmp_path)
    _answered(tmp_path, REFS)
    _wait(tmp_path, "the editor to read the server while the tooltip is up",
          lambda: _response_read(tmp_path, REFS), WIRE_S)
    ui = _ui(tmp_path)
    assert KEPT_FOR_TURN in ui, "the answer should be kept for the turn:\n%s" % ui
    assert ui.count(MODAL_LEAVE) == left_before, \
        "the tooltip should still be up:\n%s" % ui
    assert REFS_LISTED not in ui, "the list waits for the tooltip:\n%s" % ui
    xwpe.key("Escape", delay=0.3)
    _wait(tmp_path, "the list to open once the tooltip is closed",
          lambda: REFS_LISTED in _ui(tmp_path), TIP_S)


# @scenario SC-lsp-turn-04
@pytest.mark.parametrize("xwpe", [_param([HOVER])], indirect=True)
def test_a_key_typed_in_the_gap_is_handled_before_the_answer(xwpe, tmp_path):
    """The hover's answer waits behind the prefix.  The prefix is closed and
    two letters typed in one go: the letters reach the file, and the answer,
    for the text before them, is dropped as stale: no tooltip opens."""
    _hover_read_behind_the_prefix(xwpe, tmp_path)
    _typed_in_the_gap(xwpe, len(PLAIN_KEYS) + 1,
                      lambda: [xwpe.key_now(key) for key in PLAIN_KEYS])
    saved = _save_and_read(xwpe, tmp_path, PLAIN_MARK)
    assert PLAIN_MARK in saved, "both letters should reach the file:\n%r" % saved
    assert _tooltips(tmp_path) == 0, \
        "a hover for the text before the keys must not open:\n%s" % _ui(tmp_path)
    assert TURN_LINE in _ui(tmp_path), \
        "the turn should have met the answer and dropped it:\n%s" % _ui(tmp_path)


# @scenario SC-lsp-turn-05
@pytest.mark.parametrize("xwpe", [_param([HOVER])], indirect=True)
def test_esc_in_the_gap_gives_the_ready_answer_up(xwpe, tmp_path):
    """The hover's answer waits behind the prefix.  The prefix is closed and
    Esc typed in one go: Esc gives the ready answer up and no tooltip opens.
    Red on the tree where the answer is shown and Esc only dismisses it."""
    _hover_read_behind_the_prefix(xwpe, tmp_path)
    _typed_in_the_gap(xwpe, 2, lambda: xwpe.key_now("Escape"))
    xwpe.type(PLAIN_MARK, delay=0.3)
    saved = _save_and_read(xwpe, tmp_path, PLAIN_MARK)
    assert PLAIN_MARK in saved, "the editor should take the keys after the Esc"
    assert _tooltips(tmp_path) == 0, \
        "Esc should give the ready answer up, no tooltip may open:\n%s" % _ui(tmp_path)


# @scenario SC-lsp-turn-07
@pytest.mark.parametrize("xwpe", [_param([HOVER], LONG_SEED)], indirect=True)
def test_a_wheel_step_typed_in_the_gap_scrolls(xwpe, tmp_path):
    """The hover's answer waits behind the prefix.  The prefix is closed and
    the wheel rolled down in one go (buttons 4 and 5 on X11, an axis event on
    Wayland).  The wheel step is the user's: it is handled first and the view
    scrolls, and the turn does not drop it.  Both displays show, as the view's
    first row, the row that showed the step's line count (3) before the
    prefix opened, and the cursor, pulled into the scrolled view, is no longer
    on the first line: the mark typed after the step lands at or past that
    line.  Red when the step is dropped (the first row stays, the mark lands
    on line 0) and when the step moves the cursor and not the view."""
    shown_before = xwpe.screenshot()      # before the Alt-Q prefix opens
    third_line = _text_row(shown_before, WHEEL_STEP_LINES)
    _hover_read_behind_the_prefix(xwpe, tmp_path)
    _typed_in_the_gap(xwpe, WHEEL_KEYS,
                      lambda: xwpe.wheel("down", count=1, px=WHEEL_AT[0], py=WHEEL_AT[1],
                                         delay=0.2))
    xwpe.key("Escape", delay=0.3)     # closes the tooltip the answer opened
    wait_for(lambda: _changed(_text_row(xwpe.screenshot(), 0), third_line) == 0,
             "the view's first row to show the line the step scrolled to",
             SAVED_S, state_fn=_state(tmp_path))
    scrolled = xwpe.screenshot()
    # The pixel scrollbar's thumb moved with the view, on both displays, by
    # pixels: less than one cell (a cell scrollbar's thumb moves by a whole one).
    assert _changed(_scrollbar_strip(shown_before), _scrollbar_strip(scrolled)) > 0, \
        "the scrollbar's thumb did not move with the view"
    moved_by = _thumb_top(scrolled) - _thumb_top(shown_before)
    assert 0 < moved_by < TEXT_CELL_PX, \
        "the thumb moved by %d px, wanted a part of a %d px cell" % (moved_by, TEXT_CELL_PX)
    xwpe.type(PLAIN_MARK, delay=0.3)
    saved = _save_and_read(xwpe, tmp_path, PLAIN_MARK)
    line = _mark_line(saved, PLAIN_MARK)
    assert line is not None and line >= WHEEL_STEP_LINES, \
        "the mark should land in the scrolled view (line >= %d), it is on line %s" \
        % (WHEEL_STEP_LINES, line)


RESIZE_TO = (640, 400)            # a size the compositor gives the window
GRID_S = 10                       # the editor's grid has followed the size by then


def _window_of(xwpe):
    """The id the display's door knows the editor's window by."""
    return getattr(xwpe, "wid", None) or xwpe.win


def _resized_in_the_gap(xwpe, tmp_path):
    """Close the prefix and ask for another window size while the editor is
    stopped, then let it run: it meets the closing key, the resize and the
    answer it has already read in one go.  On X11 the window is one the manager
    leaves to its size, and the editor's grid is shown to have followed."""
    on_x11 = not hasattr(xwpe, "wid")
    if on_x11:
        from resize_owner import make_the_window_sizeable      # the Wayland twin runs this body and has no X11 helper
        make_the_window_sizeable(xwpe)
    with gui_owner.held(xwpe, keys=1):
        xwpe.key_now(PREFIX_CLOSER)
        xwpe.door.resize(_window_of(xwpe), RESIZE_TO[0], RESIZE_TO[1], wait=False)
    if on_x11:
        from resize_owner import grids_taken
        assert holds_within(lambda: len(set(grids_taken(_ui(tmp_path)))) >= 2, "the grid to follow the resize",
                            GRID_S, poll=0.2), "the resize asked in the gap was not taken:\n" + _ui(tmp_path)[-800:]


# @scenario SC-lsp-turn-03
@pytest.mark.parametrize("xwpe", [_param([HOVER])], indirect=True)
def test_an_answer_kept_for_the_turn_is_shown_once_after_a_resize(xwpe, tmp_path):
    """The hover's answer waits behind the prefix.  The prefix is closed and
    the window is resized in one go (the key and the resize reach the key
    loop together).  The tooltip opens once, by the turn, with no stray-modal
    line (the guard of this file judges it).  On Wayland the window really
    changes size and the row also waits for the new frame; on X11 under the
    suite's window manager, which keeps the window full-screen, the request is
    sent and the editor's answer to it is what is asserted, the size is
    checked by hand (WAYLAND-TESTING.txt).  A guard where the resize adds no
    behaviour of its own, red on the tree whose reader shows the answer from
    inside a callback (the guard's stray lines)."""
    _hover_read_behind_the_prefix(xwpe, tmp_path)
    before = xwpe.screenshot()
    _resized_in_the_gap(xwpe, tmp_path)
    _wait(tmp_path, "the tooltip to open once the resize settled",
          lambda: _tooltips(tmp_path) == 1, TIP_S)
    if hasattr(xwpe, "wid"):
        _wait(tmp_path, "a frame at the new size",
              lambda: xwpe.screenshot().size[0] < before.size[0], TIP_S)
    xwpe.key("Escape", delay=0.3)     # closes the tooltip
    xwpe.type(PLAIN_MARK, delay=0.3)
    _save_and_read(xwpe, tmp_path, PLAIN_MARK)
    assert _tooltips(tmp_path) == 1, \
        "the answer should be shown once:\n%s" % _ui(tmp_path)
    assert TURN_LINE in _ui(tmp_path), \
        "the key loop's turn should show the answer:\n%s" % _ui(tmp_path)
