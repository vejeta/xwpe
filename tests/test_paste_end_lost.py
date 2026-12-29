"""A paste whose end mark never comes.

Silence never ends a paste, however long it lasts: a line that stalls inside
a paste and goes on is still the user's text, so a pasted "n" or Enter after a
long gap answers no question and sends no half prompt.  The end mark ends the
paste, and so does a key that begins with Esc and is no paste mark (Esc alone,
an arrow, an Alt key): that key ends it and does nothing else.  After one
second without a byte the status row says "Paste not finished: Esc ends it",
and the line goes when bytes come again or the paste ends.
"""
import os
import signal

import pytest

from wpe_driver import ALT, WpeSession, wait_screen

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"
ENTER = "\r"
CTRL_V = "\x16"
KEPT = "The clipboard is empty"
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


# What the pasted text holds around an Esc key, as a list of writes and pauses
# (seconds of the editor's own time).  The paste is going on on both sides, so
# the key is text of it, as a terminal that passes such bytes on means it.
INSIDE = {
    "arrow": ["AA" + ESC + "[A" + "BB"],
    "function_key": ["AA" + ESC + "OQ" + "BB"],
    "alt_x": ["AA" + ESC + "x" + "BB"],
    "lone_esc": ["AA" + ESC, 0.15, "BB"],
    "arrow_after_half_a_second": ["AA", 0.5, ESC + "[A" + "BB"],
}


# @scenario SC-term-key-reader-24
@pytest.mark.parametrize("case", list(INSIDE))
def test_an_esc_key_inside_the_pasted_text_is_part_of_the_paste(tmp_path, case):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key("Z", delay=0.3)
        s.key(ESC + "x", delay=0.8)
        assert "Cancel" in _screen(s), "the save question did not open:\n" + _screen(s)
        s.key(PASTE_BEG, delay=0)
        for piece in INSIDE[case]:
            if isinstance(piece, float):
                _pause(s, piece)
            else:
                s.key(piece, delay=0)
        s.key("n" + PASTE_END, delay=0.6)
        assert s.alive(), "the editor ended: the n after the Esc key answered the question"
        assert "Cancel" in _screen(s), "the n after the Esc key answered the question:\n" + _screen(s)


# @scenario SC-term-key-reader-24
def test_an_esc_key_after_a_second_of_silence_ends_the_paste(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key("Z", delay=0.3)
        s.key(ESC + "x", delay=0.8)
        assert "Cancel" in _screen(s), "the save question did not open:\n" + _screen(s)
        s.key(PASTE_BEG + "AA", delay=0)
        _pause(s, STALL_S)
        s.key(ESC + "[A", delay=0.6)
        assert "Cancel" in _screen(s), "the key that ended the paste also acted:\n" + _screen(s)
        s.key("n", delay=0)
        s.ended_within(8, "the n after the end to answer the question")


# @scenario SC-term-key-reader-25
def test_the_note_gives_back_the_status_line_it_took_the_row_from(tmp_path):
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key(CTRL_V, delay=0.6)          # an empty clipboard says so on the row
        assert KEPT in _screen(s), "no kept line to start from:\n" + _screen(s)
        s.key(PASTE_BEG, delay=0)         # a paste begins and goes silent: no key was pressed
        _pause(s, STALL_S)
        assert NOTE in _screen(s) and KEPT not in _screen(s), _screen(s)
        s.key(PASTE_END, delay=0.6)
        assert NOTE not in _screen(s), "the note stayed after the end mark:\n" + _screen(s)
        assert KEPT in _screen(s), "the kept line was lost under the note:\n" + _screen(s)


ESC_KEYS = {"arrow": ESC + "[A", "function_key": ESC + "OQ", "alt_x": ESC + "x", "lone_esc": ESC}


def _stop(s):
    os.kill(s.proc.pid, signal.SIGSTOP)


def _go(s):
    os.kill(s.proc.pid, signal.SIGCONT)


# @scenario SC-term-key-reader-26
@pytest.mark.parametrize("key", list(ESC_KEYS))
def test_an_editor_that_stood_still_counts_its_own_standstill_as_no_silence(tmp_path, key):
    """Part of a paste is read, the editor stops for two seconds, and the rest
    comes at once: the Esc key in it is text, and the n after it does not
    answer the save question."""
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key("Z", delay=0.3)
        s.key(ESC + "x", delay=0.8)
        assert "Cancel" in _screen(s), "the save question did not open:\n" + _screen(s)
        s.key(PASTE_BEG + "AA", delay=0)
        _pause(s, 0.3)
        _stop(s)
        s.key(ESC_KEYS[key] + "BBn" + PASTE_END, delay=0)
        _pause(s, 2.0)
        _go(s)
        s.key("", delay=1.0)
        _pause(s, 0.8)
        assert s.alive(), "the editor ended: a pasted n answered the question"
        assert "Cancel" in _screen(s), "a pasted n answered the question:\n" + _screen(s)


# @scenario SC-term-key-reader-26
@pytest.mark.parametrize("key", ["arrow", "alt_x"])
def test_a_paste_in_slow_pieces_keeps_an_esc_key_with_more_bytes_behind_it(tmp_path, key):
    """Pieces of one paste 1.1 s apart, an Esc key first in one of them with
    text behind it in the same read: it is part of the paste, as the n after
    it, so the save question stays."""
    with WpeSession(str(tmp_path), SEED, filename="t.c") as s:
        s.key("Z", delay=0.3)
        s.key(ESC + "x", delay=0.8)
        assert "Cancel" in _screen(s), "the save question did not open:\n" + _screen(s)
        for piece in (PASTE_BEG + "AA", "BB", ESC_KEYS[key] + "CCn", "DD", PASTE_END):
            s.key(piece, delay=0)
            _pause(s, 1.1)
        assert s.alive(), "the editor ended: a pasted n answered the question"
        assert "Cancel" in _screen(s), "a pasted n answered the question:\n" + _screen(s)


# @scenario SC-term-key-reader-26
def test_a_kept_line_that_stopped_being_true_does_not_come_back_under_the_note(tmp_path):
    """The note lies over a kept line and leaves it to its owner: the debugger
    says the program runs, the note comes, the program stops meanwhile and the
    debugger drops its line; when the paste ends the row does not say again
    that the program runs."""
    flag = tmp_path / "go"
    # its name alone: with a long path the line would stand on two rows, and Down would stop short
    src = "import os\na = 1\nwhile not os.path.exists(%r): pass\nb = 2\nprint(b)\n" % flag.name
    running = "The program is running"
    with WpeSession(str(tmp_path), src, filename="p.py", wait=2.0, cols=100) as s:
        s.key("\033[B", delay=0.2)
        s.key("\x07", "b", delay=0.5)
        s.key("\033[B", "\033[B", delay=0.2)
        s.key("\x07", "b", delay=0.5)
        s.key("\x07", "r", delay=1.0)
        _pause(s, 6.0)
        s.key("\x07", "r", delay=0.8)
        _pause(s, 1.0)
        s.key("\x07", "k", delay=0.8)
        assert wait_screen(s, running, 20), _screen(s)
        s.key(PASTE_BEG, delay=0)
        _pause(s, STALL_S)
        assert NOTE in _screen(s), _screen(s)
        flag.write_text("")
        _pause(s, 5.0)
        s.key(PASTE_END, delay=0.8)
        assert running not in _screen(s), "the program stopped and the row says it runs:\n" + _screen(s)
