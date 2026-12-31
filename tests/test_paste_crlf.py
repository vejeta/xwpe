"""A bracketed paste with CR LF line endings: one line break per line.

The terminal reader (we_term.c, e_t_getch) turns a pasted LF into Enter so
the editor inserts a real line break.  Text copied from a CRLF source (a
Windows application, a DOS-format file) ends each line with CR *and* LF;
each of the two used to be an Enter of its own, so every pasted line was
followed by a blank one.  The reader now folds the LF that follows a CR
into that CR's line break (e_t_paste_swallows_lf), while a lone LF -- or
two of them, a blank line in a Unix paste -- still breaks the line as
before.
"""
import os
import re

import pytest

from edit_model.oracle import EditSession
from wpe_driver import ALT, WpeSession, wait_screen

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"

# A big paste is drawn as it comes (when the terminal has no more bytes ready
# and every tenth of a second), not after every character: the editor may
# write this many bytes to the terminal per pasted byte.  Drawing the window
# after each character wrote about 75, and took ten seconds of processor time
# for 60 kB.
PASTE_LINES = 600
PASTE_PAINT_BYTES_PER_BYTE = 16


def test_pasted_crlf_is_one_line_break(tmp_path):
    text = "one\r\ntwo\n\nthree"
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text + PASTE_END, delay=0.5)
        s.save()
        disk = s.text()
    assert disk.startswith("one\ntwo\n\nthree"), \
        "a pasted CR LF did not give one line break -- disk=%r" % disk


def test_a_big_paste_is_not_drawn_after_every_character(tmp_path):
    """A paste of many lines costs the terminal a few pictures of the window,
    not one per character: what the editor writes while it streams in is a
    few bytes per pasted byte, the status row shows the cursor at its end,
    and every byte is in the file."""
    text = "".join("line %05d abcdefghijklmnopqrstuvwxyz\n" % i for i in range(PASTE_LINES))
    position = " %d:1 " % (PASTE_LINES + 1)
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        before = len(s.raw)
        s.key(PASTE_BEG + text + PASTE_END, delay=0.5)
        assert wait_screen(s, position, 60), "the status row never showed the cursor at the paste's end"
        written = len(s.raw) - before
        s.save()
        disk = s.text()
    assert disk.startswith(text), "the file lacks pasted bytes: %d of %d" % (len(disk), len(text))
    assert written <= PASTE_PAINT_BYTES_PER_BYTE * len(text), \
        "the editor wrote %d bytes to the terminal for %d pasted: %.1f per byte" % (
            written, len(text), written / len(text))


# A showing of the screen puts the terminal's cursor in its place.  When the
# editor made one for each pasted byte, the cursor went one cell to the right on
# the wire for each, and the showings were two thirds of the work of a paste.
CURSOR_RIGHT = re.compile(rb"\x1b\[C")
PASTED_BYTES_PER_MOVE = 20


def test_a_big_paste_does_not_show_the_screen_for_every_character(tmp_path):
    text = "".join("line %05d abcdefghijklmnopqrstuvwxyz\n" % i for i in range(PASTE_LINES))
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        before = len(s.raw)
        s.key(PASTE_BEG + text + PASTE_END, delay=0.5)
        assert wait_screen(s, " %d:1 " % (PASTE_LINES + 1), 60), "the cursor never came to the paste's end"
        moves = len(CURSOR_RIGHT.findall(bytes(s.raw[before:])))
    assert moves <= len(text) / PASTED_BYTES_PER_MOVE, \
        "the cursor was moved %d times for %d pasted bytes" % (moves, len(text))


CTRL_U = "\x15"
CTRL_R = "\x12"

# The shapes of text a paste brings, each saved as the editor saved it before
# the paste was drawn as it comes and made one Undo: the pasted bytes with
# CR LF as one line break, no auto-indent added to a pasted line (in a C file
# too, see PASTE_C_SHAPES), and the final line break the file gets.
PASTE_SHAPES = [
    "alpha beta\ngamma delta\nepsilon\n",
    "one\r\ntwo\r\n\r\nthree\r\n",
    "\tindented with a tab\n\t\tdeeper\nback\n",
    "    four spaces\n  two\nnone\n",
    "int main(void)\n{\n    if (x) {\n        y();\n    }\n    return 0;\n}\n",
    "no final newline",
    "\n\n\nblank lines first\n\n\n",
    "caf\u00e9 \u00fcber \u4e2d\u6587 \U0001f600 end\n",
    "x" * 300 + "\nshort\n",
    "tab\tin the\tmiddle\n   trailing spaces   \n",
]


def test_a_paste_of_each_shape_is_in_the_file_byte_for_byte(tmp_path):
    saved = []
    for i, text in enumerate(PASTE_SHAPES):
        folder = tmp_path / ("shape%d" % i)
        folder.mkdir()
        with WpeSession(str(folder), "", filename="t.txt") as s:
            s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
            s.save()
            saved.append(s.text())
    want = [t.replace("\r\n", "\n") + "\n" for t in PASTE_SHAPES]
    assert saved == want


DOWN = ESC + "[B"
HOME = ESC + "[H"
SHIFT_RIGHT = ESC + "[1;2C"
INSERT = ESC + "[2~"

# (what the window holds, keys typed before the paste, the paste, the file
# after it): each as the editor saved it before a paste was drawn as it comes.
PASTE_PLACES = [
    # Shift-Right over "two": the paste goes in at the cursor
    ("one\ntwo\nthree\n", [DOWN, HOME, SHIFT_RIGHT, SHIFT_RIGHT, SHIFT_RIGHT], "XY\nZ",
     "one\ntwoXY\nZ\nthree\n"),
    # overwrite mode: each pasted character takes the place of one
    ("abcdefghij\n", [INSERT, HOME], "XYZ", "XYZdefghij\n"),
    # ... and a pasted line break ends the overwriting
    ("abcdefghij\n", [INSERT, HOME], "XY\nZ", "XY\nZdefghij\n"),
    # ... a letter past ASCII goes in front, and those behind it still overwrite
    ("abcdefghij\n", [INSERT, HOME], "\u00e9XY", "\u00e9XYcdefghij\n"),
    # a long paste after a selection
    ("one\ntwo\nthree\n", [DOWN, HOME, SHIFT_RIGHT, SHIFT_RIGHT, SHIFT_RIGHT],
     "".join("p%02d\n" % i for i in range(40)),
     "one\ntwo" + "".join("p%02d\n" % i for i in range(40)) + "\nthree\n"),
]


def test_a_paste_goes_in_as_before_over_a_selection_and_in_overwrite_mode(tmp_path):
    saved = []
    for i, (seed, keys, text, _want) in enumerate(PASTE_PLACES):
        folder = tmp_path / ("place%d" % i)
        folder.mkdir()
        with WpeSession(str(folder), seed, filename="t.txt") as s:
            for key in keys:
                s.key(key, delay=0.3)
            s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
            s.save()
            saved.append(s.text())
    assert saved == [want for (_s, _k, _t, want) in PASTE_PLACES]


PASTE_MIDDLE_SEED = "first line\nsecond line\nthird line\n"


def test_a_paste_is_undone_and_redone_byte_for_byte_in_each_place_and_shape(tmp_path):
    """The paste's keys are one record, so Ctrl-U gives the file back as it
    was and Ctrl-R as the paste left it, whatever the text and wherever it
    went in: the middle of a text, over a selection, in overwrite mode."""
    cases = [(PASTE_MIDDLE_SEED, [DOWN, HOME, ESC + "[C"], text) for text in PASTE_SHAPES]
    cases += [(seed, keys, text) for (seed, keys, text, _want) in PASTE_PLACES]
    wrong = []
    for i, (seed, keys, text) in enumerate(cases):
        folder = tmp_path / ("case%d" % i)
        folder.mkdir()
        with WpeSession(str(folder), seed, filename="t.txt") as s:
            for key in keys:
                s.key(key, delay=0.3)
            s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
            s.save()
            pasted = s.text()
            s.key(CTRL_U, delay=0.8)
            s.save()
            undone = s.text()
            s.key(CTRL_R, delay=0.8)
            s.save()
            redone = s.text()
        if undone != seed or redone != pasted:
            wrong.append((i, undone, redone))
    assert not wrong, "Ctrl-U or Ctrl-R gave other bytes: %r" % wrong[:2]


# A C file indents a new line by itself and a Tab aligns it; text pasted into
# it goes in as it is, with no second indent on top of its own.
PASTE_C_SHAPES = [
    "int f(void)\n{\n    a;\n    b;\n}\n",
    "int f(void)\n{\n\ta;\n\t\tb;\n}\n",
    "if (x) {\n        y();\n}\n",
]


def test_a_paste_into_a_c_file_is_not_indented_on_top_of_its_own(tmp_path):
    saved = []
    for i, text in enumerate(PASTE_C_SHAPES):
        folder = tmp_path / ("c%d" % i)
        folder.mkdir()
        with WpeSession(str(folder), "", filename="t.c") as s:
            s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
            s.save()
            saved.append(s.text())
    assert saved == [t + "\n" for t in PASTE_C_SHAPES]


FIRST_PASTE = "one two\nthree\n"
SECOND_PASTE = "four five\nsix\n"


def test_two_pastes_that_come_together_are_two_steps(tmp_path):
    """Both pastes in one write: one Ctrl-U takes the second back and the
    next the first, whole, as when they come in two writes."""
    both = PASTE_BEG + FIRST_PASTE + PASTE_END + PASTE_BEG + SECOND_PASTE + PASTE_END
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(both, delay=1.0)
        s.key(CTRL_U, delay=0.8)
        s.save()
        after_one = s.text()
        s.key(CTRL_U, delay=0.8)
        s.save()
        after_two = s.text()
    assert after_one == FIRST_PASTE + "\n", "one Ctrl-U left %r" % after_one
    assert after_two.strip() == "", "two Ctrl-U left %r" % after_two


def test_three_pastes_that_come_together_are_three_steps(tmp_path):
    """Three pastes in one write: each Ctrl-U takes back one paste, the last
    first; the end of a kept paste ends its step, so what is still kept
    after it belongs to the next paste."""
    third = "seven\n"
    everything = (PASTE_BEG + FIRST_PASTE + PASTE_END + PASTE_BEG + SECOND_PASTE + PASTE_END +
                  PASTE_BEG + third + PASTE_END)
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(everything, delay=1.0)
        seen = []
        for _ in range(3):
            s.key(CTRL_U, delay=0.8)
            s.save()
            seen.append(s.text())
    assert seen[0] == FIRST_PASTE + SECOND_PASTE + "\n", seen[0]
    assert seen[1] == FIRST_PASTE + "\n", seen[1]
    assert seen[2].strip() == "", seen[2]


def test_two_pastes_cut_at_any_byte_are_two_steps(tmp_path):
    both = PASTE_BEG + FIRST_PASTE + PASTE_END + PASTE_BEG + SECOND_PASTE + PASTE_END
    for i, cut in enumerate((3, 9, len(PASTE_BEG) + len(FIRST_PASTE) + 2, len(both) - 4)):
        folder = tmp_path / ("cut%d" % i)
        folder.mkdir()
        with WpeSession(str(folder), "", filename="t.txt") as s:
            s.key(both[:cut], delay=0.01)   # a terminal's reads come a few ms apart
            s.key(both[cut:], delay=1.0)
            s.key(CTRL_U, delay=0.8)
            s.save()
            after_one = s.text()
            s.key(CTRL_U, delay=0.8)
            s.save()
            after_two = s.text()
        assert after_one == FIRST_PASTE + "\n", "cut %d: one Ctrl-U left %r" % (cut, after_one)
        assert after_two.strip() == "", "cut %d: two Ctrl-U left %r" % (cut, after_two)


# What comes inside a bracketed paste is text and never a command: the bytes
# a key or a chord sends, and a control byte, go into the file as they came.
# (pasted, the file after it)
PASTE_NO_COMMANDS = [
    ("abc\x15def", "abc\x15def\n"),                   # Ctrl-U: it undid the paste so far
    ("x\ny\x1b[Az", "x\ny\x1b[Az\n"),                 # Esc [ A, the Up arrow
    ("a\x0b\x18b", "a\x0b\x18b\n"),                   # Ctrl-K Ctrl-X
    ("a\x1bxb", "a\x1bxb\n"),                         # Esc x, Alt-X
    ("a\x1bOPb", "a\x1bOPb\n"),                       # Esc O P, F1
    ("a\x1b[11~b", "a\x1b[11~b\n"),                   # Esc [ 1 1 ~, F1 on the console
    ("a\x1b[<0;5;5Mb", "a\x1b[<0;5;5Mb\n"),           # a mouse report
    ("ab\x1b", "ab\x1b\n"),                           # an Esc as the last byte before the end mark
    ("a\x7fb", "a\x7fb\n"),                           # DEL, which a typed Backspace sends
    ("a\x1b[20;5mred\x1b[0m", "a\x1b[20;5mred\x1b[0m\n"),   # a log's colour codes, whole
    ("a\x1b[200~b", "a\x1b[200~b\n"),                 # the start mark inside a paste
    ("a\x1b[201b", "a\x1b[201b\n"),                   # most of the end mark
]


def test_a_pasted_command_is_text_in_the_window(tmp_path):
    saved = []
    for i, (text, _want) in enumerate(PASTE_NO_COMMANDS):
        folder = tmp_path / ("cmd%d" % i)
        folder.mkdir()
        with WpeSession(str(folder), "", filename="t.txt") as s:
            s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
            s.save()
            saved.append(s.text())
    assert saved == [want for (_t, want) in PASTE_NO_COMMANDS]


def test_a_key_typed_between_two_pastes_is_a_typed_key(tmp_path):
    """A Ctrl-U or a Backspace typed after a paste, with the next paste
    already coming in the same write, is a key and not text."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "one" + PASTE_END + "\x15" + PASTE_BEG + "two" + PASTE_END, delay=1.0)
        s.save()
        undone = s.text()
    (tmp_path / "bs").mkdir()
    with WpeSession(str(tmp_path / "bs"), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "one" + PASTE_END + "\x7f" + PASTE_BEG + "two" + PASTE_END, delay=1.0)
        s.save()
        erased = s.text()
    assert undone == "two\n", undone
    assert erased == "ontwo\n", erased


def test_a_key_that_comes_in_two_pieces_behind_a_paste_is_one_key(tmp_path):
    """A Left arrow whose bytes come 5 ms apart right behind a paste's end is
    one Left, not a "D" in the text; and the start mark of a second paste cut
    the same way still opens a paste, whose text and line breaks go in as text
    in one step."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "one" + PASTE_END + "\x1b[", delay=0.005)
        s.key("DX", delay=0.8)
        s.save()
        arrow = s.text()
    (tmp_path / "second").mkdir()
    with WpeSession(str(tmp_path / "second"), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "one" + PASTE_END + "\x1b[", delay=0.005)
        s.key("200~two\nthree" + PASTE_END, delay=1.0)
        s.key(CTRL_U, delay=0.8)
        s.save()
        undone = s.text()
    (tmp_path / "behind_esc").mkdir()
    with WpeSession(str(tmp_path / "behind_esc"), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "one" + PASTE_END + "\x1b", delay=0.005)
        s.key("[200~two\nthree" + PASTE_END, delay=1.0)
        s.key(CTRL_U, delay=0.8)
        s.save()
        undone_after_esc = s.text()
    assert arrow == "onXe\n", arrow
    assert undone == "one\n", undone
    assert undone_after_esc == "one\n", undone_after_esc


def test_a_paste_whose_start_mark_a_slow_line_cuts_behind_its_esc_is_text(tmp_path):
    """The rest of the mark comes 100 ms behind its Esc, when the Esc has been
    taken for the key: the pasted text still goes in as text, its line breaks
    too, and one undo takes it out again."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key("one" + "\x1b", delay=0)
        s.pause_at_his_pace(0.1)
        s.key("[200~two\nthree" + PASTE_END, delay=1.0)
        s.save()
        pasted = s.text()
        s.key(CTRL_U, delay=0.8)
        s.save()
        undone = s.text()
    assert pasted == "onetwo\nthree\n", pasted
    assert undone == "one\n", undone


def test_an_end_mark_cut_in_two_still_ends_the_paste(tmp_path):
    """The end mark arrives in two reads a few milliseconds apart: the paste
    ends there, the Esc that begins it is not text, and the next letter typed
    is a typed key."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "ab" + PASTE_END[:2], delay=0.01)
        s.key(PASTE_END[2:] + "Z", delay=0.8)
        s.save()
        saved = s.text()
    assert saved == "abZ\n", saved


def test_a_pasted_command_is_left_out_of_a_dialog_field(tmp_path):
    """A field cannot hold a control byte: the Ctrl-U and the Esc of
    the paste are left out, the rest is the field's text, the dialog stays
    open, and the field says what the paste brought."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.menu(ALT.SEARCH, "r")                       # Replace: the Find field is active
        s.key(PASTE_BEG + "abc\x15def\x1b[Ag" + PASTE_END, delay=0.8)
        shown = "\n".join(s.display())
    assert "abcdef[Ag" in shown, shown
    assert "Replace" in shown, "the dialog was closed by the paste:\n" + shown


def test_a_nul_in_a_paste_is_left_out_and_said(tmp_path):
    """No row can hold a NUL: it is left out of the text, and the status row
    says one control byte of the paste was left out."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + "a\x00b" + PASTE_END, delay=1.0)
        said = wait_screen(s, "1 control byte of the paste left out", 20)
        s.save()
        saved = s.text()
    assert saved == "ab\n", saved
    assert said, "the status row did not say a byte was left out"


def test_one_ctrl_u_takes_a_whole_paste_back_and_ctrl_r_puts_it_again(tmp_path):
    """A paste is one Undo step: one Ctrl-U empties the window of it, one
    Ctrl-R brings all of it back (it was one letter a key)."""
    text = "".join("line %03d\n" % i for i in range(60))
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
        s.key(CTRL_U, delay=1.0)
        s.save()
        after_undo = s.text()
        s.key(CTRL_R, delay=1.0)
        s.save()
        after_redo = s.text()
    assert after_undo.strip() == "", "one Ctrl-U left %r" % after_undo[:80]
    assert after_redo.startswith(text), "one Ctrl-R did not give the paste back: %r" % after_redo[:80]


# The terminal gives pasted text a byte at a time, and each character through
# the whole key loop took eleven seconds for two megabytes.  What has arrived
# goes in by the stretch; the editor's trace says each one.
STRETCH = re.compile(r"paste stretch (\d+)")
STRETCH_LINES = 200


def test_the_plain_text_of_a_paste_goes_in_by_the_stretch(tmp_path):
    text = "".join("line %05d abcdefghijklmnopqrstuvwxyz\n" % i for i in range(STRETCH_LINES))
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as s:
        s.key(PASTE_BEG + text + PASTE_END, delay=0.5)
        assert wait_screen(s, " %d:1 " % (STRETCH_LINES + 1), 60), "the cursor never came to the paste's end"
        s.save()
        disk = s.text()
    stretches = [int(n) for n in STRETCH.findall(trace.read_text(errors="replace"))]
    assert disk.startswith(text), "the file lacks pasted bytes: %d of %d" % (len(disk), len(text))
    assert len(stretches) <= len(text) / 8, "the paste went in %d times for %d bytes" % (len(stretches), len(text))
    assert sum(stretches) >= 0.9 * len(text) - STRETCH_LINES, \
        "only %d of %d pasted bytes went in by the stretch" % (sum(stretches), len(text))


# Stretches meet the right margin in other places than single keys do; the rows
# must still be the ones the file has when it is opened again.
PARAGRAPH = "the quick brown fox jumps over the lazy dog "
WRAPPED_PASTES = [
    PARAGRAPH * 20,
    "x" * 500 + " tail",
    "é中 " * 150,
    "well-known-and-hyphen-rich-" * 15,
    " " * 200 + "a\t" + "b " * 200 + "\r\nlast",
]


@pytest.mark.parametrize("pasted", WRAPPED_PASTES)
def test_a_paste_into_a_paragraph_wraps_as_the_file_opens(tmp_path, pasted):
    seed = PARAGRAPH * 4 + "\ntail\n"
    first = tmp_path / "pasted"
    first.mkdir()
    with EditSession(str(first), seed) as s:
        for key in [DOWN, ESC + "OC", ESC + "OC"]:
            s.send([key])
        data = (PASTE_BEG + pasted + PASTE_END).encode()
        s.reader.dumps.clear()
        for at in range(0, len(data), 512):
            os.write(s.master_fd, data[at:at + 512])
            s.read_quiet(0.05, 0.05)
        s.read_quiet(0.5, 0.5)
        shown = s.reader.dumps[-1].win
        rows, disk = shown.text_rows(), shown.disk()
    again = tmp_path / "again"
    again.mkdir()
    with EditSession(str(again), disk.decode()) as s:
        assert s.last.win.text_rows() == rows


# A line longer than the window is scrolled sideways as it comes in.  Where the
# view lands depends on the places it moved at, so a stretch must not pass one.
def test_a_long_pasted_line_leaves_the_view_where_typing_it_does(tmp_path):
    line = "well-known-and-hyphen-rich-" * 30
    views = []
    for how in ("typed", "pasted"):
        home = tmp_path / how
        home.mkdir()
        with EditSession(str(home), PARAGRAPH + "\ntail\n") as s:
            for key in [DOWN, ESC + "OC", ESC + "OC"]:
                s.send([key])
            if how == "typed":
                s.send(list(line))
            else:
                s.reader.dumps.clear()
                os.write(s.master_fd, (PASTE_BEG + line + PASTE_END).encode())
                s.read_quiet(1.0, 0.5)
            w = s.reader.dumps[-1].win if how == "pasted" else s.last.win
            views.append((w.text_rows(), w.cursor, w.view))
    assert views[1] == views[0]


def test_a_paste_that_stalls_shows_the_text_it_has(tmp_path):
    """The window shows the text as it comes: a paste that stops after its
    first lines, with no end mark yet, has them on the screen, and the status
    row says the paste is not finished."""
    text = "".join("line %03d\n" % i for i in range(20))
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text, delay=0.5)
        assert wait_screen(s, " 21:1 ", 20), "the status row does not show the cursor after the pasted lines"
        assert wait_screen(s, "Paste not finished", 20), "the status row never said the paste is not finished"
        s.key(PASTE_END, delay=0.5)
