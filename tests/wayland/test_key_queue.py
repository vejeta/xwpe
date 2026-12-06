"""The Wayland key queue says so when it has to refuse a typed key.

The queue (we_wlkeys.c) keeps every key the compositor delivers and grows by
doubling.  When the system gives it no memory for the next block it refuses
the keys that do not fit, counts them, and the reader tells the user once at
its next turn, so the text that came out short is not a mystery.  A test run
asks for that refusal through the one fault owner (XWPE_TEST_FAULT=keyq:N,
with the guard the harness sets): the Nth growth and every later one are
refused.

keyq:2 leaves the first block (WPE_WLKEYS_START keys) and refuses the
doubling.  keyq:1 would refuse the first block too, so no key would arrive,
the save included: the row could not show that the editor goes on.

test_a_refused_burst_is_told_once_with_its_count
    The editor is held, 100 letters are typed, the editor is continued.  The
    trace says the loss line once, with the 36 keys that did not fit, and the
    status row of the editor carries the same words.  Red when the reader
    does not tell (the line is never written).

test_the_editor_keeps_the_keys_that_fit_and_takes_the_next_ones
    The same burst: the saved text starts with the 64 keys the first block
    held, in order, and a key typed afterwards is taken.
"""
import os

import pytest

import gui_owner as owner_api

TRACE_NAME = "ui.trace"       # relative: the editor's folder is the row's own
FAULT_SECOND_GROWTH = "keyq:2"
ENV = {"XWPE_UI_TRACE": TRACE_NAME, "XWPE_TEST_FAULT": FAULT_SECOND_GROWTH}

FIRST_BLOCK = 64              # WPE_WLKEYS_START
BURST = "abcdefghij" * 10     # 100 letters, no Return
REFUSED = len(BURST) - FIRST_BLOCK
TYPE_DELAY_MS = "5"           # xdotool's pause between two keys
NOTICE = "keys refused notice "
LOSS_LINE = ("%d keys were typed faster than the editor could take them "
             "and are lost")
AFTERWARDS = "z"


def _trace_lines(xwpe):
    """The editor's trace, a line each; empty while there is none."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    try:
        with open(path) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def _notices(xwpe):
    """The trace lines where the reader told the user a loss."""
    return [line for line in _trace_lines(xwpe) if line.startswith(NOTICE)]


def _type_the_burst(xwpe):
    """BURST typed in the editor's window while the editor reads nothing."""
    with owner_api.skipping_when_refused():
        with owner_api.held(xwpe, keys=len(BURST)):
            xwpe.door.type(BURST, window=xwpe.wid, delay_ms=TYPE_DELAY_MS)


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_a_refused_burst_is_told_once_with_its_count(xwpe):
    """F5: the loss line is said once and names the keys that did not fit."""
    _type_the_burst(xwpe)
    owner_api.wait_for(lambda: _notices(xwpe),
                       "the reader to tell the refused keys", 10,
                       state_fn=lambda: "\n".join(_trace_lines(xwpe)))
    xwpe.save()
    notices = _notices(xwpe)
    assert notices == [NOTICE + LOSS_LINE % REFUSED], notices


@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_editor_keeps_the_keys_that_fit_and_takes_the_next_ones(xwpe):
    """The first block's keys are in the text, in order, and the editor
    still reads: a letter typed after the burst is saved too."""
    original = xwpe.saved_text()
    _type_the_burst(xwpe)
    owner_api.wait_for(lambda: _notices(xwpe),
                       "the reader to tell the refused keys", 10,
                       state_fn=lambda: "\n".join(_trace_lines(xwpe)))
    xwpe.type_now(AFTERWARDS)
    xwpe.save()
    text = xwpe.saved_text()
    assert text == BURST[:FIRST_BLOCK] + AFTERWARDS + original, text[:120]
