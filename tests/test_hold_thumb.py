"""A window's scrollbar thumb held down (terminal).

The terminal has no pixel track to drag a thumb over, so pressing it follows
nothing; what the rows guard is the rest of what a held thumb promises on every
display (the graphical rows are tests/x11/test_hold_thumb.py and its Wayland
twin): a request to end the editor is served with the thumb held, the editor
uses no CPU while it is held, and a key typed meanwhile is read once.  The
terminal's pointer reads no longer wait on their own (the one-shot reads are
no-wait reads), so a click that is let go at once still scrolls a page and
nothing in a hold pauses 50 ms per read.

The hold is a raw SGR press with motion reports and no release, the way a
terminal reports a button still down.
"""
import os
import signal

from hold_rows import CPU_BOUND, cpu_fraction as _cpu_fraction
from wpe_driver import WpeSession

LINES = 120
SEED = "".join("line %03d of the text\n" % i for i in range(LINES))
TYPED = "qzxkept"
THUMB = (80, 4)                   # 1-based (col, row): the vertical thumb at the top of the track
THUMB_MOVED_TO = (80, 10)
SETTLE_S = 0.8
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_WATCH_S = 2.0


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row); button 32 is
    motion with the left button down."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _hold_the_thumb(w):
    """Press on the thumb, move down the track and keep the button down."""
    w.key(_sgr(0, THUMB[0], THUMB[1]), delay=SETTLE_S)
    w.key(_sgr(32, THUMB_MOVED_TO[0], THUMB_MOVED_TO[1]), delay=SETTLE_S)


# @scenario SC-hold-thumb-02
def test_sigterm_with_a_thumb_held_ends_the_editor_and_saves_the_text(tmp_path):
    """Text typed and not saved, the thumb pressed and dragged, SIGTERM: the
    editor ends by the signal and the recovery file holds the text.
    Guard: green before the thumb moved onto the hold owner too."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(TYPED, delay=0.5)
        _hold_the_thumb(w)
        os.kill(w.proc.pid, signal.SIGTERM)
        w.ended_within(END_BOUND_S, "the editor to end by SIGTERM with a thumb held")
        assert w.proc.poll() == -signal.SIGTERM
    saved = [p for p in os.listdir(str(tmp_path)) if p.endswith(".ESV")]
    assert saved, "no recovery file in %r" % os.listdir(str(tmp_path))
    with open(os.path.join(str(tmp_path), saved[0]), errors="replace") as fh:
        assert TYPED in fh.read(), "the recovery file lacks the typed text"


# @scenario SC-hold-thumb-03
def test_a_thumb_held_with_the_pointer_still_uses_no_cpu(tmp_path):
    """Two seconds with the thumb pressed and the pointer still: the editor sleeps.
    Guard: green before the thumb moved onto the hold owner too."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_thumb(w)
        used = _cpu_fraction(w.proc.pid, CPU_WATCH_S)
        assert used < CPU_BOUND, \
            "the editor used %.0f%% of a core with a thumb held" % (used * 100)


# @scenario SC-hold-thumb-05
def test_a_key_typed_with_a_thumb_held_is_read_once(tmp_path):
    """A word typed with the thumb held reaches the text once, whole.
    Guard: green before the thumb moved onto the hold owner too."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_thumb(w)
        w.key(TYPED, delay=SETTLE_S)
        used = _cpu_fraction(w.proc.pid, 1.0)
        assert used < CPU_BOUND, "the editor used %.0f%% of a core after the key" % (used * 100)
        w.key(_sgr(0, THUMB_MOVED_TO[0], THUMB_MOVED_TO[1], press=False), delay=SETTLE_S)
        w.save()
        assert w.disk().count(TYPED.encode()) == 1, \
            "the key typed with the thumb held was not read exactly once"
