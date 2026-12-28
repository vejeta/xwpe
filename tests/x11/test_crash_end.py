"""A crash inside the C library's heap ends the graphical editor within seconds.

The rows of tests/test_crash_handler.py for a window: the text typed is not
saved, '~' damages the heap (XWPE_TEST_CRASH=heap), and the editor must go,
by SIGABRT, leaving the crash file with its trace and the file on disk as it
was.  tests/wayland/test_crash_end.py runs the same rows.
"""
import pytest

from conftest import XWPE_BIN
from crash_rows import CRASHES, CRASH_KEY, END_S, TYPED, assert_crash_left
from gui_owner import wait_for
from host_tools import skip_where_the_crash_cannot_be_made

KIND = "heap"


def _state_env(folder):
    return {"XDG_STATE_HOME": str(folder / "state")}


# @scenario SC-platform-crash-end-02
# @scenario SC-platform-crash-end-03
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_CRASH": KIND, "XWPE_TEST_ENV_FOR": _state_env,
                                   "XWPE_TEST_EXPECT_CRASH": CRASHES[KIND][0]}],
                         indirect=True)
def test_a_damaged_heap_ends_the_editor_with_its_trace(xwpe, tmp_path):
    skip_where_the_crash_cannot_be_made(KIND, XWPE_BIN)
    sig = CRASHES[KIND][0]
    source = tmp_path / "t.c"
    before = source.read_text()
    pid = xwpe.proc.pid
    xwpe.type(TYPED)
    xwpe.type_now(CRASH_KEY)
    wait_for(lambda: xwpe.proc.poll() is not None, "the editor to crash", END_S)
    assert xwpe.proc.poll() == -sig
    assert_crash_left(tmp_path, str(tmp_path / "state"), pid, KIND, str(source), before)
