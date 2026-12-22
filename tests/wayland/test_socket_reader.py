"""The editor takes the compositor's events from the socket while it is busy.

Opening a large file or folder keeps the editor in one call for seconds.
The compositor writes the pointer's motion, the keys and the resizes into
the socket meanwhile, and a compositor whose socket stays full for long
ends the connection, so the editor used to close by itself with the user's
text in it.  A reader thread (we_wlsock.c) now moves the bytes from the
socket into the library's queues, and only the editor's own thread delivers
them.

Each row holds the editor's own thread where it opens a file (the test hold
"file-open": XWPE_UI_HOLD=file-open=<fifo>, with a trace on), which stops
that thread only; the reader goes on.  The fifo is made after the editor has
started, so the file the editor opens at start is not held.

test_pointer_moves_while_held_do_not_end_the_connection
    Many pointer moves arrive while the editor is held.  The editor lives,
    takes a key after the release, and the trace says the reader held at
    least the bytes of the moves before the release.  Red before the reader:
    "connection to the Wayland compositor lost" (the compositor ended it).
    The X11 twin is tests/x11/test_socket_reader.py.

test_keys_typed_while_held_arrive_whole_and_in_order
    Two hundred letters typed while held arrive whole and in order.

test_compositor_end_while_held_counts_every_key
    The compositor ends while held with keys typed: the line counts every
    one of them.

test_compositor_killed_while_held_counts_every_key
    The same when the compositor is killed and leaves requests unread.

test_a_resize_among_moves_while_held_is_taken
    A resize given while held, followed by many moves, is applied after the
    release.  Red before the reader: the compositor ended the connection.

test_a_key_pair_typed_while_held_is_one_key
    A key pressed and released while held gives one character.

test_a_release_beside_the_timer_s_expiry_ends_the_repeat
    A key let go while the editor is stopped in its wait: one key.  Red when
    the due repeat is given before the socket is read.

test_an_idle_editor_uses_no_processor_time
    The reader sleeps while idle, and also while parked after the end of
    the connection.

test_the_reader_blocks_sigchld
    The reader thread is named and blocks SIGCHLD.
"""
import contextlib
import os
import re
import signal

import pytest

import gui_owner as owner_api
import procinfo
from conftest import wait_for
from hold_rows import cpu_fraction
from test_display_lost import (STATE_ROW, _lost_line, _wait_exit, LOST_LINE,
                               NOT_APPLIED, xserver)  # noqa: F401  (xserver is a fixture)
from wpe_driver import release_fifo_hold

WAIT_S = 30.0
OPEN_KEYS = ("F3",)
OPENED_NAME = "other.txt"
MOVES = 1500                        # 2 events each: far past what the socket holds
MOVES_PER_CALL = 50                 # of the sender: a process for each move cost the row minutes
MOVE_BYTES_FLOOR = 8                # the least a move can be on the wire
LETTERS = 400                       # the compositor ended the connection after about 140
TAKE_S = 90.0                       # the editor repaints for each of them
TYPED_KEYS = 40
KEYS_PER_GROUP = 4                  # "kNNx"
HELD_SIZE = (700, 450)              # smaller than the window the row starts with
IDLE_S = 2.0
IDLE_CPU_SHARE = 0.05               # of one processor, over IDLE_S; measured: idle 0.00, a
                                    # spin on a crowded machine only 0.21
READER_NAME = "wl-reader"
SIGCHLD_BIT = 1 << 16
HOLD_LINE = "hold file-open"
KEY_TAKEN = "wl keys added=1 taken=1 "
TAKEN_POLL_S = 0.01                 # the press must be seen before its repeat comes (600 ms)
REPEAT_LINE = "wl key repeat give "
TIMER_LINE = re.compile(r"^wl key repeat timer fd=(\d+)$", re.M)
HELD_LINE = re.compile(r"wl reader held (\d+) bytes")


def _hold_env(tmp_path):
    """The editor's trace and the hold of its file read, in the row's folder
    and beside it: the fifo is made by the row once the editor runs."""
    return {"XWPE_UI_TRACE": str(tmp_path / "ui.trace"),
            "XWPE_UI_HOLD": "file-open=%s" % (tmp_path.parent / (tmp_path.name + "-so.fifo"))}


HELD_ROW = dict(STATE_ROW, XWPE_TEST_ENV_FOR=_hold_env)


class Held:
    """The editor's own thread stopped where it opens a file."""

    def __init__(self, xwpe):
        self.x = xwpe
        self.folder = os.path.dirname(xwpe.srcfile)
        self.trace = os.path.join(self.folder, "ui.trace")
        self.fifo = os.path.join(os.path.dirname(self.folder),
                                 os.path.basename(self.folder) + "-so.fifo")
        with open(os.path.join(self.folder, OPENED_NAME), "w"):
            pass
        os.mkfifo(self.fifo)

    def ui(self):
        try:
            with open(self.trace) as fh:
                return fh.read()
        except OSError:
            return ""

    def begin(self):
        """Ask for the file; return once the editor stands at the hold."""
        self.x.key(*OPEN_KEYS, delay=0.8)
        self.x.type_now(OPENED_NAME)
        self.x.key_now("Return")
        wait_for(lambda: HOLD_LINE in self.ui(), "the editor to stop where it opens a file",
                 WAIT_S)

    def release(self):
        release_fifo_hold(self.fifo, WAIT_S)

    def reader_held(self):
        """The bytes the reader told the editor it held, the largest."""
        return max([int(n) for n in HELD_LINE.findall(self.ui())] or [0])


def _repeat_timer_ticks(held):
    """How often the editor's repeat timer expired unread, by the kernel."""
    found = TIMER_LINE.search(held.ui())
    assert found, "the editor did not trace its key-repeat timer"
    return procinfo.timer_expirations(held.x.proc.pid, int(found.group(1)))


def _move_the_pointer(xwpe, moves):
    places = [(100 + (i % 7) * 30, 100 + (i % 5) * 30) for i in range(moves)]
    for start in range(0, moves, MOVES_PER_CALL):
        xwpe.door.pointer_through(places[start:start + MOVES_PER_CALL], xwpe.wid)


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_pointer_moves_while_held_do_not_end_the_connection(xwpe):
    """The pointer moves over the window while the editor is held; the editor
    is alive after the release and takes a key; the reader held the moves."""
    h = Held(xwpe)
    h.begin()
    _move_the_pointer(xwpe, MOVES)
    assert xwpe.proc.poll() is None, "the editor ended while it was held"
    h.release()
    owner_api.seed_text(xwpe, "z")
    assert xwpe.proc.poll() is None
    held = h.reader_held()
    assert held >= MOVES * MOVE_BYTES_FLOOR, \
        "the reader held %d bytes, wanted at least %d: %s" % (held, MOVES * MOVE_BYTES_FLOOR, h.ui())


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_keys_typed_while_held_arrive_whole_and_in_order(xwpe):
    """200 letters typed while held give the same 200 letters in the window
    the file opened."""
    h = Held(xwpe)
    h.begin()
    text = "".join(chr(ord("a") + i % 26) for i in range(LETTERS))
    for start in range(0, LETTERS, 20):
        xwpe.type_now(text[start:start + 20])
    h.release()
    owner_api.wait_text(xwpe, text + owner_api.LAST_LINE_BREAK, "the letters typed while held",
                        timeout=TAKE_S)


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_compositor_end_while_held_counts_every_key(xserver, xwpe):
    """The compositor ends while the editor is held with keys typed: the
    editor exits 1 and the line counts every key, none lost uncounted."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    h = Held(xwpe)
    h.begin()
    for i in range(TYPED_KEYS // KEYS_PER_GROUP):
        xwpe.type_now("k%02dx" % i)
    xserver.compositor.end()
    h.release()
    code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1" % code
    line = _lost_line(xwpe)
    assert line is not None and line.startswith(LOST_LINE), xwpe.owned.log_text()
    found = NOT_APPLIED.search(line)
    assert found, "the line has no count of the keys not applied: %r" % line
    assert int(found.group(1)) == TYPED_KEYS, line


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_compositor_killed_while_held_counts_every_key(xserver, xwpe):
    """The compositor is killed, with no word to its clients, while the
    editor is held with keys typed: the line counts every key."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    h = Held(xwpe)
    h.begin()
    for i in range(TYPED_KEYS // KEYS_PER_GROUP):
        xwpe.type_now("k%02dx" % i)
    xserver.compositor.watch.signal(signal.SIGKILL)
    xserver.compositor.end()
    h.release()
    code = _wait_exit(xwpe)
    assert code == 1, "exit code %r, wanted 1" % code
    found = NOT_APPLIED.search(_lost_line(xwpe) or "")
    assert found, "no count of the keys not applied: %s" % xwpe.owned.log_text()
    assert int(found.group(1)) == TYPED_KEYS, xwpe.owned.log_text()


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_a_resize_among_moves_while_held_is_taken(xwpe):
    """The window is resized while held, then the pointer moves more often
    than the socket holds: after the release the frame has the new size."""
    h = Held(xwpe)
    h.begin()
    xwpe.door.resize(xwpe.wid, *HELD_SIZE)
    _move_the_pointer(xwpe, MOVES)
    assert xwpe.proc.poll() is None, "the editor ended while it was held"
    h.release()
    wait_for(lambda: xwpe.screenshot().size == HELD_SIZE,
             "the frame to take the size given while held", WAIT_S,
             state_fn=lambda: xwpe.screenshot().size)


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_a_key_pair_typed_while_held_is_one_key(xwpe):
    """A key pressed and released while held, delivered together after the
    release, gives one character and no repeat."""
    h = Held(xwpe)
    h.begin()
    xwpe.key_now("a")
    h.release()
    owner_api.wait_text(xwpe, "a" + owner_api.LAST_LINE_BREAK, "one key")


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_a_release_beside_the_timer_s_expiry_ends_the_repeat(xwpe):
    """The editor sleeps in its wait with a key held, and is stopped there;
    the key is let go and the repeat timer expires.  Continued, it wakes for
    the timer and reads the release before it gives a repeat: one key."""
    h = Held(xwpe)
    with contextlib.ExitStack() as pressed:
        pressed.enter_context(xwpe.door.held_key("a"))
        wait_for(lambda: KEY_TAKEN in h.ui(), "the editor to take the press", WAIT_S,
                 poll=TAKEN_POLL_S)
        with owner_api.held(xwpe) as hold:
            wait_for(lambda: procinfo.run_state(xwpe.proc.pid) == "T", "the editor to stop", WAIT_S)
            before = h.ui().count(REPEAT_LINE)
            pressed.close()
            wait_for(lambda: hold.queued_bytes() > 0, "the release to reach the socket", WAIT_S)
            wait_for(lambda: _repeat_timer_ticks(h) > 0, "the repeat timer to expire", WAIT_S)
    owner_api.wait_text(xwpe, "a" * (1 + before) + owner_api.LAST_LINE_BREAK,
                        "the press and the repeats given before the stop")
    xwpe.key_now("b")
    owner_api.wait_text(xwpe, "a" * (1 + before) + "b" + owner_api.LAST_LINE_BREAK,
                        "no repeat after the release")


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_an_idle_editor_uses_no_processor_time(xwpe):
    """Idle for IDLE_S the editor, reader included, uses next to nothing."""
    share = cpu_fraction(xwpe.proc.pid, IDLE_S)
    assert share < IDLE_CPU_SHARE, "an idle editor used %.0f%% of a processor" % (share * 100)


@pytest.mark.parametrize("xwpe", [HELD_ROW], indirect=True)
def test_a_parked_reader_does_not_spin_after_the_end(xserver, xwpe):
    """The compositor ends while the editor is held: the reader parks and
    uses no processor time while the hang-up stays on the socket."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    h = Held(xwpe)
    h.begin()
    xserver.compositor.end()
    share = cpu_fraction(xwpe.proc.pid, IDLE_S)
    h.release()
    _wait_exit(xwpe)
    assert share < IDLE_CPU_SHARE, "the held editor used %.0f%% of a processor after the end" % (share * 100)


@pytest.mark.skipif(not procinfo.has_procfs(), reason="the system shows no thread masks")
def test_the_reader_blocks_sigchld(xwpe):
    """The Wayland editor always has its reader thread, named, with SIGCHLD
    blocked (the editor's own thread must be the one that takes it)."""
    blocked = procinfo.thread_blocked_mask(xwpe.proc.pid, READER_NAME)
    assert blocked is not None, "no thread named %s in the editor" % READER_NAME
    assert blocked & SIGCHLD_BIT, hex(blocked)
