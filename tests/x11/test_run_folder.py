"""The graphical editor makes its temporary folder below TMPDIR and says where.

Twin of tests/test_run_folder.py for the window editors (the Wayland suite
runs this same body).  The folder is made by code every backend shares, but
a window editor starts its helpers (the sys script of a terminal window, a
debugger's pipes) from it too, so the placement is shown here as well: below
the TMPDIR the owner gave the editor with mode 0700, told in the trace, and
removed by File > Quit; a TMPDIR that cannot hold it falls back to /tmp, says
so, and the editor starts.
"""
import os
import shutil
import signal
import stat

import pytest

from conftest import _WAIT_SCALE

TRACE = "ui.trace"
TRACED = {"XWPE_UI_TRACE": TRACE}
SAID_PREFIX = "run folder /"
REFUSED_LINE = "run folder: TMPDIR refused"
RUN_FOLDER_MODE = 0o700
EXIT_DEADLINE_S = 10 * _WAIT_SCALE
MISSING_TMPDIR = "/nonexistent-folder-for-the-run-folder-row"


def trace_text(xwpe):
    """What the editor has traced so far ("" when nothing)."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), TRACE)
    try:
        with open(path, errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def folder_said(xwpe):
    """The folder the editor says it made ("run folder <path>"), or None."""
    said = [line[len("run folder "):] for line in trace_text(xwpe).splitlines()
            if line.startswith(SAID_PREFIX)]
    return said[-1] if said else None


def quit_from_the_menu(xwpe):
    """File > Quit on an editor with nothing to save, waited for."""
    xwpe.menu("f", "q")
    xwpe.proc.wait(timeout=EXIT_DEADLINE_S)


# @scenario SC-run-folder-33
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_the_window_editor_makes_its_run_folder_below_its_TMPDIR(xwpe):
    folder = folder_said(xwpe)
    assert folder, "the editor said no run folder:\n" + trace_text(xwpe)
    assert os.path.isdir(folder)
    assert stat.S_IMODE(os.stat(folder).st_mode) == RUN_FOLDER_MODE
    assert os.path.dirname(folder) == os.path.realpath(xwpe.owned.env["TMPDIR"]), (
        "the folder is not below the editor's TMPDIR: " + folder)
    quit_from_the_menu(xwpe)
    assert not os.path.exists(folder), "the quit left " + folder


# @scenario SC-run-folder-01
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP])
@pytest.mark.parametrize("xwpe", [TRACED], indirect=True)
def test_a_signal_end_removes_the_window_editors_run_folder(xwpe, sig):
    """A kill or a logout ends a window editor the way it ends the terminal
    one: the folder is removed after the teardown, before the signal's end."""
    folder = folder_said(xwpe)
    try:
        assert folder, "the editor said no run folder:\n" + trace_text(xwpe)
        xwpe.proc.send_signal(sig)
        xwpe.proc.wait(timeout=EXIT_DEADLINE_S)
        assert not os.path.exists(folder), "the signal's end left " + folder
    finally:
        if folder and os.path.isdir(folder):
            shutil.rmtree(folder, ignore_errors=True)


# @scenario SC-run-folder-34
@pytest.mark.parametrize("xwpe", [dict(TRACED, TMPDIR=MISSING_TMPDIR)], indirect=True)
def test_a_window_editor_with_an_unusable_TMPDIR_falls_back_and_starts(xwpe):
    folder = folder_said(xwpe)
    try:
        assert folder, "the editor said no run folder:\n" + trace_text(xwpe)
        assert os.path.dirname(folder) == "/tmp"
        assert REFUSED_LINE in trace_text(xwpe)
        quit_from_the_menu(xwpe)
        assert not os.path.exists(folder), "the quit left " + folder
    finally:
        if folder and os.path.isdir(folder):
            shutil.rmtree(folder, ignore_errors=True)
