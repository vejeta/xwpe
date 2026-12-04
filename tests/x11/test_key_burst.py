"""Keys typed faster than the editor reads them are all kept, on X11.

The terminal keeps what a user types in the line's own buffer and Xlib keeps
every key event in a queue that grows, so a burst typed while the editor is
busy (a build, a slow paint, a pasted text) is all there when the editor
comes back to read.  The native-Wayland editor used to keep 63 keys and drop
the rest without a word.  The Wayland twin (tests/wayland/test_key_burst.py)
runs this body, so this X11 row is the parity control: green before and after.

The editor is stopped through the owner's watch on its exact pid, 200 keys
are typed as 40 numbered lines (one `key Return` per line: `xdotool type`
gives the editor no Return for a newline), the editor is continued, and the
saved text is asserted whole.  The release is in a `finally`, so a row that
fails while the editor is held never leaves it stopped.

test_a_burst_typed_while_the_editor_is_stopped_is_all_kept
    200 keys: 40 lines of "kNNx" and a Return.  Red on the Wayland ring of
    63 slots (the text ended after 12 lines); green with the key queue that
    grows.
"""
import contextlib
import os
import signal

import pytest

import conftest
import gui_owner as owner_api
from conftest import _xdo
from test_box_layout import _window, TRACED, TRACE_NAME

LINES = 40
KEYS_SENT = LINES * 5      # "kNNx" and a Return per line
# What the Wayland key queue says it took (the X11 editor has no such line).
KEY_COUNTS = "wl keys added=%d taken=%d refused=0 dropped=0"
ON_WAYLAND = hasattr(conftest, "WL_WIDTH")
TYPE_DELAY_MS = "5"        # xdotool's pause between two keys


@contextlib.contextmanager
def _held(xwpe):
    """The editor stopped for the body, and continued however the body ends."""
    xwpe.owned.watch.signal(signal.SIGSTOP)
    try:
        yield
    finally:
        xwpe.owned.watch.signal(signal.SIGCONT)


def _type_numbered_lines(xwpe):
    """LINES lines of "kNNx", each ended with a real Return key."""
    win = _window(xwpe)
    for i in range(LINES):
        _xdo("type", "--window", win, "--delay", TYPE_DELAY_MS, "k%02dx" % i)
        _xdo("key", "--window", win, "Return")


def _groups_kept(text):
    """How many of the typed groups are in @text, whole, for the failure line."""
    return sum(1 for i in range(LINES) if "k%02dx\n" % i in text)


def _key_counts_line(xwpe):
    """The editor's "wl keys" trace line once it has taken every key it was
    sent, or None while there is none."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    try:
        with open(path) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return None
    wanted = KEY_COUNTS % (KEYS_SENT, KEYS_SENT)
    return next((line for line in lines if wanted in line), None)


@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_burst_typed_while_the_editor_is_stopped_is_all_kept(xwpe):
    """Stop the editor, type 200 keys, continue it, save: the file starts
    with the 40 typed lines, every key once and in order.  On Wayland the
    editor's trace also says the queue took all 200 and refused none."""
    original = xwpe.saved_text()
    typed = "".join("k%02dx\n" % i for i in range(LINES))
    with _held(xwpe):
        _type_numbered_lines(xwpe)
    if ON_WAYLAND:
        owner_api.wait_for(lambda: _key_counts_line(xwpe),
                           "the trace line %r" % (KEY_COUNTS % (KEYS_SENT, KEYS_SENT)),
                           10)
    xwpe.save()
    text = xwpe.saved_text()
    assert text == typed + original, (
        "the editor kept %d of %d typed lines; saved text starts %r"
        % (_groups_kept(text), LINES, text[:120]))
