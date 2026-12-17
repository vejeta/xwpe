"""The terminal's reader: what comes in one read is what the user did.

Rows of the clicks curses folds together.  Two press and release pairs that
reach the editor in one read come back from curses as one double click, and
three as one triple click; each is the clicks the user made, so each pair
acts as its own click.

Driven by raw SGR reports written in one write: on a checkbox of the AI
settings dialog (Options > AI, 64x21 cells), which a double click leaves as
it was, and on the down arrow of the window's scrollbar, where each click is
one line, so one, two and three clicks all end on different lines.  A click
the terminal reported before a program took the terminal is not given to the
program's Hit CR wait nor to the editor after it.
"""
import os
import re

import pytest

from build_config import requires
from wpe_driver import WpeSession, ALT, checkbox_mark, wait_screen, wait_until

ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
SEED = "int main(void){return 0;}\n"
CHECKBOX_LABEL = "Web access"
CHECKBOX_OFF, CHECKBOX_ON = "[ ]", "[X]"
# How many cells a checkbox's "[ ] " mark and its space take, counted back
# from its caption, so the click lands on the mark.
CHECKBOX_GLYPH_BACK = 3
SETTLE_S = 0.8


def _label_pos(s, label):
    """(row, col) of the first cell of @label on the screen, 0-based."""
    for i, row in enumerate(s.display()):
        c = row.find(label)
        if c >= 0:
            return (i, c)
    raise AssertionError("%r not on screen:\n%s" % (label, "\n".join(s.display())))


def _clicks_in_one_write(s, col, row, pairs):
    """@pairs press and release pairs of button 1 on the 0-based cell
    (col, row), written as ONE write so curses reads them together."""
    one = "\033[<0;%d;%dM\033[<0;%d;%dm" % (col + 1, row + 1, col + 1, row + 1)
    s.key(one * pairs, delay=SETTLE_S)


def _open_ai_settings(tmp_path):
    s = WpeSession(str(tmp_path), SEED, env_extra=ENV)
    s.key(ALT.OPTIONS, delay=0.5)
    s.key("i", delay=0.7)
    return s


# 1 pair is one CLICKED, 2 a DOUBLE_CLICKED and 3 a TRIPLE_CLICKED; the box
# flips once per pair, so an even count leaves it as it was.
@requires("enable-ai")
@pytest.mark.parametrize("pairs,mark", [(1, CHECKBOX_ON), (2, CHECKBOX_OFF), (3, CHECKBOX_ON)])
def test_two_clicks_in_one_write_are_two_clicks(tmp_path, pairs, mark):
    """One, two or three clicks written together flip the checkbox they land
    on once for each, so a double click leaves it as it was."""
    with _open_ai_settings(tmp_path) as s:
        row, col = _label_pos(s, CHECKBOX_LABEL)
        assert checkbox_mark(s, CHECKBOX_LABEL) == CHECKBOX_OFF, \
            "the checkbox is not off before the clicks:\n" + "\n".join(s.display())
        _clicks_in_one_write(s, col - CHECKBOX_GLYPH_BACK - 1, row, pairs)
        settled = wait_screen(s, mark + " " + CHECKBOX_LABEL, 8)
        rows = s.display()
    assert settled, "%d press+release pair%s in one write left the checkbox %r, " \
        "not %r:\n%s" % (pairs, "" if pairs == 1 else "s", checkbox_mark_text(rows), mark,
                         "\n".join(rows))


def checkbox_mark_text(rows):
    for row in rows:
        at = row.find(CHECKBOX_LABEL)
        if at >= 0:
            return row[at - 4:at - 1]
    return None


# The window of an 80x30 session: the down arrow of its vertical scrollbar,
# 0-based (col, row); one click on it moves the cursor one line.
DOWN_ARROW = (79, 19)
ARROW_SEED = "".join("line %03d of the text\n" % i for i in range(120))
POSITION = re.compile(r"(\d+):(\d+)")


def _line(s):
    """The cursor's line as the status row shows it, 1-based, or None."""
    for row in s.display():
        found = POSITION.search(row)
        if found:
            return int(found.group(1))
    return None


@pytest.mark.parametrize("pairs", [1, 2, 3])
def test_three_clicks_in_one_write_are_three_clicks(tmp_path, pairs):
    """One, two or three clicks written together on the down arrow move the
    cursor one line each, so a triple click is three lines, not one."""
    with WpeSession(str(tmp_path), ARROW_SEED) as s:
        assert _line(s) == 1, "the cursor is not on line 1:\n" + "\n".join(s.display())
        _clicks_in_one_write(s, DOWN_ARROW[0], DOWN_ARROW[1], pairs)
        want = 1 + pairs
        reached = wait_until(s, lambda: _line(s) == want, 5, what="the cursor on line %d" % want)
        got = _line(s)
        rows = s.display()
    assert reached and got == want,"%d press+release pair%s in one write on the down arrow left " \
        "the cursor on line %s, not %d:\n%s" % (pairs, "" if pairs == 1 else "s", got, want,
                                                "\n".join(rows))


# File > Execute: the File-Manager lists only what can be run, and a double
# click on a name runs it, then waits for Return under the program's output.
EXEC_SCRIPT = "a.sh"
EXEC_OUTPUT = "ran-it"
HIT_CR = "Strike <Return> to continue"
FILE_MENU_EXECUTE = "e"
EXEC_NAME_CELL = (45, 10)         # 0-based: the first name of the Files panel
RAN_LINE = "child ran the command"
ENTER = "\r"


def _executable(workdir):
    path = workdir / EXEC_SCRIPT
    path.write_text("#!/bin/sh\necho %s\n" % EXEC_OUTPUT)
    path.chmod(0o755)


def _shown(s):
    return "\n".join(s.display())


def test_a_program_a_triple_click_started_keeps_its_wait_and_runs_once(tmp_path):
    """Three clicks in one write on a program in File > Execute: the first two
    run it, and the third, made before the program ran, neither ends the Hit CR
    wait under its output nor runs it again once Return is pressed."""
    _executable(tmp_path)
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), SEED, env_extra={"XWPE_UI_TRACE": str(trace)}) as s:
        s.key(ALT.FILE, delay=0.6)
        s.key(FILE_MENU_EXECUTE, delay=1.0)
        assert EXEC_SCRIPT in _shown(s), "File > Execute does not list the program:\n" + _shown(s)
        _clicks_in_one_write(s, EXEC_NAME_CELL[0], EXEC_NAME_CELL[1], 3)
        waited = wait_screen(s, HIT_CR, 8)
        shown = _shown(s)
        assert waited and EXEC_OUTPUT in shown, \
            "the program's output and its Hit CR wait are not on the screen:\n" + shown
        s.key(ENTER, delay=1.5)
        back = wait_screen(s, "File-Manager", 8)
        shown = _shown(s)
        runs = trace.read_text().count(RAN_LINE)
    assert back and HIT_CR not in shown, "Return did not bring the File-Manager back:\n" + shown
    assert runs == 1, "the program ran %d times, not once" % runs


# ---- a letter whose bytes come apart is one letter --------------------------
#
# Bytes go through os.write(w.input_fd, ...) with a drain at each "|" of the
# row names below, far longer than any wait the editor ever had for the rest
# of a letter.  The rows assert the file and the screen, never a time.

GAP_S = 0.3
REPLACEMENT_BYTES = b"\xef\xbf\xbd"
RESIZE_FIRST, RESIZE_SECOND = (100, 40), (90, 36)
CLICK_TEXT = "line one\nline two\nline three\n"
CLICK_LINE = "line three"
CLICK_INTO_LINE = 4          # characters of "line three" left of the click
SGR_PRESS, SGR_RELEASE = "\033[<0;%d;%dM", "\033[<0;%d;%dm"
CTRL_F9 = "\033[20;5~"       # curses folds it to one function key
SCRIPT_NAME, SCRIPT_TEXT = "h.sh", "echo HITMARK\n"


def _write_in_pieces(w, pieces):
    """Each of @pieces is written alone, then the editor is given a long gap."""
    for piece in pieces:
        os.write(w.input_fd, piece)
        w._drain(GAP_S)


SPLITS = [
    ("d1_8f", "я", [b"\xd1", b"\x8f"]),
    ("e2_82ac", "€", [b"\xe2", b"\x82\xac"]),
    ("e282_ac", "€", [b"\xe2\x82", b"\xac"]),
    ("f0_9f9880", "\U0001f600", [b"\xf0", b"\x9f\x98\x80"]),
    ("f09f_9880", "\U0001f600", [b"\xf0\x9f", b"\x98\x80"]),
    ("f09f98_80", "\U0001f600", [b"\xf0\x9f\x98", b"\x80"]),
]


@pytest.mark.parametrize("label,letter,pieces", SPLITS, ids=[s[0] for s in SPLITS])
def test_a_letter_whose_bytes_come_apart_is_one_letter(tmp_path, label, letter, pieces):
    """The bytes of one letter written with a long gap in them are the one
    letter on disk: a lead byte waits for its continuation bytes and is not
    typed as a Latin-1 letter followed by a second character."""
    with WpeSession(str(tmp_path), "") as w:
        _write_in_pieces(w, pieces)
        w.save()
        got = w.disk()
    assert got == letter.encode("utf-8") + b"\n", "the letter came out as %r" % got


def test_a_resize_in_a_long_gap_inside_a_letter_keeps_the_letter(tmp_path):
    """The lead byte, a long gap, the terminal's new size, another gap, the
    rest of the letter: the screen is laid out at the new width and the
    letter is whole on disk."""
    with WpeSession(str(tmp_path), "") as w:
        os.write(w.input_fd, b"\xd1")
        w._drain(GAP_S)
        w.resize(RESIZE_FIRST[0], RESIZE_FIRST[1], delay=GAP_S)
        os.write(w.input_fd, b"\x8f")
        w._drain(GAP_S)
        frame = w.display()[1].rstrip()
        assert len(frame) == RESIZE_FIRST[0], \
            "the window kept its old width:\n" + "\n".join(w.display())
        w.save()
        got = w.disk()
    assert got == "я".encode("utf-8") + b"\n", "the letter came out as %r" % got


def test_a_click_between_the_bytes_of_a_letter_acts_and_the_letter_is_whole(tmp_path):
    """The lead byte, a long gap, a click on another line, another gap, the
    rest of the letter: the click moves the caret and the whole letter is
    typed at the new place."""
    with WpeSession(str(tmp_path), CLICK_TEXT) as w:
        row, col = _label_pos(w, CLICK_LINE)
        os.write(w.input_fd, b"\xd1")
        w._drain(GAP_S)
        cell = (col + CLICK_INTO_LINE + 1, row + 1)
        os.write(w.input_fd, ((SGR_PRESS % cell) + (SGR_RELEASE % cell)).encode())
        w._drain(GAP_S)
        os.write(w.input_fd, b"\x8f")
        w._drain(GAP_S)
        w.save()
        got = w.disk()
    want = b"line one\nline two\nline" + "я".encode("utf-8") + b" three\n"
    assert got == want, "the click and the letter left %r" % got


def test_alt_with_a_letter_whose_bytes_come_apart_types_nothing(tmp_path):
    """Esc and the lead byte of a letter, a long gap, its last byte: one Alt
    key the editor has no use for, so only the a and the b are in the file."""
    with WpeSession(str(tmp_path), "") as w:
        _write_in_pieces(w, [b"a", b"\x1b\xd1", b"\x8f", b"b"])
        w.save()
        got = w.disk()
    assert got == b"ab\n", "the file holds %r, not ab" % got


def test_a_lead_byte_and_then_a_plain_letter_are_two_keys(tmp_path):
    """A lead byte, a long gap, then a plain Q: the lead was never a letter,
    so it is one replacement character, and the Q is typed as a Q."""
    with WpeSession(str(tmp_path), "") as w:
        _write_in_pieces(w, [b"\xd1", b"Q"])
        w.save()
        got = w.disk()
    assert got == REPLACEMENT_BYTES + b"Q\n", "the file holds %r" % got


def test_half_a_letter_before_a_program_runs_is_not_part_of_the_next_key(tmp_path):
    """A lead byte and Ctrl-F9 (which runs the script and waits for a key
    with the terminal handed over), then a function key and Return at the
    wait: the function key ends the wait and the Return is the editor's.  The
    half letter from before the program is not the start of anything after
    it, so the Return is no replacement character and the file is as it was."""
    with WpeSession(str(tmp_path), SCRIPT_TEXT, filename=SCRIPT_NAME) as w:
        os.write(w.input_fd, b"\xd1" + CTRL_F9.encode())
        waited = wait_screen(w, HIT_CR, 12)
        assert waited, "the script's wait did not appear:\n" + _shown(w)
        os.write(w.input_fd, (CTRL_F9 + ENTER).encode())
        w._drain(1.0)
        w.save()
        got = w.disk()
    assert got == SCRIPT_TEXT.encode(), "the file holds %r" % got


def test_half_a_letter_typed_at_a_programs_wait_is_not_part_of_the_next_key(tmp_path):
    """Ctrl-F9 runs the script and waits for a key; at the wait a lead byte
    and a function key (which ends the wait), then Return in the editor.
    Half a letter typed while the program had the terminal is not the start
    of anything after the editor takes it back, so the file is as it was."""
    with WpeSession(str(tmp_path), SCRIPT_TEXT, filename=SCRIPT_NAME) as w:
        os.write(w.input_fd, CTRL_F9.encode())
        waited = wait_screen(w, HIT_CR, 12)
        assert waited, "the script's wait did not appear:\n" + _shown(w)
        os.write(w.input_fd, b"\xd1" + CTRL_F9.encode())
        w._drain(1.0)
        os.write(w.input_fd, ENTER.encode())
        w._drain(1.0)
        w.save()
        got = w.disk()
    assert got == SCRIPT_TEXT.encode(), "the file holds %r" % got


MANY_LINES = "".join("line %d\n" % n for n in range(1, 9))
KEYPAD_DOWN = b"\033OB"      # the arrow as the keypad sends it: curses folds it
MANY_DOWNS = 6               # more keys than the decoder holds at once


def test_many_arrows_inside_an_alt_letter_all_act(tmp_path):
    """Esc, the lead byte of a letter, six Down arrows and the letter's last
    byte, in one write (an arrow held down over a slow link): every arrow
    moves the caret, so an x typed after them lands on line 7; the Alt
    letter types nothing."""
    with WpeSession(str(tmp_path), MANY_LINES) as w:
        os.write(w.input_fd, b"\x1b\xd1" + KEYPAD_DOWN * MANY_DOWNS + b"\x8f")
        w._drain(1.0)
        os.write(w.input_fd, b"x")
        w._drain(GAP_S)
        w.save()
        got = w.disk()
    want = MANY_LINES.replace("line 7", "xline 7").encode()
    assert got == want, "the arrows and the x left %r" % got
