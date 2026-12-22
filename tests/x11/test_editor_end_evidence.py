"""The close button of a graphical window while the quit question is open (X11).

Question 8 of the editor's end (tests/test_editor_end_evidence.py holds the
others): the window manager's close button reaches the editor as a message
inside the reader of events, and calls the quit from there, so its boxes
open under whatever was waiting for a key.  With the quit question already
open, a second close must leave that one question as it is: the editor stays,
nothing is written, and no second box covers the first.

The Wayland twin cannot be written: no harness sends the compositor's close
of a window (tests/wayland/test_hold_end.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q
     tests/x11/test_editor_end_evidence.py
"""
import ctypes
import ctypes.util

import pytest

from build_config import requires_gui
from conftest import changed_pixels, wait_for
from test_question_typeahead import APPROVE_ENV, Held

CLIENT_MESSAGE = 33              # X.h: ClientMessage
NO_EVENT_MASK = 0
CURRENT_TIME = 0
QUESTION_PIXELS = 400            # a box on screen changes at least this many
SAME_PIXELS = 50                 # two looks at one box differ by less
ANSWER_S = 8.0
TYPED = "x"


class _ClientMessage(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong),
                ("send_event", ctypes.c_int), ("display", ctypes.c_void_p),
                ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
                ("format", ctypes.c_int), ("data", ctypes.c_long * 5)]


class _Event(ctypes.Union):
    _fields_ = [("client", _ClientMessage), ("pad", ctypes.c_long * 24)]


def _close_as_the_window_manager(display_name, window):
    """Send the window the message a window manager sends when the user
    closes it: WM_PROTOCOLS with WM_DELETE_WINDOW."""
    lib_name = ctypes.util.find_library("X11")
    if not lib_name:
        pytest.skip("libX11 not found")
    xlib = ctypes.CDLL(lib_name)
    xlib.XOpenDisplay.restype = ctypes.c_void_p
    xlib.XOpenDisplay.argtypes = [ctypes.c_char_p]
    xlib.XInternAtom.restype = ctypes.c_ulong
    xlib.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    xlib.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int,
                                ctypes.c_long, ctypes.c_void_p]
    xlib.XFlush.argtypes = [ctypes.c_void_p]
    xlib.XCloseDisplay.argtypes = [ctypes.c_void_p]
    dpy = xlib.XOpenDisplay(display_name.encode())
    assert dpy, "cannot open the display %s" % display_name
    try:
        event = _Event()
        event.client.type = CLIENT_MESSAGE
        event.client.display = dpy
        event.client.window = window
        event.client.message_type = xlib.XInternAtom(dpy, b"WM_PROTOCOLS", 0)
        event.client.format = 32
        event.client.data[0] = xlib.XInternAtom(dpy, b"WM_DELETE_WINDOW", 0)
        event.client.data[1] = CURRENT_TIME
        xlib.XSendEvent(dpy, window, 0, NO_EVENT_MASK, ctypes.byref(event))
        xlib.XFlush(dpy)
    finally:
        xlib.XCloseDisplay(dpy)


# @scenario SC-editor-end-73
def test_the_close_button_with_the_quit_question_open_leaves_it_alone(xserver, xwpe):
    """An unsaved file, the quit question open, then the window manager's
    close: the editor is still there, the file is as it was on disk, and the
    screen shows the same one question.  Measured on this tree: it already
    holds; the row keeps it so a later change of how the close button reaches
    the quit does not lose it."""
    before_text = open(xwpe.srcfile).read()
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("f", "q")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question to be on screen", ANSWER_S)
    asked = xwpe.screenshot()
    _close_as_the_window_manager(xserver, int(xwpe.win))
    # The answer is an event, not a time: the editor ends, or the screen
    # changes, or neither happens inside the bound and the question stayed.
    try:
        wait_for(lambda: xwpe.proc.poll() is not None
                 or changed_pixels(asked, xwpe.screenshot()) > SAME_PIXELS,
                 "the editor to act on the second close", ANSWER_S)
    except AssertionError:
        pass
    ended = xwpe.proc.poll()
    moved = changed_pixels(asked, xwpe.screenshot()) if ended is None else -1
    on_disk = open(xwpe.srcfile).read()
    assert ended is None and moved <= SAME_PIXELS and on_disk == before_text, (
        "the second close should leave the one question as it is: the "
        "editor's exit status %r, pixels changed since the question %d, the "
        "file on disk unchanged=%s" % (ended, moved, on_disk == before_text))


# @scenario SC-editor-end-91
def test_a_second_close_leaves_the_question_the_one_that_takes_the_key(xserver, xwpe):
    """The question is open and the window manager closes the window again: the
    question stays on the screen and is what the next key goes to.  Esc then
    gives it up and the screen is the one from before; a typed n does not end
    the editor behind a screen that shows no question."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    _close_as_the_window_manager(xserver, int(xwpe.win))
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the question to be on screen", ANSWER_S)
    asked = xwpe.screenshot()
    _close_as_the_window_manager(xserver, int(xwpe.win))
    wait_for(lambda: changed_pixels(asked, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to still show the question", ANSWER_S)
    xwpe.key("Escape")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as it was before the question", ANSWER_S)
    assert xwpe.proc.poll() is None


# @scenario SC-editor-end-92
def test_a_close_with_find_open_waits_for_it(xserver, xwpe):
    """Search > Find is open and the window manager closes the window: Find
    stays as it is and takes the next key (Esc closes it), and only then does
    the quit question come, because the close was not lost; Esc gives that up
    and the screen is the one from before."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    xwpe.menu("s", "f")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "Find to be on screen", ANSWER_S)
    with_find = xwpe.screenshot()
    _close_as_the_window_manager(xserver, int(xwpe.win))
    wait_for(lambda: changed_pixels(with_find, xwpe.screenshot()) <= SAME_PIXELS,
             "Find to stay on the screen as it was", ANSWER_S)
    xwpe.key("Escape")                      # Find takes it and closes
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question that waited", ANSWER_S)
    xwpe.key("Escape")                      # the question is given up
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as before", ANSWER_S)
    assert xwpe.proc.poll() is None


# @scenario SC-editor-end-93
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [APPROVE_ENV], indirect=True)
def test_a_close_with_the_approval_open_waits_for_it(xserver, xwpe):
    """The assistant's question about running a command is open and the window
    manager closes the window: the approval stays as it is and takes the next
    key (n refuses the command), and only then does the quit question come,
    because the close was not lost; Esc gives that up."""
    h = Held(xwpe)
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    h.start_run("run it", "approve")
    held = xwpe.screenshot()
    h.release()
    wait_for(lambda: changed_pixels(held, xwpe.screenshot()) > QUESTION_PIXELS,
             "the approval to be on screen", ANSWER_S)
    wait_for(lambda: "ask approve" in h.ui(), "the approval to be asked", ANSWER_S)
    asked = xwpe.screenshot()
    _close_as_the_window_manager(xserver, int(xwpe.win))
    wait_for(lambda: changed_pixels(asked, xwpe.screenshot()) <= SAME_PIXELS,
             "the approval to stay on the screen as it was", ANSWER_S)
    xwpe.key("n", delay=0.5)                # refuses the command
    wait_for(lambda: xwpe.proc.poll() is not None
             or changed_pixels(asked, xwpe.screenshot()) > QUESTION_PIXELS,
             "the quit question that waited", ANSWER_S)
    assert xwpe.proc.poll() is None, "the editor ended on the typed n"
    xwpe.key("Escape")
    assert xwpe.proc.poll() is None
    assert not h.made("ran.txt"), "the refused command ran"


# @scenario SC-editor-end-90
def test_esc_after_the_close_button_paints_the_whole_screen_again(xserver, xwpe):
    """The window manager's close with an unsaved file opens the question; Esc
    gives it up.  The screen is the one from before the question, cursor, scroll
    bars and all: nothing of the box or of a half drawn frame is left."""
    xwpe.type(TYPED)
    plain = xwpe.screenshot()
    _close_as_the_window_manager(xserver, int(xwpe.win))
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) > QUESTION_PIXELS,
             "the question to be on screen", ANSWER_S)
    xwpe.key("Escape")
    wait_for(lambda: changed_pixels(plain, xwpe.screenshot()) <= SAME_PIXELS,
             "the screen to be as it was before the question", ANSWER_S)
    assert xwpe.proc.poll() is None
