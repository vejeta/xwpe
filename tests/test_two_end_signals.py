"""Two end signals that come together keep the text, as a logout sends them.

systemd sends SIGHUP right after SIGTERM to every login session and terminal
scope it ends.  A second signal used to end the editor at once, "the user asks
again because nothing happened", even when the loop had not yet served the
first, so the editor ended with no .ESV and no word.  A second signal that comes
less than a second after the first changes nothing now; one that comes later
still ends an editor whose save hangs at once (tests/test_signal_save.py).

Run: tests/.venv/bin/python -m pytest -q tests/test_two_end_signals.py
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

from test_signal_save import TYPED, esv_text, type_into_buffer, wait_for_exit  # noqa: E402
from wpe_driver import WpeSession  # noqa: E402

END_S = 10
# 80 keys at 100 ms are eight seconds of work: the editor is busy taking keys in.
KEYS = 80
KEY_MS = 100
LETTER = "x"

ORDERS = [
    pytest.param((signal.SIGTERM, signal.SIGHUP), id="term-hup"),
    pytest.param((signal.SIGHUP, signal.SIGTERM), id="hup-term"),
    pytest.param((signal.SIGTERM, signal.SIGTERM), id="term-term"),
    pytest.param((signal.SIGTERM, signal.SIGHUP, signal.SIGTERM), id="three"),
]


# @scenario SC-editor-end-110
@pytest.mark.parametrize("sigs", ORDERS)
def test_signals_that_come_together_keep_the_text_of_an_idle_editor(tmp_path, sigs):
    with WpeSession(str(tmp_path), "") as w:
        type_into_buffer(w)
        for sig in sigs:
            os.kill(w.proc.pid, sig)
        code = wait_for_exit(w, END_S)
        assert code is not None, "the editor did not end"
        # Two signals that are pending together are taken lowest number first, so the editor
        # ends by whichever of them it took first.
        assert code in [-sig for sig in sigs], code
        assert TYPED in esv_text(str(tmp_path))


# @scenario SC-editor-end-111
@pytest.mark.parametrize("sigs", ORDERS)
def test_signals_that_come_together_keep_the_text_of_an_editor_taking_keys(tmp_path, sigs):
    with WpeSession(str(tmp_path), "", env_extra={"XWPE_TEST_FAULT": "key-slow:%d" % KEY_MS}) as w:
        os.write(w.input_fd, (LETTER * KEYS).encode())
        for sig in sigs:
            os.kill(w.proc.pid, sig)
        code = wait_for_exit(w, END_S)
        assert code is not None, "the editor did not end"
        text = esv_text(str(tmp_path))
        assert text.startswith(LETTER), repr(text)
