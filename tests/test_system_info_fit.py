"""System Info shows a long folder by the cells it takes, on whole letters.

The Current Directory line goes on over as many rows as the folder needs.  It
was wrapped and cut by bytes, so a folder of wide letters was split inside a
letter and drawn as stray bytes, and a row of wide letters ran past the frame.
Each row now holds whole letters within the cells the box has, and the rows
together are the whole folder.

Run: WPE_BIN=$PWD/wpe pytest tests/test_system_info_fit.py
"""
import os
import pathlib
import unicodedata

import pytest

import deep_folder
from mode_premise import names_may_be_any_bytes
from wpe_driver import ALT, FRAME_BOTTOM_LEFT, FRAME_TOP_LEFT, WpeSession

WIDE_FOLDER = "\u65e5\u672c\u8a9e" * 22          # 66 letters of two cells: 132 cells
COLS, ROWS = 80, 30
LONG_BASE = 130          # bytes of the folder a row's own folder lies in, as deep as a temporary folder of macOS
TALL_ROWS = 50           # a screen that holds the whole box of a folder this deep
BOX_TITLE = "Information"


def _shown(w):
    return "\n".join(w.display())


def _cells(text):
    """The cells a screen line takes: a wide letter two, a mark none."""
    return sum(0 if unicodedata.combining(ch) else 2 if unicodedata.east_asian_width(ch) in "WF" else 1
               for ch in text)


def _box_rows(screen):
    """The rows of the Information box, from its title down to its bottom, each
    from the box's left side on.

    The bottom is the row with the corner under the title's own corner: a tall
    box stands over the bottom row of the window behind it, which has corners
    too."""
    lines = screen.split("\n")
    top = next(i for i, line in enumerate(lines) if BOX_TITLE in line)
    left = lines[top].rindex(FRAME_TOP_LEFT, 0, lines[top].index(BOX_TITLE))
    box = []
    for line in lines[top:]:
        box.append(line[left:])
        if line[left:left + 1] == FRAME_BOTTOM_LEFT:
            return box
    raise AssertionError("the bottom of the box is not on the screen:\n" + screen)


def _blank_rows_before_the_count(box):
    """How many rows with no text stand between the last row of the folder and
    the line of the number of files."""
    at = next(i for i, line in enumerate(box) if "Number of Files" in line)
    gap = 0
    for line in reversed(box[:at]):
        if line.strip("xa\u25ae^v ").strip():      # the frames and the window's bar are no text
            break
        gap += 1
    return gap


@pytest.mark.parametrize("cols", [45, 60])
def test_a_folder_that_is_no_utf8_keeps_its_end_and_the_count_of_files(tmp_path, cols):
    """Sixty bytes that are no character are shown as \\xe9, four cells each:
    the box is as tall as the rows it holds, so the end of the folder and the
    line of the number of files are both on the screen."""
    name = b"\xe9" * 60
    names_may_be_any_bytes(str(tmp_path), name)
    folder = os.path.join(os.fsencode(deep_folder.at_least(tmp_path, LONG_BASE)), name)
    os.mkdir(folder)
    with WpeSession(os.fsdecode(folder), "AAA\n", cols=cols, rows=TALL_ROWS) as w:
        w.menu(ALT.SYSTEM, "s")
        screen = _shown(w)
        assert "Number of Files" in screen, screen
        assert screen.count("\\xe9") >= 60, screen


def _blank_rows_after_the_count(box):
    """How many rows with no text stand between the line of the number of
    files and the bottom of the box."""
    at = next(i for i, line in enumerate(box) if "Number of Files" in line)
    return sum(1 for line in box[at + 1:-1] if not line.strip("xa\u25ae^v ").strip())


def _blanks_after_the_count(folder, cols):
    with WpeSession(str(folder), "AAA\n", cols=cols, rows=ROWS) as w:
        w.menu(ALT.SYSTEM, "s")
        screen = _shown(w)
        return _blank_rows_after_the_count(_box_rows(screen)), screen


@pytest.mark.parametrize("cols", [60, 80])
@pytest.mark.parametrize("name", ["e\u0301" * 40, WIDE_FOLDER], ids=["accents", "wide"])
def test_the_box_is_not_taller_than_the_folder_needs(tmp_path, name, cols):
    """A folder of letters whose bytes are more than their cells leaves as many
    blank rows under the number of files as a folder of plain letters of as many
    cells, not two or three more.  The folders lie deep, so on the narrow screen
    the box stands over the bottom row of the window behind it."""
    shown_cells = _cells(name)
    base = pathlib.Path(deep_folder.at_least(tmp_path, LONG_BASE))
    plain = base / ("p" * shown_cells)
    plain.mkdir()
    wanted, plain_screen = _blanks_after_the_count(plain, cols)
    folder = base / name
    folder.mkdir()
    got, screen = _blanks_after_the_count(folder, cols)
    assert got == wanted, (got, wanted, screen, plain_screen)


def test_a_folder_of_wide_letters_is_wrapped_on_whole_letters_inside_the_frame(tmp_path):
    folder = tmp_path / WIDE_FOLDER
    folder.mkdir()
    with WpeSession(str(folder), "AAA\n", cols=COLS, rows=ROWS) as w:
        w.menu(ALT.SYSTEM, "s")
        screen = _shown(w)
        assert BOX_TITLE in screen, screen
        lines = screen.split("\n")
        top = next(i for i, line in enumerate(lines) if BOX_TITLE in line)
        box = lines[top:top + 12]
        assert "\\x" not in screen and "\ufffd" not in screen, screen
        assert WIDE_FOLDER in "".join(
            part for line in box for part in line.split() if "\u65e5" in part), screen
        assert len({_cells(line.rstrip()) for line in box if "\u65e5" in line}) >= 1
        frame_right = _cells(box[0].rstrip())
        for line in box[1:6]:
            assert _cells(line.rstrip()) <= frame_right, screen
