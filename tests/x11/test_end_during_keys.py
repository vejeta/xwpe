"""The end of a graphical editor is served before the next key, however many
keys wait (X11; the native Wayland twin is tests/wayland/test_end_during_keys.py,
the terminal's is tests/test_end_during_keys.py).

The slow editor is the test seam key-slow:N (N milliseconds after every key).
The keys are typed at once and SIGHUP or SIGTERM follows: the editor must be
gone within a few seconds of the signal, with the letters it had applied in
its .ESV file, and not by the end's five-second deadline with no copy.
"""
import os
import signal

import pytest

import gui_owner as owner_api

KEYS = 80
KEY_MS = 100
LETTER = "x"
# The editor must be gone this soon after the signal (stretched by the owner's wait scale).
SERVED_S = 4
ENV = {"XWPE_TEST_FAULT": "key-slow:%d" % KEY_MS, "XWPE_TEST_SOURCE": ""}


def _ended(xwpe, what):
    """True when the editor ended within the bound, waited for as the wait
    owner waits."""
    return owner_api.holds_within(lambda: xwpe.proc.poll() is not None, what, SERVED_S)


# @scenario SC-editor-end-109
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP])
def test_the_end_comes_before_the_keys_that_wait(xwpe, sig):
    xwpe.type_now(LETTER * KEYS)
    xwpe.proc.send_signal(sig)
    assert _ended(xwpe, "the editor to end after the signal"), \
        "the editor was still applying keys %d s after the signal" % SERVED_S
    assert xwpe.proc.returncode == -sig, xwpe.proc.returncode
    saved = xwpe.srcfile + ".ESV"
    assert os.path.exists(saved), sorted(os.listdir(os.path.dirname(saved)))
    with open(saved) as fh:
        text = fh.read()
    assert text.startswith(LETTER) and len(text) < KEYS, repr(text)
