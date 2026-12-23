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

import gui_owner
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, checkbox_mark, wait_screen, wait_until
from hold_rows import last_repeat_hold
from test_hold_repeat import (DOWN_ARROW as HELD_ARROW, SEED as REPEAT_SEED,
                              _press, _release, _trace_text)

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


# The editor is held this long (the key-busy seam) after it took the first Esc
# of a key: longer than the 25 ms the decoder waits for the byte that goes on
# an Esc, as a long work is between two reads.
KEY_BUSY_MS = 2000
KEY_BUSY_ENV = {"XWPE_TEST_SEAMS": "1", "XWPE_TEST_FAULT": "key-busy:%d" % KEY_BUSY_MS}
RIGHT_ARROW_REST = b"[C"


def test_an_arrow_key_whose_rest_waited_in_the_pty_while_the_editor_was_busy_is_one_key(tmp_path):
    """Esc, then the editor busy past the wait for the next byte with the rest
    of the Right arrow already in the pty: the Esc is not given up, so the
    arrow moves the caret and no "[" or "C" is typed."""
    with WpeSession(str(tmp_path), "abc\n", env_extra=KEY_BUSY_ENV) as w:
        os.write(w.input_fd, b"\x1b")
        w._drain(0.5)               # the editor has the Esc and is held for two seconds
        os.write(w.input_fd, RIGHT_ARROW_REST)
        w._drain(GAP_S + KEY_BUSY_MS / 1000.0)
        w.key("X")
        w.save()
        got = w.disk()
    assert got == b"aXbc\n", "the arrow key left %r, not aXbc" % got


def test_a_lone_esc_under_the_same_hold_is_still_an_esc(tmp_path):
    """The same hold with nothing behind the Esc: its time is up and nothing
    waits, so it is an Esc and closes the dialog it was typed in."""
    second = {"XWPE_TEST_SEAMS": "1", "XWPE_TEST_FAULT": "key-busy:%d@2" % KEY_BUSY_MS}
    with WpeSession(str(tmp_path), "abc\n", env_extra=second) as w:
        w.menu(ALT.SEARCH, "f")
        wait_screen(w, "Text to Find", 20)
        os.write(w.input_fd, b"\x1b")
        w._drain(GAP_S + KEY_BUSY_MS / 1000.0)
        shown = "\n".join(w.display())
    assert "Text to Find" not in shown, "the Esc did not close the dialog:\n" + shown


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


# ---- an escape sequence whose bytes come apart is one key -------------------
#
# The same pieces as above, now for what starts with Esc.  A sequence is
# either whole at the user's keyboard or it is not a key; a gap inside it must
# not turn its tail into typed text.  Esc, Esc Esc and Esc with one byte are
# keys by themselves, so they are told by what follows, not by waiting for
# more bytes than the editor was sent.

WORDS = "one two\n"
CTRL_RIGHT_WHOLE = b"\x1b[1;5C"
AFTER_THE_WORD = b"one Xtwo\n"
TWO_LINES = "a\nb\n"
DOWN_KEY = b"\x1b[B"
UP_KEYPAD = b"\x1bOA"
MARK = b"X"


def _typed_after(workdir, seed, pieces, env=None):
    """The file after @pieces were written, each alone with a long gap, then
    an X was typed."""
    workdir.mkdir(exist_ok=True)
    with WpeSession(str(workdir), seed, env_extra=env) as w:
        _write_in_pieces(w, pieces)
        _write_in_pieces(w, [MARK])
        w.save()
        return w.disk()


ARROW_SPLITS = [
    ("esc_bracket_1__rest", WORDS, AFTER_THE_WORD, [b"\x1b[1", b";5C"]),
    ("esc_bracket_1_semicolon__rest", WORDS, AFTER_THE_WORD, [b"\x1b[1;", b"5C"]),
    ("esc_bracket_1_semicolon_5__final", WORDS, AFTER_THE_WORD, [b"\x1b[1;5", b"C"]),
    ("esc_o_1_semicolon_5__final", WORDS, AFTER_THE_WORD, [b"\x1bO1;5", b"C"]),
    ("esc_o_1__rest", WORDS, AFTER_THE_WORD, [b"\x1bO1", b";5C"]),
]


@pytest.mark.parametrize("label,seed,want,pieces", ARROW_SPLITS, ids=[s[0] for s in ARROW_SPLITS])
def test_an_arrow_with_parameters_split_inside_is_the_arrow(tmp_path, label, seed, want, pieces):
    """An arrow or a Ctrl chord whose bytes come apart with a long gap acts
    as the whole sequence does, and none of its tail is typed: the caret
    moves, and the X typed after lands where the key put it."""
    whole = _typed_after(tmp_path / "whole", seed, [b"".join(pieces)])
    split = _typed_after(tmp_path / "split", seed, pieces)
    assert whole == want, "the whole sequence left %r, not %r" % (whole, want)
    assert split == want, "the sequence split as %r left %r, not %r" % (pieces, split, want)


MODERN_KEYS = {"XWPE_KEYS": "modern"}
THREE_LINES = "a\nb\nc\n"
RXVT_ALT_UP = b"\x1b\x1b[A"
LINE_MOVED_UP = b"a\nXc\nb\n"


def test_rxvt_alt_up_is_one_key(tmp_path):
    """rxvt sends Esc Esc [ A for Alt-Up: the line moves up and nothing of
    the sequence is typed (it used to type [A)."""
    got = _typed_after(tmp_path, THREE_LINES, [DOWN_KEY, DOWN_KEY, RXVT_ALT_UP],
                       env=MODERN_KEYS)
    assert got == LINE_MOVED_UP, "Esc Esc [ A left %r, not %r" % (got, LINE_MOVED_UP)


PASTE_BEGIN, PASTE_END = b"\x1b[200~", b"\x1b[201~"
PASTED = b"text"


def test_a_paste_marker_split_inside_still_pastes(tmp_path):
    """The paste's opening marker cut by a long gap is still the marker: the
    file holds the pasted text and none of the marker's digits."""
    got = _typed_after(tmp_path, "", [b"\x1b[20", b"0~" + PASTED + PASTE_END], env=None)
    assert got == PASTED + MARK + b"\n", "the paste left %r" % got


KEYBOARD_REPLY = (b"\x1b[?1", b"u")


def test_a_keyboard_reply_split_inside_types_nothing(tmp_path):
    """The terminal's answer about its keyboard protocol, cut by a long gap,
    is still an answer and not a key: nothing of it is typed."""
    got = _typed_after(tmp_path, "", list(KEYBOARD_REPLY))
    assert got == MARK + b"\n", "the reply left %r" % got


RAW_TERM = {"TERM": "vt220"}
INFOCMP_S = 30                      # one infocmp of that entry
RAW_REPORT_FIRST, RAW_REPORT_REST = "\033[<0;%d;", "%dM"


def test_a_raw_mouse_report_split_inside_is_a_click(tmp_path):
    """A terminal whose entry has no SGR mouse key sends the report raw; cut
    by a long gap inside its numbers it is still the click it was: the caret
    moves there, an X typed after lands at that place, and no digit is
    typed."""
    listing = gui_owner.run_tool(["infocmp", "-1", RAW_TERM["TERM"]], INFOCMP_S,
                                 check=True).stdout.decode()
    assert "kmous" not in listing, "the %s entry has a mouse key of its own" % RAW_TERM["TERM"]
    with WpeSession(str(tmp_path), CLICK_TEXT, env_extra=RAW_TERM) as w:
        row, col = _label_pos(w, CLICK_LINE)
        cell = (col + CLICK_INTO_LINE + 1, row + 1)
        first = (RAW_REPORT_FIRST % cell[0]).encode()
        rest = ((RAW_REPORT_REST % cell[1]) + (SGR_RELEASE % cell)).encode()
        _write_in_pieces(w, [first, rest, MARK])
        w.save()
        got = w.disk()
    want = b"line one\nline two\nlineX three\n"
    assert got == want, "the split click and the X left %r" % got


FILE_MENU_ROW = "Save As"
CLOSE_WAIT_S = 8


def _menu_is_open(w):
    return FILE_MENU_ROW in "\n".join(w.display(drain=0))


def _open_file_menu(w):
    os.write(w.input_fd, ALT.FILE.encode())
    opened = wait_until(w, lambda: _menu_is_open(w), CLOSE_WAIT_S, what="the File menu open")
    assert opened, "the File menu did not open:\n" + _shown(w)


def _menu_closes(w):
    return wait_until(w, lambda: not _menu_is_open(w), CLOSE_WAIT_S, what="the File menu closed")


def test_esc_alone_closes_the_menu_with_no_other_key(tmp_path):
    """One Esc and nothing after it closes the open menu: the editor does not
    wait for a second key to tell it from the start of a sequence."""
    with WpeSession(str(tmp_path), "") as w:
        _open_file_menu(w)
        os.write(w.input_fd, b"\x1b")
        closed = _menu_closes(w)
        screen = _shown(w)
    assert closed, "an Esc alone left the menu open:\n" + screen


def test_esc_esc_is_one_esc(tmp_path):
    """Esc Esc written together is one Esc: the menu closes and the key typed
    after it is text."""
    with WpeSession(str(tmp_path), "") as w:
        _open_file_menu(w)
        os.write(w.input_fd, b"\x1b\x1b")
        closed = _menu_closes(w)
        _write_in_pieces(w, [MARK])
        w.save()
        got = w.disk()
    assert closed, "Esc Esc left the menu open"
    assert got == MARK + b"\n", "the file holds %r" % got


def test_esc_then_a_late_letter_is_esc_and_the_letter(tmp_path):
    """Esc, a long gap, then x: the Esc acted on its own (it closed the menu)
    and the x is typed, not taken as Alt-X."""
    with WpeSession(str(tmp_path), "") as w:
        _open_file_menu(w)
        _write_in_pieces(w, [b"\x1b"])
        closed = _menu_closes(w)
        _write_in_pieces(w, [b"x"])
        w.save()
        got = w.disk()
    assert closed, "the Esc did not close the menu"
    assert got == b"x\n", "the file holds %r" % got


ALT_F_ONE_WRITE = b"\x1bf"


def test_alt_letter_in_one_write_is_alt(tmp_path):
    """Esc and f in one write is Alt-F: the File menu opens and no f is typed."""
    with WpeSession(str(tmp_path), "") as w:
        os.write(w.input_fd, ALT_F_ONE_WRITE)
        opened = wait_until(w, lambda: _menu_is_open(w), CLOSE_WAIT_S, what="the File menu open")
        screen = _shown(w)
        os.write(w.input_fd, b"\x1b")
        closed = _menu_closes(w)
        w.save()
        got = w.disk()
    assert opened, "Esc f in one write did not open the File menu:\n" + screen
    assert closed, "the Esc did not close the menu"
    assert got == b"\n", "the file holds %r" % got


def test_esc_then_a_resize_is_the_resize_and_the_esc(tmp_path):
    """Esc and then a new terminal size, with the menu open: the screen is
    laid out at the new width and the Esc still closes the menu."""
    with WpeSession(str(tmp_path), "") as w:
        _open_file_menu(w)
        os.write(w.input_fd, b"\x1b")
        w.resize(RESIZE_FIRST[0], RESIZE_FIRST[1], delay=GAP_S)
        closed = _menu_closes(w)
        frame = w.display()[1].rstrip()
        screen = _shown(w)
    assert closed, "the Esc was lost with the resize"
    assert len(frame) == RESIZE_FIRST[0], "the window kept its old width:\n" + screen


# ---- what is no key between a prefix and its letter ------------------------
#
# Ctrl-K b sets the block's begin.  Something the terminal sends that is no
# key (a sequence the editor has no binding for, an answer to a question it
# asked) is read and set aside; the prefix still takes the b, so no b is typed.

CTRL_K = b"\x0b"
BLOCK_BEGIN_LETTER = b"b"


def _prefix_with_between(workdir, between):
    """The file after Ctrl-K, @between and b in one write, then an X."""
    with WpeSession(str(workdir), "") as w:
        os.write(w.input_fd, CTRL_K + between + BLOCK_BEGIN_LETTER)
        w._drain(SETTLE_S)
        _write_in_pieces(w, [MARK])
        w.save()
        return w.disk()


UNKNOWN_SEQUENCES = [("csi_999z", b"\x1b[999z"), ("da_reply", b"\x1b[?62;22c")]


@pytest.mark.parametrize("label,between", UNKNOWN_SEQUENCES, ids=[u[0] for u in UNKNOWN_SEQUENCES])
def test_an_unknown_sequence_between_a_prefix_and_its_letter_does_not_cancel_the_prefix(tmp_path, label, between):
    """Ctrl-K, a sequence that is no key, b: the b goes to the prefix and is
    not typed, so only the X typed after it is in the file."""
    got = _prefix_with_between(tmp_path, between)
    assert got == MARK + b"\n", "Ctrl-K %r b left %r" % (between, got)


REPLIES = [("kitty_flags", b"\x1b[?1u"), ("mok_level", b"\x1b[>4;2m")]


@pytest.mark.parametrize("label,between", REPLIES, ids=[r[0] for r in REPLIES])
def test_a_reply_between_a_prefix_and_its_letter_does_not_cancel_the_prefix(tmp_path, label, between):
    """Ctrl-K, the terminal's answer about its keyboard, b, in one write: the
    answer is noted, the b goes to the prefix and is not typed."""
    got = _prefix_with_between(tmp_path, between)
    assert got == MARK + b"\n", "Ctrl-K %r b left %r" % (between, got)


# ---- a key typed while a button is held --------------------------------------
#
# Ctrl-Space arrives as the byte NUL.  It is a key like any other: while a
# button is held it ends the hold, and the reader never mistakes it for "no key
# came".

NUL = b"\x00"
HOLD_ENDS_S = 5            # how long the row waits for the editor to say the hold ended


def test_ctrl_space_typed_while_a_button_is_held_is_ctrl_space(tmp_path):
    """The button is held on the down arrow of the scrollbar, which steps the
    cursor again and again until the hold ends; Ctrl-Space (NUL) typed meanwhile
    is a key, so it ends the hold at once, with the button still down: the
    editor traces the end of the hold before the release is sent."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), REPEAT_SEED,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        _press(w, HELD_ARROW)
        assert last_repeat_hold(_trace_text(trace)) is None, \
            "the hold ended before a key was typed"
        os.write(w.input_fd, NUL)
        ended = wait_until(w, lambda: last_repeat_hold(_trace_text(trace)) is not None,
                           HOLD_ENDS_S, what="the hold ended by Ctrl-Space")
        assert ended, "Ctrl-Space did not end the hold while the button was down:\n" + \
            _trace_text(trace)[-400:] + "\n" + _shown(w)
        _release(w, HELD_ARROW)


# ---- what a waiting box keeps -----------------------------------------------
#
# A box that says the editor is waiting keeps what was typed before it and
# gives it back, in order, to the next reader.  The paste's end marker is kept
# in its place among the keys, not acted on while the box keeps them.


@requires("enable-ai")
@needs("git", "fact:namespaces")
def test_a_paste_end_kept_by_a_waiting_box_runs_where_it_is_given_back(tmp_path):
    """A paste of two lines typed before the waiting box: the box keeps its
    keys, and the paste's end runs once, after the last pasted key, when they
    are given back to the composer (which paints once for the whole paste).
    The box and its helpers are the waiting-box rows' own (imported here, not
    at the top, because importing them changes the editor's session setup for
    the rows above)."""
    from test_ai_capture_keys import (RELEASE as PASTE_RELEASE, _ui_lines,
                                      _paste_before_the_box)

    def after(s, trace):
        s.key("z", delay=0.8)

    shown, trace = _paste_before_the_box(tmp_path, after)
    released = _ui_lines(tmp_path, PASTE_RELEASE)
    assert trace.count("input paste painted once") == 1, trace[-800:]
    assert any("back=" in l for l in released), released
