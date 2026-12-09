"""A mouse button held down does not stop the editor serving its loop (X11).

Every wait for the pointer while a button is held is the one owner's
(we_hold.c): a sleep in the editor's own fd loop.  So the request to end the
editor (SIGTERM, SIGHUP) is served while the button is down, the editor uses
no CPU while it waits, and a key typed during the hold is read after it, once.

The Wayland twin (tests/wayland/test_hold_end.py) runs the same body.  What
only X11 has (the window manager's close request, another client's request
for the selection, the grab's release outside the window) is in
test_hold_end_display.py.

Each row presses the button on the scrollbar's track with xdotool and keeps it
down, so the editor is inside the owner's wait.
"""
import os
import signal
import time

import pytest

import gui_owner as owner_api
from hold_rows import CPU_BOUND, CPU_WINDOW_S, cpu_fraction as _cpu_fraction
from test_box_layout import _door, _window
from test_drag_keys import _seed, _text_holds, DRAG_ENV

TRACK_X, TRACK_Y = 1019, 400      # on the vertical track, below the thumb
HOLD_ENV = dict(DRAG_ENV)
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
KEYS_WAIT_S = 20.0
KEPT = "qzxkept"
HOLD_SETTLE_S = 0.8               # for the editor to be inside the wait


def _press_on_the_track(xwpe):
    """Put the pointer on the track, where the held press starts a hold."""
    _door(xwpe).pointer(TRACK_X, TRACK_Y, window=_window(xwpe))


def _settle():
    """Let the editor reach the owner's wait."""
    time.sleep(HOLD_SETTLE_S)


def _ends_by(xwpe, sig):
    """Send @sig to the editor and return its status once it has ended."""
    xwpe.proc.send_signal(sig)
    xwpe.proc.wait(timeout=END_BOUND_S)
    return xwpe.proc.returncode


# @scenario SC-hold-end-11
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_sigterm_with_a_track_click_held_ends_the_editor(xwpe):
    """Button down on the scrollbar track, SIGTERM: the editor ends within a
    moment, by the signal."""
    _seed(xwpe)
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        status = _ends_by(xwpe, signal.SIGTERM)
    assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-end-12
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_sighup_with_a_track_click_held_ends_the_editor(xwpe):
    """The same with SIGHUP."""
    _seed(xwpe)
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        status = _ends_by(xwpe, signal.SIGHUP)
    assert status == -signal.SIGHUP, "the editor ended with status %r" % status


# @scenario SC-hold-end-13
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_held_button_with_nothing_to_do_uses_no_cpu(xwpe):
    """Three seconds with the button down and no motion: the editor sleeps."""
    _seed(xwpe)
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        used = _cpu_fraction(xwpe.proc.pid, CPU_WINDOW_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with a button held" % (used * 100)


# @scenario SC-hold-end-14
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_key_typed_during_a_hold_is_read_after_it_once(xwpe):
    """A word typed with the button down ends the hold and reaches the text
    once, whole and in order; the editor then sleeps with the button still
    down, as the terminal's row does after its key."""
    _seed(xwpe)
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        _door(xwpe).type(KEPT, window=_window(xwpe))
        owner_api.wait_for(lambda: _text_holds(xwpe, KEPT),
                           "the editor to take the keys typed during the hold",
                           KEYS_WAIT_S)
        used = _cpu_fraction(xwpe.proc.pid, 1.0)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core after the keys ended the hold" % (used * 100)
    state = xwpe.owned.state
    state.pump()
    assert state.text.count(KEPT.encode()) == 1, \
        "the word typed during the hold was not read exactly once"
    assert xwpe.proc.poll() is None, "xwpe died"
