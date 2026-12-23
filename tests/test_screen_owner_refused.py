"""A paint the owner refuses is said, and nothing of it is left half done.

The owner's queue of kept paints can be full; the test fault
paint-refuse:N@2 (the debugger's stop) and @3 (its end) refuse that paint as
if it were.  What the user sees when a debugger's stop is refused while a box
is open: the box stays whole, the editor answers its keys, and the debugger's
keys do not say that the program still runs at a program that stopped.
"""
import test_legacy_debuggers as legacy
from build_config import requires
from test_ai_tool_line_asked import _command
from test_screen_owner_modal import (
    BOX_TITLE, END_LINE, SDB, _env, _screen, _stub_end_delay_s,
    _stub_under_the_approval_box, _trace)

REFUSE_STOP = "paint-refuse:1@2"
REFUSED_STOP = "paint refused the program's stop"
RUNNING_KEY = "Pause"       # on the bottom row while the debugger's program runs


def _run_stop_under_the_box(tmp_path, fault):
    """The stand-in runs its continue, the program ends and the debugger says
    so late, while the assistant's question box is open.  Returns (screen
    under the box, trace, Messages once the box was answered, the screen)."""
    cmd = _command(tmp_path, 784)
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    extra = _env(tmp_path, reply)
    if fault:
        extra["XWPE_TEST_FAULT"] = fault
    with legacy._session(tmp_path, SDB, continue_delay_s=_stub_end_delay_s(),
                         extra=extra) as w:
        legacy._start_session(w, tmp_path, SDB)
        _stub_under_the_approval_box(w, tmp_path)
        w._drain(_stub_end_delay_s() + 2)
        under = _screen(w)
        w.key("n", delay=1.0)
        w._drain(2)
        return under, _trace(tmp_path), legacy._messages(w), _screen(w)


@requires("enable-ai")
def test_a_run_stop_under_a_box_is_shown_when_it_closes(tmp_path):
    """The control: with nothing refused, the end of the program that comes
    under the question box is kept and shown when the box closes."""
    under, traced, messages, after = _run_stop_under_the_box(tmp_path, None)
    assert BOX_TITLE in under, under
    assert REFUSED_STOP not in traced, traced
    assert END_LINE in messages, messages
    assert RUNNING_KEY not in after, after


@requires("enable-ai")
def test_a_refused_run_stop_leaves_the_keys_of_a_stopped_program(tmp_path):
    """The queue refuses the stop that came under the box.  It is not drawn,
    and the debugger's keys do not say that the program runs at a program that
    stopped."""
    under, traced, _messages, after = _run_stop_under_the_box(tmp_path, REFUSE_STOP)
    assert BOX_TITLE in under, "the box is gone:\n" + under
    assert REFUSED_STOP in traced, traced
    assert RUNNING_KEY not in after, "the keys still say the program runs:\n" + after
