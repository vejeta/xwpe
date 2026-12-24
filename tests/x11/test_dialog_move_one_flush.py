"""One step of a moved dialog is one flush to the display (X11 and Wayland).

The windows under the old place are drawn again and the dialog is drawn at the new one; the flushes asked
for in between are held by the paint owner and one goes out when the step ends, so the desk without the
dialog is never sent.  The paint trace counts the flushes that went out and those that were held: "paint
flush" is a picture the display was given, so one of them in a step is one picture.

The Wayland twin runs the body of this module (tests/wayland/test_dialog_move_one_flush.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_dialog_move_one_flush.py
"""
import pytest

from conftest import wait_for

TRACE = "ui.trace"
SETTLE_S = 1.0
STEPS = 3


def _flushes(path):
    """(sent, held): the flushes the paint trace says went out, and those it says were held."""
    try:
        text = open(path).read()
    except OSError:
        return 0, 0
    lines = text.splitlines()
    return (sum(1 for l in lines if l.endswith("paint flush")), sum(1 for l in lines if l.endswith("paint flush held")))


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
