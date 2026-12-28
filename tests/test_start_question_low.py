"""The question about a folder's command on a screen of few rows.

A phone over ssh and a tiled window have 8 to 12 rows.  The box that asks before the folder's Arguments are
run used to need ten: under that its frame was cut and no button was on the screen.  Every answer is in view at
every size the editor takes, what is asked is read page by page, and Run it stands on the last page only.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_start_question_low.py
"""
import re

import pytest

from test_startcmd import Folder, _screen, _wait
from wpe_driver import WpeSession

CTRL_F9, ESC, ALT_R, PAGE_DOWN = "\033[20;5~", "\033", "\033r", "\033[6~"
SEED = "int main(void){return 0;}\n"
ARGUMENTS = "[Programming]\nArguments : from-the-folder\n"
BOX_WAIT = 20
MOST_PAGES = 20
BOX_ROW = re.compile(r"^xx(.*)x.{0,2}$")   # a row inside the box, the frames of box and window around it
# what the box says, each a word that is whole on one row at every width here
SAID = ("sets", "from-the-folder", "Arguments", "setting", "Folder:")


def _answers(folder):
    return re.findall(r"startcmd answer \S+ (\S+)", folder.traced())


def _ask(folder, s):
    s.key(CTRL_F9, delay=0.0)
    assert _wait(s, lambda: "Cancel" in _screen(s) and "startcmd page" in folder.traced(), BOX_WAIT), _screen(s)


def _read_all(s):
    """Turn every page; what was on the screen of each, the last page last."""
    seen = [_screen(s)]
    while "Next" in seen[-1] and len(seen) < MOST_PAGES:
        s.key(PAGE_DOWN, delay=0.4)
        seen.append(_screen(s))
    return seen


def _session(folder, cols, rows):
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace)}
    return WpeSession(str(folder.ws), SEED, env_extra=env, cols=cols, rows=rows)


def _run_button(page):
    """Run it stands among the answers: on the row that also has Cancel."""
    return any("Run it" in row and "Cancel" in row for row in page.split("\n"))


def _check_pages(seen):
    for n, page in enumerate(seen):
        assert "Use mine" in page and "Cancel" in page, "page %d has not every answer:\n%s" % (n + 1, page)
        assert _run_button(page) == (n == len(seen) - 1), "Run it stands on the last page only:\n" + page
    whole = "\n".join(seen)
    glued = "".join(_read(page) for page in seen)
    for word in SAID:
        assert word in whole or word.replace(" ", "") in glued, "%r was on no page:\n%s" % (word, whole)


def _read(page):
    """The rows of words on a page, joined as they read: no frame, no wrap mark, no blanks."""
    words = []
    for row in page.split("\n"):
        inner = BOX_ROW.match(row)
        if inner and not any(word in row for word in ("Cancel", "Next", "Back")):
            words.append(inner.group(1).strip().rstrip("\\"))
    return "".join(words).replace(" ", "")


@pytest.mark.parametrize("cols,rows", [(80, 8), (40, 8), (30, 8), (80, 9), (40, 9), (40, 12), (60, 15)])
def test_every_answer_is_in_view_and_every_word_is_reached(tmp_path, cols, rows):
    folder = Folder(tmp_path, ARGUMENTS)
    with _session(folder, cols, rows) as s:
        _ask(folder, s)
        _check_pages(_read_all(s))
        assert not _answers(folder), "turning pages answered: %s" % _answers(folder)
        s.key(ESC, delay=0.6)
        assert _wait(s, lambda: _answers(folder) == ["cancel"], BOX_WAIT), folder.traced()[-1500:]
        assert "Cancel" not in _screen(s), _screen(s)


@pytest.mark.parametrize("cols,rows", [(80, 6), (30, 6), (80, 7), (40, 7)])
def test_a_screen_with_no_row_to_read_on_still_shows_what_answers_and_no_run(tmp_path, cols, rows):
    folder = Folder(tmp_path, ARGUMENTS)
    with _session(folder, cols, rows) as s:
        _ask(folder, s)
        shown = _screen(s)
        assert "Use mine" in shown and "Cancel" in shown and not _run_button(shown), shown
        assert "needs 8 rows" in shown, "the box does not say why Run it is missing:\n" + shown
        s.key(ALT_R, delay=1.6)
        assert not _answers(folder), "Run it was taken where it is not offered: %s" % _answers(folder)
        s.key(ESC, delay=0.6)
        assert _wait(s, lambda: _answers(folder) == ["cancel"], BOX_WAIT), folder.traced()[-1500:]


def test_a_screen_shrunk_with_the_box_open_keeps_its_answers(tmp_path):
    folder = Folder(tmp_path, ARGUMENTS)
    with _session(folder, 80, 24) as s:
        _ask(folder, s)
        s.resize(40, 8)
        _check_pages(_read_all(s))
        s.resize(80, 24)
        assert _wait(s, lambda: "Run it" in _screen(s) and "Next" not in _screen(s), BOX_WAIT), _screen(s)
        s.key(ESC, delay=0.6)
        assert _wait(s, lambda: _answers(folder) == ["cancel"], BOX_WAIT), folder.traced()[-1500:]
