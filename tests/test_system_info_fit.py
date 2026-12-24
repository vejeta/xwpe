"""System Info shows a long folder by the cells it takes, on whole letters.

The Current Directory line goes on over as many rows as the folder needs.  It
was wrapped and cut by bytes, so a folder of wide letters was split inside a
letter and drawn as stray bytes, and a row of wide letters ran past the frame.
Each row now holds whole letters within the cells the box has, and the rows
together are the whole folder.

Run: WPE_BIN=$PWD/wpe pytest tests/test_system_info_fit.py
"""
import unicodedata

from wpe_driver import ALT, WpeSession

WIDE_FOLDER = "\u65e5\u672c\u8a9e" * 22          # 66 letters of two cells: 132 cells
COLS, ROWS = 80, 30
BOX_TITLE = "Information"


def _shown(w):
    return "\n".join(w.display())


def _cells(text):
    """The cells a screen line takes: a wide letter two, a mark none."""
    return sum(0 if unicodedata.combining(ch) else 2 if unicodedata.east_asian_width(ch) in "WF" else 1
               for ch in text)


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
