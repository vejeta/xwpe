"""A question of the assistant that opened while he worked in another window has its
second from the moment he is back, under X11/Xft.

He sends a task and goes to another window; "run this command?" opens and its second
passes there.  He comes back with a y still held from the other window, or presses y as
he comes: neither runs the command.  A y after he had the question before him does.
Self-skips if the graphical harness or --enable-ai is missing.
"""
import pytest
import conftest
from build_config import requires_gui
from conftest import wait_for
from gui_owner import holds_within
from test_ai_question_net import ENV
from test_question_typeahead import WAIT_S, Held

KEEP = dict(ENV, XWPE_KEEP_ANSWER_SILENCE="1")
QUIET = "question quiet for a second"
REPEATS_S = 1.5                       # the held key repeats some thirty times in it


def _window(xwpe):
    """The X window that has the keyboard for the editor: its own, or the Wayland compositor's."""
    return xwpe.win if hasattr(xwpe, "win") else xwpe.wid


def _question_while_he_is_away(xwpe, request, tmp_path):
    """The question about the command opens in the editor's pane while the other window has the keyboard."""
    h = Held(xwpe)
    door = xwpe.door
    before = set(door.window_ids("--class", "XLogo"))
    conftest.launch_client(request.getfixturevalue("gui_owner"), tmp_path, request, ["xlogo"])
    wait_for(lambda: set(door.window_ids("--class", "XLogo")) - before, "the other window", WAIT_S)
    other = (set(door.window_ids("--class", "XLogo")) - before).pop()
    xwpe.focus()
    xwpe.key("alt+a")
    xwpe.key("a", delay=0.8)
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key_now("Return")
    door.focus(other)
    return h, door


def _still_there_and_answers(xwpe, h):
    """It is awake still, and his y runs it once he has had it before him for a second."""
    wait_for(lambda: QUIET in h.ai().rpartition("question ignored")[2], "the second of the question he is back at", WAIT_S)
    xwpe.key_now("y")
    wait_for(lambda: h.made("ranword"), "the command, after his own y", WAIT_S)


# @scenario SC-ai-two-keys-07
@requires_gui("enable-ai")
@pytest.mark.parametrize("held", [True, False], ids=["y-held-from-there", "y-as-he-comes"])
@pytest.mark.parametrize("xwpe", [KEEP], indirect=True, ids=["real-second"])
def test_a_y_from_another_window_runs_nothing(xwpe, request, tmp_path, held):
    h, door = _question_while_he_is_away(xwpe, request, tmp_path)
    if held:
        with door.held_key("y"):
            wait_for(lambda: QUIET in h.ai(), "a second with the question open and nobody there", WAIT_S)
            door.focus(_window(xwpe))
            assert not holds_within(lambda: h.made("ranword"), "the command", REPEATS_S), \
                "a y held since another window ran the command"
    else:
        wait_for(lambda: QUIET in h.ai(), "a second with the question open and nobody there", WAIT_S)
        door.tool("windowfocus", _window(xwpe), "key", "y")
        assert not holds_within(lambda: h.made("ranword"), "the command", REPEATS_S), \
            "a y pressed as he came back ran the command"
    _still_there_and_answers(xwpe, h)
