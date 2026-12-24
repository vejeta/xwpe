"""A key sent together with the new size answers the box built for that size?  Not before it is drawn (X11).

The editor is held (stopped) while a key and a new window size are sent, then let go: it meets the size and the
key in one go, so the key waits in the queue while the question is built again.  The key was the box's answer
once the box was up for a second: Alt-R ran the folder's command on a box nobody had seen at its new size.
The terminal rows are in tests/test_box_reflow_queued_keys.py, the Wayland ones in
tests/wayland/test_box_reflow_queued_keys.py.
"""
import os
import stat

import pytest

import gui_owner
from resize_owner import make_the_window_sizeable, resize_window

TRACE = "ui.trace"
SESSION = {"XWPE_UI_TRACE": TRACE, "XDG_STATE_HOME": ""}
ASK_S = 20
SETTLED_S = 1.2           # the box has been up a second: a plain key would answer it
SMALL = (420, 250)
FULL = (1000, 750)
LONG_ARGS = " ".join("-DWORD%03d=value%03d" % (i, i) for i in range(18))

FAKE = '''#!/bin/sh
touch "%(marker)s"
exit 1
'''


def _trace(tmp_path):
    try:
        return (tmp_path / TRACE).read_text()
    except OSError:
        return ""


@pytest.fixture
def folder_command(tmp_path):
    fake = tmp_path / "fake-cc"
    fake.write_text(FAKE % {"marker": tmp_path / "ran-fake"})
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    (tmp_path / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc %s\n" % LONG_ARGS)
    return tmp_path


@pytest.mark.parametrize("xwpe", [SESSION], indirect=True)
def test_alt_r_sent_with_the_new_size_does_not_run_the_command(folder_command, xwpe):
    make_the_window_sizeable(xwpe)
    xwpe.key("F9", delay=0.4)
    assert gui_owner.holds_within(lambda: "startcmd ask build/C" in _trace(folder_command), "the question", ASK_S, poll=0.2)
    resize_window(xwpe, SMALL[0], SMALL[1], str(folder_command / TRACE))
    gui_owner.hold_for(SETTLED_S, "the question to have been up for a second at its small size")
    with gui_owner.held(xwpe, keys=1):
        xwpe.door.resize(xwpe.win, FULL[0], FULL[1], wait=False)
        xwpe.key_now("alt+r")
    gui_owner.hold_for(SETTLED_S, "the editor to take the size and the key")
    assert "startcmd answer build/C run" not in _trace(folder_command), _trace(folder_command)[-600:]
    assert not os.path.exists(str(folder_command / "ran-fake")), "the command ran on a key sent with the size"
    xwpe.key("Escape", delay=0.4)
    assert xwpe.proc.poll() is None
