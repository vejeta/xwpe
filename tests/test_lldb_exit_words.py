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

RAISES = ("extern \"C\" { fn raise(sig: i32) -> i32; }\nfn main() {\n    unsafe { raise(%d); }\n}\n")
KILLED = RAISES % 9
EXITS = "fn main() {\n    std::process::exit(%d);\n}\n"
EITHER = "Program exited: code %d or signal %d (lldb does not say which)"
# A signal lldb stops at, shown, and gone on from: it ends the program, or the program catches it
# and ends with its number as the exit code.  lldb reports the two alike.
SHOWN = "Program exited: code %d or signal %s (lldb does not say which)"
CATCHES = ("extern \"C\" {\n    fn raise(sig: i32) -> i32;\n    fn signal(sig: i32, handler: extern \"C\" fn(i32)) -> usize;\n"
           "    fn _exit(code: i32) -> !;\n}\nextern \"C\" fn done(sig: i32) {\n    unsafe { _exit(sig) }\n}\n"
           "fn main() {\n    unsafe {\n        signal(15, done);\n        raise(15);\n    }\n}\n")

pytestmark = needs("rustc", "lldb-dap")


# @scenario SC-debug-172
@pytest.mark.parametrize("source,words", [(KILLED, BOTH), (EXITS % 9, BOTH), (EXITS % 3, PLAIN % 3),
                                          (RAISES % 14, EITHER % (14, 14)), (RAISES % 27, EITHER % (27, 27)),
                                          (RAISES % 34, EITHER % (34, 34))],
                         ids=["killed", "exit-9", "exit-3", "alarm", "profiling", "realtime"])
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


# @scenario SC-debug-172
@pytest.mark.parametrize("source,number,name", [(RAISES % 15, 15, "SIGTERM"), (CATCHES, 15, "SIGTERM"),
                                                (RAISES % 24, 24, "SIGXCPU")],
                         ids=["ends-the-program", "caught-and-exit-15", "cpu-limit"])
def test_a_signal_shown_and_gone_on_from_is_named_at_the_end(tmp_path, source, number, name):
    """A stop for a signal, then Run: the end line names the signal he saw, and
    stays true of a program that caught it and exited with its number."""
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), source, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb", "XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the stop at the start"), \
            "\n".join(w.display())
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: name in "\n".join(w.display()), START_S, what="the stop for the signal"), \
            "\n".join(w.display())
        if any("OK" in row for row in w.display()):
            w.key("\r", delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: SHOWN % (number, name) in "\n".join(w.display()), START_S,
                          what="the line of the end"), \
            "\n".join(w.display())


# @scenario SC-debug-172
@needs("gdb")
def test_gdb_names_an_exit_code_that_is_a_signals_number(tmp_path):
    """gdb tells a signal from an exit: exit(9) is told as that alone."""
    with WpeSession(str(tmp_path), EXITS % 9, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "gdb"}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the stop at the start"), \
            "\n".join(w.display())
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PLAIN % 9 in "\n".join(w.display()), START_S, what="the line of the end"), \
            "\n".join(w.display())
