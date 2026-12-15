"""What the rows of a held mouse button share: reading the editor's own CPU
time, so a row can say "it slept" in numbers.

Used by tests/test_hold_end.py (terminal), tests/x11/test_hold_end.py (and its
Wayland twin) and tests/x11/test_hold_end_display.py.
"""
import fcntl
import os
import re
import struct
import termios
import time

import pytest

from procinfo import cpu_ticks

F_GETPIPE_SZ = getattr(fcntl, "F_GETPIPE_SZ", 1032)   # Linux's F_SETPIPE_SZ + 1

CPU_BOUND = 0.05                  # of one core: a hold with nothing to do
CPU_WINDOW_S = 3.0                # how long a row watches it
PIPE_WRITE_WCHAN = "pipe_write"   # in the kernel symbol where a process asleep in a write to a full pipe waits


REPEAT_LINE = re.compile(
    r"hold repeat press-read=(-?\d+) release-read=(-?\d+) steps=(\d+)")


def last_repeat_hold(trace_text):
    """(press_read_ms, release_read_ms, steps) of the last repeating hold the
    editor's trace names, on the editor's own clock; None when it names none."""
    found = REPEAT_LINE.findall(trace_text)
    if not found:
        return None
    return tuple(int(part) for part in found[-1])


def check_click_steps(trace_text, delay_ms, moved):
    """A click held a moment, judged by the editor's clock and not the row's.

    The repeat delay counts from the press as the editor read it, so on a
    loaded host a release that reaches the editor late is a long hold for
    the editor.  The row asserts: the cursor moved as many steps as the
    editor says it took, and when the editor read the release inside the
    delay it took exactly one.  @moved is the lines (or columns) the cursor
    went.  Two steps inside the delay by the editor's own clock is the
    product's failure and is reported as one.

    A release the editor read at or after the delay was not a short click on
    its clock (a loaded host, or a row that held too long): nothing is
    checked about the delay then, and that is said by a skip that names the
    times, never by a pass."""
    hold = last_repeat_hold(trace_text)
    assert hold is not None, "the editor traced no repeating hold:\n" + trace_text
    press, release, steps = hold
    assert release >= 0, "the editor did not read the release"
    assert moved == steps, \
        "the cursor moved %d, the editor took %d steps" % (moved, steps)
    if release - press >= delay_ms:
        pytest.skip("the editor read the release %d ms after the press, not "
                    "inside the %d ms repeat delay: no short click to judge "
                    "(press-read %d, release-read %d)"
                    % (release - press, delay_ms, press, release))
    assert steps == 1, \
        "the editor stepped %d times inside the repeat delay (read the " \
        "press at %d ms and the release at %d ms)" % (steps, press, release)


def check_repeat_pace(trace_text, delay_ms, pace_ms, moved, low, high, slack):
    """A hold's repeats judged by the editor's clock and not the row's.

    The pace is the steps the editor took over the time it says the button
    was down: the click's own step, then one per @pace_ms after @delay_ms.
    The row's own stopwatch around its pointer moves is not that time (sixty
    moves can end before the delay, and a loaded host stretches them), so
    the count the row expects comes from the editor's press and release
    readings, as the click rows' does.  @moved is the lines the cursor went;
    the editor must say it took as many steps.  @low, @high and @slack are
    the fraction of the pace accepted below, above, and the few steps over
    allowed for a timer a turn early.  The rows hold the button longer than
    the repeat delay on purpose, and load only lengthens the editor's reading
    of the hold, so a reading inside the delay is an editor defect and fails,
    naming the times."""
    hold = last_repeat_hold(trace_text)
    assert hold is not None, "the editor traced no repeating hold:\n" + trace_text
    press, release, steps = hold
    assert release >= 0, "the editor did not read the release"
    assert moved == steps, \
        "the cursor moved %d, the editor took %d steps" % (moved, steps)
    held_ms = release - press
    assert held_ms > delay_ms, \
        "the editor read the release %d ms after the press, inside the %d ms " \
        "repeat delay, though the row held the button longer (press-read %d, " \
        "release-read %d)" % (held_ms, delay_ms, press, release)
    repeats = steps - 1                 # the click's own step is the first
    expected = (held_ms - delay_ms) / pace_ms
    assert expected * low <= repeats <= expected * high + slack, \
        "%d repeats in %.1f s of the editor's clock, the pace is %.0f" % (
            repeats, held_ms / 1000.0, expected)


def blocked_writing_to_a_pipe(pid):
    """Is the process asleep inside a write to a full pipe right now?

    A row that runs its editor with XWPE_TEST_STATE_DUMP gives it a pipe for
    its state dump, and the owner's reader thread takes every byte of it the
    moment it is written, so the editor cannot sleep in that write.  A true
    answer for the dump pipe then means the reader is broken, and a true
    answer for another full pipe (a program's) is a spin that holds still: an
    editor that writes a dump or other output on every turn and sleeps in a
    write to a full pipe uses no CPU and looks idle.  An idle editor sleeps in
    a poll, never in a pipe write, so this tells the two apart where the CPU
    time cannot.

    The kernel's wait channel says it where the host shows one.  A host whose
    /proc/<pid>/wchan reads "0" (the symbol is hidden) or is missing says
    nothing, and the answer then comes from the pipe itself: a pipe the
    editor and this process share that holds as many bytes as the pipe can
    (FIONREAD equal to F_GETPIPE_SZ, read through this process's own end of
    it) is full, so the editor is stuck writing to it.  A row whose editor has
    no pipe shared with this process (no state dump) has nothing to find, and
    the answer is False: that is the one case where this reports nothing."""
    try:
        with open("/proc/%d/wchan" % pid) as fh:
            channel = fh.read().strip()
    except OSError:
        channel = ""
    if channel not in ("", "0"):
        return PIPE_WRITE_WCHAN in channel
    return a_shared_pipe_is_full(pid)


def _pipe_links(directory):
    """{fd: 'pipe:[inode]'} of the pipes the process behind @directory holds."""
    found = {}
    try:
        names = os.listdir(directory)
    except OSError:
        return found
    for name in names:
        try:
            target = os.readlink(os.path.join(directory, name))
        except OSError:
            continue
        if target.startswith("pipe:["):
            found[name] = target
    return found


def a_shared_pipe_is_full(pid):
    """Does a pipe that the process @pid and this process both hold sit full?

    Opens this process's own side of each shared pipe without blocking, and
    compares the bytes waiting in it (FIONREAD) with its capacity
    (F_GETPIPE_SZ)."""
    mine = _pipe_links("/proc/self/fd")
    theirs = set(_pipe_links("/proc/%d/fd" % pid).values())
    for name, target in mine.items():
        if target not in theirs:
            continue
        try:
            fd = os.open("/proc/self/fd/" + name, os.O_RDONLY | os.O_NONBLOCK)
        except OSError:
            continue
        try:
            waiting = struct.unpack("i", fcntl.ioctl(fd, termios.FIONREAD, b"\0\0\0\0"))[0]
            if waiting and waiting == fcntl.fcntl(fd, F_GETPIPE_SZ):
                return True
        except OSError:
            pass
        finally:
            os.close(fd)
    return False


def cpu_fraction(pid, seconds):
    """The fraction of one core the process uses over @seconds.

    Fails when the editor ends the window asleep in a pipe write (see
    blocked_writing_to_a_pipe): a low CPU figure then hides a spin that a
    full dump pipe holds still.

    The CPU time comes from procinfo, which reads /proc where there is one
    and ps elsewhere; a reading that cannot be taken means the editor is
    gone, which fails the row instead of passing as an idle editor."""
    first = cpu_ticks(pid)
    assert first is not None, "the editor ended before its CPU time was read"
    start = time.monotonic()
    time.sleep(seconds)
    last = cpu_ticks(pid)
    assert last is not None, "the editor ended while its CPU time was measured"
    used = (last - first) / os.sysconf("SC_CLK_TCK")
    fraction = used / (time.monotonic() - start)
    assert not blocked_writing_to_a_pipe(pid), \
        "the editor sleeps in a write to a full pipe: a spin that reads as %.0f%% of a core" \
        % (fraction * 100)
    return fraction
