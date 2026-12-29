"""The question a folder's command raises is built again when the screen changes size.

The box shares the screen's rows among the command, the plan's lines and its buttons when it opens.  It used
to keep that share when the terminal shrank, so its buttons were cut off the screen.  The dialog's owner now
runs the box's builder again for the new size (o->reflow): the buttons are on the screen at every size the box
can be drawn at, whether Run it is offered is decided again from the command whole, and the keys, the focus
and the quiet second begin as they do for a box the user has not seen.
"""
import pytest

from test_startcmd import (BOX_TITLE, BOX_WAIT, ENTER, ESC, Folder, RUN_IT, USE_MINE, _screen)
from wpe_driver import wait_screen, wait_until

F9 = "\033[20~"
LONG_ARGS = " ".join("-DWORD%03d=value%03d" % (i, i) for i in range(18))      # about 380 bytes: whole at 80x24
SHOWN_BUTTONS = ("Use mine", "Cancel")


def _open(folder, s):
    s.key(F9, delay=0.8)
    assert wait_screen(s, BOX_TITLE, tmo=BOX_WAIT), _screen(s)


def _buttons_shown(screen):
    return all(name in screen for name in SHOWN_BUTTONS)


def _run_it_button(screen):
    """Is Run it among the buttons?  The first of several pages names it in a sentence too."""
    return any("Run it" in row and "Cancel" in row for row in screen.split("\n"))


@pytest.mark.parametrize("size", [(60, 15), (40, 12)], ids=lambda z: "%dx%d" % z)
def test_the_buttons_are_on_the_screen_when_it_shrinks_and_after_it_grows(tmp_path, size):
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc\n")
    with folder.session() as s:
        _open(folder, s)
        assert _buttons_shown(_screen(s)), _screen(s)
        s.resize(*size)
        assert wait_until(s, lambda: _buttons_shown(_screen(s)), 10, what="the buttons at the new size"), _screen(s)
        s.resize(80, 24)
        assert wait_until(s, lambda: _buttons_shown(_screen(s)) and "Run it" in _screen(s), 10,
                          what="the buttons at the first size"), _screen(s)
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists(), "the folder's compiler ran after Esc"


def test_run_it_is_offered_only_where_the_command_is_whole(tmp_path):
    """A command that is whole at 80x24 and cut at 60x15 has no Run it there, and Alt-R runs nothing;
    when the screen grows Run it is back."""
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc %s\n" % LONG_ARGS)
    with folder.session() as s:
        _open(folder, s)
        assert _run_it_button(_screen(s)), "the command is not whole at 80x24:\n" + _screen(s)
        s.resize(60, 15)
        assert wait_until(s, lambda: _buttons_shown(_screen(s)), 10, what="the buttons"), _screen(s)
        assert not _run_it_button(_screen(s)), "Run it is offered for a command that is cut:\n" + _screen(s)
        s.key(RUN_IT, delay=0.8)
        assert not folder.marker.exists(), "Alt-R ran a command the box showed cut"
        s.resize(80, 24)
        assert wait_until(s, lambda: _run_it_button(_screen(s)), 10, what="Run it back at the first size"), _screen(s)
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()


def test_a_screen_too_small_holds_the_box_and_enter_is_never_a_yes(tmp_path):
    folder = Folder(tmp_path, "[Language/C]\nCompiler : ./fake-cc\n")
    with folder.session() as s:
        _open(folder, s)
        s.resize(30, 6)
        s._drain(0.8)
        s.key(ENTER, delay=0.6)
        s.key(RUN_IT, delay=0.6)
        assert not folder.marker.exists(), "an answer was taken from a box nobody could read"
        s.key(ESC, delay=0.6)
    assert not folder.marker.exists()
