"""What the start question keeps and what it asks again when the screen changes size.

The question is built again for each size (tests/test_startcmd_reflow.py).  These rows hold what the user
must not lose or get by accident: a key typed just after the box grew is no answer (its quiet second
begins again, also after a size the box was held at), and the focus is never handed to a button he did not
choose: a button that went takes the focus to Cancel and does not get it back when it returns.
The one-second rule is the real one here (KEEP_ANSWER_SILENCE).
"""
import pytest

from test_startcmd import BOX_TITLE, BOX_WAIT, ESC, Folder, RUN_IT, SEED, _screen
from test_startcmd_reflow import F9, LONG_ARGS
import gui_owner
from gui_owner import KEEP_ANSWER_SILENCE
from wpe_driver import WpeSession, wait_screen, wait_until

SILENCE_S = 1.3          # longer than the second the question waits for
SILENCE_WHY = "a second in which no key is typed"
TAB = "\t"
BUTTONS = ("Run it", "Use mine", "Cancel")


def _session(folder):
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), KEEP_ANSWER_SILENCE: "1"}
    return WpeSession(str(folder.ws), SEED, filename="t.c", env_extra=env)


def _open(s):
    s.key(F9, delay=0.8)
    assert wait_screen(s, BOX_TITLE, tmo=BOX_WAIT), _screen(s)


def _focused(s):
    """The one button drawn unlike the others (the focus), or None."""
    disp = s.display(drain=0)
    looks = {}
    for name in BUTTONS:
        for y, row in enumerate(disp):
            x = row.find(name)
            if x >= 0 and "Folder" not in row:
                cell = s.screen.buffer[y][x + 2]
                looks[name] = (cell.fg, cell.bg, cell.bold, cell.reverse)
    odd = [n for n in looks if list(looks.values()).count(looks[n]) == 1]
    return odd[0] if len(odd) == 1 else None


# @scenario SC-compile-28
@pytest.mark.parametrize("small", [(30, 6), (60, 15)], ids=["held", "fits"])
def test_a_plain_letter_just_after_the_box_grew_answers_nothing(tmp_path, small):
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc\n")
    with _session(folder) as s:
        _open(s)
        gui_owner.hold_for(SILENCE_S, SILENCE_WHY)       # a letter would answer the box now
        s.resize(*small)
        gui_owner.hold_for(SILENCE_S, SILENCE_WHY)
        s.resize(80, 24, delay=0)
        s.pause_at_his_pace(0.1)                 # the box is drawn, and a letter comes at once: no second has passed
        s.key("r", delay=0.3)
        assert BOX_TITLE in _screen(s), ("the letter answered the box before it was seen:\n" + _screen(s)
                                         + "\n" + folder.traced())
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists(), "the folder's command ran from a letter typed at once"


# @scenario SC-compile-28
@pytest.mark.parametrize("under", [(22, 24), (18, 24), (80, 5)], ids=["22-columns", "18-columns", "5-rows"])
def test_run_it_is_judged_again_for_a_terminal_under_the_least_grid(tmp_path, under):
    """A window that shrinks under 30 columns shows words and buttons cut off the screen: Run it is gone and
    Alt-R starts nothing; when the window grows again it is offered."""
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc\n")
    with _session(folder) as s:
        _open(s)
        gui_owner.hold_for(SILENCE_S, SILENCE_WHY)
        s.resize(30, 24)                               # exactly the least grid, then under it: the grid is the same
        s.resize(*under)
        s.key(RUN_IT, delay=0.8)
        assert not folder.marker.exists(), "Alt-R started the command of a question nobody could read"
        s.resize(80, 24)
        assert wait_until(s, lambda: "Run it" in _screen(s), 10, what="Run it back at 80 columns"), _screen(s)
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()


# @scenario SC-compile-28
@pytest.mark.parametrize("small", [(30, 6), (60, 15)], ids=["held", "fits"])
def test_the_focus_of_a_button_that_went_does_not_come_back_with_it(tmp_path, small):
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc %s\n" % LONG_ARGS)
    with _session(folder) as s:
        _open(s)
        gui_owner.hold_for(SILENCE_S, SILENCE_WHY)
        for _ in range(len(BUTTONS)):
            if _focused(s) == "Run it":
                break
            s.key(TAB, delay=0.3)
        assert _focused(s) == "Run it", _screen(s)
        s.resize(*small)
        gui_owner.hold_for(SILENCE_S, SILENCE_WHY)
        s.resize(80, 24)
        assert wait_until(s, lambda: "Run it" in _screen(s), 10, what="Run it back"), _screen(s)
        assert _focused(s) != "Run it", "the focus went back to the button that had come and gone:\n" + _screen(s)
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()
