"""A key typed just after the Esc that stops a Grep never reaches its list (X11, and Wayland).

A search the user stops opens a list the user has not seen.  The keys typed
while it ran are dropped and told, also when it was stopped before its row
showed (about 300 ms): a Return typed right after the Esc would otherwise open
whatever the list holds.  The editor holds a fifo (XWPE_UI_HOLD="work
Grep=<fifo>") at the work's first look, as tests/x11/test_work_look.py does;
the row types with the server and then writes to the fifo, so the keys are in
the queue at the look by order of events and no clock decides.  The terminal
rows are in tests/test_work_search.py; the same module runs under the native
Wayland backend through tests/wayland/test_work_search.py.
"""
import os
import re

import pytest
from conftest import wait_for
from wpe_driver import release_fifo_hold

WAIT_S = 20.0
UI_TRACE = "ui.trace"            # relative: the editor runs in the row's folder
HOLD_FIFO = "../work-hold-search.fifo"
HOLD_ENV = {
    "XWPE_UI_TRACE": UI_TRACE,
    "XWPE_UI_HOLD": "work Grep=%s" % HOLD_FIFO,
    "XDG_STATE_HOME": "",
}
HELD = "hold work Grep"
END_STOPPED = "work end Grep stopped=1"
KEYS_DROPPED = "work end Grep keys dropped="
NEEDLE = "needle"
FILES = ("a.c", "b.c", "c.c")


def _ui(folder):
    try:
        with open(os.path.join(folder, UI_TRACE)) as fh:
            return fh.read()
    except OSError:
        return ""


@pytest.mark.parametrize("xwpe", [HOLD_ENV], indirect=True)
def test_a_return_typed_after_the_esc_is_dropped_not_taken_by_the_list(xwpe):
    folder = os.path.dirname(xwpe.srcfile)
    fifo = os.path.normpath(os.path.join(folder, HOLD_FIFO))
    if os.path.exists(fifo):
        os.unlink(fifo)
    os.mkfifo(fifo)
    for name in FILES:
        with open(os.path.join(folder, name), "w") as fh:
            fh.write("a line with the %s in it\n" % NEEDLE)
    xwpe.key("alt+f", delay=0.5)
    xwpe.key("g", delay=1.0)
    xwpe.type(NEEDLE)
    xwpe.key("Return", delay=0.2)
    wait_for(lambda: HELD in _ui(folder), "the editor to stop at the hold of the Grep", WAIT_S)
    xwpe.type("q")
    xwpe.key("Escape", delay=0.2)
    xwpe.key("Return", delay=0.2)
    release_fifo_hold(fifo, WAIT_S)
    wait_for(lambda: END_STOPPED in _ui(folder), "the Grep to end stopped", WAIT_S)
    wait_for(lambda: KEYS_DROPPED in _ui(folder), "the keys typed after the Esc to be dropped", WAIT_S)
    found = re.search(KEYS_DROPPED + r"(\d+)", _ui(folder))
    assert found and int(found.group(1)) >= 1, _ui(folder)    # the Return after the Esc
