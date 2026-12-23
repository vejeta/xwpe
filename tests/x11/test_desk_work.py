"""X11 and Wayland: a notice opens with no key pressed over the window in front,
and a click in a list is the list's own.

The terminal rows are in tests/test_desk_work.py; this is their twin for the
graphical editor, and the same module runs under the native Wayland backend
through tests/wayland/test_desk_work.py.

A graphical row cannot read the screen, so what the terminal rows read from
it is read here from the editor's trace: "paint turn notice" is the turn
showing the kept notice, "modal enter depth=1 an error box" its box, and
"modal leave depth=0" the box closing.  The click row clicks a blank row under
the last file of the File Manager's Files list (the manager opens at a known
place on the suite's 1024x768 display) and presses Enter: the file must be
read into a window (a new "buffer splice" line in the trace).  Closing a box over a field leaves nothing to repair here: both
backends draw from the cell grid, and the box gives its saved cells back.
Self-skips if the graphical harness is missing.
"""
import pytest
from build_config import requires_gui
from conftest import wait_for
from desk_work_rig import Desk

SEED = "int main(void){return 0;}\n"
WAIT_S = 30
NOTICE_TURN = "paint turn notice"
ERROR_BOX = "modal enter depth=1 an error box"
# The box has thrown away what was typed before it was seen and reads keys now.
BOX_READS = "ask error box dropped="
FILE_READ = "buffer splice"
STATE_TAIL = 1500
BLANK_FILES_ROW = (600, 400)      # under the last file of the manager's Files list


class Rig(Desk):
    """The shared Desk, built from the row's folder by the fixture."""

    def __init__(self):
        self.fifo = None

    def __call__(self, tmp_path):
        Desk.__init__(self, tmp_path)
        return self.env(1)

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
    # A box nobody asked for takes its Enter only after a second with no key.
    wait_for(lambda: "a second of silence is over" in rig.text().split(ERROR_BOX)[-1],
             "the box's second with no key", WAIT_S, state_fn=rig.state)
>>>>>>> 514ae4c0 (Let a kept notice take its Enter only after its second)
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: rig.text().rstrip().endswith("modal leave depth=0")
             or "modal leave depth=0" in rig.text().split(ERROR_BOX)[-1],
             "the box to close", WAIT_S, state_fn=rig.state)
    assert xwpe.proc.poll() is None, rig.state()


# @scenario SC-desk-work-x11-02
@requires_gui()
@pytest.mark.parametrize("xwpe", [_param()], indirect=True)
def test_a_click_below_the_last_file_then_enter_keeps_the_editor_under_x11(xwpe, request):
    """A click on a blank row under the last file selects it as before, and
    Enter then opens it: the file is read into a window, which the trace
    shows as a new buffer splice."""
    rig = _rig_of(request)
    xwpe.key("F3", delay=1.2)
    xwpe.key("Tab", delay=0.4)
    xwpe.click(*BLANK_FILES_ROW, delay=0.8)
    spliced = rig.text().count(FILE_READ)
    xwpe.key("Return", delay=1.5)
    wait_for(lambda: rig.text().count(FILE_READ) > spliced,
             "the file to be read into a window", WAIT_S, state_fn=rig.state)
    assert xwpe.proc.poll() is None, rig.state()
