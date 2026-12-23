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
from wpe_driver import WpeSession, wait_screen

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
