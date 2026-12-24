"""A line wider than Max. Columns is one line: a command on lines leaves the
same file however many rows the editor shows the line on.

Each row sends the same keys to two sessions, one that wraps the long line
(Max. Columns 120) and one wide enough to show it on a row of its own, and
compares the two files after a save.  Nothing here reads the editor's rows, so
a command that takes a wrapped row for a line cannot pass by agreeing with a
model that reads rows too.
"""
import os
import re

import pytest

pytest.importorskip("pyte")

from program_gate import widen_options  # noqa: E402
from wpe_driver import WpeSession  # noqa: E402

CTRL_K = "\x0b"
UP, DOWN, LEFT, HOME, END = "\x1b[A", "\x1b[B", "\x1b[D", "\x1b[H", "\x1b[F"
BACKSPACE, SHIFT_TAB, TAB, ENTER = "\x7f", "\x1b[Z", "\t", "\r"
SHIFT_UP, SHIFT_DOWN = "\x1b[1;2A", "\x1b[1;2B"
FIND = "\x1bs"

WORDS = " ".join("w%03d" % i for i in range(60))
# Blanks where the row ends, so that a row below starts with some of them.
GAPS = "g001 " + "a" * 100 + " " * 30 + "g002 " + "b" * 90 + " " * 30 + "g003 " + "c" * 20
SEED = "\n".join(["int one;", "        " + WORDS, "    two;", "        " + GAPS, "  three;",
                  "last", ""])


MENUS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "we_menus.c")


def _file_after(folder, columns, style, word, keys):
    folder.mkdir()
    config = folder / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : %d\nKeysNotice : 1\n" % columns)
    with WpeSession(str(folder), SEED, filename="t.c", env_extra={"XWPE_KEYS": style}) as w:
        w.key(FIND, "f", *word, ENTER, delay=0.3)      # the cursor behind the word, on any row
        w.key(*keys, delay=0.3)
        w.save()
        return w.text()


# name -> (key style, keys)
COMMANDS = {
    "indent": ("borland", [CTRL_K, "l", CTRL_K, "i"]),
    "indent-all": ("borland", [CTRL_K, "x", CTRL_K, "i"]),
    "unindent": ("borland", [CTRL_K, "l", CTRL_K, "u"]),
    "unindent-all": ("borland", [CTRL_K, "x", CTRL_K, "u"]),
    "enter": ("borland", [ENTER, "Z"]),
    "tab": ("borland", [TAB, "Z"]),
    "backspace": ("borland", [BACKSPACE, "Z"]),
    "delete-line": ("borland", ["\x19"]),
    "mark-line-delete": ("borland", [CTRL_K, "l", CTRL_K, "y"]),
    "shift-tab": ("modern", [SHIFT_TAB, "Z"]),
    "delete-line-modern": ("modern", ["\x1b[27;6;75~"]),
    "comment": ("modern", ["\x1f", "Z"]),
    "uncomment": ("modern", ["\x1f", CTRL_K, "\x15", CTRL_K, "\x03", "Z"]),
    "enter-over-a-selection": ("modern", ["\x1b[1;2C", "\x1b[1;2C", ENTER, "Z"]),
    "move-up": ("modern", ["\x1b[1;3A", "Z"]),
    "move-down": ("modern", ["\x1b[1;3B", "Z"]),
    "duplicate": ("modern", ["\x1b[1;8B", "Z"]),
    "duplicate-up": ("modern", ["\x1b[1;8A", "Z"]),
}
# The first, a middle and the last row of a wrapped line, a line that keeps
# its row, and the word a row of blanks comes before.
PLACES = ["w003", "w030", "w059", "g002", "g003", "two"]
UNDO = {"borland": "\x15", "modern": "\x1a"}

# The commands of the menus and the palette whose names speak of lines or of
# an indent, by their action, and the rows above that hold each to the line.
HELD_BY = {
    "BLOCK_LINE": ["mark-line-delete"], "BLOCK_INDENT": ["indent", "indent-all"],
    "BLOCK_UNINDENT": ["unindent", "unindent-all"], "UNINDENT": ["shift-tab"],
    "DELETE_LINE": ["delete-line", "delete-line-modern"],
    "COMMENT_TOGGLE": ["comment"], "COMMENT_ADD": ["uncomment"], "COMMENT_REMOVE": ["uncomment"],
    "MOVE_LINE_UP": ["move-up"], "MOVE_LINE_DOWN": ["move-down"],
    "DUPLICATE_LINE": ["duplicate"], "DUPLICATE_LINE_UP": ["duplicate-up"],
}
# And those that are not held here, each with the reason.
NOT_HELD = {
    "DELETE_TO_EOL": "deletes to the end of the row, as the compatibility chapter says",
    "GOTO_LINE": "changes no text; it asks the owner for the line's first row",
    "HELP_MARK_LINE": "marks the block, not a line",
}
SPEAKS_OF_LINES = re.compile(r"line|indent|comment|move to (left|right)", re.I)


@pytest.mark.parametrize("word", PLACES)
@pytest.mark.parametrize("name", list(COMMANDS))
def test_a_command_on_lines_does_not_see_where_the_line_wraps(tmp_path, name, word):
    style, keys = COMMANDS[name]
    wide = _file_after(tmp_path / "wide", 2000, style, word, keys)
    wrapped = _file_after(tmp_path / "wrapped", 120, style, word, keys)
    assert wide != SEED, "the keys reached the editor"
    assert wrapped.split("\n") == wide.split("\n")


@pytest.mark.parametrize("name", ["indent", "unindent", "delete-line", "mark-line-delete", "shift-tab",
                                  "delete-line-modern", "comment", "move-down", "duplicate"])
def test_one_undo_gives_the_whole_line_back(tmp_path, name):
    """The command on the middle row of a wrapped line, then one Undo."""
    style, keys = COMMANDS[name]
    keys = [k for k in keys if k != "Z"] + [UNDO[style]]
    assert _file_after(tmp_path / "wrapped", 120, style, "w030", keys).split("\n") == SEED.split("\n")


@pytest.mark.parametrize("columns", [2000, 120], ids=["wide", "wrapped"])
def test_shift_tab_leaves_the_cursor_on_its_character(tmp_path, columns):
    """The line is wrapped anew when its indent goes, and the character the
    cursor was on can stand on another row: the next key still goes in front
    of it."""
    got = _file_after(tmp_path / "t", columns, "modern", "w043", [SHIFT_TAB, "Z"])
    assert "w043Z w044" in got, got


@pytest.mark.parametrize("columns", [2000, 120], ids=["wide", "wrapped"])
def test_a_second_click_on_a_marked_word_marks_the_whole_line(tmp_path, columns):
    """The click puts the cursor on the word, the next marks the word, the
    next the line; Ctrl-K Y then takes the line's text and leaves it empty."""
    (tmp_path / ".config" / "xwpe").mkdir(parents=True)
    (tmp_path / ".config" / "xwpe" / "xwperc").write_text("[General]\nMaxColumn : %d\n" % columns)
    with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra={"XWPE_KEYS": "borland"}) as w:
        w.key(FIND, "f", *"w030", ENTER, delay=0.3)
        shown = w.display()
        y = next(i for i, line in enumerate(shown) if "w030" in line)
        x = shown[y].index("w030") + 1
        for _ in range(3):
            w.key("\x1b[<0;%d;%dM" % (x + 1, y + 1), "\x1b[<0;%d;%dm" % (x + 1, y + 1), delay=0.5)
        w.key(CTRL_K, "y", delay=0.4)
        w.save()
        want = SEED.split("\n")
        want[1] = ""
        assert w.text().split("\n") == want


def test_every_command_that_names_lines_is_held_to_the_line():
    """A new command on lines comes in here with a row of its own, or says why
    it needs none."""
    with open(MENUS, encoding="utf-8") as fh:
        rows = re.findall(r'^ (?:BOUND|ONLY)\(\w+, "([^"]+)",(?: \d+, \'.\',)? ?([^)]*)\)', fh.read(), re.M)
    assert len(rows) > 40, "the menu table is read"
    named = {}
    for title, rest in rows:
        words = [w.strip() for w in rest.split(",")]
        action = next(w for w in words if re.fullmatch(r"[A-Z][A-Z_]+", w))
        if SPEAKS_OF_LINES.search(title) or SPEAKS_OF_LINES.search(action):
            named[action] = title
    assert set(named) == set(HELD_BY) | set(NOT_HELD), named
    assert set(sum(HELD_BY.values(), [])) <= set(COMMANDS)
