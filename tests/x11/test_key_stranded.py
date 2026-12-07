"""A typed key reaches the editor at once, on X11, and never waits for the next.

A shifted letter is a Shift press, which the key reader answers with no key,
and then the letter.  The letter can reach the connection in the moment
between the reader's look at Xlib's queue and its flush; Xlib's flush reads
the socket into its own queue, so a reader that sleeps after that flush sleeps
on an empty socket with the letter in the queue, and the user sees the letter
only when another event comes.  The one X11 wait flushes first and sleeps only
when nothing is queued (e_x_wait_for_event).

test_every_uppercase_letter_is_taken_within_a_bound
    Uppercase letters are sent one at a time, each to the window by xdotool;
    the editor's own count of keys taken must reach each letter within the
    bound, with no other key or event to wake it.  Red before the owner
    flushes first (a letter stays in Xlib's queue and the count does not
    move), green after.
"""
import pytest

import gui_owner as owner_api

LETTERS = 300
LETTER_BOUND_S = 3.0
ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
STATE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}


# @scenario SC-edit-model-67
@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_every_uppercase_letter_is_taken_within_a_bound(xwpe):
    """Each letter is counted by the editor's state dump within the bound
    after it was sent; the next letter is sent only then, so a letter kept in
    Xlib's queue is a timeout and not a key that the next one pushes out."""
    taken = owner_api.keys_taken(xwpe, 0, "the start")
    for i in range(LETTERS):
        xwpe.type_now(ALPHABET[i % len(ALPHABET)])
        taken = owner_api.keys_taken(
            xwpe, taken + 1, "uppercase letter %d" % (i + 1),
            timeout=LETTER_BOUND_S)
