"""A paste whose end mark never comes.

Silence never ends a paste, however long it lasts: a line that stalls inside
a paste and goes on is still the user's text, so a pasted "n" or Enter after a
long gap answers no question and sends no half prompt.  The end mark ends the
paste, and so does a key that begins with Esc and is no paste mark (Esc alone,
an arrow, an Alt key): that key ends it and does nothing else.  After one
second without a byte the status row says "Paste not finished: Esc ends it",
and the line goes when bytes come again or the paste ends.
"""
import pytest

from wpe_driver import ALT, WpeSession, wait_screen

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"
ENTER = "\r"
SEED = "a foo b\n"
DIALOG_TITLE = "Find"
NOTE = "Paste not finished: Esc ends it"
STALL_S = 1.5                 # the editor's own time: longer than the note's second
SETTLE = 1.0
LOOK_S = 0.2                  # the unscaled read before a look at the note
NOTE_LOOKS = 6                # bytes sent, each followed by a look at the row


def _pause(s, seconds):
    """The editor's own time passes; the pause is part of what is tested, so
    it does not follow the wait scale."""
    s._read_for(seconds, seconds + SETTLE)


def _screen(s):
    return "\n".join(s.display())


def _look(s):
    """The screen as it is now, after a short unscaled read: the note of a
    silent paste comes again a second after the last byte, so a look that
    waited as long as the scaled drain does would find it back."""
    s._read_for(LOOK_S, LOOK_S)
    return "\n".join(s.display(drain=0))


def _dialog_is_open(s):
    return any(DIALOG_TITLE in row for row in s.display()[1:-2])


def _open_find(s):
    s.menu(ALT.SEARCH, "f")
    assert wait_screen(s, DIALOG_TITLE), _screen(s)


# @scenario SC-term-key-reader-21
def test_silence_never_ends_a_paste(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        _open_find(s)
        s.key(PASTE_BEG + "fo", delay=0.3)
        _pause(s, STALL_S)
        s.key("o" + ENTER, delay=0.8)
        assert _dialog_is_open(s), "an Enter after a stall was taken as typed:\n" + _screen(s)
        _pause(s, STALL_S)
        s.key(ENTER, delay=0.8)
        assert _dialog_is_open(s), "an Enter after a second stall was taken as typed:\n" + _screen(s)
        assert "foo" in _screen(s), _screen(s)


# @scenario SC-term-key-reader-22
def test_the_status_row_says_the_paste_is_not_finished_and_it_goes_with_the_next_byte(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        _open_find(s)
        s.key(PASTE_BEG + "fo", delay=0)
        assert NOTE not in _look(s), "the note came before a second of silence"
        assert wait_screen(s, NOTE), "no note after a second of silence:\n" + _look(s)
        # a byte is sent before every look, because the note comes again
        # after a second of silence
        for _ in range(NOTE_LOOKS):
            s.key("o", delay=0)
            if NOTE not in _look(s):
                return
        pytest.fail("the note stayed after bytes came again:\n" + _look(s))


# @scenario SC-term-key-reader-22
def test_the_note_goes_when_the_paste_ends(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        _open_find(s)
        s.key(PASTE_BEG + "foo", delay=0.3)
        _pause(s, STALL_S)
        assert NOTE in _screen(s), _screen(s)
        s.key(PASTE_END, delay=0.6)
        assert NOTE not in _screen(s), "the note stayed after the end mark:\n" + _screen(s)


# @scenario SC-term-key-reader-23
@pytest.mark.parametrize("ender", [ESC, ESC + "[C", ESC + "[D"], ids=["esc", "right", "left"])
def test_a_key_that_begins_with_esc_ends_the_paste_and_does_nothing_else(tmp_path, ender):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        _open_find(s)
        s.key(PASTE_BEG + "foo", delay=0.3)
        _pause(s, STALL_S)
        s.key(ender, delay=0.8)
        assert _dialog_is_open(s), "the key that ended the paste also acted:\n" + _screen(s)
        assert NOTE not in _screen(s), _screen(s)
        s.key(ENTER, delay=0.8)
        assert not _dialog_is_open(s), "the Enter after the end was still taken as text:\n" + _screen(s)


# @scenario SC-term-key-reader-23
def test_a_paste_over_a_question_is_not_its_answer_until_esc_ends_it(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key("Z", delay=0.3)
        s.key(ESC + "x", delay=0.8)
        assert "Cancel" in _screen(s), "the save question did not open:\n" + _screen(s)
        s.key(PASTE_BEG + "a", delay=0.3)
        _pause(s, STALL_S)
        s.key("n", delay=0.6)
        assert "Cancel" in _screen(s), "a pasted n answered the question:\n" + _screen(s)
        s.key(ESC, delay=0.8)
        assert "Cancel" in _screen(s), "the Esc that ended the paste also cancelled:\n" + _screen(s)
