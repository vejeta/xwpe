"""A held key repeats until its release, and never after it (Wayland).

The compositor sends one press and one release for a key and leaves the
repeat to the client: the editor arms a timer at the press and gives the key
again at each expiry until the release.  The release can wait in the
editor's display socket while the editor is busy, and the timer expires
meanwhile.  The key is the user's only while it is held, so the editor reads
what the compositor sent before it gives a repeat: a release that came
before the expiry ends the repeat, however late the editor reads it.  (On
X11 the server sends the repeats itself, between the press and the release,
so there is nothing for the editor to decide.)

test_a_release_that_waits_in_the_socket_stops_the_repeat
    Right is pressed and the editor reads the press.  The editor is stopped,
    the key is let go (the release waits in its socket) and the editor's
    repeat timer expires after that.  The editor is continued: the cursor is
    one column further for the press and for each repeat the editor gave
    before it was stopped, and not one more.

test_a_held_key_repeats_and_each_repeat_moves_the_cursor
    Right is held until the editor gave five repeats, then let go: the
    cursor moved once for the press and once for each repeat given.

test_the_release_of_an_earlier_key_leaves_the_held_key_repeating
    Left is pressed, then Right is pressed and held, then Left is let go:
    Right goes on repeating until its own release, as the X server repeats
    the last key pressed whatever other key is let go meanwhile.
"""
import contextlib
import re

import pytest

import gui_owner as owner_api
import procinfo
from edit_model.oracle import Dump

WIDE = {"XWPE_TEST_SOURCE": ("x" * 300 + "\n") * 5,   # a long line to walk along
        "XWPE_TEST_STATE_DUMP": True, "XWPE_TEST_UI_TRACE": True}
HELD_KEY = "Right"
EARLIER_KEY = "Left"              # pressed before HELD_KEY and let go first
DUMP_WAIT_S = 10.0                # for the editor's word on what it read
SOCKET_WAIT_S = 10.0              # for the release to be in the editor's socket
TIMER_WAIT_S = 10.0               # for the repeat timer to expire
REPEAT_WAIT_S = 10.0              # for a held key to repeat MIN_REPEATS times
MIN_REPEATS = 5                   # repeats, far more than a press gives
SHOWN_TRACE = 2000                # the end of the trace, for a failure line
TIMER_LINE = re.compile(r"^wl key repeat timer fd=(\d+)$", re.M)
GIVEN_LINE = re.compile(r"^wl key repeat give ", re.M)
GIVEN_CODE = re.compile(r"^wl key repeat give code=(-?\d+)$", re.M)


def _trace_text(xwpe):
    """What the editor has traced so far, empty before it traced anything."""
    try:
        with open(xwpe.ui_trace) as fh:
            return fh.read()
    except OSError:
        return ""


def _repeats_given(xwpe):
    """How many repeats of a held key the editor has given so far."""
    return len(GIVEN_LINE.findall(_trace_text(xwpe)))


def _repeat_timer_ticks(xwpe):
    """How many times the editor's key-repeat timer expired unread, from the
    kernel's own record of the timer (the editor names its descriptor in its
    trace)."""
    found = TIMER_LINE.search(_trace_text(xwpe))
    assert found, "the editor did not trace its key-repeat timer"
    ticks = procinfo.timer_expirations(xwpe.proc.pid, int(found.group(1)))
    assert ticks is not None, "the system keeps no record of the editor's timer"
    return ticks


def _keys_read(xwpe):
    """The editor's dumps, kept whole from now on, and how many keys it had
    read at the last one."""
    state = owner_api._state_of(xwpe)
    state.keep_whole()
    state.pump()
    del state.whole[:]
    return state, state.keys


def _dumps_after(state, taken):
    """The dumps the editor wrote after it read more than @taken keys."""
    state.pump()
    return [d for d in state.whole if int(d[0].split(" ")[1]) > taken]


def _column(xwpe):
    """The column of the cursor, 0-based, as the editor says it after one
    harmless key (Right) that makes it write where its cursor is."""
    state, taken = _keys_read(xwpe)
    xwpe.key_now(HELD_KEY)
    dumps = owner_api.wait_for(lambda: _dumps_after(state, taken),
                               "the editor's word on its cursor", DUMP_WAIT_S)
    return Dump(dumps[-1]).win.x - 1


@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_a_release_that_waits_in_the_socket_stops_the_repeat(xwpe):
    """The release reached the socket before the timer expired: no repeat."""
    start = _column(xwpe)
    door = xwpe.door
    with contextlib.ExitStack() as pressed:
        state, taken = _keys_read(xwpe)
        pressed.enter_context(door.held_key(HELD_KEY))
        owner_api.wait_for(lambda: _dumps_after(state, taken),
                           "the editor to read the press", DUMP_WAIT_S)
        with owner_api.held(xwpe) as hold:
            given = _repeats_given(xwpe)
            pressed.close()                 # the release, the editor stopped
            owner_api.wait_for(lambda: hold.queued_bytes() > 0,
                               "the release to wait in the editor's socket",
                               SOCKET_WAIT_S)
            owner_api.wait_for(lambda: _repeat_timer_ticks(xwpe) > 0,
                               "the editor's repeat timer to expire", TIMER_WAIT_S)
    column = _column(xwpe)
    want = start + 1 + given + 1           # the press, its repeats, the key that asked
    assert column == want, \
        "column %d after the release, from column %d with %d repeats before it " \
        "(want %d): the key repeated after the release" % (column, start, given, want)
    assert xwpe.proc.poll() is None, "xwpe died"


@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_a_held_key_repeats_and_each_repeat_moves_the_cursor(xwpe):
    """Right held until the editor gave MIN_REPEATS repeats, then let go:
    the cursor moved once for the press and once for each repeat the
    editor gave, so the repeats are keys and none was given twice."""
    start = _column(xwpe)
    with xwpe.door.held_key(HELD_KEY):
        owner_api.wait_for(lambda: _repeats_given(xwpe) >= MIN_REPEATS,
                           "the held key to repeat %d times" % MIN_REPEATS,
                           REPEAT_WAIT_S,
                           state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])
    column = _column(xwpe)
    given = _repeats_given(xwpe)
    want = start + 1 + given + 1           # the press, its repeats, the key that asked
    assert column == want, \
        "column %d from column %d with %d repeats given (want %d)" % (
            column, start, given, want)


def _codes_given(xwpe):
    """The key codes of the repeats the editor has given so far, in order."""
    return GIVEN_CODE.findall(_trace_text(xwpe))


@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_the_release_of_an_earlier_key_leaves_the_held_key_repeating(xwpe):
    """Left pressed, Right pressed and held, Left let go: Right repeats on,
    MIN_REPEATS times and nothing but Right, until its own release."""
    door = xwpe.door
    with contextlib.ExitStack() as earlier:
        earlier.enter_context(door.held_key(EARLIER_KEY))
        with door.held_key(HELD_KEY):
            earlier.close()                 # Left let go, Right still held
            before = len(_codes_given(xwpe))
            owner_api.wait_for(
                lambda: len(_codes_given(xwpe)) >= before + MIN_REPEATS,
                "the held key to repeat %d times after the other key's release"
                % MIN_REPEATS, REPEAT_WAIT_S,
                state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])
    after = _codes_given(xwpe)[before:]
    assert len(set(after)) == 1, \
        "the repeats after the other key's release were of codes %s, not of the held key alone" % after
    assert xwpe.proc.poll() is None, "xwpe died"
