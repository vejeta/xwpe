"""gdb speaking DAP reads the program's folder's ./.gdbinit, so the box lists
it and asks; "Use mine" starts gdb told to leave that file alone.

A Rust program is debugged through `gdb --interpreter=dap`, started in the
program's folder.  A folder that holds a ./.gdbinit gets the question every
debug start gets: Run it lets gdb read the file, Use mine starts gdb with
`-iex "set auto-load local-gdbinit off"`, before any init file, so the file
never runs and the user's own ~/.gdbinit still does.

HOME is the test's own and its ~/.gdbinit widens gdb's auto-load trust to
every folder and runs a command of its own, so a gdb that is not told to
leave the folder alone fires the folder's marker.  The canary is the real
gdb started directly in the folder with that HOME: it must fire both
markers, or the row is skipped naming the broken probe.
"""
import os
import subprocess

import pytest

from host_tools import needs
from wpe_driver import WpeSession, wait_screen
from test_startplan_debug import (CTRL_G, ENTER, ESC, RUN_IT, USE_MINE, RAN_WAIT,
                                  SETTLE, BOX_WAIT, Folder, _debug_box, _own_line_joined,
                                  _screen, _wait)

pytestmark = needs("rustc", "gdb")

CANARY_S = 40
STOP_S = 40                # rustc, gdb's start and the program's end
SEED_RS = "fn main() {\n    println!(\"hi\");\n}\n"
HOME_INIT = "set auto-load safe-path /\nshell touch %s\n"
OWN_WORDS = "gdb without the folder's ./.gdbinit"
BOX_TITLE = "Command from ./.gdbinit"


class DapFolder(Folder):
    """A start folder holding main.rs and a ./.gdbinit that touches a marker,
    and a HOME whose ~/.gdbinit trusts every folder and touches its own."""

    def __init__(self, tmp_path):
        super().__init__(tmp_path)
        self.home_ran = tmp_path / "home-ran"
        (self.home / ".gdbinit").write_text(HOME_INIT % self.home_ran)
        (self.ws / ".gdbinit").write_text("shell %s\n" % self.touch_line())

    def session(self, seed=SEED_RS, filename="main.rs"):
        return super().session(filename, seed)

    def canary(self):
        """The real gdb started in the folder fires both markers, or skip."""
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": str(self.home),
               "TERM": "dumb"}
        subprocess.run(["gdb", "-q", "-batch"], cwd=str(self.ws), env=env, timeout=CANARY_S,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        fired = self.ran.exists() and self.home_ran.exists()
        for marker in (self.ran, self.home_ran):
            if marker.exists():
                marker.unlink()
        if not fired:
            pytest.skip("canary: a gdb started directly in the folder did not fire the "
                        "folder's marker and the user's own: this probe is dead here")


# @scenario SC-debug-115
def test_gdb_dap_use_mine_leaves_the_folders_gdbinit_alone(tmp_path):
    """The box lists ./.gdbinit and offers Use mine, named for what it does;
    Use mine starts gdb, the user's own ~/.gdbinit runs, the folder's never."""
    folder = DapFolder(tmp_path)
    folder.canary()
    with folder.session() as s:
        box = _debug_box(s, BOX_TITLE)
        rows = s.display()
        buttons = [r for r in box.splitlines() if "Use mine" in r and "Cancel" in r]
        assert buttons and "Run it" in buttons[0], box
        s.key(USE_MINE, delay=0.8)
        started = _wait(s, folder.home_ran.exists, STOP_S)
        s._drain(SETTLE * 2)
    assert OWN_WORDS in _own_line_joined(rows), box
    assert started, "gdb never started after Use mine:\n" + folder.traced()
    assert not folder.ran.exists(), "gdb read the folder's ./.gdbinit after Use mine"


# @scenario SC-debug-115
def test_gdb_dap_run_it_lets_gdb_read_the_folders_gdbinit(tmp_path):
    """The same box, answered Run it: gdb reads the folder's file."""
    folder = DapFolder(tmp_path)
    folder.canary()
    with folder.session() as s:
        _debug_box(s, BOX_TITLE)
        s.key(RUN_IT, delay=0.8)
        ran = _wait(s, folder.ran.exists, STOP_S)
        s._drain(SETTLE)
    assert ran, "gdb did not read the folder's ./.gdbinit after Run it:\n" + folder.traced()
