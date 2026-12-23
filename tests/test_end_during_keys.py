"""The end of the editor is served before the next key, however many keys wait.

A "kill PID", a closed terminal or a logout was served only when the editor had
no key left to read.  A run of keys that took more than the end's five seconds
to apply (a fast typist or a paste on a busy machine, a long Undo or Change
All done key by key) ended the editor by the deadline, with no .ESV file and no
word.  Now the key loop asks for the end before each key it takes: what is in
the buffer is saved and the keys not yet applied are dropped.

The slow editor is the test seam key-slow:N (N milliseconds after every key),
so the row needs no load on the machine.

Run: tests/.venv/bin/python -m pytest -q tests/test_end_during_keys.py
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

from test_signal_save import wait_for_exit  # noqa: E402
from wpe_driver import WpeSession  # noqa: E402

# 80 keys at 100 ms are eight seconds of work, more than the end's five.
KEYS = 80
KEY_MS = 100
LETTER = "x"
# The editor must be gone this soon after the signal: the key it is applying
# and the save, not the keys that wait.
SERVED_S = 3


def _typed_fast(tmp_path, sig):
    with WpeSession(str(tmp_path), "", env_extra={"XWPE_TEST_FAULT": "key-slow:%d" % KEY_MS}) as w:
        os.write(w.input_fd, (LETTER * KEYS).encode())
        os.kill(w.proc.pid, sig)
        code = wait_for_exit(w, SERVED_S)
        assert code is not None, "the editor was still applying keys %d s after the signal" % SERVED_S
        assert code == -sig, code


PASTE_START = b"\033[200~"
PASTE_CUT_SAYS = b"A paste was still arriving"


def _ended_with(tmp_path, data):
    """Send @data to a slow editor, end it with SIGHUP and return what it printed."""
    with WpeSession(str(tmp_path), "", env_extra={"XWPE_TEST_FAULT": "key-slow:%d" % KEY_MS}) as w:
        os.write(w.input_fd, data)
        os.kill(w.proc.pid, signal.SIGHUP)
        assert wait_for_exit(w, SERVED_S) is not None, "the editor did not end"
        return bytes(w.raw)


# @scenario SC-editor-end-116
def test_an_end_that_cuts_a_paste_says_so(tmp_path):
    """A paste whose end never arrived (the rest is still on its way) is cut by the end: the line
    the end prints says that its rest was not kept."""
    printed = _ended_with(tmp_path, PASTE_START + (LETTER * KEYS).encode())
    assert PASTE_CUT_SAYS in printed, printed[-300:]


# @scenario SC-editor-end-117
def test_an_end_that_cuts_typing_says_nothing_of_a_paste(tmp_path):
    printed = _ended_with(tmp_path, (LETTER * KEYS).encode())
    assert PASTE_CUT_SAYS not in printed, printed[-300:]


# @scenario SC-editor-end-108
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP])
def test_the_end_comes_before_the_keys_that_wait(tmp_path, sig):
    _typed_fast(tmp_path, sig)
    saved = os.path.join(str(tmp_path), "t.c.ESV")
    assert os.path.exists(saved), sorted(os.listdir(str(tmp_path)))
    with open(saved) as fh:
        text = fh.read()
    assert text.startswith(LETTER), "the letters applied before the end are not in the copy: %r" % text
    assert len(text) < KEYS, "all the keys were applied before the end was served"
