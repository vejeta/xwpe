"""The status row and the syntax_def box are cut by cells, on the graphical editor.

Twin of tests/test_status_row_fit.py and of the box rows of
tests/test_syntax_def_token.py, read from the dump's screen rows
(we_testdump.c): the cells the editor drew, not a terminal.  The width of the
window is whatever the grid has; the rows take it from the window's frame.
The Wayland twin runs these bodies.

test_status_row_is_cut_by_cells
    A status sentence of two-byte letters, wider than the row in bytes and
    narrower in cells, is whole on the row.
test_syntax_box_names_the_installed_file_by_cells
    The error box that names a syntax_def with a word too long keeps the
    file's name, and its sentence is the oracle's fit.
"""
import os

import pytest

import wpe_driver as drv

pytest.importorskip("pyte", reason="the dump reader needs the terminal driver's modules")

from edit_model.gui_session import GuiEditSession  # noqa: E402
from edit_model.oracle import FRAME_LINE_PIECES  # noqa: E402

ALT_P = "\033p"
F9 = "\033[20~"
ESC = "\033"
ENTER = "\r"
WAS_NOT_RUN = "was not run"
STATUS_MARGIN = 2           # the cells the status row keeps free
BOX_MARGIN = 12             # the cells the syntax box leaves its frame
TOO_LONG_WORD = 5000        # past the 4096 bytes of the editor's word buffer
BOX_HEAD = "A word of the installed syntax_def is too long: "
PROJECT_NAME = "ñ" * 70 + ".prj"
LIB_NAME = "ñ" * 60
EXE_PROJECT = ("CMP=\tgcc\nCMPFLAGS=\t-g\nEXENAME=\t$(HOME)/.local/bin/git\n"
               "FILES=\tt.c\n")


# The graphical window is 128 cells wide (tests/x11/test_window_title_fit.py
# counts its frame's room from it).
GRID_CELLS = 128


def _grid_cells(dump):
    """The cells of one row of the editor's grid, checked against the file
    window's frame when the dump has one (a box over the start has none)."""
    if 1 in dump.windows:
        assert dump.windows[1].view[5] + 1 == GRID_CELLS, dump.windows[1].view
    return GRID_CELLS


def _project_env(tmp_path):
    """The folder of the status row: a project file whose build writes outside
    the folder, so F9 asks, in a HOME with the program's own folder empty."""
    (tmp_path / ".local" / "bin").mkdir(parents=True)
    (tmp_path / PROJECT_NAME).write_text(EXE_PROJECT)
    return {}


def _lib_folder(tmp_path):
    """The library folder of the box row: beside the row's HOME, never in it,
    so its path is not written with ~."""
    return tmp_path.parent / (tmp_path.name + "-lib") / LIB_NAME


def _lib_env(tmp_path):
    """A library folder outside the HOME that holds a syntax_def with a word
    too long, which the editor reads as the installed file."""
    lib = _lib_folder(tmp_path)
    lib.mkdir(parents=True)
    (lib / "syntax_def").write_text("a" * TOO_LONG_WORD + " 0 0 NULL NULL NULL NULL\n")
    return {"XWPE_LIB": str(lib)}


STATUS_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
              "XWPE_TEST_UI_TRACE": True, "XWPE_TEST_ENV_FOR": _project_env,
              "XWPE_TEST_XWPERC": "[Programming]\nExedir : \n"}
BOX_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True,
           "XWPE_TEST_ENV_FOR": _lib_env}


def _said(xwpe):
    """The last sentence the editor said about the answer, from its trace."""
    for line in reversed(open(xwpe.ui_trace).read().splitlines()):
        if WAS_NOT_RUN in line and "say " in line:
            return line.split("say ", 1)[1]
    return None


@pytest.mark.parametrize("xwpe", [STATUS_ROW], indirect=True)
def test_status_row_is_cut_by_cells(xwpe, tmp_path):
    """Open the project, F9, Esc: the status row is the whole sentence, which
    is wider than the row in bytes and not in cells.  Red when the row counts
    bytes: the sentence then loses its start to the mark."""
    ses = GuiEditSession(xwpe, "t.c")
    cols = _grid_cells(ses.last)
    ses.send([ALT_P])
    ses.send(["p"])
    ses.send([ENTER])
    ses.send([ENTER])
    ses.send([F9])
    dump = ses.send([ESC])
    sentence = _said(xwpe)
    room = cols - STATUS_MARGIN
    assert sentence is not None, "the editor said no sentence about the answer"
    assert len(sentence.encode()) > room, "the premise: the sentence fits in bytes"
    assert drv.fit_end(sentence, room).cut == 0, "the premise: it does not fit in cells"
    last = max(dump.screen)
    row = dump.screen[last].strip()
    assert row == sentence, "status row %r, the sentence is %r" % (row, sentence)


@pytest.mark.parametrize("xwpe", [BOX_ROW], indirect=True)
def test_syntax_box_names_the_installed_file_by_cells(xwpe, tmp_path):
    """The box's sentence read from the drawn cells is the oracle's fit of the
    words and the path to the room the screen leaves it, and ends with the
    file's name.  Red when the path is cut by bytes."""
    ses = GuiEditSession(xwpe, "t.c")
    dump = ses.last
    cols = _grid_cells(dump)
    path = os.path.join(os.path.realpath(str(_lib_folder(tmp_path))), "syntax_def")
    want = drv.fit_line(cols - BOX_MARGIN, [(drv.FIT_KEEP, BOX_HEAD, 0),
                                            (drv.FIT_PATH, path, 0)])
    rows = [r for r in dump.screen.values() if BOX_HEAD[:20] in r]
    assert rows, "no box on the screen: %r" % sorted(dump.screen.items())
    got = rows[0][rows[0].index("A word"):].rstrip(FRAME_LINE_PIECES + " ")
    assert want.cut, "the premise: the path fits, there is nothing to cut"
    assert got == want.text, "the box says %r, the fit gives %r" % (got, want.text)
    assert got.endswith("syntax_def"), got
