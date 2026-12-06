"""What the rows of a held mouse button share: reading the editor's own CPU
time, so a row can say "it slept" in numbers.

Used by tests/test_hold_end.py (terminal), tests/x11/test_hold_end.py (and its
Wayland twin) and tests/x11/test_hold_end_display.py.
"""
import os
import time

CPU_BOUND = 0.05                  # of one core: a hold with nothing to do
CPU_WINDOW_S = 3.0                # how long a row watches it


def ticks(pid):
    """The CPU time (user + system) the process has used, in clock ticks."""
    with open("/proc/%d/stat" % pid) as fh:
        fields = fh.read().rsplit(")", 1)[1].split()
    return int(fields[11]) + int(fields[12])


def cpu_fraction(pid, seconds):
    """The fraction of one core the process uses over @seconds."""
    first = ticks(pid)
    start = time.monotonic()
    time.sleep(seconds)
    used = (ticks(pid) - first) / os.sysconf("SC_CLK_TCK")
    return used / (time.monotonic() - start)
