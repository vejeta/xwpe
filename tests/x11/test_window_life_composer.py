"""The assistant's composer ended by its own close key, under X11/Xft.

Twin of the composer rows of tests/test_window_life.py (L3).  Ctrl-W inside
the multi-line composer is a cancel: nothing is sent, no Esc is needed, and
the next letter typed lands in the window that was under the composer.  The
sanitizer build ends the editor at the first report, so a dead editor is the
red.  Self-skips if the X11 harness or --enable-ai is missing.
"""
import os
import subprocess

import pytest
from conftest import XWPE_BIN

TYPED_KEY = "z"
COMPOSER_TEXT = "what the composer holds"
TRACE_NAME = "ai.trace"
STREAM_START = "stream start"     # the trace line of a request that went out

TASK_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "MOCK-REPLY-MARKER",
    "XWPE_AI_TRACE": TRACE_NAME,       # relative: the editor runs in the row's folder
    "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
}


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


def read_source(xwpe):
    """The text of the window's file as written to disk."""
    with open(xwpe.srcfile) as fh:
        return fh.read()


# @scenario SC-window-lifetime-L3
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [TASK_ENV], indirect=True)
def test_a_letter_after_the_composers_close_key_goes_to_the_window_under_it(xwpe):
    """Ctrl-W in the composer: the editor lives, nothing is sent, and the next
    letter is typed into the file window under the composer."""
    before = read_source(xwpe)
    xwpe.key("alt+g", delay=0.6)                 # the assistant's prefix
    xwpe.key("g", delay=1.0)                     # the agent task prompt
    xwpe.type(COMPOSER_TEXT, delay=0.6)
    xwpe.key("alt+m", delay=1.5)                 # Multi-line: the composer
    xwpe.key("ctrl+w", delay=1.0)                # its own close key
    assert xwpe.proc.poll() is None, "the editor died on the composer's close key"
    xwpe.key(TYPED_KEY, delay=0.6)
    xwpe.key("F2", delay=1.0)                    # save the window now on top
    xwpe.key("Escape", delay=1.0)                # the key that used to end the composer's loop
    assert xwpe.proc.poll() is None, "the editor died after the composer's close key"
    assert read_source(xwpe) == TYPED_KEY + before, \
        "the letter did not land in the window under the composer"
    trace = os.path.join(os.path.dirname(xwpe.srcfile), TRACE_NAME)
    sent = open(trace).read() if os.path.exists(trace) else ""
    assert STREAM_START not in sent, "a request went out:\n%s" % sent
