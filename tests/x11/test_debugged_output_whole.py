"""A script under the debugger writes to stderr as in a terminal, on X11.

The graphical editor starts pdb in its helper script on named pipes, another
way than the terminal's; the logic after it is shared, and the terminal rows
(tests/test_debugged_output_whole.py) hold every debugger and size.  The
Wayland twin (tests/wayland/test_debugged_output_whole.py) runs this body.
"""
import os

import pytest
from host_tools import needs

from gui_owner import holds_within

END_WAIT_S = 90
LINES = 10000                   # a megabyte
SOURCE = """import os, sys
n, why = 0, 'none'
def burst():
    global n, why
    try:
        for n in range(1, %d + 1):
            sys.stderr.write('L%%06d ' %% n + 'x' * 90 + '\\n')
    except BaseException as e:
        why = repr(e)
burst()
with open(os.path.join(os.path.dirname(os.path.abspath(sys.argv[0])), 'noted.txt'), 'w') as out:
    out.write('%%d %%s' %% (n, why))
""" % LINES
SCRIPT = {"XWPE_TEST_FILE": "p.py", "XWPE_TEST_SOURCE": SOURCE,
          "XWPE_TEST_STREAMING": True}


def _read(xwpe, name):
    try:
        with open(os.path.join(os.path.dirname(xwpe.srcfile), name)) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-debug-173
@needs("python3")
@pytest.mark.parametrize("xwpe", [SCRIPT], indirect=True)
def test_a_script_writes_a_megabyte_to_stderr_under_pdb(xwpe):
    xwpe.key("ctrl+g", "r", delay=0.6)              # no breakpoint: pdb runs it to its end
    assert holds_within(lambda: _read(xwpe, "noted.txt") != "", "the script to run through", END_WAIT_S, poll=0.2), \
        "the script stands still in a write"
    assert _read(xwpe, "noted.txt") == "%d none" % LINES
