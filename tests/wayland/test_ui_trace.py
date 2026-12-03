"""The native-Wayland editor says in its trace what the compositor told it.

A test that waits for the compositor to hand over a size or a keymap, or for
a debugger stop to be on the screen, needs an event to wait on and not a
fixed sleep.  With $XWPE_UI_TRACE set the editor writes "wl configure WxH"
when the compositor suggests a size, "wl keymap N" when it sends the Nth
keymap of the run, and "stop shown line N" when a stop of the program is
drawn.  Nothing is written when the variable is unset.

The frame dump (XWPE_WL_DUMP) is written under a temporary name and renamed,
so a reader never sees half a picture; the last row reads it again and again
while the editor repaints and fails on any short file.
"""
import os
import re
import threading

import pytest

from conftest import wait_for

TRACE = "wpe.trace"          # relative: the editor runs in the row's directory
TRACE_TIMEOUT_S = 20
STOP_TIMEOUT_S = 60
PPM_HEADER = re.compile(rb"P6\n(\d+) (\d+)\n255\n")
BYTES_PER_PIXEL = 3
TYPED = "x" * 30
TYPING_DELAY_S = 0.05

STOP_PROG = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    "  int a = 1;\n"
    "  int b = 2;\n"
    "  int c = a + b;\n"
    "  printf(\"%d\\n\", c);\n"
    "  return 0;\n"
    "}\n"
)
STOP_AT = 6                  # the line the breakpoint is on


def _trace(xwpe):
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), TRACE)) as fh:
            return fh.read()
    except OSError:
        return ""


def _traced(xwpe, pattern):
    """The match of `pattern` (per line) in the trace so far, or None."""
    return re.search(pattern, _trace(xwpe), re.M)


# @scenario SC-display-04
@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": TRACE}], indirect=True)
def test_a_start_writes_the_configure_and_the_keymap_lines(xwpe):
    """The compositor's first size suggestion and its keymap are traced."""
    wait_for(lambda: _traced(xwpe, r"^wl keymap 1$"), "the keymap line",
             TRACE_TIMEOUT_S, state_fn=lambda: _trace(xwpe))
    wait_for(lambda: _traced(xwpe, r"^wl configure \d+x\d+$"),
             "the configure line", TRACE_TIMEOUT_S,
             state_fn=lambda: _trace(xwpe))


# @scenario SC-display-04
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": STOP_PROG,
                                   "XWPE_UI_TRACE": TRACE}], indirect=True)
def test_a_debugger_stop_writes_the_line_it_shows(xwpe):
    """Breakpoint on line 6, Ctrl-G R: the stop is drawn and traced."""
    for _ in range(STOP_AT - 1):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b")
    xwpe.key("ctrl+g", "r")
    want = "stop shown line %d" % STOP_AT
    wait_for(lambda: want in _trace(xwpe), "the stop line", STOP_TIMEOUT_S,
             state_fn=lambda: _trace(xwpe))


def _is_short(path):
    """1 when the dump at `path` is shorter or longer than its own header
    says, 0 when whole, None when there is no picture to judge."""
    try:
        with open(path, "rb") as fh:
            data = fh.read()
    except OSError:
        return None
    head = PPM_HEADER.match(data)
    if not head:
        return None
    width, height = int(head.group(1)), int(head.group(2))
    return int(len(data) != head.end() + width * height * BYTES_PER_PIXEL)


def _read_until(path, done, counts):
    """Read the dump again and again until `done` is set, counting the reads
    and the short ones in `counts`.  The reader only reads; the row's main
    thread starts every process (the owner's rule)."""
    while not done.is_set():
        verdict = _is_short(path)
        if verdict is None:
            continue
        counts["reads"] += 1
        counts["short"] += verdict


# @scenario SC-display-04
def test_the_frame_dump_is_never_seen_half_written(xwpe):
    """While the editor repaints (typing), every read of the dump is whole."""
    counts = {"reads": 0, "short": 0}
    typing_done = threading.Event()
    reader = threading.Thread(
        target=lambda: _read_until(xwpe.dump, typing_done, counts))
    reader.start()
    try:
        xwpe.type(TYPED, delay=TYPING_DELAY_S)
    finally:
        typing_done.set()
        reader.join()
    reads, short = counts["reads"], counts["short"]
    assert reads > 0, "the dump was never readable"
    assert short == 0, "%d of %d reads of the dump were short" % (short, reads)
