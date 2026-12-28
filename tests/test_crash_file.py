"""A crash leaves its file under a name of its own, in the editor's state
folder, and never writes through a name somebody else planted.

The crash handler used to open the fixed name /tmp/xwpe-crash.txt: any user
could have put a link there.  Now it makes "<state>/xwpe/crash-<pid>.txt",
one file per process, new (O_EXCL, O_NOFOLLOW), in a folder it checks.

Run: tests/.venv/bin/python -m pytest -v tests/test_crash_file.py
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

from crash_rows import CRASH_NOT_WRITTEN, CRASH_SAID  # noqa: E402
from wpe_driver import WpeSession, wait_until  # noqa: E402

EXIT_DEADLINE_S = 10
EXIT_TURN_S = 0.1    # how often the end of the editor is looked for
VICTIM_TEXT = "keep me\n"
RUN_RECORDS = "run"  # the state folder's place for the records of run folders


def _state_env(tmp_path):
    """The state folder this row's editor uses, a folder that does not exist
    yet: the crash makes it."""
    return str(tmp_path / "state")


def _wait_for_exit(w, seconds):
    ended = wait_until(w, lambda: w.proc.poll() is not None, seconds,
                       what="the editor to end", turn_s=EXIT_TURN_S)
    return w.proc.poll() if ended else None


def _crash(w):
    """SIGSEGV to the exact process this row started; its exit code."""
    os.kill(w.proc.pid, signal.SIGSEGV)
    code = _wait_for_exit(w, EXIT_DEADLINE_S)
    assert code is not None, "wpe still running after SIGSEGV"
    return code


# @scenario SC-chosen-names-07
def test_a_crash_leaves_its_file_under_a_per_process_name(tmp_path):
    state = _state_env(tmp_path)
    with WpeSession(str(tmp_path), "int x;\n", env_extra={"XDG_STATE_HOME": state},
                    expect_crash=signal.SIGSEGV) as w:
        pid = w.proc.pid
        assert _crash(w) == -signal.SIGSEGV
    crash = os.path.join(state, "xwpe", "crash-%d.txt" % pid)
    assert os.path.exists(crash), (os.path.exists(state) and sorted(os.listdir(state)))
    with open(crash) as fh:
        assert fh.read().startswith("CRASH: signal %d" % signal.SIGSEGV)
    assert (os.stat(crash).st_mode & 0o777) == 0o600
    assert (os.stat(os.path.dirname(crash)).st_mode & 0o777) == 0o700


# @scenario SC-platform-crash-end-08
@pytest.mark.parametrize("folder_open", (True, False), ids=("written", "refused"))
def test_a_crash_says_where_its_file_is_or_that_there_is_none(tmp_path, folder_open):
    """The shell's screen gets one line: the crash file's name, or that it
    could not be written there."""
    state = _state_env(tmp_path)
    folder = os.path.join(state, "xwpe")
    os.makedirs(folder, mode=0o700)
    with WpeSession(str(tmp_path), "int x;\n", env_extra={"XDG_STATE_HOME": state},
                    expect_crash=signal.SIGSEGV) as w:
        if not folder_open:
            os.chmod(folder, 0o777)     # others can write it now: no crash file goes there
        crash =os.path.join(folder, "crash-%d.txt" % w.proc.pid)
        assert _crash(w) == -signal.SIGSEGV
        said = bytes(w.raw).decode("utf-8", "replace").replace("\r\n", "\n")
    assert os.path.exists(crash) == folder_open
    line = CRASH_SAID if folder_open else CRASH_NOT_WRITTEN
    assert said.endswith(line % crash), said[-300:]


# @scenario SC-chosen-names-07
def test_a_crash_does_not_write_through_a_planted_link(tmp_path):
    state = _state_env(tmp_path)
    folder = os.path.join(state, "xwpe")
    os.makedirs(folder, mode=0o700)
    victim = tmp_path / "victim"
    victim.write_text(VICTIM_TEXT)
    with WpeSession(str(tmp_path), "int x;\n", env_extra={"XDG_STATE_HOME": state},
                    expect_crash=signal.SIGSEGV) as w:
        planted = os.path.join(folder, "crash-%d.txt" % w.proc.pid)
        os.symlink(str(victim), planted)
        assert _crash(w) == -signal.SIGSEGV
    assert victim.read_text() == VICTIM_TEXT, "the crash wrote through the planted link"
    assert os.path.islink(planted)
    # The record of the run folder is there too: a crash leaves it for the next start.
    assert [n for n in os.listdir(folder) if n != RUN_RECORDS] == [os.path.basename(planted)]
