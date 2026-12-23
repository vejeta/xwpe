"""Two end signals that come together keep the text of a graphical editor (X11;
the native Wayland twin is tests/wayland/test_two_end_signals.py, the
terminal's is tests/test_two_end_signals.py).

systemd sends SIGHUP right after SIGTERM to a login session or a terminal
scope it ends.  The second signal, less than a second after the first, must
change nothing: the editor saves its unsaved window and ends as for one.
"""
import os
import signal

import pytest

import gui_owner as owner_api

TYPED = "hello two signals"
# The deadline of we_unix.c (WPE_END_GRACE_S) and the slack a loaded machine
# is given on top of it (both stretched by the owner's wait scale).
END_BOUND_S = 5
END_SLACK_S = 8
IDLE_ENV = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}
ORDERS = [
    pytest.param((signal.SIGTERM, signal.SIGHUP), id="term-hup"),
    pytest.param((signal.SIGHUP, signal.SIGTERM), id="hup-term"),
    pytest.param((signal.SIGTERM, signal.SIGHUP, signal.SIGTERM), id="three"),
]


def _ended(xwpe, what):
    """True when the editor ended within the bound plus slack, waited for as
    the wait owner waits."""
    return owner_api.holds_within(lambda: xwpe.proc.poll() is not None, what,
                                  END_BOUND_S + END_SLACK_S)


# @scenario SC-editor-end-112
@pytest.mark.parametrize("xwpe", [IDLE_ENV], indirect=True)
@pytest.mark.parametrize("sigs", ORDERS)
def test_signals_that_come_together_keep_the_text(xwpe, sigs):
    owner_api.seed_text(xwpe, TYPED)
    for sig in sigs:
        xwpe.proc.send_signal(sig)
    assert _ended(xwpe, "the editor to end after two signals")
    saved = xwpe.srcfile + ".ESV"
    assert os.path.exists(saved), sorted(os.listdir(os.path.dirname(saved)))
    with open(saved) as fh:
        assert TYPED in fh.read()
