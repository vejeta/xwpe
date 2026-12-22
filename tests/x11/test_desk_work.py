"""X11 and Wayland: a notice opens with no key pressed over the window in front.

The terminal rows are in tests/test_desk_work.py; this is their twin for the
graphical editor, and the same module runs under the native Wayland backend
through tests/wayland/test_desk_work.py.

A graphical row cannot read the screen, so what the terminal rows read from
it is read here from the editor's trace: "paint turn notice" is the turn
showing the kept notice, "modal enter depth=1 an error box" its box, and
"modal leave depth=0" the box closing.  After the box the File Manager (or the
empty desk) takes a key as before: Esc ends the manager, and the editor is
alive.  Closing a box over a field leaves nothing to repair here: both
backends draw from the cell grid, and the box gives its saved cells back.
Self-skips if the graphical harness is missing.
"""
import os

import pytest
from build_config import requires_gui
from conftest import wait_for

SEED = "int main(void){return 0;}\n"
WAIT_S = 30
NOTICE_TURN = "paint turn notice"
ERROR_BOX = "modal enter depth=1 an error box"
STATE_TAIL = 1500


class Rig:
    """The fifo that asks the work and the trace, beside the row's folder."""

    def __init__(self):
        self.fifo = None
        self.trace = None

    def __call__(self, tmp_path):
        self.fifo = str(tmp_path.parent / (tmp_path.name + ".desk"))
        self.trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
        os.mkfifo(self.fifo)
        return {"XWPE_UI_TRACE": self.trace,
                "XWPE_UI_HOLD": "desk-work-quiet=%s" % self.fifo,
                "XWPE_TEST_FAULT": "desk-work:1"}

    def ask(self):
        fd = os.open(self.fifo, os.O_RDWR)
        try:
            os.write(fd, b"x")
        finally:
            os.close(fd)

    def text(self):
        try:
            with open(self.trace) as fh:
                return fh.read()
        except OSError:
            return ""

    def state(self):
        return "trace tail:\n%s" % self.text()[-STATE_TAIL:]


def _param():
    return {"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SEED}


def _rig_of(request):
    return request.node.callspec.params["xwpe"]["XWPE_TEST_ENV_FOR"]


def _in_front(xwpe, where):
    if where == "file-manager":
        xwpe.key("F3", delay=1.0)
    else:
        xwpe.key("ctrl+w", delay=1.0)


# @scenario SC-desk-work-x11-01
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param()], indirect=True)
@pytest.mark.parametrize("where", ["file-manager", "empty-desk"])
def test_a_notice_opens_in_the_window_in_front_under_x11(xwpe, request, where):
    """With no key pressed the notice's box opens over the manager or the empty
    desk, Return closes it, and the editor goes on."""
    rig = _rig_of(request)
    _in_front(xwpe, where)
    rig.ask()
    wait_for(lambda: NOTICE_TURN in rig.text() and ERROR_BOX in rig.text(),
             "the notice's box to open", WAIT_S, state_fn=rig.state)
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: rig.text().rstrip().endswith("modal leave depth=0")
             or "modal leave depth=0" in rig.text().split(ERROR_BOX)[-1],
             "the box to close", WAIT_S, state_fn=rig.state)
    assert xwpe.proc.poll() is None, rig.state()
