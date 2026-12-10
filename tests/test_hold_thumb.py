"""A window's scrollbar thumb held down (terminal).

The terminal drags the thumb over a track of cells, one cell of the pointer
for one cell of the track (the graphical rows are tests/x11/test_hold_thumb.py
and its Wayland twin, over a track of pixels).  The rows also guard the rest of
what a held thumb promises on every display: a request to end the editor is
served with the thumb held, the editor uses no CPU while it is held, and a key
typed meanwhile is read once.  The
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
CURSOR_DOWN = "\x1b[B"
CURSOR_LINE = 15                  # lines below the top the cursor is moved to
MAX_LINES_PER_CELL = 8            # a cell of the 16 cell track is about 7 lines
LAST_SEED_LINES = 150
LAST_TRACK_ROW = 19               # 1-based: the last cell of the track, above the down arrow
THUMB_MARK = "▮"             # the thumb's cell
MIN_SCROLLED_LINES = 20          # six rows down a 17 row track scroll about 40 lines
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


def _first_line_shown(w):
    """The number of the first text line on the screen, from the seed's
    "line NNN of the text" rows."""
    for line in w.display():
        at = line.find("line ")
        if at >= 0 and line[at + 5:at + 8].isdigit():
            return int(line[at + 5:at + 8])
    raise AssertionError("no seed line on the screen:\n" + "\n".join(w.display()))


# @scenario SC-hold-thumb-01
def test_a_thumb_dragged_with_the_button_held_scrolls_the_view(tmp_path):
    """The vertical thumb pressed and dragged down the track: the view
    scrolls before the button comes up."""
    with WpeSession(str(tmp_path), SEED) as w:
        assert _first_line_shown(w) == 0
        _hold_the_thumb(w)
        shown = _first_line_shown(w)
        assert shown >= MIN_SCROLLED_LINES, \
            "the view did not follow the thumb (first line %d)" % shown


# @scenario SC-hold-thumb-08
def test_a_thumb_pressed_and_let_go_without_moving_leaves_the_view(tmp_path):
    """The thumb pressed and let go in the same place: the press itself
    scrolls nothing."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(_sgr(0, THUMB[0], THUMB[1]), delay=SETTLE_S)
        w.key(_sgr(0, THUMB[0], THUMB[1], press=False), delay=SETTLE_S)
        assert _first_line_shown(w) == 0


# @scenario SC-hold-thumb-09
def test_a_thumb_taken_with_the_cursor_far_from_the_view_moves_by_the_pointers_travel(tmp_path):
    """The cursor moved to line 15 first (the view stays at the top, so the
    thumb stays at the top): the thumb pressed and the pointer moved one cell.
    The view moves by one cell of the track, a few lines; a drag that took
    its place from the cursor line instead of the view would jump to about
    line 21."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(CURSOR_DOWN * CURSOR_LINE, delay=SETTLE_S)
        assert _first_line_shown(w) == 0
        w.key(_sgr(0, THUMB[0], THUMB[1]), delay=SETTLE_S)
        w.key(_sgr(32, THUMB[0], THUMB[1] + 1), delay=SETTLE_S)
        shown = _first_line_shown(w)
        assert 0 < shown <= MAX_LINES_PER_CELL, \
            "one cell of travel put the first line at %d" % shown


# @scenario SC-hold-thumb-10
def test_a_thumb_dragged_to_the_last_cell_of_the_track_shows_the_last_line(tmp_path):
    """The thumb pressed at the top and the pointer moved to the last cell of
    the track: the view is on the last page, the last line of the file shown,
    and the thumb is drawn in that cell."""
    seed = "".join("line %03d of the text\n" % i for i in range(LAST_SEED_LINES))
    with WpeSession(str(tmp_path), seed) as w:
        w.key(_sgr(0, THUMB[0], THUMB[1]), delay=SETTLE_S)
        w.key(_sgr(32, THUMB[0], LAST_TRACK_ROW), delay=SETTLE_S)
        shown = "\n".join(w.display())
        last = "line %03d of the text" % (LAST_SEED_LINES - 1)
        assert last in shown, "the last line is not on the screen:\n" + shown
        assert w.display()[LAST_TRACK_ROW - 1].endswith(THUMB_MARK), \
            "the thumb is not in the last cell of the track:\n" + shown


FIRST_STEP_ROW = THUMB[1] + 1     # the first row the pointer is moved to
THUMB_COLUMN = THUMB[0] - 1       # 0-based column of the scrollbar


def _thumb_row(w):
    """The 1-based screen row of the thumb's cell in the vertical bar."""
    rows = [i + 1 for i, line in enumerate(w.display())
            if len(line) >= THUMB[0] and line[THUMB_COLUMN] == THUMB_MARK]
    assert len(rows) == 1, "no single thumb cell: %r" % rows
    return rows[0]


# @scenario SC-hold-thumb-11
def test_the_thumb_is_drawn_on_the_pointers_row_at_every_step_both_ways(tmp_path):
    """The thumb pressed and the pointer moved one row at a time down the
    track and back: after every step the thumb is on the pointer's row, and
    the view moves at every step (no step that is lost on a reversal)."""
    path = list(range(FIRST_STEP_ROW, LAST_TRACK_ROW + 1))
    path += list(range(LAST_TRACK_ROW - 1, THUMB[1] , -1))
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(_sgr(0, THUMB[0], THUMB[1]), delay=SETTLE_S)
        before = _first_line_shown(w)
        for row in path:
            w.key(_sgr(32, THUMB[0], row), delay=SETTLE_S)
            assert _thumb_row(w) == row, \
                "pointer on row %d, thumb on row %d" % (row, _thumb_row(w))
            now = _first_line_shown(w)
            assert now != before, "the view did not move at row %d" % row
            before = now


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
