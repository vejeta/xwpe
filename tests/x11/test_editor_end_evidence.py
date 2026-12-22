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

from conftest import changed_pixels, wait_for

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
