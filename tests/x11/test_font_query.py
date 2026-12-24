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
from conftest import _find_xwpe_window, launch_editor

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
EXPOSE_ANSWERED = "x11 expose answered"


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
    assert owner_api.holds_within(lambda: not _pid_alive(pid),
                                  "the font query to be gone", GONE_S, poll=0.2), \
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
        # The editor takes a first grid before its font is loaded and the one it keeps after; it
        # answers the first expose once the window has the grid it keeps.
        owner_api.wait_for(lambda: EXPOSE_ANSWERED in owner_api.trace_text(home / TRACE),
            "the editor to answer the expose under %s" % answer, WINDOW_S)
        grids = TAKEN_GRID.findall(owner_api.trace_text(home / TRACE))
    finally:
        owned.end()
    assert grids, "the editor under %s never said which grid it took" % answer
    return tuple(int(n) for n in grids[-1])


def _installed_monospace_family():
    """One monospace family this machine has, from fontconfig, or None.
    The family is the first name of the first line fc-list prints."""
    try:
        listing = owner_api.run_tool(["fc-list", ":spacing=mono", "family"],
                                     WINDOW_S)
    except (OSError, owner_api.OwnerFailure):
        return None
    for line in (listing.stdout or b"").decode("utf-8", "replace").splitlines():
        family = line.split(",")[0].strip()
        if family and "'" not in family:
            return family
    return None


def _trace_has(home, needle):
    """The first line of the editor's trace in @home holding @needle."""
    return owner_api.trace_line(home / TRACE, needle)


# @scenario SC-macos-32
def test_a_styled_setting_of_an_installed_family_keeps_the_family(
        xserver, gui_owner, tmp_path, request):
    """A desktop setting that adds a style to an installed family ("Bold")
    keeps the family: the editor does not fall back to "monospace" because
    the whole string is not a family name."""
    family = _installed_monospace_family()
    if family is None:
        pytest.skip("no monospace family listed by fc-list on this machine")
    setting = "'%s Bold 10'" % family
    _grid_under_setting(gui_owner, request, tmp_path / "styled", setting)
    kept = _trace_has(tmp_path / "styled", "font family kept: %s Bold" % family)
    assert kept, "under %s the editor did not keep the family %s: %s" % (
        setting, family, owner_api.trace_text(tmp_path / "styled" / TRACE))


# @scenario SC-macos-30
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
