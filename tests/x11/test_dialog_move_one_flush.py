"""One step of a moved dialog is one flush to the display (X11), one frame (Wayland).

The windows under the old place are drawn again and the dialog is drawn at the new one; the flushes asked
for in between are held by the paint owner and one goes out when the step ends, so the desk without the
dialog is never sent.  The paint trace counts the flushes that went out and those that were held.

Wayland: the editor mirrors every painted frame to a PPM (XWPE_WL_DUMP); the frames that differ during a
step are counted.  X11: the UI trace says "paint flush" for each flush sent.

The Wayland twin runs the body of this module (tests/wayland/test_dialog_move_one_flush.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_dialog_move_one_flush.py
"""
import hashlib
import threading
import time

import pytest

from conftest import wait_for

TRACE = "ui.trace"
SETTLE_S = 1.0
STEPS = 3
POLL_S = 0.003


def _flushes(path):
    """(sent, held): the flushes the paint trace says went out, and those it says were held."""
    try:
        text = open(path).read()
    except OSError:
        return 0, 0
    lines = text.splitlines()
    return (sum(1 for l in lines if l.endswith("paint flush")), sum(1 for l in lines if l.endswith("paint flush held")))


def _frame_digest(xwpe):
    return hashlib.md5(xwpe.screenshot().tobytes()).hexdigest()


def _frames_during(xwpe, key):
    """The number of distinct frames the display shows while @key is pressed (Wayland: the dump of frames)."""
    seen = [_frame_digest(xwpe)]
    stop = []

    def watch():
        while not stop:
            d = _frame_digest(xwpe)
            if d != seen[-1]:
                seen.append(d)
            time.sleep(POLL_S)

    thread = threading.Thread(target=watch)
    thread.start()
    xwpe.key(key, delay=SETTLE_S)
    stop.append(1)
    thread.join()
    return len(seen) - 1


def test_a_step_of_a_moved_dialog_is_one_frame_on_wayland(xwpe):
    if not hasattr(xwpe, "dump"):
        pytest.skip("the frames are counted from the dump of frames only Wayland's editor writes")
    wait_for(lambda: xwpe.proc.poll() is None, "the editor to be alive", 3.0)
    xwpe.menu("s", "f")
    xwpe.key("Tab", delay=SETTLE_S)
    xwpe.key("alt+F2", delay=SETTLE_S)
    for step in range(STEPS):
        frames = _frames_during(xwpe, "Down")
        assert frames == 1, "step %d showed %d frames: the desk without the dialog is one of them" % (step, frames)
    xwpe.key("Return", delay=SETTLE_S)


@pytest.mark.parametrize("xwpe", [{"XWPE_UI_TRACE": TRACE}], indirect=True)
def test_a_step_of_a_moved_dialog_sends_one_flush(xwpe, tmp_path):
    trace = str(tmp_path / TRACE)
    wait_for(lambda: xwpe.proc.poll() is None, "the editor to be alive", 3.0)
    xwpe.menu("s", "f")
    xwpe.key("Tab", delay=SETTLE_S)
    xwpe.key("alt+F2", delay=SETTLE_S)
    for step in range(STEPS):
        sent_before, held_before = _flushes(trace)
        xwpe.key("Down", delay=SETTLE_S)
        sent, held = _flushes(trace)
        assert sent - sent_before == 1, \
            "step %d: %d flushes were sent, %d held (one is sent)" % (step, sent - sent_before, held - held_before)
        assert held - held_before >= 1, "step %d: no flush was held: the parts of the step were each sent" % step
    xwpe.key("Return", delay=SETTLE_S)
