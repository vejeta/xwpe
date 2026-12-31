"""Save As and Block > Write from a window nobody types in write what it shows.

Messages, a file closed to writing and the editor's own pages are read-only.
The user names a file for their text and finds it there: the window goes on as
what it was, and the status row says a copy was saved.  Before, Enter in the
box did nothing and said nothing.

Run: WPE_BIN=$PWD/wpe pytest tests/test_save_as_copy.py
"""
import os

import pytest

from host_tools import needs
from wpe_driver import WpeSession, wait_screen, wait_until

F9 = "\033[20~"
ALT_F, ALT_B, ALT_NAME, ALT_1, ALT_2 = "\033f", "\033b", "\033n", "\0331", "\0332"
BROKEN = "int main(void) { return missing_name; }\n"
LOCKED = "one\ntwo with \u00e9\nthree\n"


def _read(path):
    """The file's text, or None while it is not there."""
    try:
        with open(path, encoding="utf-8") as fh:
            return fh.read()
    except FileNotFoundError:
        return None


def _names_the_file(w, name):
    """Type @name into the open box and press Enter."""
    assert wait_screen(w, "Name", 10), "\n".join(w.display())
    w.key(ALT_NAME, delay=0.4)
    w.key(name, delay=0.4)
    w.key("\r", delay=0.5)


def _written(w, path):
    """The text of @path once it is there, else a red row with the screen."""
    assert wait_until(w, lambda: bool(_read(path)), 10, what="the file"), \
        "no file was written:\n" + "\n".join(w.display())
    return _read(path)


def _failed_build(w):
    """F9 on a program that does not compile, then Messages brought to the front."""
    w.key(F9, delay=1.0)
    assert wait_screen(w, "Messages", 20) and wait_screen(w, "1 error", 20), "\n".join(w.display())
    w.key(ALT_2, delay=0.5)


@needs("gcc")
def test_save_as_of_messages_writes_the_output_of_the_build(tmp_path):
    out = tmp_path / "build.txt"
    with WpeSession(str(tmp_path), BROKEN, filename="t.c") as w:
        _failed_build(w)
        w.key(ALT_F, delay=0.5)
        w.key("a", delay=0.8)
        _names_the_file(w, "build.txt")
        text = _written(w, out)
        assert wait_screen(w, "saved a copy: build.txt", 10), "\n".join(w.display())
        assert wait_screen(w, "Messages", 5), "Messages lost its name:\n" + "\n".join(w.display())
    assert "missing_name" in text and "error" in text, text
    assert _read(tmp_path / "t.c") == BROKEN


def _narrow_rows(home, columns):
    """Give the session opened on @home the option Max. Columns @columns."""
    folder = home / ".config" / "xwpe"
    folder.mkdir(parents=True)
    (folder / "xwperc").write_text("[General]\nMaxColumn : %d\n" % columns)


@needs("gcc")
def test_save_as_of_messages_keeps_a_row_longer_than_max_columns(tmp_path):
    """A compiler's line longer than Max. Columns is saved whole, and the
    line behind it starts a line of its own."""
    name = "missing_" + "x" * 120
    broken = "int main(void) { return %s; }\n" % name
    out = tmp_path / "build.txt"
    _narrow_rows(tmp_path, 20)
    with WpeSession(str(tmp_path), broken, filename="t.c") as w:
        _failed_build(w)
        w.key(ALT_F, delay=0.5)
        w.key("a", delay=0.8)
        _names_the_file(w, "build.txt")
        lines = _written(w, out).split("\n")
    errors = [i for i, line in enumerate(lines) if "error: " in line and name in line]
    assert errors, lines
    ends = ("in this function)", "use of undeclared identifier '%s'" % name)      # gcc's words, and clang's
    assert lines[errors[0]].endswith(ends), lines
    assert any(line.startswith("    1 | int main") for line in lines), lines


@needs("gcc")
def test_block_write_of_messages_writes_the_marked_text(tmp_path):
    out = tmp_path / "part.txt"
    with WpeSession(str(tmp_path), BROKEN, filename="t.c") as w:
        _failed_build(w)
        w.key(ALT_B, delay=0.5)
        w.key("o", delay=0.5)                 # Mark Whole
        w.key(ALT_B, delay=0.5)
        w.key("w", delay=0.8)
        _names_the_file(w, "part.txt")
        text = _written(w, out)
    assert "missing_name" in text, text


@pytest.mark.skipif(os.geteuid() == 0, reason="root may write any file")
def test_save_as_of_a_file_closed_to_writing_leaves_it_and_its_window(tmp_path):
    locked = tmp_path / "locked.txt"
    locked.write_text(LOCKED, encoding="utf-8")
    locked.chmod(0o444)
    with WpeSession(str(tmp_path), "other\n", filename="t.c", args=("locked.txt",)) as w:
        w.key(ALT_1, delay=0.5)
        assert wait_screen(w, "three", 10), "\n".join(w.display())
        w.key(ALT_F, delay=0.5)
        w.key("a", delay=0.8)
        _names_the_file(w, "mine.txt")
        text = _written(w, tmp_path / "mine.txt")
        assert wait_screen(w, "locked.txt", 5), "\n".join(w.display())
    assert text == LOCKED
    assert _read(locked) == LOCKED
