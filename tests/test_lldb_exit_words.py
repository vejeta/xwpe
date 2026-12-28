"""What lldb-dap can say of a program's end, and what the editor claims of it.

lldb-dap reports a program that a signal ended, one it does not stop at, with
the signal's number as the exit code and nothing else: kill -9 and exit(9) give
the same events.  The line must not claim an exit it does not know of; a code
that no such signal has is told as it is.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_lldb_exit_words.py
"""
import pytest

from host_tools import needs
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
START_S = 90
BOTH = "Program exited: code 9 or signal 9 (lldb does not say which)"
PLAIN = "Program exited with code %d"

KILLED = ("extern \"C\" { fn raise(sig: i32) -> i32; }\nfn main() {\n    unsafe { raise(9); }\n}\n")
EXITS = "fn main() {\n    std::process::exit(%d);\n}\n"

pytestmark = needs("rustc", "lldb-dap")


# @scenario SC-debug-172
@pytest.mark.parametrize("source,words", [(KILLED, BOTH), (EXITS % 9, BOTH), (EXITS % 3, PLAIN % 3)],
                         ids=["killed", "exit-9", "exit-3"])
def test_the_end_line_claims_only_what_lldb_tells(tmp_path, source, words):
    """Run to the end: the line in Messages names the code, and says so where
    lldb cannot tell it from a signal."""
    with WpeSession(str(tmp_path), source, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb"}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the stop at the start"), \
            "\n".join(w.display())
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: words in "\n".join(w.display()), START_S, what="the line of the end"), \
            "\n".join(w.display())
