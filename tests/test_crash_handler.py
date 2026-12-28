"""A crash ends the editor, whatever state the crash left it in.

A crash the C library reports from inside malloc or free holds the heap's
lock: a handler that then allocates waits for it for ever, and the user has a
frozen window.  The same is true of a handler that faults itself, that has no
stack left to run on, or that meets a call that never returns.  Each row types
text that is not saved, sets one of those off (XWPE_TEST_CRASH, at the first
'~'), and asks that the editor is gone within seconds, by the signal of the
crash, with the terminal given back, the crash file written, and the file on
disk as it was: a crash saves nothing.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_crash_handler.py
"""
import pytest

pytest.importorskip("pyte")

import terminfo  # noqa: E402
from crash_rows import CRASHES, CRASH_KEY, END_S, SEED, TYPED, assert_crash_left  # noqa: E402
from host_tools import needs, skip_where_the_crash_cannot_be_made  # noqa: E402
from test_terminal_owner import release_string  # noqa: E402
from wpe_driver import WPE_BIN, WpeSession  # noqa: E402


# @scenario SC-platform-crash-end-01
@needs("tput", "infocmp", "tic")
@pytest.mark.parametrize("kind", sorted(CRASHES))
def test_a_crash_ends_the_editor_and_gives_the_terminal_back(tmp_path, kind):
    skip_where_the_crash_cannot_be_made(kind, WPE_BIN)
    state = str(tmp_path / "state")
    database = terminfo.private_database(tmp_path)
    env = dict(terminfo.environment(database), XDG_STATE_HOME=state, XWPE_TEST_CRASH=kind)
    sig = CRASHES[kind][0]
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c",
                    expect_crash=sig) as w:
        pid = w.proc.pid
        w.key(TYPED, delay=0.5)
        w.key(CRASH_KEY, delay=0)
        code = w.ended_within(END_S, "the editor to crash")
        raw = bytes(w.raw)
    assert code == -sig, code
    assert raw.endswith(release_string(database)), \
        "the terminal was not given back:\n%r" % raw[-200:]
    assert_crash_left(tmp_path, state, pid, kind, str(tmp_path / "t.c"))
