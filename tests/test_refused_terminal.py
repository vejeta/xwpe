"""A terminal the editor cannot drive: it says so and exits 1.

TERM=dumb has no cursor addressing, so the terminal start refuses it with
"Terminal Not in the right mode" and status 1, before any window exists.
What the user gets: that line and a clean exit, not a crash -- the end
of the session it runs then must not reach for a window that was never
made.
"""
import gui_owner
from wpe_driver import WPE_BIN

REFUSAL_TIMEOUT_S = 20
EXIT_REFUSED = 1
REFUSAL_LINE = "Terminal Not in the right mode"


# @scenario SC-session-end-18
def test_a_terminal_without_cursor_addressing_is_refused_cleanly():
    done = gui_owner.Terminal.run(gui_owner.current(), WPE_BIN, [],
                                  REFUSAL_TIMEOUT_S, extra_env={"TERM": "dumb"})
    said = (done.stdout or b"").decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, said)
    assert REFUSAL_LINE in said, said


# What a terminal mode is switched with: a private-mode set or reset (mouse,
# paste), an OSC (pointer shape), and the keyboard protocol's push, pop and
# query.  A terminal that is refused has had none of them turned on.
MODE_INTRODUCERS = ("\x1b[?", "\x1b]", "\x1b[>", "\x1b[<", "\x1b[=")


# @scenario SC-session-end-19
def test_a_refused_terminal_gets_no_mode_written():
    """TERM=dumb is refused before any mode is turned on, and the end of the
    session does not switch off what was never switched on: the output holds
    the refusal line and no mode sequence, so a dumb terminal never gets mouse,
    paste, pointer-shape or keyboard-protocol bytes it cannot read."""
    done = gui_owner.Terminal.run(gui_owner.current(), WPE_BIN, [],
                                  REFUSAL_TIMEOUT_S, extra_env={"TERM": "dumb"})
    said = (done.stdout or b"").decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, said)
    assert REFUSAL_LINE in said, said
    written = [m for m in MODE_INTRODUCERS if m in said]
    assert not written, "a refused terminal was sent %r: %r" % (written, said)
