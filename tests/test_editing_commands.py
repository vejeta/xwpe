"""Editing commands that must leave the text alone, or change it once.

Terminal layer.  Each row drives the keys a user presses and checks what the
user then sees: the file on disk (saved with F2, or the clipboard pasted into
a file that can be saved) and the window on the screen.

- A window the user cannot change -- a file opened read-only (0444) and the
  clipboard viewer (Alt-Y) -- keeps its text through every command that
  edits a block or a line (Ctrl-K I, U, D, F; Ctrl-O B, L, U, M, H, E;
  Search > Replace), and the status row says why.
- At the end of the text Ctrl-T deletes nothing and Ctrl-Right stays.
- The ten markers Ctrl-K 0-9 / Ctrl-O 0-9 each keep their own place.
- Ctrl-O E (the help file's end-of-page mark) is one Undo step.
"""
import os
import re

import pytest

from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen
from edit_model.oracle import EditSession
from edit_model import keymap

CTRL_K = "\x0b"
CTRL_O = "\x0f"
CTRL_U = "\x15"
CTRL_R = "\x12"
CTRL_T = "\x14"
CTRL_C = "\x03"          # Edit > Copy
CTRL_V = "\x16"          # Edit > Paste
CTRL_W = "\x17"          # close the window
ALT_Y = "\033y"          # Show Buffer: the clipboard viewer
ALT_1 = "\0331"          # window 1
ALT_N = "\033n"
ALT_P = "\033p"
ALT_A = "\033a"
DOWN = "\033[B"
UP = "\033[A"
RIGHT = "\033[C"
CTRL_RIGHT = "\033[1;5C"
HOME = "\033OH"
END = "\033OF"
ENTER = "\r"
F2 = "\033OQ"
F2_KEY = F2              # Save
INSERT_KEY = "\033[2~"   # Insert: typing overwrites
F3 = "\033OR"            # File > Open: the File Manager
HFE = "\x06"             # the help file's end-of-page mark (Ctrl-F)
HBG = "\x01"             # the help file's button start (Ctrl-A)
READ_ONLY_SAID = "Read-only"

# The text every command below works on.  Its first line holds a help mark
# for Ctrl-O L to delete; the second is indented for Ctrl-K U and the
# beautifiers; "two" is what Replace changes.
LOCK_SEED = "o" + HBG + "ne\n  two\nthree\n"
LOCK_WORDS = ("ne", "two", "three")

MARK_ALL = (CTRL_K, "x")
# The commands below that open a dialog first (Ctrl-K D: Change Case).
ASKS_FIRST = ("ctrl-k-d",)
# A block of the first two characters of the first line, for the help-file
# marks Ctrl-O U, M and H, which take a block inside one line.
MARK_IN_LINE = (HOME, CTRL_K, "b", RIGHT, RIGHT, CTRL_K, "k")

# Each command a locked window must refuse, with the keys that make it change
# the text of a window the user can change.
LOCK_COMMANDS = {
    "ctrl-k-i": MARK_ALL + (CTRL_K, "i"),
    "ctrl-k-u": MARK_ALL + (CTRL_K, "u"),
    "ctrl-k-d": MARK_ALL + (CTRL_K, "d"),
    "ctrl-k-f": MARK_ALL + (CTRL_K, "f"),
    "ctrl-o-b": (CTRL_O, "b", ENTER),
    "ctrl-o-l": (HOME, CTRL_O, "l"),
    "ctrl-o-u": MARK_IN_LINE + (CTRL_O, "u"),
    "ctrl-o-m": MARK_IN_LINE + (CTRL_O, "m"),
    "ctrl-o-h": MARK_IN_LINE + (CTRL_O, "h"),
    "ctrl-o-e": (CTRL_O, "e"),
    "replace": (ALT.SEARCH, "r", "two", ALT_N, "TWO", ALT_P, ALT_A, ENTER),
}
# Replace is refused before its dialog, so in a locked window the keys that
# fill the dialog in are never sent: after the refusal they would be keys of
# the window.  Every other command is sent whole.
LOCKED_KEYS = dict(LOCK_COMMANDS, replace=(ALT.SEARCH, "r"))


def _keys(s, keys, delay=0.3):
    """Send @keys; return whether the screen said the window is read-only
    after any of them (a box that closes on the last key may say it)."""
    said = False
    for k in keys:
        s.key(k, delay=delay)
        said = said or _status_says_read_only(s)
    s._drain(0.6)
    return said or _status_says_read_only(s)


def _text_rows(s):
    """The rows of the screen that show the seed's text, with their place,
    without the scroll bar on the right, which moves with the cursor."""
    return [(i, row[:-1].rstrip()) for i, row in enumerate(s.display(drain=0.3))
            if any(w in row for w in LOCK_WORDS)]


def _status_says_read_only(s):
    return READ_ONLY_SAID in "\n".join(s.display(drain=0.2))


def _open_read_only(s, tmp_path, name="ro.c"):
    """Open a 0444 file from the File Manager, over the writable window."""
    path = os.path.join(str(tmp_path), name)
    with open(path, "w") as fh:
        fh.write(LOCK_SEED)
    os.chmod(path, 0o444)
    s.key(F3, delay=1.0)
    s.key(name, delay=0.4)
    s.key(ENTER, delay=1.0)
    assert any(name in row for row in s.display(drain=0.3)[:3]), \
        "the read-only file did not open:\n" + "\n".join(s.display())
    return path


def _clipboard_on_disk(s):
    """Paste the clipboard into the writable window and save: its text."""
    s.key(CTRL_V, delay=0.8)
    return s.saved_text(F2)


@pytest.mark.parametrize("command", sorted(LOCK_COMMANDS))
def test_each_lock_command_changes_a_window_the_user_can_change(tmp_path, command):
    """The keys each row below sends do change the text of an ordinary
    file, so a row that sees no change in a locked window tests a refusal,
    not keys that do nothing."""
    with WpeSession(str(tmp_path), LOCK_SEED) as s:
        before = _text_rows(s)
        _keys(s, LOCK_COMMANDS[command])
        # A command that opens a dialog changes nothing until it is
        # answered, so F2 reaches the dialog and writes nothing.
        saved = s.saved_text(F2, lands=command not in ASKS_FIRST)
        assert saved != LOCK_SEED or _text_rows(s) != before, \
            "%s changed nothing in a writable file:\n%s" % (command, "\n".join(s.display()))
        assert s.alive(), "wpe died"


@pytest.mark.parametrize("command", sorted(LOCK_COMMANDS))
def test_a_read_only_file_keeps_its_text_through_each_command(tmp_path, command):
    """A file opened read-only: each block and line command leaves its text
    as it was, the window does not read as changed, and the status row says
    the window is read-only.  Copied out and pasted into a writable file,
    the text is the file's own."""
    with WpeSession(str(tmp_path), "") as s:
        path = _open_read_only(s, tmp_path)
        before = _text_rows(s)
        said = _keys(s, LOCKED_KEYS[command])
        assert _text_rows(s) == before, \
            "%s changed a read-only window:\n%s" % (command, "\n".join(s.display()))
        assert said, \
            "%s was refused without a word:\n%s" % (command, "\n".join(s.display()))
        _keys(s, MARK_ALL + (CTRL_C,))
        s.key(ALT_1, delay=0.8)                     # back to the writable t.c
        assert _clipboard_on_disk(s) == LOCK_SEED, \
            "after %s the read-only window held %r" % (command, s.text())
        with open(path) as fh:
            assert fh.read() == LOCK_SEED, "the read-only file changed on disk"
        assert s.alive(), "wpe died"


@pytest.mark.parametrize("command", sorted(LOCK_COMMANDS))
def test_the_clipboard_viewer_keeps_its_text_through_each_command(tmp_path, command):
    """The clipboard shown with Alt-Y: each block and line command leaves
    what was copied as it was, and the status row says the viewer is
    read-only; pasted afterwards, the clipboard gives the copied text."""
    copied = LOCK_SEED.rstrip("\n")
    with WpeSession(str(tmp_path), LOCK_SEED) as s:
        _keys(s, MARK_ALL + (CTRL_C,))
        s.key(ALT_Y, delay=0.8)
        assert " Buffer " in "\n".join(s.display()), "Alt-Y did not show the clipboard"
        _keys(s, (UP,) * LOCK_SEED.count("\n") + (HOME,))   # the viewer opens at the end
        before = _text_rows(s)
        said = _keys(s, LOCKED_KEYS[command])
        assert _text_rows(s) == before, \
            "%s changed the clipboard viewer:\n%s" % (command, "\n".join(s.display()))
        assert said, \
            "%s was refused without a word:\n%s" % (command, "\n".join(s.display()))
        _keys(s, MARK_ALL)                          # Paste takes what the viewer marks
        s.key(CTRL_W, delay=0.8)
        assert _clipboard_on_disk(s) == copied + LOCK_SEED, \
            "after %s the clipboard held %r" % (command, s.text())
        assert s.alive(), "wpe died"


END_SEED = "one\ntwo\n"


def _to_the_end_of_the_text(s):
    s.key(DOWN, DOWN, delay=0.2)
    s.key(END, delay=0.3)


def test_ctrl_t_at_the_end_of_the_text_deletes_nothing(tmp_path):
    """At the end of the last line Ctrl-T has no word and no line to its
    right: the text keeps its last line break and the cursor stays at the
    end, however often it is pressed, as in the Borland editors."""
    with WpeSession(str(tmp_path), END_SEED) as s:
        _to_the_end_of_the_text(s)
        s.key(CTRL_T, delay=0.5)
        s.key(CTRL_T, delay=0.5)
        saved = s.saved_text(F2)
        assert saved == END_SEED, "Ctrl-T at the end of the text gave %r" % saved
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert saved == "one\ntwoX\n", "the cursor left the end of the text: %r" % saved
        assert s.alive(), "wpe died"


def test_ctrl_t_at_the_end_of_a_line_joins_the_next(tmp_path):
    """Ctrl-T at the end of a line that is not the last joins the next line
    to it, as before."""
    with WpeSession(str(tmp_path), END_SEED) as s:
        s.key(END, delay=0.3)
        s.key(CTRL_T, delay=0.5)
        saved = s.saved_text(F2)
        assert saved == "onetwo\n", "Ctrl-T at the end of the first line gave %r" % saved
        assert s.alive(), "wpe died"


def test_ctrl_right_at_the_end_of_the_text_stays_there(tmp_path):
    """Ctrl-Right at the end of the text has no word to go to: the cursor
    stays, and what is typed next goes at the end."""
    with WpeSession(str(tmp_path), END_SEED) as s:
        _to_the_end_of_the_text(s)
        s.key(CTRL_RIGHT, delay=0.4)
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert saved == "one\ntwoX\n", "after Ctrl-Right, X went to %r" % saved
        assert s.alive(), "wpe died"


MARKER_SEED = "".join("line%d\n" % i for i in range(10))


MARKER_COLUMN = 2


def _set_markers_from_the_last_line_up(s):
    """Marker n on column 2 of line n, the last line's marker 9 set first:
    every later Ctrl-K n moves the cursor and the search mark, so a marker
    that shared memory with them would be lost."""
    for _ in range(9):
        s.key(DOWN, delay=0.1)
    s.key(HOME, RIGHT, RIGHT, delay=0.2)
    for n in "9876543210":
        s.key(CTRL_K, n, delay=0.2)
        s.key(UP, delay=0.1)


@pytest.mark.parametrize("marker", ["0", "5", "9"])
def test_each_marker_keeps_its_own_place(tmp_path, marker):
    """Ctrl-K 0 to Ctrl-K 9 set ten markers, one per line; Ctrl-O <n> goes
    back to marker n, where X is typed: each of the ten is a marker of its
    own, as Borland's ten bookmarks are."""
    line = int(marker)
    want = MARKER_SEED.replace("line%d" % line,
                               ("line%d" % line)[:MARKER_COLUMN] + "X" +
                               ("line%d" % line)[MARKER_COLUMN:], 1)
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _set_markers_from_the_last_line_up(s)
        s.key(CTRL_O, marker, delay=0.4)
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert saved == want, \
            "Ctrl-O %s did not go back to marker %s: %r" % (marker, marker, saved)
        assert s.alive(), "wpe died"


MARKED_LINE = 5          # the line the marker rows set marker 1 on, at MARKER_COLUMN
CTRL_Y = "\x19"          # delete the line
BACKSPACE = "\x7f"


def _marker_one_on_its_line(s):
    """Marker 1 on column 2 of line 5; the cursor goes back to the top."""
    for _ in range(MARKED_LINE):
        s.key(DOWN, delay=0.1)
    s.key(HOME, RIGHT, RIGHT, delay=0.2)
    s.key(CTRL_K, "1", delay=0.2)
    for _ in range(MARKED_LINE):
        s.key(UP, delay=0.1)
    s.key(HOME, delay=0.2)


def _x_at_marker_one(s):
    """Go to marker 1, type X there and give the file the editor writes."""
    s.key(CTRL_O, "1", delay=0.4)
    s.key("X", delay=0.4)
    return s.saved_text(F2)


def _marked_line_with_x(prefix=""):
    """MARKER_SEED with X typed on column 2 of the marked line."""
    text = "line%d" % MARKED_LINE
    return MARKER_SEED.replace(text, prefix + text[:MARKER_COLUMN] + "X" + text[MARKER_COLUMN:], 1)


# @scenario SC-markers-follow-01
def test_a_marker_follows_its_text_when_lines_are_put_in_above(tmp_path):
    """Two lines put in above the marked line: Ctrl-O goes to the same
    character of the same line, not to the row number it had."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        s.key(ENTER, ENTER, delay=0.3)
        saved = _x_at_marker_one(s)
        assert saved == "\n\n" + _marked_line_with_x(), \
            "marker 1 stayed on its row after two lines went in above: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_follows_its_text_when_a_line_is_deleted_above(tmp_path):
    """The first line deleted: the marked line moved up and so did the marker."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        s.key(CTRL_Y, delay=0.3)
        saved = _x_at_marker_one(s)
        assert saved == _marked_line_with_x().replace("line0\n", "", 1), \
            "marker 1 stayed on its row after a line was deleted above: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_follows_text_typed_before_it_in_its_row(tmp_path):
    """Two letters typed at the start of the marked line: the marker stands on
    the character it stood on, two columns on."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        for _ in range(MARKED_LINE):
            s.key(DOWN, delay=0.1)
        s.key("a", "b", delay=0.2)
        saved = _x_at_marker_one(s)
        assert saved == _marked_line_with_x("ab"), \
            "marker 1 stayed on its column after letters went in before it: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_whose_line_is_deleted_stands_where_the_text_was(tmp_path):
    """The marked line deleted: the marker stands at the start of the line that
    took its place, and Undo brings it back to the character it was on."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        for _ in range(MARKED_LINE):
            s.key(DOWN, delay=0.1)
        s.key(CTRL_Y, delay=0.3)
        s.key(CTRL_O, "1", delay=0.4)
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert saved == MARKER_SEED.replace("line5\n", "", 1).replace("line6", "Xline6", 1), \
            "the marker did not stand where the deleted text was: %r" % saved
        s.key(CTRL_U, delay=0.6)           # the X
        s.key(CTRL_U, delay=0.6)           # the deleted line
        saved = _x_at_marker_one(s)
        assert saved == _marked_line_with_x(), \
            "Ctrl-U did not bring the marker back to its character: %r" % saved


SHIFT_RIGHT = "\033[1;2C"

BEAUTIFY_SEED = "int main(){\nint a=1;\nif(a){\nreturn 0;\n}\nreturn 1;\n}\n"
BEAUTIFIED_LINE = "\t     int a=1;\n"           # what Beautify makes of the second line


# @scenario SC-markers-follow-01
def test_a_marker_follows_its_text_through_beautify(tmp_path):
    """Run > Beautify puts six blanks in front of the second line: marker 1,
    set on its "a", stays on the "a"."""
    from test_row_readers import _beautify, _saved_after
    with WpeSession(str(tmp_path), BEAUTIFY_SEED, filename="t.c") as s:
        s.key(DOWN, HOME, RIGHT, RIGHT, RIGHT, RIGHT, delay=0.2)    # on the a of "int a=1;"
        s.key(CTRL_K, "1", delay=0.2)
        _beautify(s)
        _saved_after(s)
        s.key(CTRL_O, "1", delay=0.4)
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert BEAUTIFIED_LINE.replace("int a", "int Xa") in saved, \
            "marker 1 did not stay on the a through Beautify: %r" % saved


# @scenario SC-markers-follow-01
@requires("enable-ai")
def test_a_marker_follows_its_text_through_the_assistants_edit(tmp_path):
    """The assistant's accepted edit puts two lines in above the marker's line:
    marker 1, set on the c of the third line, stays on that c."""
    orig = "int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\n"
    new = "int x0;\nint x1;\n" + orig
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": new,
           "XWPE_AI_TRACE": str(tmp_path / "e.trace")}
    with WpeSession(str(tmp_path), orig, env_extra=env, filename="t.c") as s:
        s.key(DOWN, DOWN, HOME, RIGHT, RIGHT, RIGHT, RIGHT, delay=0.2)   # on the c of "int c = 3;"
        s.key(CTRL_K, "1", delay=0.2)
        s.key(ALT.AI)
        s.key("e")
        s._drain(0.5)
        s.key("put two lines first")
        s.key("\r", delay=0.8)
        assert wait_screen(s, "Proposed change 1/1"), "the edit was not shown"
        s.key("y", delay=0.6)
        s._drain(0.8)
        s.key(CTRL_O, "1", delay=0.4)
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert saved == new.replace("int c", "int Xc", 1), \
            "marker 1 stayed on its row through the assistant's edit: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_follows_its_text_when_a_line_wraps_without_a_new_line(tmp_path):
    """Max. Columns 20: letters typed at the start of a line that has a
    marker on its last word make the row wrap into two rows of one line.  The
    marker stays on its character, not on its column of the first row."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 20\n")
    with WpeSession(str(tmp_path), "aaaa bbbb cccc\nsecond\n", filename="t.txt") as s:
        s.key(HOME, delay=0.2)
        for _ in range(10):
            s.key(RIGHT, delay=0.05)                  # on the first c
        s.key(CTRL_K, "1", delay=0.2)
        s.key(HOME, delay=0.2)
        s.key("x" * 13, delay=0.4)                    # 27 bytes: two rows of one line
        s.key(CTRL_O, "1", delay=0.4)
        s.key("X", delay=0.4)
        saved = s.saved_text(F2)
        assert saved == "xxxxxxxxxxxxxaaaa bbbb Xcccc\nsecond\n", \
            "marker 1 left its character when the line wrapped: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_at_the_place_text_is_typed_goes_behind_the_text(tmp_path):
    """A letter typed on the marker's own character puts the marker behind it:
    the marker stays on the character it was on."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        for _ in range(MARKED_LINE):
            s.key(DOWN, delay=0.1)
        s.key(RIGHT, RIGHT, delay=0.1)     # the marker's own column
        s.key("q", delay=0.2)
        saved = _x_at_marker_one(s)
        assert saved == MARKER_SEED.replace("line5", "liqXne5", 1), \
            "marker 1 did not go behind the letter typed on it: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_follows_its_text_when_a_paste_goes_in_before_it(tmp_path):
    """Three letters copied and pasted at the start of the marked line: the
    marker stands on the character it stood on, three columns on."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        for _ in range(MARKED_LINE):
            s.key(DOWN, delay=0.1)
        s.key(SHIFT_RIGHT, SHIFT_RIGHT, SHIFT_RIGHT, delay=0.1)
        s.key(CTRL_C, delay=0.3)
        s.key(HOME, delay=0.2)
        s.key(CTRL_V, delay=0.4)
        saved = _x_at_marker_one(s)
        assert saved == MARKER_SEED.replace("line5", "linliXne5", 1), \
            "marker 1 stayed on its column after a paste went in before it: %r" % saved


# @scenario SC-markers-follow-01
def test_a_marker_follows_its_text_through_a_split_and_a_join(tmp_path):
    """Enter before the marker's column splits the line: the marker goes down
    with its character.  Backspace joins the pieces again: it goes back."""
    with WpeSession(str(tmp_path), MARKER_SEED) as s:
        _marker_one_on_its_line(s)
        for _ in range(MARKED_LINE):
            s.key(DOWN, delay=0.1)
        s.key(RIGHT, delay=0.1)            # column 1, before the marker's column 2
        s.key(ENTER, delay=0.3)
        saved = _x_at_marker_one(s)
        assert saved == MARKER_SEED.replace("line5", "l\niXne5", 1), \
            "marker 1 did not go down with its character in a split: %r" % saved
        s.key(CTRL_U, delay=0.6)           # the X
        s.key(CTRL_U, delay=0.6)           # the split
        saved = _x_at_marker_one(s)
        assert saved == _marked_line_with_x(), \
            "Ctrl-U of a split did not give the marker back: %r" % saved


HELP_SEED = "one\ntwo\nthree\n"


def test_ctrl_o_e_is_one_undo_and_one_redo(tmp_path):
    """Ctrl-O E puts the end-of-page mark on a line of its own above the
    cursor's line; one Ctrl-U takes the line away, one Ctrl-R brings it
    back, and the user's lines stay as they were: a second Ctrl-U has
    nothing left to undo."""
    marked = HFE + "\n" + HELP_SEED
    with WpeSession(str(tmp_path), HELP_SEED, filename="t.txt") as s:
        s.key(CTRL_O, "e", delay=0.5)
        saved = s.saved_text(F2)
        assert saved == marked, "Ctrl-O E gave %r" % saved
        s.key(CTRL_U, delay=0.6)
        saved = s.saved_text(F2)
        assert saved == HELP_SEED, "one Ctrl-U gave %r" % saved
        s.key(CTRL_R, delay=0.6)
        saved = s.saved_text(F2)
        assert saved == marked, "one Ctrl-R gave %r" % saved
        s.key(CTRL_U, delay=0.6)
        s.key(CTRL_U, delay=0.6)
        assert "No more Undo" in s.display()[-1], \
            "a second Ctrl-U found something to undo:\n" + "\n".join(s.display())
        assert "Error" not in "\n".join(s.display()), "the refusal is a line, not a box"
        # the next key acts: no box to close
        saved = s.saved_text(F2)
        assert saved == HELP_SEED, "a second Ctrl-U took the user's text: %r" % saved
        assert s.alive(), "wpe died"


def test_redo_of_ctrl_o_e_leaves_the_cursor_behind_the_mark(tmp_path):
    """Ctrl-R brings the end-of-page mark back with the cursor where Ctrl-O E
    had left it, so the next letter goes to the same place: behind the mark."""
    with WpeSession(str(tmp_path), HELP_SEED, filename="t.txt") as s:
        s.key(CTRL_O, "e", delay=0.5)
        s.key("X", delay=0.5)
        typed = s.saved_text(F2)
        assert typed == HFE + "X\n" + HELP_SEED, "behind the mark: %r" % typed
        s.key(CTRL_U, delay=0.6)
        s.key(CTRL_U, delay=0.6)
        s.key(CTRL_R, delay=0.6)
        s.key("Y", delay=0.5)
        saved = s.saved_text(F2)
        assert saved == HFE + "Y\n" + HELP_SEED, "after one Ctrl-R: %r" % saved


# Ctrl-T on the last word takes the line break with it: a last line of blanks
# with no break, which Tab indents by putting the new blanks in first.
NO_BREAK_SEED = "top {\n   zz\n"
TO_A_LAST_LINE_OF_BLANKS = (DOWN, RIGHT, RIGHT, RIGHT, CTRL_T, HOME)


@pytest.mark.parametrize("key", ["\t"], ids=["tab"])
def test_redo_on_a_last_line_with_no_break_puts_the_cursor_where_the_key_left_it(tmp_path, key):
    """A letter typed after Ctrl-U and Ctrl-R goes where one typed right
    after the key goes."""
    typed = []
    for name, replay in (("key", ()), ("redo", (CTRL_U, CTRL_R))):
        (tmp_path / name).mkdir()
        with WpeSession(str(tmp_path / name), NO_BREAK_SEED, filename="t.c") as s:
            _keys(s, TO_A_LAST_LINE_OF_BLANKS + (key,) + replay + ("X",))
            typed.append(s.saved_text(F2))
    assert typed[1] == typed[0]
    assert typed[0].splitlines()[-1] == "   X"


CTRL_Z = "\x1a"          # delete to the end of the row
# A last line with no line break, one word long: Ctrl-T on it deletes the
# whole row.
LAST_WORD_SEED = "a\n-"


def _saved(s):
    """The file once F2 has written it (the session waits for the write)."""
    return s.saved_text(F2)


# @scenario SC-buffer-01
def test_undo_of_ctrl_t_on_the_last_row_puts_the_row_back(tmp_path):
    """Ctrl-T on the only word of the last line takes the line with it;
    Ctrl-U gives the word back on its own line, Ctrl-R takes it again, and
    a second Ctrl-U gives it back once more.  (The file is compared with
    the one the editor writes before any change, since saving ends the
    last line with a line break.)"""
    with WpeSession(str(tmp_path), LAST_WORD_SEED, filename="t.txt") as s:
        original = _saved(s)
        s.key(DOWN, HOME, delay=0.3)
        s.key(CTRL_T, delay=0.5)
        assert _saved(s) == "a\n", "Ctrl-T gave %r" % s.text()
        s.key(CTRL_U, delay=0.6)
        assert _saved(s) == original, "Ctrl-U gave %r" % s.text()
        s.key(CTRL_R, delay=0.6)
        assert _saved(s) == "a\n", "Ctrl-R gave %r" % s.text()
        s.key(CTRL_U, delay=0.6)
        assert _saved(s) == original, "the second Ctrl-U gave %r" % s.text()
        assert s.alive(), "wpe died"


# A line Ctrl-T takes whole, its line break with it.
DASH_LINE_SEED = "a\nb\n-\nz\n"


# @scenario SC-buffer-01
@pytest.mark.parametrize("block_key", ["c", "v"], ids=["copy", "move"])
def test_a_block_marked_by_undo_of_a_line_break_copies_and_undoes_whole(tmp_path, block_key):
    """Ctrl-T on a line of one character takes it and its line break;
    Ctrl-U gives both back and marks them.  Ctrl-K C (or Ctrl-K V) of that
    block two lines up, then Ctrl-U: the file is as it was, no line lost."""
    with WpeSession(str(tmp_path), DASH_LINE_SEED, filename="t.txt") as s:
        s.key(DOWN, DOWN, HOME, delay=0.3)
        s.key(CTRL_T, delay=0.5)
        assert _saved(s) == "a\nb\nz\n", "Ctrl-T gave %r" % s.text()
        s.key(CTRL_U, delay=0.6)
        assert _saved(s) == DASH_LINE_SEED, "Ctrl-U gave %r" % s.text()
        s.key(UP, UP, delay=0.3)
        s.key(CTRL_K, block_key, delay=0.6)
        s.key(CTRL_U, delay=0.6)
        assert _saved(s) == DASH_LINE_SEED, \
            "Ctrl-U of Ctrl-K %s gave %r" % (block_key.upper(), s.text())
        assert s.alive(), "wpe died"


# @scenario SC-buffer-01
def test_undo_of_a_line_break_marks_up_to_the_start_of_the_next_row(tmp_path):
    """The block Ctrl-U marks around a line it gave back ends at the start
    of the next row, never past the end of the line's own row."""
    with EditSession(str(tmp_path), DASH_LINE_SEED, filename="t.txt") as s:
        s.send([DOWN, DOWN, HOME, CTRL_T])
        w = s.send([CTRL_U]).win
    assert w.lines == [("H", b"a"), ("H", b"b"), ("H", b"-"), ("H", b"z")], w.lines
    assert (w.mb, w.me) == ((2, 0), (3, 0)), "the block is %r to %r" % (w.mb, w.me)


def _action_keys(name):
    """The keys of a named action under the default key style."""
    return keymap.keys_for(keymap.STYLE_OLD, name, None)


def _marks_inside_rows(w):
    """No block mark past the end of its row."""
    for y, x in (w.mb, w.me):
        if 0 <= y < len(w.lines):
            assert x <= len(w.lines[y][1]), "mark (%d,%d) past %r" % (y, x, w.lines)


# @scenario SC-buffer-01
@pytest.mark.parametrize("marker", ["help_header", "help_button", "help_highlight"])
def test_a_shift_block_after_overwrite_at_a_line_end_stays_in_its_row(tmp_path, marker):
    """In overwrite mode a character typed at the end of a line goes in; a
    Shift selection from there and Ctrl-O H, U or M on it: every mark stays
    inside its row, the rows keep their shape, and the file saved holds
    every byte the window shows."""
    with EditSession(str(tmp_path), "a\n\n", filename="t.txt") as s:
        s.send([INSERT_KEY, DOWN, " "])
        w = s.send(_action_keys("shift_end")).win
        _marks_inside_rows(w)
        w = s.send(_action_keys(marker)).win
        _marks_inside_rows(w)
        assert w.rows == -1, "Ctrl-O left row %d out of shape: %r" % (w.rows, w.lines)
        shown = w.disk()
        s.send([F2_KEY])
        assert s.disk() == shown, "saved %r, the window showed %r" % (s.disk(), shown)


# Overwrite mode: a typed character replaces the one under the cursor.
WIDE_SEEDS = [("e-acute", "aéb\n", "azb\n"), ("euro", "a€b\n", "azb\n"),
              ("ascii", "axb\n", "azb\n")]


# @scenario SC-buffer-01
@pytest.mark.parametrize("name,seed,edited", WIDE_SEEDS, ids=[c[0] for c in WIDE_SEEDS])
def test_overwrite_replaces_a_whole_character(tmp_path, name, seed, edited):
    """In overwrite mode a letter typed over `é` or `€` replaces the whole
    character, so the line stays valid UTF-8; Ctrl-U gives the character
    back whole, Ctrl-R types over it again."""
    with EditSession(str(tmp_path), seed, filename="t.txt") as s:
        s.send([INSERT_KEY, RIGHT])
        w = s.send(["z"]).win
        assert w.disk() == edited.encode("utf-8"), "typed over: %r" % w.disk()
        assert w.cursor == (0, 2), w.cursor
        assert s.send([CTRL_U]).win.disk() == seed.encode("utf-8")
        assert s.send([CTRL_R]).win.disk() == edited.encode("utf-8")
        assert s.send([CTRL_U]).win.disk() == seed.encode("utf-8")
        s.send([F2_KEY])
        assert s.disk() == seed.encode("utf-8"), "saved %r" % s.disk()


# @scenario SC-buffer-01
def test_ctrl_z_at_the_end_of_a_row_is_no_undo_step(tmp_path):
    """Ctrl-Z at the end of a row has nothing to delete and is no step of
    its own: the Ctrl-U after it takes back the X typed before it, and
    Ctrl-R types it again."""
    seed = "abc\ndef\n"
    with WpeSession(str(tmp_path), seed, filename="t.txt") as s:
        s.key("X", delay=0.4)
        s.key(END, delay=0.3)
        s.key(CTRL_Z, delay=0.5)
        assert _saved(s) == "Xabc\ndef\n", "Ctrl-Z at the end gave %r" % s.text()
        s.key(CTRL_U, delay=0.6)
        assert _saved(s) == seed, "Ctrl-U after Ctrl-Z gave %r" % s.text()
        s.key(CTRL_R, delay=0.6)
        assert _saved(s) == "Xabc\ndef\n", "Ctrl-R gave %r" % s.text()
        assert s.alive(), "wpe died"


# A tab and three blanks: 11 columns of indent with Tabstops 8.
TAB_INDENT_SEED = "\t   x\n"
# Ctrl-K U takes Tabstops / 2 = 4 columns: 7 are left, as blanks.
TAB_INDENT_LEFT = " " * 7 + "x\n"


# @scenario SC-buffer-01
def test_unindent_of_a_tab_and_blanks_leaves_the_columns_as_blanks(tmp_path):
    """Ctrl-K U on a line indented by a tab and three blanks moves it four
    columns left: the tab goes and the columns it held beyond the four come
    back as blanks.  Ctrl-U gives the tab back and Ctrl-R shifts again (the
    shift is still two Ctrl-U today, the deletion and the blanks, until it
    becomes one step: either count is accepted, never a third)."""
    with WpeSession(str(tmp_path), TAB_INDENT_SEED, filename="t.txt") as s:
        s.key(CTRL_K, "l", delay=0.4)
        s.key(CTRL_K, "u", delay=0.5)
        assert _saved(s) == TAB_INDENT_LEFT, "Ctrl-K U gave %r" % s.text()
        assert _replayed_until(s, CTRL_U, TAB_INDENT_SEED) == TAB_INDENT_SEED, \
            "Ctrl-U gave %r" % s.text()
        assert _replayed_until(s, CTRL_R, TAB_INDENT_LEFT) == TAB_INDENT_LEFT, \
            "Ctrl-R gave %r" % s.text()
        assert s.alive(), "wpe died"


# The most Ctrl-U (or Ctrl-R) one shift of Ctrl-K U takes today.
SHIFT_STEPS_MAX = 2


def _replayed_until(s, key, want):
    """Press @key until the saved file reads @want, at most SHIFT_STEPS_MAX
    times; the file as last saved."""
    for _ in range(SHIFT_STEPS_MAX):
        s.key(key, delay=0.6)
        if _saved(s) == want:
            break
    return s.text()


def _cursor_readout(s):
    """The "line:column" the status row of the current window shows."""
    for row in s.display(drain=0.3):
        found = re.search(r"\b(\d+:\d+)\s", row)
        if found and "ro.c" not in row:
            return found.group(1)
    return None


# @scenario SC-buffer-01
def test_backspace_with_auto_indent_in_a_read_only_window_keeps_the_cursor(tmp_path):
    """In a read-only C file Backspace behind the first letter of an
    indented line changes nothing: the text is as it was and the cursor
    stays where it was, never one column to the left."""
    with WpeSession(str(tmp_path), "") as s:
        _open_read_only(s, tmp_path)
        s.key(DOWN, END, delay=0.4)
        before = _cursor_readout(s)
        assert before is not None, "no cursor readout:\n" + "\n".join(s.display())
        rows = _text_rows(s)
        s.key("\x7f", delay=0.5)
        assert _cursor_readout(s) == before, \
            "Backspace moved the cursor of a read-only window:\n" + "\n".join(s.display())
        assert _text_rows(s) == rows, "Backspace changed a read-only window"
        assert s.alive(), "wpe died"
