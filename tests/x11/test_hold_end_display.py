"""What only an X11 display brings to a held button.

The hold sleeps in the editor's loop and reads the display's events in three
sets: the key events and the window manager's messages stay queued for the
main reader, the window's repaint and size events and another client's
requests for the selection are answered at once, and the pointer's own events
are taken and dropped.  The grab keeps the release, wherever the pointer is.

The shared rows (a terminate request, the CPU, a typed key) are in
test_hold_end.py, which the Wayland suite runs too.  Here:

- the window manager's close request, sent while a button is held, is not
  lost: the editor ends after the release;
- another client asking for the selection is answered while the button is
  still down;
- keys and a close request queued during a long hold cost no CPU.

The release of a button let go outside the window (the grab delivers it) is
a row here that skips when the window manager keeps the editor's window at
the screen's size, as the harness's matchbox does.  The order that matters,
the grab let go only after the release was read, is held by the C row
test_hold.c, which fails when e_hold_end ungrabs first.
"""
import shutil
import time

import pytest

import gui_owner as owner_api
from test_box_layout import _door, _window
from test_child_end_letgo_display import _close_as_the_window_manager
from test_drag_keys import _seed, _text_holds, DRAG_ENV
from hold_rows import CPU_BOUND, CPU_WINDOW_S, cpu_fraction as _cpu_fraction

TRACK_X, TRACK_Y = 1019, 400      # on the vertical track, below the thumb
HOLD_ENV = dict(DRAG_ENV)
KEPT = "qzxkept"
HOLD_SETTLE_S = 0.8               # for the editor to be inside the wait


def _press_on_the_track(xwpe):
    """Put the pointer on the track, where the held press starts a hold."""
    _door(xwpe).pointer(TRACK_X, TRACK_Y, window=_window(xwpe))


def _settle():
    """Let the editor reach the owner's wait."""
    time.sleep(HOLD_SETTLE_S)


END_S = 10.0
SMALL_W, SMALL_H = 640, 480       # the editor's window, smaller than the screen
OUTSIDE_X, OUTSIDE_Y = 900, 700   # on the screen, outside the small window
ANSWER_S = 1.0                   # another client's request is answered within this


def _primary(xwpe, timeout_s):
    """Ask for the PRIMARY selection as another client does; the text, or
    None when it was not answered in time."""
    try:
        done = owner_api.run_tool(["xclip", "-selection", "primary", "-o"],
                                  timeout_s, display=_door(xwpe).x_display)
    except owner_api.OwnerTimeout:
        return None
    return done.stdout.decode(errors="replace")


# @scenario SC-hold-end-21
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_close_request_sent_during_a_hold_ends_the_editor_after_the_release(xwpe, xserver):
    """The window manager closes the window with a button held: the request
    waits in the queue, the editor does not end under the held button, and
    ends once, after the release.  The text is the fixture's own and unsaved
    edits would make the close ask to save, so none is made."""
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        _close_as_the_window_manager(xserver, int(xwpe.win))
        time.sleep(1.0)
        assert xwpe.proc.poll() is None, "the editor ended under the held button"
    xwpe.proc.wait(timeout=END_S)


# @scenario SC-hold-end-22
@pytest.mark.skipif(shutil.which("xclip") is None, reason="xclip is not installed")
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_another_clients_request_for_the_selection_is_answered_during_a_hold(xwpe):
    """The editor owns PRIMARY with some text; with a button held another
    client asks for it and is answered within a second, not after the
    release."""
    _seed(xwpe)
    xwpe.key("ctrl+k")                # the block prefix
    xwpe.key("x")                     # mark the whole text
    xwpe.key("ctrl+c")                # copy: PRIMARY and CLIPBOARD
    time.sleep(0.6)
    wanted = _primary(xwpe, END_S)
    assert wanted, "the editor did not own PRIMARY after the copy"
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        got = _primary(xwpe, ANSWER_S)
    assert got == wanted, "the request was answered %r, wanted %r" % (got, wanted)


# @scenario SC-hold-end-23
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_release_outside_the_window_ends_the_hold(xwpe):
    """A button pressed on the track and let go outside the editor's window:
    the grab delivers the release, the hold ends and a word typed after it is
    read.  Needs a window smaller than the screen; a window manager that keeps
    the window at the screen's size skips the row."""
    _door(xwpe).resize(_window(xwpe), SMALL_W, SMALL_H, wait=False)
    time.sleep(1.0)
    if _door(xwpe).geometry(_window(xwpe)) != (SMALL_W, SMALL_H):
        pytest.skip("the window manager keeps the editor's window at the screen's size")
    _seed(xwpe)
    _door(xwpe).pointer(SMALL_W - 8, SMALL_H // 2, window=_window(xwpe))
    with _door(xwpe).held_button(1):
        _settle()
        _door(xwpe).pointer(OUTSIDE_X, OUTSIDE_Y)
        time.sleep(0.3)
    time.sleep(0.5)
    _door(xwpe).type(KEPT, window=_window(xwpe))
    owner_api.wait_for(lambda: _text_holds(xwpe, KEPT),
                       "a word typed after a release outside the window to be read", END_S)


# @scenario SC-hold-end-24
@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_keys_and_a_close_request_queued_in_a_hold_cost_no_cpu(xwpe, xserver):
    """Three seconds with a word typed and a close request queued: the
    kept events are not what wakes the wait, so the editor sleeps."""
    _seed(xwpe)
    _press_on_the_track(xwpe)
    with _door(xwpe).held_button(1):
        _settle()
        _door(xwpe).type(KEPT, window=_window(xwpe))
        _close_as_the_window_manager(xserver, int(xwpe.win))
        used = _cpu_fraction(xwpe.proc.pid, CPU_WINDOW_S)
    assert used < CPU_BOUND, \
        "the editor used %.0f%% of a core with kept events queued" % (used * 100)
    # the word typed is unsaved text: the close asks to save, the editor stays
    assert xwpe.proc.poll() is None, "the editor ended with unsaved text"
