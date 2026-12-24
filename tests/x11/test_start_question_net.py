"""The start question takes a plain key only after a second of silence, on X11.

The question that asks before a folder's Arguments reach gdb opens at the
debugger's key, before the build.  A user who types on ("here is", Enter, Tab, a held
key) must not run the program with them: the question takes a plain key only
after a second in which no key was read, Esc and Alt with a letter answer at
once, and a user who waits answers with his first key.  Both key styles run.
The Wayland twin (tests/wayland/test_start_question_net.py) runs these same
bodies; the terminal rows are in tests/test_start_question_net.py.
"""
import os

import pytest
import gui_owner
from host_tools import needs

from test_startplan_debug import (ASK_WAIT_S, RAN_WAIT_S, SESSION, SETTLE_S, _trace, _wait,
                                  folder_arguments)  # noqa: F401

BURST_KEYS = 20                # keys sent in a row, with no wait between them
SILENCE_S = 1.4                # a second in which no key was read, and a little more
# A compiler that takes three seconds, first on the PATH: he types on while it builds.
SLOW_BIN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "stubs", "slowbuild")
SLOW_PATH = "%s:/usr/local/bin:/usr/bin:/bin" % os.path.normpath(SLOW_BIN)
BORLAND = dict(SESSION, PATH=SLOW_PATH)
MODERN = dict(BORLAND, XWPE_KEYS="modern")
BOTH = [BORLAND, MODERN]
STYLES = ["borland", "modern"]


def _is_modern():
    """Whether the row runs in the modern key style (its id says so)."""
    return "modern" in os.environ["PYTEST_CURRENT_TEST"]


def _command_key(xwpe, modern):
    """The user's own command key: Run/Continue in the style he uses."""
    if modern:
        xwpe.key("F5", delay=0.05)
    else:
        xwpe.key("ctrl+g", "r", delay=0.05)


def _asked(folder):
    # "startcmd ask" is written before the box is drawn, and a key that comes
    # before it is on the screen is dropped; the second line says it is there.
    return _wait(lambda: "startcmd ask debug/gdb" in _trace(folder)
                 and "ask Command from" in _trace(folder), ASK_WAIT_S)


def _answered(folder, what):
    return "startcmd answer debug/gdb %s" % what in _trace(folder)


# @scenario SC-debug-115
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", BOTH, indirect=True, ids=STYLES)
@pytest.mark.parametrize("typing", [["h", "e", "r", "e", "space", "r", "u", "n"], ["Return"],
                                    ["Tab", "r"], ["Down", "r"], ["r"], ["BackSpace"]],
                         ids=["letters", "enter", "tab", "arrow", "held_r", "backspace"])
def test_typing_on_answers_nothing(folder_arguments, xwpe, typing):
    """The user types through the build and two seconds after the box opens."""
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    _command_key(xwpe, _is_modern())
    # Keys are sent with no settle wait between them: a loaded host reads two
    # keys sent "50 ms" apart a second apart, and a second is an answer.  A first
    # burst goes while the program is built, a second as the box opens.
    for i in range(BURST_KEYS):
        xwpe.key_now(typing[i % len(typing)])
    assert _asked(folder_arguments), _trace(folder_arguments)
    for i in range(BURST_KEYS):
        xwpe.key_now(typing[i % len(typing)])
    assert "startcmd ask debug/gdb" in _trace(folder_arguments), _trace(folder_arguments)
    assert not any(_answered(folder_arguments, w) for w in ("run", "use", "cancel")), \
        _trace(folder_arguments)
    xwpe.key("Escape", delay=0.4)
    assert _wait(lambda: _answered(folder_arguments, "cancel"), ASK_WAIT_S), \
        _trace(folder_arguments)
    gui_owner.hold_for(RAN_WAIT_S, "the time a program run by the typed text would take")
    assert not (folder_arguments / "ran").exists(), "the typed text ran the program"
    assert xwpe.proc.poll() is None, "xwpe died answering the question"


def _own_home(folder):
    """A home of the user's own: a .gdbinit in it is his, one in the folder is not."""
    home = folder / "home"
    home.mkdir()
    return {"HOME": str(home)}


# The build brings the start-up file gdb would read: nothing could be asked at the key.
BROUGHT = dict(BORLAND, SLOWBUILD_GDBINIT="shell touch ran", XWPE_TEST_ENV_FOR=_own_home)


# @scenario SC-debug-115
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [BROUGHT], indirect=True, ids=["borland"])
def test_a_box_that_opened_by_itself_takes_no_plain_letter(tmp_path, xwpe):
    """After a second of silence too, r and Enter answer nothing; Alt-R does."""
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    _command_key(xwpe, False)
    assert _asked(tmp_path), _trace(tmp_path)
    for key in ("r", "Return"):
        gui_owner.hold_for(SILENCE_S, "a second in which no key is read")
        xwpe.key(key, delay=0.4)
    assert not any(_answered(tmp_path, w) for w in ("run", "use", "cancel")), _trace(tmp_path)
    assert not (tmp_path / "ran").exists()
    xwpe.key("alt+r", delay=0.4)
    assert _wait(lambda: _answered(tmp_path, "run"), ASK_WAIT_S), _trace(tmp_path)


# @scenario SC-debug-115
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [BORLAND], indirect=True, ids=["borland"])
def test_alt_answers_at_once_while_he_types(folder_arguments, xwpe):
    """Alt-R answers Run it at once, whatever he typed before."""
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    _command_key(xwpe, False)
    for letter in "here":
        xwpe.key_now(letter)
    assert _asked(folder_arguments), _trace(folder_arguments)
    xwpe.key("alt+r", delay=0.4)
    assert _wait(lambda: _answered(folder_arguments, "run"), ASK_WAIT_S), \
        _trace(folder_arguments)


# @scenario SC-debug-115
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", BOTH, indirect=True, ids=STYLES)
def test_a_user_who_waits_answers_with_his_first_key(folder_arguments, xwpe):
    """Nothing typed: after a second of silence the plain letter answers."""
    gui_owner.hold_for(SETTLE_S, "the editor to settle after its start")
    _command_key(xwpe, _is_modern())
    assert _asked(folder_arguments), _trace(folder_arguments)
    gui_owner.hold_for(SILENCE_S, "a second in which no key is read")
    xwpe.key("r", delay=0.4)
    assert _wait(lambda: _answered(folder_arguments, "run"), ASK_WAIT_S), \
        _trace(folder_arguments)
