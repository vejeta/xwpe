"""A script under pdb asks the user and gets his answer, on X11.

The graphical editor starts pdb in its helper script on named pipes, another
way than the terminal's; the terminal rows
(tests/test_debugged_program_terminal.py) hold every other corner.  Each row
runs twice: the editor started as a desktop launcher does, with no terminal
of its own, and as an ordinary child of the test.  The script's terminal is
one the editor makes, so both must work.  The Wayland twin
(tests/wayland/test_debugged_program_terminal.py) runs this body.
"""
import os

import pytest
from host_tools import needs

from gui_owner import holds_within

START_WAIT_S = 60
ANSWER_WAIT_S = 20
SOURCE = """import os, sys
here = os.path.dirname(os.path.abspath(sys.argv[0]))
def note(name, text):
    with open(os.path.join(here, name + '.tmp'), 'w') as out:
        out.write(text)
    os.rename(os.path.join(here, name + '.tmp'), os.path.join(here, name))
note('asked.txt', '%d %d %d' % tuple(s.isatty() for s in (sys.stdin, sys.stdout, sys.stderr)))
name = input('name? ')
note('answer.txt', name)
"""
LAUNCHES = [{"XWPE_TEST_FILE": "p.py", "XWPE_TEST_SOURCE": SOURCE, "XWPE_TEST_DETACHED": "1"},
            {"XWPE_TEST_FILE": "p.py", "XWPE_TEST_SOURCE": SOURCE}]


def _read(xwpe, name):
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), name)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-174
@needs("python3")
@pytest.mark.parametrize("xwpe", LAUNCHES, indirect=True, ids=["session-leader", "child"])
def test_a_script_under_pdb_asks_and_is_answered(xwpe):
    xwpe.key("ctrl+g", "r", delay=0.6)
    assert holds_within(lambda: _read(xwpe, "asked.txt") != "", "the script to ask", START_WAIT_S, poll=0.2), \
        "the script never ran"
    assert _read(xwpe, "asked.txt") == "1 1 1", "its streams are not a terminal"
    xwpe.key("ctrl+g", "p", delay=0.4)              # Messages, where the program asks
    xwpe.type("bob")
    xwpe.key("Return")
    assert holds_within(lambda: _read(xwpe, "answer.txt") == "bob", "the answer to reach the script", ANSWER_WAIT_S,
                        poll=0.2), "input() got %r" % _read(xwpe, "answer.txt")
    assert xwpe.saved_text() == SOURCE, "the answer went into the file"
