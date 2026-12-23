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

from test_end_in_a_save import (BACKUP_ROWS, LONG_ROWS, _file_whole_or_copy_has_the_text,  # noqa: E402
                                _rows)
from test_signal_save import TYPED, esv_text, type_into_buffer, wait_for_exit  # noqa: E402
from wpe_driver import ALT, WpeSession, wait_until  # noqa: E402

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


# @scenario SC-editor-end-113
@pytest.mark.parametrize("sigs", ORDERS)
def test_signals_that_come_together_keep_the_text_with_a_box_open(tmp_path, sigs):
    with WpeSession(str(tmp_path), "") as w:
        type_into_buffer(w)
        w.menu(ALT.SEARCH, "f", delay=1.0)          # Search > Find: a box is open
        for sig in sigs:
            os.kill(w.proc.pid, sig)
        code = wait_for_exit(w, END_S)
        assert code is not None, "the editor did not end"
        assert TYPED in esv_text(str(tmp_path))


def _two_signals_in_a_save(tmp_path, sigs, rows, begun):
    """Start a slow Save of @rows rows, wait for the event @begun(path, old_size) says the step
    was reached, send @sigs together, and check the new text is in the file or the .ESV."""
    old = _rows(rows)
    with WpeSession(str(tmp_path), old, env_extra={"XWPE_TEST_FAULT": "save-slow:100"}, cols=100) as w:
        size = os.path.getsize(w.path)
        w.key("X", delay=0.6)
        w.key(ALT.FILE, "s", delay=0.0)
        assert wait_until(w, lambda: begun(w.path, size), END_S, what="the Save to reach its step"), \
            "the Save never reached the step"
        for sig in sigs:
            os.kill(w.proc.pid, sig)
        code = wait_for_exit(w, END_S)
        assert code is not None, "the editor did not end"
    _file_whole_or_copy_has_the_text(tmp_path, "t.c", "X" + old, old)


# @scenario SC-editor-end-114
@pytest.mark.parametrize("sigs", ORDERS)
def test_signals_that_come_together_during_the_backup_copy_keep_the_text(tmp_path, sigs):
    _two_signals_in_a_save(tmp_path, sigs, BACKUP_ROWS,
                           lambda path, size: os.path.exists(os.path.splitext(path)[0] + ".bak"))


# @scenario SC-editor-end-115
@pytest.mark.parametrize("sigs", ORDERS)
def test_signals_that_come_together_during_the_write_keep_the_text(tmp_path, sigs):
    _two_signals_in_a_save(tmp_path, sigs, LONG_ROWS, lambda path, size: os.path.getsize(path) < size)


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
