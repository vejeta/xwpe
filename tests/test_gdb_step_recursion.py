"""F8 over a call that meets the same breakpoint again, in the same thread: a
function that calls itself.  Each new hit is a stop."""

import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
DOWN = "\033[B"
F8 = "\033[19~"
STOP_S = 60

DEEPER = ('#include <stdio.h>\n'
          'static int down(int n)\n'
          '{\n'
          '  int r = 0;\n'
          '  if (n > 0)\n'
          '    r = down(n - 1);\n'
          '  return r + n;\n'
          '}\n'
          'int main(void)\n'
          '{\n'
          '  printf("%d\\n", down(3));\n'
          '  return 0;\n'
          '}\n')
IF_LINE, CALL_LINE, RETURN_LINE = 5, 6, 7


def _text(w):
    return "\n".join(w.display())


def _to(w, key, line, what):
    w.key(*key, delay=2.0)
    assert wait_until(w, lambda: w.mark_line() == line, STOP_S, what=what), \
        "%s: line %d wanted, mark on %s\n%s" % (what, line, w.mark_line(), _text(w))


# @scenario SC-debug-05
@pytest.mark.parametrize("interface", ["mi", "cli"])
@pytest.mark.parametrize("marked,stops", [
    (IF_LINE, [CALL_LINE, IF_LINE, CALL_LINE, IF_LINE, CALL_LINE, IF_LINE, RETURN_LINE]),
    (CALL_LINE, [CALL_LINE, CALL_LINE, RETURN_LINE]),
], ids=["on-the-if", "on-the-call"])
def test_f8_over_a_call_shows_the_same_breakpoint_met_again(tmp_path, interface, marked, stops):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), DEEPER, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        for _ in range(marked - 1):
            w.key(DOWN, delay=0.2)
        w.key(CTRL_G, "b", delay=0.4)
        _to(w, (CTRL_G, "r"), marked, "the first hit")
        for n, line in enumerate(stops):
            _to(w, (F8,), line, "F8 number %d" % (n + 1))
