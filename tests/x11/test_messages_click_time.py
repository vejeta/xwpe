"""A double click in Messages is timed by when it was pressed, not read (X11).

After a build the source window is on top and Messages lies under it.  Two
clicks on the row of a warning jump to its line when they were pressed as one
double click, however long the editor takes to get to the second, and are two
clicks when the user paused between them, however close together the editor
reads them.  The Wayland twin (tests/wayland/test_messages_click_time.py) runs
this module under its own fixture, tests/test_compile_and_messages.py has the
terminal.
"""
import os

import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import _real_sleep
from host_tools import needs

pytestmark = needs("gcc")

WAIT_S = 20
CELL_W, CELL_H = 8, 17
# The row of the warning on line 6 in the built Messages window, counted from
# the screen's top: only lines without a path follow it, so no wrap moves it.
WARNING_ROW = 34
CLICK_COL = 10
PAUSE_BETWEEN_CLICKS_MS = 800    # longer than the editor's double-click time
WARNED_LINE = 6
SOURCE = ("#include <stdio.h>\n\nint main(void)\n{\n    int a = 1 / 0;\n"
          "    int b = 2 / 0;\n    printf(\"%d\\n\", a + b);\n    return 0;\n}\n")
ENV = {"XWPE_TEST_SOURCE": SOURCE}
# every key the editor reads costs it longer than a double click's time
SLOW_ENV = dict(ENV, XWPE_TEST_FAULT="key-slow:700")


def _notice_env(tmp_path):
    """A box nobody asked for, said when the row writes to the fifo."""
    fifo = str(tmp_path / "says.fifo")
    os.mkfifo(fifo)
    return {"XWPE_UI_TRACE": str(tmp_path / "ui.trace"),
            "XWPE_UI_HOLD": "callback-says-quiet=%s" % fifo,
            "XWPE_TEST_FAULT": "callback-says:1@1"}


NOTICE_ENV = dict(ENV, XWPE_TEST_ENV_FOR=_notice_env)


def _say_the_notice(xwpe):
    """The box, on the screen: the editor's trace says it placed it."""
    folder = os.path.dirname(xwpe.srcfile)
    fd = os.open(os.path.join(folder, "says.fifo"), os.O_RDWR)
    os.write(fd, b"x")

    def placed():
        with open(os.path.join(folder, "ui.trace")) as fh:
            return "layout placed an error box" in fh.read()

    owner_api.wait_for(placed, "the notice box to be placed", WAIT_S)
    os.close(fd)


def _built(xwpe):
    """F9 to its end: the source window back on top of Messages."""
    xwpe.key_now("F9")
    built = xwpe.srcfile[:-len(".c")] + ".e"

    def linked():
        import os
        return os.path.exists(built)

    owner_api.wait_for(linked, "the program to be linked", WAIT_S)
    _real_sleep(2)               # the editor reads the build's end and paints


def _click_twice_on_the_warning(xwpe, delay_ms=None):
    """Two presses from one call of the sender, `delay_ms` apart (its own
    short pause when None): their times hold however loaded the machine is."""
    window = getattr(xwpe, "win", None) or xwpe.wid
    px = CLICK_COL * CELL_W + CELL_W // 2
    py = WARNING_ROW * CELL_H + CELL_H // 2
    xwpe.door.pointer(px, py, window=window)
    xwpe.door.pointer(px + 1, py, window=window)
    xwpe.door.click(1, repeat=2, delay_ms=delay_ms)


def _marked_line(xwpe):
    """The number of the saved text's line that holds the typed mark, or 0."""
    for number, line in enumerate(xwpe.saved_text().split("\n"), 1):
        if "Q" in line:
            return number
    return 0


def _type_a_mark_and_save(xwpe):
    xwpe.type_now("Q")
    xwpe.save()


# @scenario SC-compile-06
@requires_gui()
@pytest.mark.parametrize("xwpe", [SLOW_ENV], indirect=True)
def test_a_double_click_a_slow_editor_takes_late_still_jumps(xwpe):
    _built(xwpe)
    _click_twice_on_the_warning(xwpe)
    _type_a_mark_and_save(xwpe)
    owner_api.wait_for(lambda: _marked_line(xwpe) == WARNED_LINE,
                       "the mark typed after the double click to be on line 6",
                       WAIT_S, state_fn=xwpe.saved_text)


# @scenario SC-compile-06
@requires_gui()
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_two_clicks_made_apart_do_not_jump_however_late_they_are_read(xwpe):
    _built(xwpe)
    with owner_api.held(xwpe):
        _click_twice_on_the_warning(xwpe, delay_ms=PAUSE_BETWEEN_CLICKS_MS)
    xwpe.key_now("Escape")       # Messages: back to the source, cursor unmoved
    _type_a_mark_and_save(xwpe)
    owner_api.wait_for(lambda: _marked_line(xwpe) != 0, "the mark to be saved",
                       WAIT_S, state_fn=xwpe.saved_text)
    assert _marked_line(xwpe) == 1, \
        "two separate clicks jumped like a double click:\n" + xwpe.saved_text()


# @scenario SC-compile-06
@requires_gui()
@pytest.mark.parametrize("xwpe", [NOTICE_ENV], indirect=True)
def test_a_double_click_that_starts_by_closing_a_notice_box_still_jumps(xwpe):
    """The first click of the two closes a box nobody asked for and is given
    back with its own time, so it and the second are one double click."""
    _built(xwpe)
    _say_the_notice(xwpe)
    _click_twice_on_the_warning(xwpe)
    _type_a_mark_and_save(xwpe)
    owner_api.wait_for(lambda: _marked_line(xwpe) == WARNED_LINE,
                       "the mark typed after the double click to be on line 6",
                       WAIT_S, state_fn=xwpe.saved_text)
