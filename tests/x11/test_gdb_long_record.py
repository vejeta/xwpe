"""A stop is marked when gdb's answer to the frames is very long (X11).

tests/stubs/gdb-long-record stands in front of the real gdb over its machine
interface and makes the answer to the first frames request as long as a row
asks: a megabyte (within what the editor reads) and 2 MiB (past it, so the
stop is marked from its own record).  Either way the stop's green bar is
drawn and the session goes on.  The terminal rows are in
tests/test_debugger_integration.py; the Wayland twin
(tests/wayland/test_gdb_long_record.py) runs the same body.
"""
import os
import shutil

import pytest
from host_tools import gdb_program, gdb_stub_path, needs

from test_debug_answer_wait import (
    MIN_BAR_PIXELS, STOP_GREEN, STOP_TIMEOUT_S, _count, _go_to_line, _wait)

HERE = os.path.dirname(os.path.abspath(__file__))
STUB_DIR = os.path.abspath(os.path.join(HERE, "..", "stubs", "gdb-long-record"))
STUB_LOG = "gdb-long-stub.log"
BREAK_LINE = 5                    # return k;
WITHIN_BOUND = 1000000
PAST_BOUND = 2097152

# A recursion 300 calls deep, stopped at its bottom.
PROG = (
    "#include <stdio.h>\n"
    "int down(int k, int depth)\n"
    "{\n"
    "  if (k >= depth)\n"
    "    return k;\n"
    "  return down(k + 1, depth) + 0;\n"
    "}\n"
    "int main(void)\n"
    "{\n"
    "  printf(\"%%d\\n\", down(0, %d));\n"
    "  return 0;\n"
    "}\n" % 300
)


def _env(nbytes):
    return {
        "XWPE_GDB_INTERFACE": "mi",
        "PATH": gdb_stub_path(STUB_DIR) + ":" + os.environ.get("PATH", ""),
        "XWPE_STUB_REAL_GDB": shutil.which(gdb_program()) or "",
        "XWPE_STUB_LONG_CMD": "-stack-list-frames",
        "XWPE_STUB_LONG_BYTES": str(nbytes),
        "XWPE_TEST_SOURCE": PROG,
    }


def _log(home):
    try:
        with open(os.path.join(home, STUB_LOG)) as fh:
            return fh.read()
    except OSError:
        return ""


def _marked_stop(xwpe, nbytes):
    """Breakpoint, Ctrl-G R: the stop's green bar is drawn and the stand-in
    made the frames answer at least @nbytes bytes long."""
    home = os.path.dirname(xwpe.srcfile)
    _go_to_line(xwpe, BREAK_LINE)
    xwpe.key("ctrl+g", "b", delay=0.6)
    xwpe.key("ctrl+g", "r", delay=1.0)
    _wait(lambda: _count(xwpe.screenshot(), STOP_GREEN) >= MIN_BAR_PIXELS,
          "the stop drawn as the green bar", STOP_TIMEOUT_S,
          state_fn=lambda: "stub log:\n%s" % _log(home))
    made = [int(w) for line in _log(home).splitlines()
            if line.startswith("LONG ") for w in line.split()[1:]]
    assert made and max(made) >= nbytes, \
        "the stand-in should have made the answer %d bytes long:\n%s" \
        % (nbytes, _log(home))


# @scenario SC-debug-68
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [_env(WITHIN_BOUND)], indirect=True)
def test_a_stop_is_marked_when_gdb_answers_the_frames_in_a_megabyte(xwpe):
    """gdb's frames answer is a megabyte: the stop is marked."""
    _marked_stop(xwpe, WITHIN_BOUND)


# @scenario SC-debug-68
@needs("gdb", "gcc")
@pytest.mark.parametrize("xwpe", [_env(PAST_BOUND)], indirect=True)
def test_a_stop_is_marked_when_gdb_answers_the_frames_past_the_bound(xwpe):
    """gdb's frames answer is 2 MiB, more than the editor reads: the stop is
    marked from its own record and the session goes on."""
    _marked_stop(xwpe, PAST_BOUND)
