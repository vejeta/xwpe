"""The model list of Options > AI answers the mouse as the editor's menus do.

A click on a row chooses it, the wheel moves the selection, and a click off the
box closes the list.  The server lists 200 models, which also shows that a
list is not cut at 32.  The Wayland twin (tests/wayland/test_ai_picker_mouse.py)
runs this module under its own fixture.
"""
import http.server
import json
import os
import re
import socket
import threading
import pytest
import gui_owner as owner_api
from build_config import requires_gui
from conftest import _real_sleep, changed_pixels
from gui_owner import wait_for

UI_TRACE = "ui.trace"            # relative: the editor's folder is the row's own
AI_TRACE = "ai.trace"
WAIT_S = 10
MODELS = 200
CELL_W, CELL_H = 8, 17
ROW_TEXT_COL = 3                 # a click inside a row's text, from the box's left edge
PLACED = re.compile(r"layout placed the model picker at (\d+),(\d+) (\d+)x(\d+)")
DIALOG_PLACED = "layout placed a dialog at"
PICKER_PLACED = "layout placed the model picker at"


def _free_port():
    """A port nothing holds now; the row's server takes it when it starts."""
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


PORT = _free_port()
ENV = {"XWPE_UI_TRACE": UI_TRACE, "XWPE_AI_TRACE": AI_TRACE,
       "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "ollama",
       "XWPE_AI_MODEL": "model-00",
       "XWPE_AI_ENDPOINT": "http://127.0.0.1:%d" % PORT}
# every key the editor reads costs it longer than a double click's time
SLOW_ENV = dict(ENV, XWPE_TEST_FAULT="key-slow:700")
PAUSE_BETWEEN_CLICKS_MS = 800    # longer than the editor's double-click time
PAUSE_INSIDE_A_RUN_MS = 300      # shorter than it; two of them are longer


@pytest.fixture(autouse=True)
def models_server():
    """A local Ollama-style server listing MODELS models, for one row."""
    tags = json.dumps({"models": [{"name": "model-%02d" % i}
                                  for i in range(MODELS)]}).encode()

    class Tags(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(tags)))
            self.end_headers()
            self.wfile.write(tags)

    http.server.HTTPServer.allow_reuse_address = True
    srv = http.server.HTTPServer(("127.0.0.1", PORT), Tags)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield
    srv.shutdown()
    srv.server_close()


def _file(xwpe, name):
    return os.path.join(os.path.dirname(xwpe.srcfile), name)


def _count(xwpe, name, needle):
    """How many times the editor's trace `name` holds `needle` so far."""
    try:
        with open(_file(xwpe, name)) as fh:
            return fh.read().count(needle)
    except OSError:
        return 0


def _picker_place(xwpe):
    """(left, top, width, height) of the model picker as last placed."""
    with open(_file(xwpe, UI_TRACE)) as fh:
        found = PLACED.findall(fh.read())
    assert found, "the owner placed no model picker"
    return tuple(int(v) for v in found[-1])


def _open_the_dialog(xwpe):
    """Options > AI, until the dialog is placed."""
    xwpe.key_now("alt+o")
    xwpe.key_now("i")
    wait_for(lambda: _count(xwpe, UI_TRACE, DIALOG_PLACED) > 0,
             "the AI settings dialog to be placed", WAIT_S)


def _painted(xwpe, box, blank):
    """The pixels of `box` once the editor has painted it: they differ from
    the same box of `blank`, a screenshot taken before the thing was opened.
    The trace says a box is placed before its frame is painted, so the wait
    is for the painted pixels and not for a quiet screen."""
    def drawn():
        now = xwpe.screenshot().crop(box)
        return now if changed_pixels(blank.crop(box), now) > 0 else None
    return wait_for(drawn, "the box to be painted", WAIT_S)


def _wait_for_the_focus(xwpe, dleft, dtop, on_first=True):
    """Until the dialog shows that its first control has the keys, or, with
    `on_first` false, that it has them no more.

    The dialog paints its text first and the bar over the focused control
    (the Enable AI assistant box) last, so a picture taken at the first
    painted pixels can lack the bar.  The bar is there once the control's
    label and its mark stand on different colours."""
    row = (dtop + AI_FIRST_CONTROL_ROW) * CELL_H + 1

    def shown():
        now = xwpe.screenshot().convert("RGB")
        mark, label = (now.getpixel(((dleft + col) * CELL_W + 1, row))
                       for col in (AI_FIRST_MARK_COL, AI_FIRST_LABEL_COL))
        return (mark != label) == on_first

    wait_for(shown, "the dialog to show which control has the keys", WAIT_S)


def _wait_for_the_clicks(xwpe, dleft, dtop):
    """Until the editor has served every click sent so far.

    A Tab sent behind the clicks is read after them: once the bar has left
    the first control and is back on it, no click is still on its way and the
    dialog stands as they left it."""
    _wait_for_the_focus(xwpe, dleft, dtop)
    xwpe.key_now("Tab")
    _wait_for_the_focus(xwpe, dleft, dtop, on_first=False)
    xwpe.key_now("shift+Tab")
    _wait_for_the_focus(xwpe, dleft, dtop)


def _open_the_list(xwpe, dialog_open=False):
    """Options > AI > Alt-M (the dialog is open already when `dialog_open`),
    until the list (not only the waiting box) is placed; returns where the
    picker is."""
    before = _count(xwpe, UI_TRACE, PICKER_PLACED)
    if not dialog_open and before == 0:
        _open_the_dialog(xwpe)
    xwpe.key_now("alt+m")
    wait_for(lambda: _count(xwpe, UI_TRACE, PICKER_PLACED) >= before + 2,
             "the waiting box and then the model list to be placed", WAIT_S)
    return _picker_place(xwpe)


def _row_pixel(place, row):
    """The pixel in the text of the list's row `row` (0 is the first shown)."""
    left, top, _, _ = place
    return ((left + ROW_TEXT_COL) * CELL_W + CELL_W // 2,
            (top + 1 + row) * CELL_H + CELL_H // 2)


def _chosen(xwpe, name):
    wait_for(lambda: _count(xwpe, AI_TRACE, "model set %s" % name) > 0,
             "the model %s to be chosen" % name, WAIT_S)


DIALOG_AT = re.compile(r"layout placed a dialog at (\d+),(\d+) (\d+)x(\d+)")
AI_MODEL_FIELD_ROW = 9           # the Model field's row, from the dialog's top (we_ai_ui.c)
AI_FIRST_CONTROL_ROW = 2         # "[X] Enable AI assistant", which has the keys at the start
AI_FIRST_MARK_COL = 2            # the cell before its "[X]", from the dialog's left
AI_FIRST_LABEL_COL = 7           # the first letter of its label


# @scenario SC-box-04
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_long_model_list_stays_off_the_model_field(xwpe):
    """More models than the window has rows: the list is cut to the room
    beside the Model field and scrolls, so it never covers the field or the
    dialog's title row."""
    left, top, _, height = _open_the_list(xwpe)
    with open(_file(xwpe, UI_TRACE)) as fh:
        dialog_top = int(DIALOG_AT.findall(fh.read())[0][1])
    field_row = dialog_top + AI_MODEL_FIELD_ROW
    bottom = top + height - 1
    assert top > field_row or bottom < field_row, \
        "the list covers the Model field (row %d): it is on rows %d to %d" \
        % (field_row, top, bottom)
    assert top > dialog_top or bottom < dialog_top, \
        "the list covers the dialog's title row (%d): it is on rows %d to %d" \
        % (dialog_top, top, bottom)


AI_CONTAINMENT_ROW = 16          # from the dialog's top (we_ai_ui.c)
AI_OFF_MARK_COL = 47             # inside the "( ) Off" mark, from the dialog's left
AI_OK_BUTTON_COL = 27            # on the Ok button, on the row above the bottom frame


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_two_separate_clicks_both_act(xwpe):
    """A click that chooses a row, then a click on the dialog: both do what
    they say, the second is no double click."""
    blank = xwpe.screenshot()
    _open_the_dialog(xwpe)
    dleft, dtop, dwidth, _ = _dialog_place(xwpe)
    row, col = dtop + AI_CONTAINMENT_ROW, dleft + AI_OFF_MARK_COL
    kept = (dleft * CELL_W, row * CELL_H, (dleft + dwidth) * CELL_W, (row + 1) * CELL_H)
    before = _painted(xwpe, kept, blank)
    place = _open_the_list(xwpe, dialog_open=True)
    xwpe.click(*_row_pixel(place, 2))
    _chosen(xwpe, "model-02")
    xwpe.click(col * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2)
    wait_for(lambda: changed_pixels(before, xwpe.screenshot().crop(kept)) > 0,
             "the click on the Off mark to change it", WAIT_S)


def _multi_click(xwpe, px, py, count, delay_ms=None):
    """`count` clicks in a row: the pointer goes there and the button is
    pressed and let go `count` times with nothing between, as a hand does it;
    `delay_ms` spaces the presses that far apart."""
    window = getattr(xwpe, "win", None) or xwpe.wid
    xwpe.door.pointer(px, py, window=window)
    xwpe.door.pointer(px + 1, py, window=window)
    xwpe.door.click(1, repeat=count, delay_ms=delay_ms)


def _dialog_place(xwpe):
    """(left, top, width, height) of the AI settings dialog as placed."""
    with open(_file(xwpe, UI_TRACE)) as fh:
        found = DIALOG_AT.findall(fh.read())
    assert found, "the owner placed no dialog"
    return tuple(int(v) for v in found[0])


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("over,count", [("containment", 2), ("ok", 2), ("containment", 3)])
def test_a_double_click_on_a_list_row_leaves_what_lies_under_it(xwpe, over, count):
    """The first click chooses the row and closes the list, the second (and a
    third) lands on what the list covered: over the Containment marks it
    changed the setting, over Ok it closed the dialog."""
    _double_click_over_the_list(xwpe, over, count)


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [SLOW_ENV], indirect=True)
@pytest.mark.parametrize("over,count", [("containment", 2), ("ok", 2), ("containment", 3)])
def test_a_double_click_a_slow_editor_takes_late_is_still_one(xwpe, over, count):
    """The editor takes longer than a double click over each key it reads, as
    on a loaded machine: the second press (and a third) was made with the
    first and is still its double (triple) click."""
    _double_click_over_the_list(xwpe, over, count)


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_third_click_is_timed_from_the_press_of_the_second(xwpe):
    """Three presses, each within a double click's time of the one before and
    the third later than that after the first, read together: one triple
    click, and nothing under the list changes."""
    kept, shown, _, _, px, py = _list_over_a_setting(xwpe, "containment")
    dleft, dtop = _dialog_place(xwpe)[:2]
    with owner_api.held(xwpe):
        _multi_click(xwpe, px, py, 3, delay_ms=PAUSE_INSIDE_A_RUN_MS)
    wait_for(lambda: _count(xwpe, AI_TRACE, "model set") > 0,
             "a model to be chosen by the first click", WAIT_S)
    _wait_for_the_clicks(xwpe, dleft, dtop)
    assert changed_pixels(shown, xwpe.screenshot().crop(kept)) == 0, \
        "the third click changed what lay under the list"


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("over", ["containment", "ok"])
def test_a_click_made_while_the_list_was_still_shown_leaves_what_it_covers(xwpe, over):
    """The editor is held while the user clicks a row of the list and, well
    after a double click's time, clicks again on the same cell of the list
    still shown: that press was aimed at the list and changes nothing under
    it.  A click made after the list has gone acts."""
    blank = xwpe.screenshot()
    kept, shown, before_list, bottom, px, py = _list_over_a_setting(xwpe, over)
    dleft, dtop = _dialog_place(xwpe)[:2]

    def acted():
        now = xwpe.screenshot().crop(kept)
        if over == "ok":                 # Ok closes the dialog: bare editor again
            return changed_pixels(blank.crop(kept), now) == 0
        return changed_pixels(shown, now) > 0

    with owner_api.held(xwpe):
        _multi_click(xwpe, px, py, 2, delay_ms=PAUSE_BETWEEN_CLICKS_MS)
    wait_for(lambda: _count(xwpe, AI_TRACE, "model set") > 0,
             "a model to be chosen by the first click", WAIT_S)
    wait_for(lambda: changed_pixels(before_list.crop(bottom), xwpe.screenshot().crop(bottom)) == 0,
             "the list to leave the screen", WAIT_S)
    _wait_for_the_clicks(xwpe, dleft, dtop)
    assert changed_pixels(shown, xwpe.screenshot().crop(kept)) == 0, \
        "a press made on the list changed what lay under it (%s)" % over
    _real_sleep(PAUSE_BETWEEN_CLICKS_MS / 1000.0)   # no click of a run with the two before
    _multi_click(xwpe, px, py, 1)
    wait_for(acted, "a click made after the list had gone to act on the %s row" % over, WAIT_S)


def _list_over_a_setting(xwpe, over):
    """The dialog with the model list open over its `over` row: the box of the
    dialog a click there would change and how it looks, the screen before the
    list, the list's bottom row, and the pixel to click."""
    blank = xwpe.screenshot()
    _open_the_dialog(xwpe)
    dleft, dtop, dwidth, dheight = _dialog_place(xwpe)
    if over == "containment":
        row, col = dtop + AI_CONTAINMENT_ROW, dleft + AI_OFF_MARK_COL
        kept = (dleft * CELL_W, row * CELL_H, (dleft + dwidth) * CELL_W, (row + 1) * CELL_H)
    else:
        row, col = dtop + dheight - 2, dleft + AI_OK_BUTTON_COL
        kept = (dleft * CELL_W, dtop * CELL_H, (dleft + dwidth) * CELL_W,
                (dtop + AI_MODEL_FIELD_ROW) * CELL_H)
    _painted(xwpe, kept, blank)
    _wait_for_the_focus(xwpe, dleft, dtop)
    before_list = xwpe.screenshot()
    shown = before_list.crop(kept)
    left, top, width, height = _open_the_list(xwpe, dialog_open=True)
    assert top < row < top + height and left < col < left + width, \
        "the list does not lie over the %s row" % over
    # the list's bottom row: only the list paints there, the waiting box is shorter
    bottom = (left * CELL_W, (top + height - 1) * CELL_H,
              (left + width) * CELL_W, (top + height) * CELL_H)
    _painted(xwpe, bottom, before_list)
    return (kept, shown, before_list, bottom,
            col * CELL_W + CELL_W // 2, row * CELL_H + CELL_H // 2)


def _double_click_over_the_list(xwpe, over, count):
    """`count` clicks in a row on a row of the list over `over`: the first
    chooses it and nothing under the list changes."""
    kept, shown, before_list, bottom, px, py = _list_over_a_setting(xwpe, over)
    dleft, dtop = _dialog_place(xwpe)[:2]
    _multi_click(xwpe, px, py, count)
    wait_for(lambda: _count(xwpe, AI_TRACE, "model set") > 0,
             "a model to be chosen by the first click", WAIT_S)
    wait_for(lambda: changed_pixels(before_list.crop(bottom), xwpe.screenshot().crop(bottom)) == 0,
             "the list to leave the screen", WAIT_S)
    _wait_for_the_clicks(xwpe, dleft, dtop)
    assert changed_pixels(shown, xwpe.screenshot().crop(kept)) == 0, \
        "the second click changed what lay under the list (%s)" % over


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_on_a_row_of_the_model_list_chooses_it(xwpe):
    place = _open_the_list(xwpe)
    assert place[3] > 4, "the list is too short to click a third row: %r" % (place,)
    xwpe.click(*_row_pixel(place, 2))
    _chosen(xwpe, "model-02")


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_on_the_last_row_shown_chooses_it(xwpe):
    # The 27th row of a list was read as a click off it.
    place = _open_the_list(xwpe)
    shown = place[3] - 2
    xwpe.click(*_row_pixel(place, shown - 1))
    _chosen(xwpe, "model-%02d" % (shown - 1))


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_on_the_menu_bar_closes_the_model_list(xwpe):
    place = _open_the_list(xwpe)
    left, top, width, height = place
    box = (left * CELL_W, top * CELL_H, (left + width) * CELL_W, (top + height) * CELL_H)
    drawn = xwpe.screenshot().crop(box)
    xwpe.click(30 * CELL_W, CELL_H // 2)
    wait_for(lambda: changed_pixels(drawn, xwpe.screenshot().crop(box)) > 0,
             "the list to leave the screen after the click on the menu bar", WAIT_S)
    assert _count(xwpe, AI_TRACE, "model set") == 0, "the click chose a model"


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_wheel_moves_the_selection_of_the_model_list(xwpe):
    place = _open_the_list(xwpe)
    xwpe.wheel("down", count=1, px=_row_pixel(place, 1)[0], py=_row_pixel(place, 1)[1])
    xwpe.key_now("Return")
    _chosen(xwpe, "model-03")        # three rows down from the model in use


# @scenario SC-ai-options-19
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_click_off_the_model_list_closes_it(xwpe):
    place = _open_the_list(xwpe)
    left, top, width, height = place
    box = (left * CELL_W, top * CELL_H, (left + width) * CELL_W, (top + height) * CELL_H)
    drawn = xwpe.screenshot().crop(box)
    xwpe.click(CELL_W, (top + height + 3) * CELL_H)   # left of the box, below it
    wait_for(lambda: changed_pixels(drawn, xwpe.screenshot().crop(box)) > 0,
             "the list to leave the screen after the click off it", WAIT_S)
    assert _count(xwpe, AI_TRACE, "model set") == 0, \
        "a click off the list chose a model"
