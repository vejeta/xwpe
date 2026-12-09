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
