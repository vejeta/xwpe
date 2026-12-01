"""A window key in the project's add-files manager, under X11/Xft.

Twin of the add-files row of tests/test_window_life_position.py (L4).  Alt-1
pressed in the manager that adds files to a project closes the manager with
nothing added and brings window 1 to the front, open; the key typed next goes
to window 1, and Esc afterwards does not end the editor.

The display is the only witness, so the row asks what the user can see and
what reaches the disk: the manager's panels are gone, a letter typed next is
saved into window 1's file, the project file is as it was, and the editor is
alive.  Self-skips if the X11 harness is missing.
"""
import os

import pytest
from conftest import changed_pixels

FIRST_FILE = "main.c"
FIRST_TEXT = "int first_window;\n"
PROJECT_FILE = "p.prj"
PROJECT_TEXT = ("#\n# xwpe - project-file: p.prj\nCMP=\tgcc\nEXENAME=\tp\n"
                "FILES=\t" + FIRST_FILE + "\n")
TYPED_KEY = "z"
MANAGER_PIXELS = 20000          # the add-files manager opening or closing repaints this much

ALSO = {"XWPE_TEST_ALSO": {FIRST_FILE: FIRST_TEXT, PROJECT_FILE: PROJECT_TEXT}}


def read_file(folder, name):
    """The text of @name in the row's folder."""
    with open(os.path.join(folder, name)) as fh:
        return fh.read()


def open_add_files_manager(xwpe):
    """Alt-P p, Enter, Enter opens the project; Alt-A in its window opens the
    manager that adds to it.  Return the screens before and with the manager."""
    xwpe.key("alt+p", delay=0.6)
    xwpe.key("p", delay=0.8)
    xwpe.key("Return", delay=1.0)
    xwpe.key("Return", delay=1.0)
    project = xwpe.screenshot()
    xwpe.key("alt+a", delay=1.0)
    return project, xwpe.screenshot()


# @scenario SC-window-lifetime-L4
@pytest.mark.parametrize("xwpe", [ALSO], indirect=True)
def test_a_window_key_in_the_add_files_manager_leaves_the_named_window_open(xwpe):
    """Alt-1 in the add-files manager: the manager goes, window 1 stays open
    and takes the next key, nothing is added to the project, the editor lives."""
    folder = os.path.dirname(xwpe.srcfile)
    project, manager = open_add_files_manager(xwpe)
    assert changed_pixels(project, manager) > MANAGER_PIXELS, \
        "the add-files manager did not open"
    xwpe.key("alt+1", delay=1.0)
    after = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "the editor died on the window key"
    assert changed_pixels(manager, after) > MANAGER_PIXELS, \
        "the add-files manager is still on the screen after the window key"
    xwpe.key(TYPED_KEY, delay=0.6)
    xwpe.key("F2", delay=1.0)                   # save the window now on top
    assert read_file(folder, FIRST_FILE) == TYPED_KEY + FIRST_TEXT, \
        "the key typed after the window key did not go to window 1"
    xwpe.key("Escape", delay=1.0)
    assert xwpe.proc.poll() is None, "the editor died on the Esc after the manager"
    assert read_file(folder, PROJECT_FILE) == PROJECT_TEXT, \
        "the project file changed: files were added"
