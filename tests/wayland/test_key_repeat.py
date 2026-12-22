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

A row that reads where the cursor is waits for the editor's own word that it
read every key the row sent and took every key it read, and reads the column
as the dump says it, the key that asked taken too.  A repeat of a held key is
a key the editor gives itself and counts as it counts a key the row sent
(we_wayland.c, wl_repeat_give_due; we_testdump.c, dump_return_is_sent_key),
so the number of keys a dump carries cannot say which of the two it counted.
What the editor traces about its key queue can: the keys it added, its own
repeats among them, and the keys it took.

test_a_release_that_waits_in_the_socket_stops_the_repeat
    Right is pressed and the editor repeats it.  The editor is stopped once
    the kernel says it stopped, the key is let go (the release waits in its
    socket) and the editor's repeat timer expires after that.  The editor is
    continued: the cursor is one column further for the press and for each
    repeat the editor gave before it was stopped, and not one more.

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
ASK_KEY = "Right"                 # the key a cursor read sends: the editor writes its
                                  # state as it comes back to read a key
ASK_STEP = 1                      # the columns that key moves the cursor, so a read says
                                  # the place the cursor has once the key was taken too
PRESS_STEP = 1                    # the columns the press of a held arrow moves the cursor
ONE_INPUT = 1                     # a key press: one input the editor counts taken
SEEDED_COLUMN = 0                 # the column a text the editor was seeded with starts on
DUMP_WAIT_S = 10.0                # for the editor's word on what it read
SOCKET_WAIT_S = 10.0              # for the release to be in the editor's socket
TIMER_WAIT_S = 10.0               # for the repeat timer to expire
REPEAT_WAIT_S = 10.0              # for a held key to repeat, once or MIN_REPEATS times
MIN_REPEATS = 5                   # repeats, far more than a press gives
FIRST_REPEAT = 1                  # the repeat that says the editor holds a key it read
STOPPED = "T"                     # the kernel's run state of an editor that stopped
STOP_WAIT_S = 10.0                # for the editor to stop once the row asked
SHOWN_TRACE = 2000                # the end of the trace, for a failure line
SHOWN_DUMPS = 12                  # the counts of the last dumps kept, for a failure line
TIMER_LINE = re.compile(r"^wl key repeat timer fd=(\d+)$", re.M)
GIVEN_LINE = re.compile(r"^wl key repeat give ", re.M)
GIVEN_CODE = re.compile(r"^wl key repeat give code=(-?\d+)$", re.M)
KEYS_LINE = re.compile(r"^wl keys added=(\d+) taken=(\d+) refused=(\d+)"
                       r" dropped=(\d+)$", re.M)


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


def _wait_stopped(xwpe):
    """Wait for the kernel's word that the stopped editor really stopped.

    The row asks for the stop and then reads what the editor traced, so it
    needs the stop to have taken: a repeat the editor gives while the stop is
    on its way is one more column the cursor moves and one the row's count of
    the repeats misses."""
    owner_api.wait_for(lambda: procinfo.run_state(xwpe.proc.pid) == STOPPED,
                       "the editor to stop", STOP_WAIT_S,
                       state_fn=lambda: procinfo.run_state(xwpe.proc.pid))


def _inputs_sent(xwpe):
    """How many inputs this row has sent the editor: every key press, which
    the editor counts taken as it counts a typed character (we_testdump.c,
    dump_return_is_sent_key).  A key's release is no input: the editor's key
    reader never returns one."""
    return getattr(xwpe, "inputs_sent", 0)


def _note_input(xwpe):
    """Note one more input this row sent the editor and return the tally: how
    many keys of the row's the editor has to say it read before one of its
    dumps is the answer to what the row sent."""
    xwpe.inputs_sent = _inputs_sent(xwpe) + ONE_INPUT
    return xwpe.inputs_sent


@contextlib.contextmanager
def _held_key(xwpe, key):
    """The door's hold of @key for the body, with its press tallied as an
    input the row sent: the editor counts a press as it counts a typed key, so
    a read that follows waits for the editor's word that it read this press
    too.  The release the body's end sends is no input."""
    with xwpe.door.held_key(key):
        _note_input(xwpe)
        yield


def _dump_count(dump):
    """The keys the editor had taken when it wrote @dump: the count its head
    line carries."""
    return int(dump[0].split(" ")[1])


def _keys_taken_once_caught_up(xwpe, asked):
    """The keys the editor took, once it caught up with the @asked inputs the
    row sent, or None while it is behind or said nothing of the sort yet.

    The editor says it caught up as it comes to its key read, in the keys its
    queue took (we_wayland.c, wl_trace_key_counts): what it added less what it
    took, refused or dropped is what still waits, and what it added less the
    repeats it gave itself is what the row sent, a repeat going through the
    one decoder of a press (we_wayland.c, wl_repeat_give_due).  A row gains
    the editor's own word that no key of its own is left, which the count in a
    dump cannot say while a held key repeats."""
    found = KEYS_LINE.findall(_trace_text(xwpe))
    if not found:
        return None
    added, taken, refused, dropped = [int(number) for number in found[-1]]
    if added > taken + refused + dropped:
        return None
    if added - _repeats_given(xwpe) < asked:
        return None
    return taken


def _keep_dumps(xwpe):
    """The reader of the editor's dumps, keeping every whole dump from now on
    and none of those already written: what a wait for the editor's word on
    what it took starts from."""
    state = owner_api._state_of(xwpe)
    state.keep_whole()
    state.pump()
    del state.whole[:]
    return state


def _catch_up_report(xwpe, state, asked):
    """The editor's word on the keys it read, for the failure line of a wait
    that it catch up with the row: the keys it added and took, its own repeats
    among the added, so the inputs of the row's it read against the tally, and
    the counts of the dumps the row keeps."""
    found = KEYS_LINE.findall(_trace_text(xwpe))
    if not found:
        return "the editor traced no count of its key queue"
    added, taken, refused, dropped = [int(number) for number in found[-1]]
    given = _repeats_given(xwpe)
    counts = [_dump_count(dump) for dump in state.whole]
    return ("the editor added %d keys, %d of them repeats it gave itself, and "
            "took %d, so it read %d of the %d inputs the row sent (refused %d, "
            "dropped %d); the %d dumps kept count %s"
            % (added, given, taken, added - given, asked, refused, dropped,
               len(counts), counts[-SHOWN_DUMPS:]))


def _dumps_that_answer(xwpe, state, asked):
    """The dumps of @state that answer the @asked inputs the row sent: those
    the editor wrote once it caught up with them, so the newest of them says
    the place the last of those inputs left the cursor.  Empty while the
    editor is behind, so a wait on this settles on the editor's word and never
    on a time."""
    taken = _keys_taken_once_caught_up(xwpe, asked)
    if taken is None:
        return []
    state.pump()
    return [d for d in state.whole if _dump_count(d) >= taken]


def _wait_for_the_answer(xwpe, state, asked, what):
    """Wait for the editor's word that it caught up with the @asked inputs the
    row sent, and return the dumps that answer them (_dumps_that_answer)."""
    return owner_api.wait_for(lambda: _dumps_that_answer(xwpe, state, asked),
                              what, DUMP_WAIT_S,
                              state_fn=lambda: _catch_up_report(xwpe, state,
                                                                asked))


def _column(xwpe):
    """The column of the cursor, 0-based, as the editor says it once it took
    every input this row sent, the key that asks included: the place the
    cursor has with that key taken too (ASK_STEP)."""
    state = _keep_dumps(xwpe)
    xwpe.key_now(ASK_KEY)
    asked = _note_input(xwpe)
    dumps = _wait_for_the_answer(xwpe, state, asked,
                                 "the editor's word on its cursor")
    return Dump(dumps[-1]).win.x


def _start_column(xwpe):
    """The column the cursor of the seeded text starts on, read as _column
    reads it, so it carries the step of the key that asked (ASK_STEP) too.  A
    read that shifts its answer by a column is then red on any host, and not
    only where the editor is slow enough to answer with an earlier dump."""
    start = _column(xwpe)
    assert start == SEEDED_COLUMN + ASK_STEP, \
        "the seeded text starts on column %d and the read's own key moves it " \
        "%d, so the read says column %d" % (SEEDED_COLUMN, ASK_STEP, start)
    return start


@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_a_release_that_waits_in_the_socket_stops_the_repeat(xwpe):
    """The release reached the socket before the timer expired: no repeat."""
    start = _start_column(xwpe)
    with contextlib.ExitStack() as pressed:
        pressed.enter_context(_held_key(xwpe, HELD_KEY))
        # A repeat is the editor's own word that it read a press of this key
        # and holds it, which is the state the row stops it in.  Its word that
        # it read this press would wait for the display to deliver a press
        # whose release has not been sent, and a starved display holds that
        # until the release follows it, however long the editor repeats.
        owner_api.wait_for(lambda: _repeats_given(xwpe) >= FIRST_REPEAT,
                           "the editor to repeat the key it read",
                           REPEAT_WAIT_S,
                           state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])
        with owner_api.held(xwpe) as hold:
            _wait_stopped(xwpe)
            given = _repeats_given(xwpe)
            pressed.close()                 # the release, the editor stopped
            owner_api.wait_for(lambda: hold.queued_bytes() > 0,
                               "the release to wait in the editor's socket",
                               SOCKET_WAIT_S)
            owner_api.wait_for(lambda: _repeat_timer_ticks(xwpe) > 0,
                               "the editor's repeat timer to expire", TIMER_WAIT_S)
    column = _column(xwpe)
    want = start + PRESS_STEP + given + ASK_STEP
    assert column == want, \
        "column %d after the release, from column %d with %d repeats before it " \
        "(want %d: the press, its repeats and the key that asked): the repeat " \
        "went on after the release, or the read answered an earlier key" % (
            column, start, given, want)
    assert xwpe.proc.poll() is None, "xwpe died"


@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_a_held_key_repeats_and_each_repeat_moves_the_cursor(xwpe):
    """Right held until the editor gave MIN_REPEATS repeats, then let go:
    the cursor moved once for the press and once for each repeat the
    editor gave, so the repeats are keys and none was given twice."""
    start = _start_column(xwpe)
    with _held_key(xwpe, HELD_KEY):
        owner_api.wait_for(lambda: _repeats_given(xwpe) >= MIN_REPEATS,
                           "the held key to repeat %d times" % MIN_REPEATS,
                           REPEAT_WAIT_S,
                           state_fn=lambda: _trace_text(xwpe)[-SHOWN_TRACE:])
    column = _column(xwpe)
    # After the column: that read waited for the editor to take the key that
    # asked, which its socket delivers after the release, so the repeat had
    # ended and this is the count of the repeats that moved the cursor.
    given = _repeats_given(xwpe)
    want = start + PRESS_STEP + given + ASK_STEP
    assert column == want, \
        "column %d from column %d with %d repeats given (want %d: the press, " \
        "its repeats and the key that asked)" % (column, start, given, want)


def _codes_given(xwpe):
    """The key codes of the repeats the editor has given so far, in order."""
    return GIVEN_CODE.findall(_trace_text(xwpe))


@pytest.mark.parametrize("xwpe", [WIDE], indirect=True)
def test_the_release_of_an_earlier_key_leaves_the_held_key_repeating(xwpe):
    """Left pressed, Right pressed and held, Left let go: Right repeats on,
    MIN_REPEATS times and nothing but Right, until its own release."""
    with contextlib.ExitStack() as earlier:
        earlier.enter_context(_held_key(xwpe, EARLIER_KEY))
        with _held_key(xwpe, HELD_KEY):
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
