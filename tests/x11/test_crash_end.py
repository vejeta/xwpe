"""A crash of the graphical editor ends it within seconds, with its trace.

The rows of tests/test_crash_handler.py for a window: the text typed is not
saved, '~' sets off the crash (XWPE_TEST_CRASH), and the editor must go, by
the crash's signal, leaving the crash file with its trace and the file on disk
as it was.  A damaged heap, a used-up stack and a second thread's used-up
stack.  tests/wayland/test_crash_end.py runs the same rows.
"""
import pytest

from conftest import XWPE_BIN
from crash_rows import CRASHES, CRASH_KEY, END_S, TYPED, assert_crash_left
from gui_owner import wait_for
from host_tools import skip_where_the_crash_cannot_be_made

KINDS = ("heap", "stack", "thread-stack")


def _state_env(folder):
    return {"XDG_STATE_HOME": str(folder / "state")}


def _asks(kind):
    return {"XWPE_TEST_CRASH": kind, "XWPE_TEST_ENV_FOR": _state_env,
            "XWPE_TEST_EXPECT_CRASH": CRASHES[kind][0]}


# @scenario SC-platform-crash-end-02
# @scenario SC-platform-crash-end-03
@pytest.mark.parametrize("xwpe, kind", [(_asks(kind), kind) for kind in KINDS],
                         ids=KINDS, indirect=["xwpe"])
def test_a_crash_ends_the_window_with_its_trace(xwpe, kind, tmp_path):
    skip_where_the_crash_cannot_be_made(kind, XWPE_BIN)
    sig = CRASHES[kind][0]
    source = tmp_path / "t.c"
    before = source.read_text()
    pid = xwpe.proc.pid
    xwpe.type(TYPED)
    xwpe.type_now(CRASH_KEY)
    wait_for(lambda: xwpe.proc.poll() is not None, "the editor to crash", END_S)
    assert xwpe.proc.poll() == -sig
    assert_crash_left(tmp_path, str(tmp_path / "state"), pid, kind, str(source), before)
