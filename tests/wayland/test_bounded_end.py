"""Native-Wayland twin of tests/x11/test_bounded_end.py: a deaf editor ends on
SIGTERM or when its compositor ends, within the end's deadline
(WPE_END_GRACE_S in we_unix.c), and an idle editor still saves first.

The compositor is the row's own (the fixture of test_display_lost.py), ended
by the row.
"""
import os
import signal

import pytest

import gui_owner as owner_api
from test_display_lost import xserver  # noqa: F401  (the row's own weston)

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
    """True when the editor ended within the bound plus slack."""
    return owner_api.holds_within(lambda: xwpe.proc.poll() is not None, what,
                                  END_BOUND_S + END_SLACK_S)


# @scenario SC-bounded-end-7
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


# @scenario SC-bounded-end-8
@pytest.mark.parametrize("xwpe", [DEAF_ENV], indirect=True)
def test_a_lost_compositor_ends_a_deaf_editor(xserver, xwpe):
    """The compositor ends under a deaf editor: it leaves with 1 within the
    bound."""
    xwpe.owned.expect_display_loss()
    xwpe.owned.expect_exit(code=1)
    folder = _wait_deaf(xwpe)
    xserver.compositor.end()
    assert _ended(xwpe, "a deaf editor to end after its compositor ended"), \
        "the editor was still running after its compositor ended"
    assert xwpe.proc.returncode == 1, xwpe.proc.returncode
    assert ("xwpe: connection to the Wayland compositor lost"
            in xwpe.owned.log_text()), \
        "the deadline's end did not say why the window went"
    assert not os.path.exists(folder), "the end left the temporary folder"


# @scenario SC-bounded-end-9
@pytest.mark.parametrize("xwpe", [IDLE_ENV], indirect=True)
def test_sigterm_at_an_idle_editor_still_saves(xwpe):
    """The guard of the cost: an editor whose loop serves the request saves its
    unsaved window before it ends."""
    owner_api.seed_text(xwpe, TYPED)
    xwpe.proc.send_signal(signal.SIGTERM)
    assert _ended(xwpe, "an idle editor to end after SIGTERM")
    saved = xwpe.srcfile + ".ESV"
    assert os.path.exists(saved), sorted(os.listdir(os.path.dirname(saved)))
    with open(saved) as fh:
        assert TYPED in fh.read()
