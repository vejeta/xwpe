"""The status row is cut by cells, not by bytes.

The bottom row says why a key did nothing or what the editor decided.  A
sentence wider than the row keeps its end; what is "wider" was counted in
bytes, so a sentence of accented letters, two bytes and one cell each, was cut
while it still had room.  The row now asks the fit owner (we_fit.c) for the
sentence in the cells of the row and draws it a character at a time.

The sentence here is the one the editor says when the user cancels the
question a project file raises (Project > Open project, then F9): it holds the
project file's name, which the test gives accented letters.  The row compares
the status row with the oracle of tests/wpe_driver.py (fit_end) for the cells
the row has, from the sentence the editor traced.

Run: WPE_BIN=$PWD/wpe pytest tests/test_status_row_fit.py
"""
import pytest

pytest.importorskip("pyte")

from host_tools import needs                                  # noqa: E402
import wpe_driver as drv                                       # noqa: E402
from wpe_driver import ALT, WpeSession, wait_screen            # noqa: E402

F9 = "\033[20~"
ESC = "\033"
ENTER = "\r"
SEED = "int main(void){return 0;}\n"
BOX_WAIT = 12
SETTLE = 1.5
WAS_NOT_RUN = "was not run"
# The status row keeps this many cells free: the one it starts in and the last.
STATUS_MARGIN = 2
# Two-byte letters in the project's name: 40 of them are 40 cells and 80
# bytes, so the sentence round them is wider than 79 bytes and narrower than
# the row.
LETTERS = "ñ" * 40
NARROW_LETTERS = "ñ" * 60
EXE_LINE = "EXENAME=\t$(HOME)/.local/bin/git\n"

needs_gcc = needs("gcc")


def _project(tmp_path, name):
    """A folder with a project file @name whose build writes outside it (so
    F9 asks), and the editor's HOME beside it."""
    ws = tmp_path / "ws"
    home = tmp_path / "home"
    ws.mkdir()
    (home / ".local" / "bin").mkdir(parents=True)
    (home / ".config" / "xwpe").mkdir(parents=True)
    # The program's folder is the user's own (empty), so the project's
    # EXENAME is the program's path and leads out of the start folder.
    (home / ".config" / "xwpe" / "xwperc").write_text("[Programming]\nExedir : \n")
    (ws / name).write_text("CMP=\tgcc\nCMPFLAGS=\t-g\n" + EXE_LINE + "FILES=\tmain.c\n")
    (ws / "main.c").write_text(SEED)
    return ws, home


def _traced_sentence(trace):
    """The sentence the editor said on the status row, from its trace."""
    for line in reversed(trace.read_text().splitlines()):
        if WAS_NOT_RUN in line:
            return line.split("say ", 1)[1] if "say " in line else line
    return None


def _status_row(session):
    """The status row as the user sees it, its blanks taken off."""
    return session.display()[-1].strip()


def _cancel_the_question(tmp_path, name, cols):
    """Open the project @name, F9, Esc; return (status row, sentence, room)."""
    ws, home = _project(tmp_path, name)
    trace = tmp_path / "ui.trace"
    env = {"HOME": str(home), "XWPE_UI_TRACE": str(trace)}
    with WpeSession(str(ws), SEED, filename="main.c", env_extra=env, cols=cols) as s:
        s.key(ALT.PROJECT, "p", delay=0.6)
        s.key(ENTER, delay=0.6)
        s.key(ENTER, delay=0.8)
        s.key(F9, delay=0.8)
        assert wait_screen(s, "Command from", tmo=BOX_WAIT), "\n".join(s.display())
        s.key(ESC, delay=0.8)
        s._drain(SETTLE)
        row = _status_row(s)
    return row, _traced_sentence(trace), cols - STATUS_MARGIN


# @scenario SC-test-paths-03
@needs_gcc
def test_status_row_is_cut_by_cells(tmp_path):
    """A status sentence of two-byte letters that is wider than the row in
    bytes and narrower in cells is whole on the row.  Red when the row counts
    bytes: the sentence then loses its start to the mark."""
    row, sentence, room = _cancel_the_question(tmp_path, LETTERS + ".prj", 100)
    assert sentence is not None, "the editor said no sentence about the answer"
    assert len(sentence.encode()) > room, "the premise: the sentence fits in bytes"
    assert drv.fit_end(sentence, room).cut == 0, "the premise: it does not fit in cells"
    assert row == sentence, "status row %r, the sentence is %r" % (row, sentence)


# @scenario SC-test-paths-03
@needs_gcc
def test_status_row_wider_than_the_row_keeps_its_end_whole_letters(tmp_path):
    """A sentence wider than the row in cells keeps its end: the row is the
    oracle's fit, the mark first and whole letters after it."""
    row, sentence, room = _cancel_the_question(tmp_path, NARROW_LETTERS + ".prj", 80)
    assert sentence is not None, "the editor said no sentence about the answer"
    want = drv.fit_end(sentence, room)
    assert want.cut, "the premise: the sentence fits the row"
    assert row == want.text, "status row %r, the fit gives %r" % (row, want.text)
    assert row.endswith(WAS_NOT_RUN), row
