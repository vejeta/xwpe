"""The ends only a graphical editor has leave no kept job behind (X11).

A background job of an assistant command is kept until the editor ends.  The
editor can end in two ways that no key and no signal of the row's own makes:
the window manager closes its window (the message a window manager sends when
the user clicks the close button), and the X server goes away under it (the
editor then runs e_display_lost_exit).  In both the job, which ignores
SIGTERM, is gone.  The Wayland twin of the second row is in
tests/wayland/test_child_end_letgo_display.py; a compositor's close of a
window is not reachable in that harness, so the first row has no twin.

Stand-ins only: the mock backend, a script the row writes, a job that holds
at the row's gate (tests/program_gate.py).
"""
import ctypes
import ctypes.util
import os
import sys

import pytest

import gui_owner as owner_api
from build_config import requires_gui
from conftest import SCREEN, serve_display, _start_window_manager, wait_for

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import program_gate  # noqa: E402

TRACE_NAME = "ai.trace"
UI_TRACE_NAME = "ui.trace"
STEP_WAIT_S = 30.0
EXIT_WAIT_S = 20.0
GONE_S = 10.0
REPLY_DONE = "agent done"                  # the assistant's last word, after its command's step
JOB_PID_FILE = "members.pid"
CLIENT_MESSAGE = 33              # X.h: ClientMessage
NO_EVENT_MASK = 0
CURRENT_TIME = 0
STANDIN = """#!/bin/sh
( trap '' TERM; %(stay)s ) >/dev/null 2>&1 &
echo $! >> %(pidfile)s
echo READY
"""
AGENT_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_POLICY": "auto",
    "XWPE_AI_CONTAIN": "off",
    "XWPE_AI_MOCK_REPLY": "TOOL run_command ./standin@@TURN@@DONE the command ran",
    "XWPE_AI_TRACE": TRACE_NAME,
    "XWPE_UI_TRACE": UI_TRACE_NAME,
}


@pytest.fixture
def xserver(gui_owner, tmp_path, request):
    """An X server of this row, with its window manager, in place of the
    suite's: a row may end it."""
    display = owner_api.start_x_server(gui_owner, request, str(tmp_path), SCREEN)
    with serve_display(display):
        _start_window_manager(gui_owner, request, display, str(tmp_path))
        yield display


def _text(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _start_kept_job(xwpe):
    """Run the assistant's command, wait for its step to end, and return the
    job's pid."""
    folder = os.path.dirname(xwpe.srcfile)
    gate = program_gate.ProgramGate(folder)
    standin = os.path.join(folder, "standin")
    with open(standin, "w") as fh:
        fh.write(STANDIN % {"stay": gate.stay_line("sh"),
                            "pidfile": os.path.join(folder, JOB_PID_FILE)})
    os.chmod(standin, 0o755)
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: REPLY_DONE in _text(os.path.join(folder, TRACE_NAME)), "the run to be over", STEP_WAIT_S)
    words =_text(os.path.join(folder, JOB_PID_FILE)).split()
    assert words and words[0].isdigit(), "the stand-in wrote no job pid"
    job = int(words[0])
    assert owner_api.process_running(job), "the job ended with its command"
    return job


class _ClientMessage(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong),
                ("send_event", ctypes.c_int), ("display", ctypes.c_void_p),
                ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
                ("format", ctypes.c_int), ("data", ctypes.c_long * 5)]


class _Event(ctypes.Union):
    _fields_ = [("client", _ClientMessage), ("pad", ctypes.c_long * 24)]


def _xlib_or_skip():
    """Load libX11, or skip the row where it is not installed.

    The user of a machine without libX11 sees the row skipped, not failed:
    the row needs the library to send the close message."""
    lib_name = ctypes.util.find_library("X11")
    if not lib_name:
        pytest.skip("libX11 not found")
    return ctypes.CDLL(lib_name)


def _close_as_the_window_manager(display_name, window):
    """Send the window the message a window manager sends when the user
    closes it: WM_PROTOCOLS with WM_DELETE_WINDOW."""
    xlib = _xlib_or_skip()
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


# @scenario SC-child-end-3
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AGENT_ENV], indirect=True)
def test_a_window_closed_by_the_window_manager_ends_a_kept_job(xserver, xwpe):
    """The window manager closes the editor's window with a job kept: the
    editor names it, he lets it go, the editor ends and the job, which ignores
    SIGTERM, is gone.  The review of
    what the run made is answered first: a close asked under an open box waits
    for it (tests/x11/test_close_request.py), and a review left for later
    with Esc is asked about at the end."""
    job = _start_kept_job(xwpe)
    try:
        trace = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
        owner_api.go_to_the_review(xwpe, lambda: _text(trace), STEP_WAIT_S)
        xwpe.key("a", delay=0.6)
        _close_as_the_window_manager(xserver.name, int(xwpe.win))
        ui = os.path.join(os.path.dirname(xwpe.srcfile), UI_TRACE_NAME)
        owner_api.leave_and_end_the_work(xwpe, lambda: _text(ui), STEP_WAIT_S)
        xwpe.proc.wait(timeout=EXIT_WAIT_S)
        wait_for(lambda: not owner_api.process_running(job),
                 "the kept job to end with the editor", GONE_S)
    finally:
        if owner_api.process_running(job):
            os.kill(job, 9)


# @scenario SC-child-end-4
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AGENT_ENV], indirect=True)
def test_the_display_going_away_ends_a_kept_job(xserver, xwpe):
    """The X server ends under the editor with a job kept: the editor exits
    through its lost-display end and the job is gone."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    job = _start_kept_job(xwpe)
    try:
        xserver.server.end()
        xwpe.proc.wait(timeout=EXIT_WAIT_S)
        wait_for(lambda: not owner_api.process_running(job),
                 "the kept job to end with the editor", GONE_S)
    finally:
        if owner_api.process_running(job):
            os.kill(job, 9)
