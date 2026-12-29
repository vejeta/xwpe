"""A graphical editor that is asked to end, or that loses its X server, ends
whatever loop it is in (X11; the native Wayland twin is
tests/wayland/test_bounded_end.py, the terminal's is tests/test_bounded_end.py).

SIGTERM, SIGHUP and a lost display are left to the editor's key loop, which
saves the unsaved windows and ends.  A loop with a bug that never gets back to
that wait used to leave the editor deaf for ever: at full speed, deaf to
SIGTERM, outliving the run that started it for days.  The end now has a
deadline (WPE_END_GRACE_S in we_unix.c).

The deaf loop is the test seam XWPE_TEST_FAULT=deaf-wait:1: the key loop's
first turn watches the display (so a lost connection is noticed) and never
polls the end request's pipe.  The rows act only after the editor's trace says
it is in that loop.

test_sigterm_ends_a_deaf_editor
    Red without the deadline: still running after the bound.
test_a_lost_x_server_ends_a_deaf_editor
    The X server ends under a deaf editor: it leaves with 1 within the bound.
    Red without the deadline.
test_sigterm_at_an_idle_editor_still_saves
    The guard: a loop that serves the request is not cut short; the unsaved
    window is in its .ESV file.
"""
import os
import signal

import pytest

import gui_owner as owner_api
from test_display_lost import xserver  # noqa: F401  (the row's own X server)

# The deadline of we_unix.c (WPE_END_GRACE_S) and the slack a loaded machine
# is given on top of it (both stretched by the owner's wait scale).
END_BOUND_S = 5
END_SLACK_S = 8
TRACE_NAME = "ui.trace"
DEAF_LINE = "deaf wait entered"
TYPED = "hello bounded end"
DEAF_ENV = {"XWPE_TEST_FAULT": "deaf-wait:1", "XWPE_UI_TRACE": TRACE_NAME,
            "XWPE_TEST_SOURCE": "int x;\n"}
IDLE_ENV = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}


def _wait_deaf(xwpe):
    """Type the key that takes the editor to the deaf loop (the seam leaves the
    first turn alone) and wait until the editor says it is in it."""
    xwpe.type_now("a")
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    owner_api.wait_for(lambda: DEAF_LINE in owner_api.trace_text(path),
                       "the editor to enter the deaf loop", 30)
    return _with_a_file(owner_api.run_folder_said(path))


def _with_a_file(folder):
    """@folder, the editor's temporary one, with a file in it: a copy such as
    a command's room keeps there, which goes with the editor however it ends."""
    with open(os.path.join(folder, "copy.c"), "w") as fh:
        fh.write(TYPED)
    return folder


def _ended(xwpe, what):
    """True when the editor ended within the bound plus slack, waited for as
    the wait owner waits."""
    return owner_api.holds_within(lambda: xwpe.proc.poll() is not None, what,
                                  END_BOUND_S + END_SLACK_S)


# @scenario SC-bounded-end-4
@pytest.mark.parametrize("xwpe", [DEAF_ENV], indirect=True)
def test_sigterm_ends_a_deaf_editor(xwpe):
    """SIGTERM to an editor whose loop never polls the end request: it ends by
    the signal within the bound."""
    folder = _wait_deaf(xwpe)
    xwpe.proc.send_signal(signal.SIGTERM)
    assert _ended(xwpe, "a deaf editor to end after SIGTERM"), \
        "the editor was still running after SIGTERM"
    assert xwpe.proc.returncode == -signal.SIGTERM, xwpe.proc.returncode
    assert not os.path.exists(folder), "the end left the temporary folder"


# @scenario SC-bounded-end-5
@pytest.mark.parametrize("xwpe", [DEAF_ENV], indirect=True)
def test_a_lost_x_server_ends_a_deaf_editor(xserver, xwpe):
    """The X server ends under a deaf editor: it leaves with 1 within the
    bound."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    folder = _wait_deaf(xwpe)
    xserver.server.end()
    assert _ended(xwpe, "a deaf editor to end after its X server ended"), \
        "the editor was still running after its X server ended"
    assert xwpe.proc.returncode == 1, xwpe.proc.returncode
    assert "xwpe: connection to the X server lost" in xwpe.owned.log_text(), \
        "the deadline's end did not say why the window went"
    assert not os.path.exists(folder), "the end left the temporary folder"


# @scenario SC-bounded-end-6
@pytest.mark.parametrize("xwpe", [IDLE_ENV], indirect=True)
def test_sigterm_at_an_idle_editor_still_saves(xwpe):
    """The guard of the cost: an editor whose loop serves the request saves
    its unsaved window before it ends."""
    owner_api.seed_text(xwpe, TYPED)
    xwpe.proc.send_signal(signal.SIGTERM)
    assert _ended(xwpe, "an idle editor to end after SIGTERM")
    saved = xwpe.srcfile + ".ESV"
    assert os.path.exists(saved), sorted(os.listdir(os.path.dirname(saved)))
    with open(saved) as fh:
        assert TYPED in fh.read()
