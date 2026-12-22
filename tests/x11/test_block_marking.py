"""X11 GUI tests: WordStar vs modern block-marking modes (xwpe).

Begin Mark (^K B) behaves differently per the Options > Editor "WordStar
block" checkbox (ED_BLOCK_WORDSTAR):

- clear (modern, default): ^K B starts a FRESH selection -- it resets BOTH
  the begin and end markers to the cursor, so re-marking never leaves the
  previous block highlighted.
- set   (WordStar): ^K B moves only the begin marker and leaves the end where
  it was -- the two markers are independent (classic Borland behaviour).

Regression guarded: the keyboard ^K B set mark_begin inline in e_ctrl_k,
bypassing e_blck_begin, so the mode flag had NO effect from the keyboard and
both modes behaved identically.  It now routes through e_blck_begin.

Method: mark a block, then Begin-Mark again ABOVE it, and compare the screen
to the unmarked baseline.  Modern clears the block (screen ~= baseline);
WordStar keeps the end, so a block from the new begin to the old end stays
highlighted (screen clearly differs).

A screen shot of a display whose editor has ended looks exactly like the
unmarked baseline, so the modern row would pass with no editor there at all;
and a screen that differs from the baseline by a lot is what an editor that
left halfway looks like, so the WordStar row would pass with one that quit at
the key it is about.  Both rows therefore first read the editor's own key
trace: a pixel count says something only once the editor answered the keys.
"""
import os

import pytest

pytest.importorskip("PIL")  # python3-pil; skip cleanly if absent
from PIL import ImageChops


def changed_pixels(img_a, img_b, thresh=40):
    diff = ImageChops.difference(img_a, img_b).convert("L")
    return diff.point(lambda p: 255 if p > thresh else 0).histogram()[255]


# The editor's own trace of its key table, which it writes only while
# XWPE_UI_TRACE names a file (we_main.c, e_binding_trace): one line per key it
# dispatched, in the folder it was started in.
TRACE = "ui.trace"
TRACED = {"XWPE_UI_TRACE": TRACE}
BEGIN_MARK = "Begin mark"   # the action ^K B gives the dispatcher
BEGIN_MARKS = 2             # the row presses ^K B twice: mark, then re-mark


def trace_text(xwpe):
    """What the editor has traced of its own keys so far ("" when nothing)."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def require_editor_answered(xwpe, action, count):
    """Fail the row unless the editor is running and took `count` of `action`.

    A row that compares two screen shots of a display whose editor has ended
    compares the bare desktop with itself, so "no pixel differs" is true of an
    editor that is not there.  The user gets a red row that says the editor
    went, instead of a green one that says his block marking is correct."""
    assert xwpe.proc.poll() is None, \
        "xwpe ended before its block marking was compared"
    traced = trace_text(xwpe)
    answered = traced.count("action=" + action)
    assert answered >= count, (
        "xwpe answered %d of the %d %r keys, so the screens compared are not "
        "an editor's:\n%s" % (answered, count, action, traced))


def mark_then_rebegin_above(xwpe):
    """Mark a block on lines 2..4, then Begin-Mark again on line 1.
    Returns (baseline_unmarked, after_rebegin)."""
    baseline = xwpe.screenshot()
    xwpe.key("Down")                       # cursor -> line 2
    xwpe.key("ctrl+k"); xwpe.key("b")      # Begin mark
    xwpe.key("Down"); xwpe.key("Down")     # cursor -> line 4
    xwpe.key("ctrl+k"); xwpe.key("k")      # End mark  (lines 2..3 highlighted)
    xwpe.key("Up"); xwpe.key("Up"); xwpe.key("Up")   # cursor -> line 1 (above end)
    xwpe.key("ctrl+k"); xwpe.key("b")      # re-Begin mark
    return baseline, xwpe.screenshot()


def set_wordstar_mode(xwpe):
    """Options > Editor: tick 'WordStar block' (Alt-K) and confirm (Alt-O OK)."""
    xwpe.key("alt+o", delay=0.7)
    xwpe.key("e", delay=1.0)
    xwpe.key("alt+k", delay=0.5)           # checkbox starts clear -> tick it
    xwpe.key("alt+o", delay=1.0)           # OK button hotkey


@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_modern_rebegin_clears_block(xwpe):
    """Modern (default): re-Begin resets begin AND end -> no stale block."""
    baseline, after = mark_then_rebegin_above(xwpe)
    require_editor_answered(xwpe, BEGIN_MARK, BEGIN_MARKS)
    changed = changed_pixels(baseline, after)
    assert changed < 600, (
        "modern ^K B should clear the previous block, but %d px still differ "
        "from the unmarked screen (stale highlight)" % changed)


@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_wordstar_rebegin_keeps_end(xwpe):
    """WordStar: re-Begin keeps the end marker -> a block stays highlighted,
    visibly different from the modern result."""
    set_wordstar_mode(xwpe)
    baseline, after = mark_then_rebegin_above(xwpe)
    require_editor_answered(xwpe, BEGIN_MARK, BEGIN_MARKS)
    changed = changed_pixels(baseline, after)
    assert changed > 1500, (
        "WordStar ^K B should keep the end marker and leave a block "
        "highlighted, but only %d px differ from the unmarked screen" % changed)


# --- shortcut path (#159): the WordStar ^K block-operation chords ---------
# Twin of tests/test_block.py's ^K chord tests in the X11 (we_xterm.c) input
# path.  Mark Whole (^K X) then operate, and assert on the SAVED file (ground
# truth) -- the chord decode is separate from the Alt-B menu route.

def test_chord_mark_whole_delete_empties_buffer(xwpe):
    """^K X (Mark Whole) then ^K Y (Delete) empties the buffer."""
    xwpe.key("ctrl+k"); xwpe.key("x")      # Mark Whole
    xwpe.key("ctrl+k"); xwpe.key("y")      # Delete
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died during ^K Y Delete"
    assert xwpe.saved_text().strip() == "", \
        "^K X + ^K Y should empty the buffer, got %r" % xwpe.saved_text()


def test_chord_indent_adds_leading_space(xwpe):
    """^K X (Mark Whole) then ^K I indents every block line."""
    xwpe.key("ctrl+k"); xwpe.key("x")      # Mark Whole
    xwpe.key("ctrl+k"); xwpe.key("i")      # Move to RIght (indent)
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died during ^K I indent"
    lines = [ln for ln in xwpe.saved_text().splitlines() if ln.strip()]
    assert lines and all(ln.startswith(" ") for ln in lines), \
        "^K I should indent every block line, got %r" % xwpe.saved_text()
