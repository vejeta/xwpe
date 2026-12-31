"""Native-Wayland clipboard with an application that is slow to read.

A Copy makes xwpe the owner of the selection.  When another application
pastes, the compositor gives xwpe the write end of a pipe, and xwpe writes
its copied text into it.  An application that reads that pipe slowly, or
stops for a while, must not freeze the editor: the loop writes what the
pipe takes and keeps serving keys.

The reader here is wl-paste whose own output goes to a pipe nobody reads, so
after its first buffers it stops reading xwpe's pipe too.  The copied text is
bigger than every pipe in the chain, so a blocking write in the editor
stalls for as long as the reader does.

What these rows cannot reach headlessly: an owner that trickles its bytes on
the paste side (the editor reading from another client's pipe).  A Wayland
client that owns the selection needs an input serial from a real seat, and
wl-copy writes at once, so a paste that is still waiting while a build keeps
printing stays a manual line of WAYLAND-TESTING.txt.  An owner that says
nothing at all is automated in test_clipboard.py, as a stopped
`wl-copy --foreground`; the paste rows there guard that the loop-driven read
still pastes.
"""
import subprocess

import pytest
import procinfo
from host_tools import needs

from gui_owner import OwnerTimeout, holds_within, wait_for

pytestmark = needs("wl-paste")

LINE = "int row_%05d = 1; /* padding padding padding padding padding */\n"
BIG_LINES = 12000
BIG_SOURCE = "".join(LINE % i for i in range(BIG_LINES))
STALL_SETTLE_S = 1.5   # the reader has taken its first buffers and stopped
OWNER_WAIT_S = 10.0


def _never():
    return False


def _hold(seconds, what):
    """Let `seconds` go by, through the owner's duration API."""
    try:
        wait_for(_never, what, seconds)
    except OwnerTimeout:
        pass                 # the time went by: that is the point


def _selection_is_offered(env):
    """True once some client owns the selection (xwpe after its Copy)."""
    done = subprocess.run(["wl-paste", "--list-types"], env=env,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                          timeout=5)
    return done.returncode == 0 and bool(done.stdout.strip())


def _mark_whole_and_copy(xwpe):
    xwpe.key("ctrl+k")
    xwpe.key("x")            # Mark Whole
    xwpe.key("ctrl+c")       # Copy: xwpe owns the selection
    wait_for(lambda: _selection_is_offered(xwpe.env),
             "xwpe to own the selection", OWNER_WAIT_S)


def _start_stalled_reader(env):
    """wl-paste whose output nobody reads: it stops reading the editor's pipe
    once its own output pipe is full."""
    return subprocess.Popen(["wl-paste", "-n"], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)


# @scenario SC-display-02
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BIG_SOURCE}],
                         indirect=True)
def test_copy_served_to_a_stalled_reader_keeps_the_editor_answering(xwpe):
    """While an application stalls on the copied text, a typed key still
    reaches the buffer and is saved.  Red when the editor writes the text
    into the pipe itself and waits for the reader."""
    _mark_whole_and_copy(xwpe)
    reader = _start_stalled_reader(xwpe.env)
    try:
        _hold(STALL_SETTLE_S, "the reader to stop reading")
        xwpe.key("ctrl+Home")
        xwpe.key("z")
        xwpe.save(settle=6.0)
        assert xwpe.proc.poll() is None, "xwpe died while a reader stalled"
        assert xwpe.saved_text().startswith("zint row_00000"), \
            "the key typed during the stall did not reach the buffer: " \
            "the editor was waiting for the reader"
    finally:
        reader.kill()
        reader.wait()


# @scenario SC-display-02
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BIG_SOURCE}],
                         indirect=True)
def test_copy_served_to_a_late_reader_arrives_whole(xwpe):
    """A reader that starts reading late gets every byte, in order: what the
    pipe did not take at first is written by the loop as the reader
    drains."""
    _mark_whole_and_copy(xwpe)
    reader = _start_stalled_reader(xwpe.env)
    try:
        _hold(STALL_SETTLE_S, "the reader to stop reading")
        out, _ = reader.communicate(timeout=30)
    finally:
        if reader.poll() is None:
            reader.kill()
            reader.wait()
    got = out.decode("utf-8", "replace")
    assert got == BIG_SOURCE.rstrip("\n") or got == BIG_SOURCE, \
        "the late reader got %d bytes of %d" % (len(got), len(BIG_SOURCE))


ABANDON_HOLD_S = 20.0   # past the 15 s the loop waits for a reader to take a byte


def _pipe_fds(pid):
    """The pipes the process holds open, as what they are named ("pipe:[N]"),
    read by the owner of /proc reads."""
    targets = procinfo.descriptor_targets(pid) or []
    return sorted(t for t in targets if t.startswith("pipe:"))


def _reader_state(xwpe, reader):
    """What became of the reader, for a row that found no pipe: whether it runs, else its exit status and the bytes
    it was given (none: the compositor or the editor closed its pipe unwritten), and the editor's keyboard turns."""
    turns = "the editor lost and got the keyboard %s times" % (xwpe._keyboard_turns(),)
    if reader.poll() is None:
        return "the reader still runs, %s" % turns
    return "the reader ended with status %d after %d bytes, %s" % (reader.returncode, len(reader.stdout.read()), turns)


# @scenario SC-display-02
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BIG_SOURCE}],
                         indirect=True)
def test_a_reader_that_never_reads_does_not_hold_the_editor_pipe_for_ever(xwpe):
    """The pipe the editor writes the copied text into is given up after the
    reader has taken nothing for a long while, so a pasting application that
    stopped does not keep a writer slot and a descriptor for the whole
    session.  Red while the pipe is still open twenty seconds after the
    reader stopped."""
    _mark_whole_and_copy(xwpe)
    before = _pipe_fds(xwpe.proc.pid)
    reader = _start_stalled_reader(xwpe.env)
    try:
        # The reader opens a window, waits for the focus and only then asks: on a slow machine that takes seconds.
        assert holds_within(lambda: len(_pipe_fds(xwpe.proc.pid)) > len(before),
                            "the editor to hold a pipe for the reader", OWNER_WAIT_S), \
            "the editor holds no pipe for the reader (%s): the row proves nothing" % _reader_state(xwpe, reader)
        _hold(ABANDON_HOLD_S, "the editor to give the pipe up")
        after = _pipe_fds(xwpe.proc.pid)
        assert xwpe.proc.poll() is None, "xwpe died while a reader stalled"
        assert len(after) <= len(before), \
            "the pipe of a reader that never reads is still held: %r then %r" % (before, after)
    finally:
        reader.kill()
        reader.wait()
