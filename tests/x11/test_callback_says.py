"""X11 and Wayland: an error told by a callback is shown at the key loop's turn.

The terminal rows are in tests/test_callback_says.py; this is their twin for the
graphical editor, and the same module runs under the native Wayland backend
through tests/wayland/test_callback_says.py.

A graphical row cannot read the screen, so it reads the editor's trace: "notice
kept for the turn" is the text kept, "paint turn notice" the turn showing it,
"modal enter depth=1 an error box" its box.  No box may open inside the
callback ("modal under a callback") and none may open over a dialog.
Self-skips if the graphical harness is missing.
"""
import pytest
from build_config import requires_gui
from conftest import wait_for
from desk_work_rig import Desk

SEED = "int main(void){return 0;}\n"
WAIT_S = 30
KEPT = "notice kept for the turn"
TURN_NOTICE = "paint turn notice"
ERROR_BOX = "modal enter depth=1 an error box"
ANSWERED_ESC = "test callback says kind=3 answer=27"
NOT_ASKED = "question not asked"
UNDER_CALLBACK = "modal under a callback"
BOX_WORDS = "notice box says: Esc closes this; Enter, after a second"
STATE_TAIL = 1500


class Rig(Desk):
    """The shared Desk for one callback-says fault, built by the fixture."""

    def __init__(self, fault):
        self.fault = fault
        self.fifo = None

    def __call__(self, tmp_path):
        Desk.__init__(self, tmp_path)
        return {"XWPE_UI_TRACE": self.trace,
                "XWPE_UI_HOLD": "callback-says-quiet=%s" % self.fifo,
                "XWPE_TEST_FAULT": self.fault}

    def state(self):
        return "trace tail:\n%s" % self.text()[-STATE_TAIL:]


def _param(fault):
    return {"XWPE_TEST_ENV_FOR": Rig(fault), "XWPE_TEST_SOURCE": SEED}


def _rig_of(request):
    return request.node.callspec.params["xwpe"]["XWPE_TEST_ENV_FOR"]


# @scenario SC-callback-says-x11-01
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param("callback-says:1@1")], indirect=True)
def test_an_error_said_by_a_callback_opens_at_the_turn(xwpe, request):
    """With no key pressed the box opens at the turn: the text was kept, the
    turn showed it, and nothing opened inside the callback."""
    rig = _rig_of(request)
    rig.ask()
    # The editor traces the words once the box is open, so the box alone is not the end of the wait.
    wait_for(lambda: BOX_WORDS in rig.text(), "the error box to open and say what closes it", WAIT_S,
             state_fn=rig.state)
    trace = rig.text()
    assert trace.index(KEPT) < trace.index(TURN_NOTICE) < trace.index(ERROR_BOX), trace
    assert UNDER_CALLBACK not in trace, trace
    xwpe.key("Return", delay=1.0)
    assert xwpe.proc.poll() is None, rig.state()


# @scenario SC-callback-says-x11-04
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param("callback-says:2@1")], indirect=True)
def test_an_ok_notice_said_by_a_callback_is_the_error_notices_box_and_an_early_enter_keeps_it(xwpe, request):
    """An Ok notice told by a callback opens at the turn as the box nobody
    asked for, with its own words about what closes it; an Enter typed as soon
    as it is up does not close it unread, and the editor is alive."""
    rig = _rig_of(request)
    rig.ask()
    # The editor traces the words once the box is open, so the box alone is not the end of the wait.
    wait_for(lambda: BOX_WORDS in rig.text(), "the notice box to open and say what closes it",
             WAIT_S, state_fn=rig.state)
    trace = rig.text()
    assert trace.index(KEPT) < trace.index(TURN_NOTICE) < trace.index(ERROR_BOX), trace
    assert UNDER_CALLBACK not in trace, trace
    xwpe.key("Return", delay=0.2)
    wait_for(lambda: "notice box kept open for an Enter inside its second" in rig.text(),
             "the early Enter to be kept out", WAIT_S, state_fn=rig.state)
    assert xwpe.proc.poll() is None, rig.state()


# @scenario SC-callback-says-x11-02
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param("callback-says:1@3")], indirect=True)
def test_an_error_said_under_a_dialog_waits_for_it_to_close(xwpe, request):
    """No box over the Find dialog; it opens after the dialog is closed."""
    rig = _rig_of(request)
    xwpe.key("F4", delay=1.5)
    rig.ask()
    wait_for(lambda: KEPT in rig.text(), "the text to be kept", WAIT_S,
             state_fn=rig.state)
    assert ERROR_BOX not in rig.text(), rig.state()
    xwpe.key("Escape", delay=1.0)
    wait_for(lambda: ERROR_BOX in rig.text(), "the box to open after the dialog",
             WAIT_S, state_fn=rig.state)
    assert UNDER_CALLBACK not in rig.text(), rig.state()
    xwpe.key("Return", delay=1.0)
    assert xwpe.proc.poll() is None, rig.state()


# @scenario SC-callback-says-x11-03
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param("callback-says:1@1")], indirect=True)
def test_a_key_under_the_box_closes_it_and_is_given_back(xwpe, request):
    """A letter typed while the box is up closes it and goes on to the
    window: the trace says the box stepped aside, and the editor is alive."""
    rig = _rig_of(request)
    rig.ask()
    wait_for(lambda: ERROR_BOX in rig.text(), "the error box to open", WAIT_S,
             state_fn=rig.state)
    xwpe.key("z", delay=1.0)
    wait_for(lambda: "notice box stepped aside for a key" in rig.text(),
             "the box to step aside", WAIT_S, state_fn=rig.state)
    assert xwpe.proc.poll() is None, rig.state()


# @scenario SC-callback-says-x11-05
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param("callback-says:3@1")], indirect=True)
def test_a_question_asked_by_a_callback_is_not_shown_and_a_notice_says_so(xwpe, request):
    """No question box opens inside the callback, the caller is told Esc, and a
    notice about it opens at the turn."""
    rig = _rig_of(request)
    xwpe.owned.expect_not_asked()
    rig.ask()
    wait_for(lambda: ANSWERED_ESC in rig.text(), "the seam's answer", WAIT_S, state_fn=rig.state)
    wait_for(lambda: BOX_WORDS in rig.text(), "the notice box to open", WAIT_S, state_fn=rig.state)
    trace = rig.text()
    assert "modal enter" not in trace.split(TURN_NOTICE)[0], trace
    assert trace.index(NOT_ASKED) < trace.index(TURN_NOTICE), trace
    assert UNDER_CALLBACK not in trace, trace
    assert xwpe.proc.poll() is None, rig.state()
