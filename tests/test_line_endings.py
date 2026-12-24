"""A file's line endings and its final line break have one owner (we_lineend.c).

Saving a file changes only the lines the user changed: a CRLF file is saved
CRLF, an LF file LF, a carriage return that is not part of a CR LF break is
a byte of the text (shown ^M) and is written back where it was.  Every row
reads the file's bytes with open(path, "rb"): the driver's text() reads in
text mode and turns CR LF into LF, which hides exactly what these rows test.

The dump's W line carries the buffer's style and whether the file ended on a
line break (eol=lf|crlf final=0|1).
"""
import os
import shutil
import signal
import time

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
from edit_model.oracle import DOWN, ENTER, ESC, F2, HOME, RIGHT, UP, EditSession, alt, ctrl  # noqa: E402
from wpe_driver import XWPE_LIB_DIR  # noqa: E402

BLOCK_READ = [ctrl("k"), "r"]
F1 = "\033OP"
END_WAIT_S = 10          # an editor told to end finishes its emergency save within this


def _folder(tmp_path, name):
    """A folder of its own for one more session of a row: a session's options
    file lives in its folder, and the next one must not read it."""
    path = os.path.join(str(tmp_path), name)
    os.makedirs(path, exist_ok=True)
    return path


def _save_after(tmp_path, seed, keys, filename="t.txt", xwperc=None, answer=None):
    """Open @seed, send @keys, save with F2: the bytes on disk.  The folder
    is the filename's own, so a row may call it again with another options
    file.  @answer is the keys that answer a question the Save asks."""
    folder = _folder(tmp_path, "%s.%s" % (filename, "rc" if xwperc else "plain"))
    with EditSession(folder, seed, filename=filename, xwperc=xwperc) as s:
        s.send(keys)
        s.send([F2])
        if answer:
            s.send(answer)
        return s.disk(filename)


def _window(tmp_path, seed, filename="t.txt", xwperc=None):
    """The dump's window of a file just opened."""
    with EditSession(str(tmp_path), seed, filename=filename, xwperc=xwperc) as s:
        return s.last.win


def _project_options(tmp_path, text):
    """An xwperc in the folder the editor starts in, as a cloned project has."""
    with open(os.path.join(str(tmp_path), "xwperc"), "w") as fh:
        fh.write("[General]\n" + text)


# @scenario SC-line-endings-01
def test_a_crlf_file_is_saved_crlf(tmp_path):
    assert _save_after(tmp_path, b"a\r\nb\r\n", ["x"]) == b"xa\r\nb\r\n"


# @scenario SC-line-endings-02
def test_a_mixed_file_keeps_each_line_as_it_was(tmp_path):
    """One CR LF among bare LFs does not make the file DOS: the lines the
    user did not touch are written as they were read."""
    got = _save_after(tmp_path, b"a\r\nb\nc\r\n", ["x"])
    assert got == b"xa\r\nb\nc\r\n", got


# @scenario SC-line-endings-03
def test_a_lone_carriage_return_is_text(tmp_path):
    """The byte stays in its row, shown ^M, and is written back where it was."""
    with EditSession(str(tmp_path), b"a\rb\n", filename="t.txt") as s:
        shown = "\n".join(s.display())
        s.send(["x"])
        s.send([F2])
        got = s.disk("t.txt")
    assert got == b"xa\rb\n", got
    assert "a^Mb" in shown, shown


# @scenario SC-line-endings-04
def test_the_dump_names_a_crlf_files_style(tmp_path):
    w = _window(tmp_path, b"a\r\nb\r\n")
    assert (w.eol, w.final) == ("crlf", 1)
    w = _window(tmp_path, b"a\nb\n")
    assert (w.eol, w.final) == ("lf", 1)


# @scenario SC-line-endings-05
def test_a_file_without_a_final_break_is_known_and_saved_with_one(tmp_path):
    """The dump says the file had no final break; a save writes one, as the
    editor always has (the option to keep it is the keymap's)."""
    with EditSession(str(tmp_path), b"a\r\nb", filename="t.txt") as s:
        w = s.last.win
        s.send([F2])
        got = s.disk("t.txt")
    assert (w.eol, w.final) == ("crlf", 0)
    assert got == b"a\r\nb\r\n", got


# @scenario SC-line-endings-06
def test_a_zero_byte_file_takes_the_default_style(tmp_path):
    """No line break says nothing of a style: the Data key of the options
    file, the original's way to ask for MS-DOS files, decides."""
    got = _save_after(tmp_path, b"", ["q"], xwperc="[General]\nData : 109\n")
    assert got == b"q\r\n", got
    got = _save_after(tmp_path, b"", ["q"], filename="u.txt")
    assert got == b"q\n", got


# @scenario SC-line-endings-07
def test_a_new_file_takes_the_default_style(tmp_path):
    with EditSession(_folder(tmp_path, "dos"), None, filename="new.txt",
                     xwperc="[General]\nData : 109\n") as s:
        w = s.last.win
        s.send(["q"])
        s.send([F2])
        got = s.disk("new.txt")
    assert w.eol == "crlf"
    assert got == b"q\r\n", got
    got = _save_after(tmp_path, None, ["q"], filename="other.txt")
    assert got == b"q\n", got


# @scenario SC-line-endings-08
def test_a_file_that_has_breaks_keeps_its_own_style_against_the_default(tmp_path):
    got = _save_after(tmp_path, b"a\nb\n", ["q"], xwperc="[General]\nData : 109\n")
    assert got == b"qa\nb\n", got
    got = _save_after(tmp_path, b"a\r\nb\r\n", ["q"], filename="c.txt")
    assert got == b"qa\r\nb\r\n", got


def _block_read(s, name):
    """Block > Read of @name at the cursor."""
    s.send(BLOCK_READ)
    s.send(list(name) + [ENTER])


# @scenario SC-line-endings-09
def test_a_file_read_into_an_lf_file_takes_the_buffers_style(tmp_path):
    with open(os.path.join(str(tmp_path), "r.txt"), "wb") as fh:
        fh.write(b"X\r\nY\r\n")
    with EditSession(str(tmp_path), b"a\nb\n", filename="t.txt") as s:
        s.send(["\033[B"])
        _block_read(s, "r.txt")
        s.send([F2])
        got = s.disk("t.txt")
    assert got == b"a\nX\nY\nb\n", got


# @scenario SC-line-endings-10
def test_a_mixed_file_read_in_keeps_the_carriage_return_of_its_line(tmp_path):
    with open(os.path.join(str(tmp_path), "r.txt"), "wb") as fh:
        fh.write(b"X\r\nY\n")
    with EditSession(str(tmp_path), b"a\nb\n", filename="t.txt") as s:
        s.send(["\033[B"])
        _block_read(s, "r.txt")
        s.send([F2])
        got = s.disk("t.txt")
    assert got == b"a\nX\r\nY\nb\n", got


# @scenario SC-line-endings-11
def test_an_autosave_of_a_crlf_file_is_crlf(tmp_path):
    rc = "[General]\nAutosave : 2\nMaxChanges : 3\n"
    with EditSession(str(tmp_path), b"a\r\nb\r\n", filename="t.txt", xwperc=rc) as s:
        s.send(["x", "y", "z", "w"])
        got = s.disk("t.txt.ASV")
    assert got == b"xyzwa\r\nb\r\n", got


# @scenario SC-line-endings-12
def test_an_emergency_save_of_a_crlf_file_is_crlf(tmp_path):
    with EditSession(str(tmp_path), b"a\r\nb\r\n", filename="t.txt") as s:
        s.send(["x"])
        s.proc.send_signal(signal.SIGTERM)
        s.wait_exit(END_WAIT_S)
        got = s.disk("t.txt.ESV")
    assert got == b"xa\r\nb\r\n", got


# @scenario SC-line-endings-13
def test_a_long_crlf_line_is_written_back_as_one_line(tmp_path):
    """A line wider than Max. Columns is wrapped into rows; the carriage
    return stays with its line break, not inside a row."""
    seed = b"a" * 200 + b"\r\n" + b"b\r\n"
    with EditSession(str(tmp_path), seed, filename="t.txt") as s:
        w = s.last.win
        s.send([F2])
        got = s.disk("t.txt")
    assert w.rows == -1, "a row is wider than Max. Columns or ends wrongly"
    assert got == seed, got


# @scenario SC-line-endings-14
def test_a_nul_byte_does_not_merge_lines(tmp_path):
    """A row cannot hold a NUL byte: the byte is dropped, but the rest of
    its row and its line break are kept.  The first Save asks, and Yes
    writes the file without the byte."""
    got = _save_after(tmp_path, b"a\x00b\nc\n", ["x"], answer=[alt("y")])
    assert got == b"xab\nc\n", got


# @scenario SC-line-endings-15
@pytest.mark.parametrize("value", ["70", "0", "68"])
def test_a_data_value_in_a_folders_options_does_not_break_the_editor(tmp_path, value):
    """Data was read into the window kind: 70 (a file manager's) crashed the
    editor at start, 0 and 68 made a window that took no keys."""
    _project_options(tmp_path, "Data : %s\n" % value)
    with EditSession(str(tmp_path), b"a\n", filename="t.txt") as s:
        assert s.alive()
        s.send(["q"])
        s.send([F2])
        got = s.disk("t.txt")
        assert s.alive()
    assert got == b"qa\n", got


# @scenario SC-line-endings-16
@pytest.mark.parametrize("value, written", [("109", "109"), ("70", "110"), ("0", "110")])
def test_the_data_key_is_written_back_as_the_original_wrote_it(tmp_path, value, written):
    """Saving the options writes Data : 109 (MS-DOS files) or 110, so an
    older editor reading the same file means the same; a value that was
    never a style is not written back.  The file is rewritten whole (it
    gets its Version line), so the check sees a save really happened."""
    rc = "[General]\nData : %s\n" % value
    folder = _folder(tmp_path, "data" + value)
    with EditSession(folder, b"a\n", filename="t.txt", xwperc=rc) as s:
        s.send([alt("o"), "s"])               # Options > Save options
        s.send([ENTER])
    with open(os.path.join(folder, ".config", "xwpe", "xwperc")) as fh:
        text = fh.read()
    assert "Version :" in text, "the options were not saved: %r" % text
    assert "Data : %s\n" % written in text, text


NUL_SEED = b"a\x00b\x00c\nd\n"


# @scenario SC-line-endings-21
def test_opening_a_file_with_nul_bytes_says_how_many_were_left_out(tmp_path):
    """A row cannot hold a NUL byte, so the reader leaves them out.  The
    user is told on the status row at once, not at the first Save."""
    with EditSession(str(tmp_path), NUL_SEED, filename="t.txt") as s:
        shown = "\n".join(s.display())
        w = s.last.win
    assert w.nul == 2
    assert "2 NUL bytes of the file were left out" in shown, shown
    with EditSession(_folder(tmp_path, "clean"), b"a\nb\n", filename="t.txt") as s:
        shown = "\n".join(s.display())
        assert s.last.win.nul == 0
    assert "NUL" not in shown, shown


# @scenario SC-line-endings-22
def test_the_first_save_of_a_file_that_lost_nul_bytes_asks(tmp_path):
    """No (or Cancel) leaves the disk exactly as it was and the window still
    modified; Yes writes the file without the bytes, and the next Save does
    not ask again."""
    with EditSession(str(tmp_path), NUL_SEED, filename="t.txt") as s:
        s.send(["x"])
        got = s.send([F2])
        assert got.ctx == "message", got.ctx
        s.send([alt("n")])
        assert s.disk("t.txt") == NUL_SEED
        assert s.last.win.save != 0 and s.last.win.nul == 2
        s.send([F2])
        s.send([ESC])                                   # Cancel
        assert s.disk("t.txt") == NUL_SEED
        s.send([F2])
        s.send([alt("y")])
        assert s.disk("t.txt") == b"xabc\nd\n", s.disk("t.txt")
        assert s.last.win.nul == 0
        s.send(["y"])
        got = s.send([F2])
        assert got.ctx != "message", "the second Save asked again"
        assert s.disk("t.txt") == b"xyabc\nd\n", s.disk("t.txt")


# @scenario SC-line-endings-35
def test_save_as_declined_leaves_the_window_under_its_name(tmp_path):
    """Save As asks the NUL question like Save; No writes nothing, and the
    window keeps the name it had instead of the one that was typed."""
    with EditSession(str(tmp_path), NUL_SEED, filename="t.txt") as s:
        s.send([alt("f"), "a"])
        s.send(list("u.txt") + [ENTER])
        got = s.send([alt("n")])
        assert got.win.name == "t.txt", got.win.name
        assert not os.path.exists(os.path.join(str(tmp_path), "u.txt"))
        assert s.disk("t.txt") == NUL_SEED


# @scenario SC-line-endings-34
def test_printing_a_file_that_lost_nul_bytes_asks_nothing_and_saves_nothing(tmp_path):
    """Print writes a copy for the printer, as autosave does: the file on
    disk and the window's modified mark stay as they were, and the Save
    question waits for a real Save."""
    with EditSession(str(tmp_path), NUL_SEED, filename="t.txt",
                     xwperc="[General]\nPrintCmd : true\n") as s:
        s.send(["x"])
        s.send([alt("f"), "p"])
        got = s.send([alt("y")])                       # print it
        assert got.ctx != "message", "Print asked the Save question"
        assert got.win.nul == 2 and got.win.save != 0, (got.win.nul, got.win.save)
        assert s.disk("t.txt") == NUL_SEED


# @scenario SC-line-endings-23
def test_a_file_read_into_the_text_says_when_it_lost_nul_bytes(tmp_path):
    """Block > Read puts the file's rows into the text; the bytes that could
    not be held are named on the status row.  The window's own file is not
    asked about: nothing of it is lost."""
    with open(os.path.join(str(tmp_path), "r.bin"), "wb") as fh:
        fh.write(b"X\x00Y\n")
    with EditSession(str(tmp_path), b"a\nb\n", filename="t.txt") as s:
        _block_read(s, "r.bin")
        shown = "\n".join(s.display())
        assert s.last.win.nul == 0
        got = s.send([F2])
        assert got.ctx != "message", "the Save asked about a file that lost nothing"
        saved = s.disk("t.txt")
    assert "1 NUL byte of the file was left out" in shown, shown
    assert saved == b"XY\na\nb\n", saved


def _until_editing(s, got, tries=3):
    """Dismiss the error box a failed write opens: Enter until the window
    has the keys again."""
    for _ in range(tries):
        if got.ctx == "edit":
            break
        got = s.send([ENTER])
    return got


# @scenario SC-line-endings-36
def test_save_as_that_cannot_write_leaves_the_window_under_its_name(tmp_path):
    """Save As into a folder that cannot be written fails; the window keeps
    its own name and stays modified, so the next Save goes to the file it
    came from, with its line breaks."""
    locked = os.path.join(str(tmp_path), "locked")
    os.mkdir(locked)
    os.chmod(locked, 0o555)
    try:
        with EditSession(str(tmp_path), b"a\r\nb\r\n", filename="t.txt") as s:
            s.send(["x"])
            s.send([alt("f"), "a"])
            got = _until_editing(s, s.send(list("locked/u.txt") + [ENTER]))
            assert got.win.name == "t.txt", got.win.name
            assert got.win.save != 0
            s.send([F2])
            assert s.disk("t.txt") == b"xa\r\nb\r\n", s.disk("t.txt")
    finally:
        os.chmod(locked, 0o755)


# @scenario SC-line-endings-37
def test_closing_a_window_whose_save_was_declined_keeps_it(tmp_path):
    """Closing a modified window that lost NUL bytes: Yes to "save?" asks
    the NUL question, and No there keeps the window open with the disk as
    it was; Quit does the same and the editor stays."""
    with EditSession(str(tmp_path), NUL_SEED, filename="t.txt") as s:
        s.send(["x"])
        s.send([ctrl("w")])
        got = s.send([alt("y")])
        assert got.ctx == "message", got.ctx
        got = s.send([alt("n")])
        assert got.win is not None and got.win.name == "t.txt", got.top
        assert s.disk("t.txt") == NUL_SEED
        s.send([alt("x")])
        s.send([alt("y")])
        got = s.send([alt("n")])
        assert s.alive()
        assert got.win is not None and got.win.name == "t.txt", got.top
        assert s.disk("t.txt") == NUL_SEED


def _help_files_with_crlf(tmp_path):
    """A copy of the editor's library folder whose help text has CR LF line
    breaks, as a help file edited on Windows has."""
    lib = os.path.join(str(tmp_path), "lib")
    os.mkdir(lib)
    for name in os.listdir(XWPE_LIB_DIR):
        src = os.path.join(XWPE_LIB_DIR, name)
        if (name.startswith("help.") or name == "syntax_def") and os.path.isfile(src):
            shutil.copy(src, os.path.join(lib, name))
    path = os.path.join(lib, "help.xwpe_eng")
    with open(path, "rb") as fh:
        data = fh.read().replace(b"\r\n", b"\n")
    with open(path, "wb") as fh:
        fh.write(data.replace(b"\n", b"\r\n"))
    return lib


# @scenario SC-line-endings-38
def test_a_help_file_with_crlf_breaks_shows_no_carriage_returns(tmp_path):
    """F1 shows a help file written with Windows line breaks as plain lines,
    with no ^M at the end of each."""
    lib = _help_files_with_crlf(tmp_path)
    with EditSession(_folder(tmp_path, "w"), b"x\n", filename="t.c",
                     env_extra={"XWPE_LIB": lib}) as s:
        got = s.send([F1])
        shown = "\n".join(s.display())
        rows = [data for w in got.windows.values() for _, data in w.lines]
    assert "Help" in shown, shown
    assert len(rows) > 5, rows
    assert "^M" not in shown, shown
    assert not [r for r in rows if r.endswith(b"\r")], rows[:5]


EXECUTE_MAKE = "\033k"
UP = "\033[A"


def _messages_rows_with(s, needles, timeout=10):
    """The rows of Messages that hold one of @needles, once each has come."""
    rows = []

    def each_needle_is_there():
        """One look: a key, so the editor answers, and the rows that hold a
        needle."""
        nonlocal rows
        got = s.send([UP])
        rows = [data for w in got.windows.values() if w.name == "Messages"
                for _, data in w.lines if any(n in data for n in needles)]
        return len(rows) >= len(needles)

    try:
        gui_owner.wait_for(each_needle_is_there, "the rows of Messages",
                           timeout, poll=0.3)
    except gui_owner.OwnerTimeout:
        pass            # the caller asserts on the rows it got
    return rows


# @scenario SC-line-endings-39
def test_build_output_with_crlf_breaks_shows_no_carriage_returns(tmp_path):
    """A build that prints Windows line breaks shows its lines in Messages
    as plain lines, with no ^M at the end of each, so a compiler's row
    reads as it would from an LF build."""
    with open(os.path.join(str(tmp_path), "Makefile"), "w") as fh:
        fh.write("all:\n\t@printf 'BUILD_ONE\\r\\nt.c:1:1: error: BUILD_TWO\\r\\n'\n")
    with EditSession(str(tmp_path), b"int main(void){return 0;}\n", filename="t.c") as s:
        s.send([EXECUTE_MAKE])
        rows = _messages_rows_with(s, [b"BUILD_ONE", b"BUILD_TWO"])
        shown = "\n".join(s.display())
    assert len(rows) == 2, (rows, shown)
    assert rows == [b"BUILD_ONE", b"t.c:1:1: error: BUILD_TWO"], rows
    assert "^M" not in shown, shown


FRAME_CORNER = "m"          # the bottom frame's left corner
FRAME_LETTER_COL = 2        # two cells right of the corner
FRAME_MODIFIED_COL = 3      # the cell that shows * for a modified file
LETTER_LF = "A"
LETTER_CRLF = "D"
FILE_MENU = alt("f")
LINE_BREAKS_KEY = "b"       # File > Line Breaks
UNDO = ctrl("u")
REDO = ctrl("r")
SGR_PRESS = "\033[<0;%d;%dM"
SGR_RELEASE = "\033[<0;%d;%dm"


def _frame_row(s):
    """The screen row of the window's bottom frame."""
    for i, line in enumerate(s.display()):
        if line.startswith(FRAME_CORNER):
            return i
    raise AssertionError("no bottom frame:\n" + "\n".join(s.display()))


def _frame_cell(s, col):
    """The character at @col of the window's bottom frame."""
    return s.display()[_frame_row(s)][col]


def _click_letter(s):
    """A mouse click on the frame letter, as a terminal reports it
    (1-based cell numbers)."""
    row = _frame_row(s) + 1
    col = FRAME_LETTER_COL + 1
    s.send([SGR_PRESS % (col, row) + SGR_RELEASE % (col, row)])


# @scenario SC-line-endings-40
def test_the_frame_letter_names_the_files_line_endings(tmp_path):
    """The letter at the left of the bottom frame was always A: it is D for
    a file whose every line break is CR LF, and stays A for an LF file."""
    with EditSession(str(tmp_path), b"a\r\nb\r\n", filename="t.txt") as s:
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_CRLF, s.display()
    with EditSession(_folder(tmp_path, "lf"), b"a\nb\n", filename="t.txt") as s:
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_LF, s.display()
    with EditSession(_folder(tmp_path, "mixed"), b"a\r\nb\n", filename="t.txt") as s:
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_LF, s.display()


# @scenario SC-line-endings-41
def test_file_line_breaks_changes_the_style_and_marks_the_window(tmp_path):
    """The File menu has Line Breaks: it flips a CRLF file to LF, the window
    shows it modified before any Save, the frame letter follows and the
    Save writes every line break the new way."""
    with EditSession(str(tmp_path), b"a\r\nb\r\n", filename="t.txt") as s:
        assert _frame_cell(s, FRAME_MODIFIED_COL) != "*"
        s.send([FILE_MENU, LINE_BREAKS_KEY])
        assert _frame_cell(s, FRAME_MODIFIED_COL) == "*", s.display()
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_LF, s.display()
        assert s.last.win.eol == "lf"
        s.send([F2])
        got = s.disk("t.txt")
    assert got == b"a\nb\n", got


# @scenario SC-line-endings-42
def test_the_style_change_is_one_undo_step_and_toggles_back(tmp_path):
    """Ctrl-U gives the first style back and leaves the letter typed before;
    Ctrl-R gives the new style again, and so does the command.  The frame
    letter and the bytes of the Save follow each time."""
    with EditSession(str(tmp_path), b"a\nb\n", filename="t.txt") as s:
        s.send(["x"])

        def shows(letter, eol, disk):
            assert _frame_cell(s, FRAME_LETTER_COL) == letter, s.display()
            assert s.last.win.eol == eol
            s.send([F2])
            assert s.disk("t.txt") == disk, s.disk("t.txt")

        s.send([FILE_MENU, LINE_BREAKS_KEY])
        shows(LETTER_CRLF, "crlf", b"xa\r\nb\r\n")
        s.send([UNDO])
        shows(LETTER_LF, "lf", b"xa\nb\n")
        s.send([REDO])
        shows(LETTER_CRLF, "crlf", b"xa\r\nb\r\n")
        s.send([FILE_MENU, LINE_BREAKS_KEY])
        shows(LETTER_LF, "lf", b"xa\nb\n")


# What each step of the row below leaves: the lines of the window, the style and the file a Save writes.
MIXED = b"one\r\ntwo\nsix\r\nten\n"
MIXED_STEPS = [
    ([b"one\r", b"two", b"six\r", b"ten"], "lf", MIXED),
    ([b"Aone\r", b"two", b"six\r", b"ten"], "lf", b"Aone\r\ntwo\nsix\r\nten\n"),
    ([b"Aone\r", b"Btwo", b"six\r", b"ten"], "lf", b"Aone\r\nBtwo\nsix\r\nten\n"),
    ([b"Aone", b"Btwo", b"six", b"ten"], "crlf", b"Aone\r\nBtwo\r\nsix\r\nten\r\n"),
    ([b"Aone", b"Btwo", b"Csix", b"ten"], "crlf", b"Aone\r\nBtwo\r\nCsix\r\nten\r\n"),
    ([b"Aone", b"Btwo", b"Csix", b"ten"], "lf", b"Aone\nBtwo\nCsix\nten\n"),
    ([b"Aone", b"Btwo", b"Csix", b"Dten"], "lf", b"Aone\nBtwo\nCsix\nDten\n"),
]


# @scenario SC-line-endings-42
def test_undo_and_redo_go_through_the_changes_of_style_to_both_ends(tmp_path):
    """A mixed file: letters typed before, between and after a change to CR LF and one to LF.  Ctrl-U goes through every
    step to the first, Ctrl-R to the last and Ctrl-U back again; at each step the lines, their ^M, the style, the frame
    letter and the bytes a Save writes are those of that step, and markers on a line with a CR and on one without
    stay on their letters."""
    with EditSession(str(tmp_path), MIXED, filename="t.txt") as s:
        def shows(k):
            lines, eol, disk = MIXED_STEPS[k]
            w = s.last.win
            assert [bytes(d) for _e, d in w.lines] == lines, "step %d: %r" % (k, w.lines)
            assert w.eol == eol, "step %d" % k
            assert _frame_cell(s, FRAME_LETTER_COL) == (LETTER_CRLF if eol == "crlf" else LETTER_LF), "step %d" % k
            assert ("^M" in "\n".join(s.display())) == any(d.endswith(b"\r") for d in lines), "step %d" % k
            assert (w.ud, w.rd) == (k, last - k), "step %d: the lists" % k
            at = [w.lines[w.pt[n][1]][1][w.pt[n][0]:w.pt[n][0] + 1] for n in (1, 2)]
            assert at == [b"x", b"w"], "step %d: the marked letters are %r" % (k, at)
            s.send([F2])
            assert s.disk("t.txt") == disk, "step %d: %r" % (k, s.disk("t.txt"))

        last = 0
        s.send([DOWN, DOWN, RIGHT, RIGHT, ctrl("k"), "1", HOME, UP, RIGHT, ctrl("k"), "2", HOME, UP])
        shows(0)
        for k, keys in enumerate((["A"], [DOWN, HOME, "B"], [FILE_MENU, LINE_BREAKS_KEY], [DOWN, HOME, "C"],
                                  [FILE_MENU, LINE_BREAKS_KEY], [DOWN, HOME, "D"]), 1):
            s.send(keys)
            last = k
            shows(k)
        for ks, key in ((range(last - 1, -1, -1), UNDO), (range(1, last + 1), REDO), (range(last - 1, -1, -1), UNDO)):
            for k in ks:
                s.send([key])
                shows(k)


# @scenario SC-line-endings-42
def test_a_marker_set_on_a_line_break_stays_on_it_when_its_cr_comes_back(tmp_path):
    """The CR of a line became part of the break; the user then sets a marker at the end of that line.  Ctrl-U brings the
    CR back in front of the break, and the marker stays on the break, behind it."""
    with EditSession(str(tmp_path), MIXED, filename="t.txt") as s:
        s.send([FILE_MENU, LINE_BREAKS_KEY])
        w = s.send([HOME, RIGHT, RIGHT, RIGHT, ctrl("k"), "1"]).win
        assert w.lines[0][1] == b"one" and tuple(w.pt[1]) == (3, 0), (w.lines, w.pt[1])
        w = s.send([UNDO]).win
    assert w.lines[0][1] == b"one\r" and tuple(w.pt[1]) == (4, 0), (w.lines, w.pt[1])


# @scenario SC-line-endings-43
def test_a_click_on_the_frame_letter_changes_the_style(tmp_path):
    with EditSession(str(tmp_path), b"a\nb\n", filename="t.txt") as s:
        _click_letter(s)
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_CRLF, s.display()
        assert s.last.win.eol == "crlf"
        s.send([F2])
        got = s.disk("t.txt")
    assert got == b"a\r\nb\r\n", got


# @scenario SC-line-endings-44
def test_a_new_file_shows_and_changes_its_style(tmp_path):
    """A name that does not exist is an LF file (the default); the command
    makes it CRLF and the first Save writes it so."""
    with EditSession(str(tmp_path), None, filename="new.txt") as s:
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_LF, s.display()
        s.send(["q"])
        s.send([FILE_MENU, LINE_BREAKS_KEY])
        s.send([F2])
        got = s.disk("new.txt")
    assert got == b"q\r\n", got


# @scenario SC-line-endings-46
def test_a_mixed_file_toggled_to_crlf_writes_crlf_not_double_cr(tmp_path):
    """A file with mixed line endings (CRLF + LF) is read as LF.  Toggling to
    CRLF via File > Line Breaks must write CRLF, not CR CR LF.  The carriage
    returns that were stored as text in the LF-mode lines are removed when the
    style becomes CRLF, because they become part of the CRLF break on Save."""
    with EditSession(str(tmp_path), b"a\r\nb\n", filename="t.txt") as s:
        assert s.last.win.eol == "lf"
        assert "a^M" in "\n".join(s.display())
        s.send([FILE_MENU, LINE_BREAKS_KEY])
        assert s.last.win.eol == "crlf"
        shown = "\n".join(s.display())
        s.send([F2])
        got = s.disk("t.txt")
        s.send([UNDO])
        assert "a^M" in "\n".join(s.display()), s.display()
        s.send([F2])
        back = s.disk("t.txt")
    assert "^M" not in shown, shown
    assert got == b"a\r\nb\r\n", f"got {got!r}"
    assert back == b"a\r\nb\n", f"Ctrl-U gives the file as it was read: {back!r}"


# @scenario SC-line-endings-45
def test_a_copy_of_crlf_lines_reaches_the_os_clipboard_with_lf(tmp_path):
    """The OS clipboard is a protocol, not the file: a CRLF file's lines
    leave it separated by LF, whatever the file's style."""
    from wpe_driver import WpeSession
    with WpeSession(str(tmp_path), "one\r\ntwo\r\n", filename="t.c") as w:
        w.key(ctrl("k"), "x")
        w.key(ctrl("c"))
        payload = w.osc52_payload()
    assert payload == "one\ntwo", repr(payload)


# @scenario SC-line-endings-48
def test_a_copy_of_the_end_of_a_line_reaches_the_os_clipboard_from_its_column(tmp_path):
    """A block that starts inside a line and ends at its end puts only that
    part on the OS clipboard, and a block across lines starts at its column
    on the first line."""
    from wpe_driver import WpeSession
    right = "\033[C"
    end = "\033[F"
    down = "\033[B"
    with WpeSession(str(tmp_path), "hello world\r\nsecond\r\n", filename="t.c") as w:
        w.key(*([right] * 6))
        w.key(ctrl("k"), "b")
        w.key(end)
        w.key(ctrl("k"), "k")
        w.key(ctrl("c"))
        within = w.osc52_payload()
    with WpeSession(_folder(tmp_path, "across"), "hello world\nsecond\n", filename="t.c") as w:
        w.key(*([right] * 6))
        w.key(ctrl("k"), "b")
        w.key(down, end)
        w.key(ctrl("k"), "k")
        w.key(ctrl("c"))
        across = w.osc52_payload()
    assert within == "world", repr(within)
    assert across == "world\nsecond", repr(across)


def _block_write_named(w, name):
    """Block > Write of the marked block to @name, then its bytes on disk."""
    w.key(ctrl("k"), "w")
    w.key(*name, "\r")
    return open(os.path.join(w.workdir, name), "rb").read()


# @scenario SC-line-endings-49
def test_block_write_of_a_block_inside_one_line_writes_only_the_marked_columns(tmp_path):
    from wpe_driver import WpeSession
    right = "\033[C"
    with WpeSession(str(tmp_path), "hello world\nsecond\n", filename="t.c") as w:
        w.key(*([right] * 6))
        w.key(ctrl("k"), "b")
        w.key(*([right] * 5))
        w.key(ctrl("k"), "k")
        got = _block_write_named(w, "out.txt")
    assert got == b"world", got


# @scenario SC-line-endings-50
def test_block_write_across_rows_keeps_its_first_and_last_partial_rows(tmp_path):
    from wpe_driver import WpeSession
    right = "\033[C"
    down = "\033[B"
    with WpeSession(str(tmp_path), "hello world\nsecond line\n", filename="t.c") as w:
        w.key(*([right] * 6))
        w.key(ctrl("k"), "b")
        w.key(down)
        w.key(ctrl("k"), "k")
        got = _block_write_named(w, "out.txt")
    assert got == b"world\nsecond", got


def test_the_drivers_text_keeps_the_carriage_return_the_editor_saved(tmp_path):
    """A CR LF file saved by the editor is read back by text() with its CR.
    text() used to translate newlines, so every on-disk assertion made with
    it was blind to a CR the editor wrote or dropped."""
    from wpe_driver import WpeSession
    with WpeSession(str(tmp_path), b"a\r\nb\r\n", filename="t.txt") as w:
        w.key("x")
        w.save()
        as_text = w.text()
        as_bytes = w.disk()
    assert as_bytes == b"xa\r\nb\r\n", as_bytes
    assert as_text == "xa\r\nb\r\n", repr(as_text)


BOM = b"\xef\xbb\xbf"
FRAME_BOM_COL = 1           # the cell left of the style letter
LETTER_BOM = "B"
BOM_KEY = "u"               # File > UTF-8 BOM


def test_the_frame_shows_a_files_byte_order_mark(tmp_path):
    """A file that starts with the byte order mark shows B left of the style
    letter, as other editors name the signature in their status line; a file
    without one shows the frame there."""
    with EditSession(str(tmp_path), BOM + b"a\r\nb\r\n", filename="t.txt") as s:
        assert _frame_cell(s, FRAME_BOM_COL) == LETTER_BOM, s.display()
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_CRLF, s.display()
    with EditSession(_folder(tmp_path, "plain"), b"a\nb\n", filename="t.txt") as s:
        assert _frame_cell(s, FRAME_BOM_COL) != LETTER_BOM, s.display()


def test_file_utf8_bom_drops_and_adds_the_mark(tmp_path):
    """File > UTF-8 BOM takes the mark away: the B goes, the window counts as
    modified and Save writes the file without it.  Again, it puts it back."""
    with EditSession(str(tmp_path), BOM + b"a\nb\n", filename="t.txt") as s:
        s.send([FILE_MENU, BOM_KEY])
        assert _frame_cell(s, FRAME_BOM_COL) != LETTER_BOM, s.display()
        assert _frame_cell(s, FRAME_MODIFIED_COL) == "*", s.display()
        s.send([F2])
        dropped = s.disk("t.txt")
        s.send([FILE_MENU, BOM_KEY])
        assert _frame_cell(s, FRAME_BOM_COL) == LETTER_BOM, s.display()
        s.send([F2])
        added = s.disk("t.txt")
    assert dropped == b"a\nb\n", dropped
    assert added == BOM + b"a\nb\n", added


READ_ONLY_SAY = "Read-only window: the text is unchanged"


@pytest.mark.parametrize("key", [BOM_KEY, LINE_BREAKS_KEY])
def test_a_read_only_window_keeps_its_mark_and_style_and_says_so(tmp_path, key):
    """File > UTF-8 BOM and File > Line Breaks in a read-only window change
    nothing, as every other edit there, and say why, so the user does not
    take the silence for a change the next Save would write."""
    with EditSession(str(tmp_path), BOM + b"a\r\nb\r\n", filename="t.txt",
                     file_mode=0o444) as s:
        s.send([FILE_MENU, key])
        said = s.display()[-1]
        assert _frame_cell(s, FRAME_BOM_COL) == LETTER_BOM, s.display()
        assert _frame_cell(s, FRAME_LETTER_COL) == LETTER_CRLF, s.display()
        assert _frame_cell(s, FRAME_MODIFIED_COL) != "*", s.display()
    assert READ_ONLY_SAY in said, said
