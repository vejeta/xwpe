"""The window opens although the desktop's font setting does not answer,
and a setting that names a font the machine lacks does not set the cell.

At start-up the graphical editor asks the desktop for its monospace font
(`gsettings get ...`).  A settings service that hangs must cost the user a
short wait at most, never the window: the query is a command of the
children's owner with a deadline, and the editor falls back to "monospace".

A setting can also answer with a family that is not installed: Homebrew's
gsettings on macOS answers GNOME's default, "Adwaita Mono".  The font map
then substitutes a face of its own choosing -- a proportional one -- whose
wide "M" sets the cell, and every letter is drawn alone in a cell too wide
for it.  The editor keeps "monospace" then, so its grid is the one a
"monospace" setting of the same size gives.
"""
import os
import re
import stat
import sys

import pytest

import gui_owner as owner_api
from conftest import _find_xwpe_window, _sleep, launch_editor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import program_gate  # noqa: E402

# The query's deadline is 1.5 s; the window must be up well inside this.
WINDOW_S = 8.0
GONE_S = 6.0

STUB = '''#!/bin/sh
echo $$ > "%(dir)s/gsettings.pid"
@@STAY@@
'''

# A `gsettings` that answers at once, as the desktop's does.
ANSWER_STUB = '''#!/bin/sh
echo "%s"
'''
# No machine has this family; the size is the one the suite pins, so the
# two editors differ in the family alone.
ABSENT_SETTING = "'Xwpe Absent Family 10'"
GENERIC_SETTING = "'monospace 10'"
TRACE = "ui.trace"
# The grid the editor takes; the last one is the size its first frame has.
TAKEN_GRID = re.compile(r"grid (\d+)x(\d+) taken")
SETTLE_S = 1.5


def _pid_alive(pid):
    """True while pid runs (a zombie has ended), asked of the process table
    through the one owner (gui_owner.process_running), never kill(pid, 0)."""
    return owner_api.process_running(pid)


def _state(pid):
    """The kernel's one-line state of @pid, for a failure message."""
    try:
        with open("/proc/%d/status" % pid) as fh:
            return next((l.strip() for l in fh if l.startswith("State:")), "?")
    except OSError:
        return "gone"


@pytest.fixture
def hanging_gsettings(tmp_path, monkeypatch):
    """A `gsettings` that never answers, first on the editor's PATH."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    stub = bindir / "gsettings"
    gate = program_gate.ProgramGate(tmp_path)
    stub.write_text(gate.fill_markers(STUB % {"dir": str(tmp_path)}, "sh"))
    stub.chmod(stub.stat().st_mode | stat.S_IXUSR)
    monkeypatch.setenv("PATH", "%s:%s" % (bindir, os.environ.get("PATH", "")))
    return tmp_path


# @scenario SC-debug-110
def test_the_window_opens_while_the_font_setting_does_not_answer(
        hanging_gsettings, xwpe):
    """A `gsettings` that hangs does not keep the window from opening, and the
    query is ended at its deadline, not left running."""
    tmp_path = hanging_gsettings
    pid_file = tmp_path / "gsettings.pid"
    assert _find_xwpe_window(timeout=WINDOW_S) is not None
    assert pid_file.exists(), "the editor never asked the desktop for its font"
    pid = int(pid_file.read_text().strip())
    owner_api.holds_within(lambda: not _pid_alive(pid),
                           "the font query to be gone", GONE_S, poll=0.2)
    assert not _pid_alive(pid), \
        "the font query (pid %d) was left running: %s" % (pid, _state(pid))
    assert xwpe.proc.poll() is None, "xwpe died"


def _answering_gsettings(home, answer):
    """A folder holding a `gsettings` that prints @answer, for a PATH."""
    bindir = home / "bin"
    bindir.mkdir(parents=True)
    stub = bindir / "gsettings"
    stub.write_text(ANSWER_STUB % answer)
    stub.chmod(stub.stat().st_mode | stat.S_IXUSR)
    return bindir


def _grid_under_setting(owner, request, home, answer):
    """The grid an editor takes when the desktop's font setting is @answer:
    its last `grid CxR taken` line, as (columns, rows)."""
    home.mkdir()
    src = home / "t.c"
    src.write_text("int main(void){return 0;}\n")
    (home / ".Xdefaults").write_text("xwpe.altMask: mod1\n")
    bindir = _answering_gsettings(home, answer)
    env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
           "XWPE_UI_TRACE": str(home / TRACE),
           "XWPE_FONT_SIZE": "10",
           "XWPE_LSP_NO_EAGER": "1"}
    owned = launch_editor(owner, home, request, [str(src)], env)
    try:
        assert _find_xwpe_window(timeout=WINDOW_S), \
            "the editor's window did not appear under %s" % answer
        _sleep(SETTLE_S)
        grids = TAKEN_GRID.findall((home / TRACE).read_text())
    finally:
        owned.end()
    assert grids, "the editor under %s never said which grid it took" % answer
    return tuple(int(n) for n in grids[-1])


def test_a_setting_naming_an_absent_font_keeps_the_monospace_grid(
        xserver, gui_owner, tmp_path, request):
    """A desktop setting whose family is not installed gives the grid a
    "monospace" setting of the same size gives, not one cut to the cell of
    a substituted proportional face."""
    generic = _grid_under_setting(gui_owner, request, tmp_path / "generic",
                                  GENERIC_SETTING)
    absent = _grid_under_setting(gui_owner, request, tmp_path / "absent",
                                 ABSENT_SETTING)
    assert absent == generic, \
        "under %s the grid is %dx%d, under %s it is %dx%d" % (
            ABSENT_SETTING, absent[0], absent[1],
            GENERIC_SETTING, generic[0], generic[1])
