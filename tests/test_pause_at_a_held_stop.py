"""Pause pressed while a stop is read and not shown yet, outside F7 and F8.

A stop waits while he types the second key of Ctrl-G I.  The stop may be a Continue's, a Finish's, the start's, a crash
or the program's end; the Pause is the stop's then: nothing is sent to the debugger, the row says so, and the next
command and the next Pause work as ever.  The editor holds the stop until the row lets it go
(XWPE_UI_HOLD=debug-run-stop-quiet), so no clock decides the moment.
"""
import pytest

from host_tools import require
from test_pause_in_a_wait import (CTRL_G, F8, HOLD_RUN, NOTHING_TO_PAUSE, PAUSE_START_S, PAUSE_STOP_S, PAUSING, StepHold,
                                  _go_to_line, _text, wait_trace_count)
from wpe_driver import WpeSession, wait_until

ESC = "\033"
# The debuggers: the program's file name, the tools and the environment.
DEBUGGERS = {
    "gdb-cli": ("p.c", ("gcc", "gdb"), {"XWPE_GDB_INTERFACE": "cli"}),
    "gdb-mi": ("p.c", ("gcc", "gdb"), {"XWPE_GDB_INTERFACE": "mi"}),
    "pdb": ("p.py", ("python3",), {}),
    "jdb": ("P.java", ("javac", "jdb"), {}),
    "dlv": ("main.go", ("dlv", "go"), {}),
    "rust-lldb": ("main.rs", ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
    "rust-gdb": ("main.rs", ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
}
C_CALLS = "volatile long n;\nstatic void f(void)\n{\n  n++;\n  n--;\n}\nint main(void)\n{\n  for (;;)\n    f();\n}\n"
PY_CALLS = "n = 0\ndef f():\n    global n\n    n += 1\n    n -= 1\n\n\nwhile True:\n    f()\n"
JAVA_CALLS = ("public class P {\n  static long n;\n  static void f() {\n    n++;\n    n--;\n  }\n"
              "  public static void main(String[] a) {\n    while (true)\n      f();\n  }\n}\n")
GO_CALLS = ("package main\n\nvar n int\n\n//go:noinline\nfunc f() {\n\tn++\n\tn--\n}\n\n"
            "func main() {\n\tprintln(\"start\")\n\tfor {\n\t\tf()\n\t}\n}\n")
RUST_CALLS = ("static mut N: i64 = 0;\n#[inline(never)]\nfn f() {\n    unsafe { N += 1; }\n    unsafe { N -= 1; }\n}\n"
              "fn main() {\n    loop {\n        f();\n    }\n}\n")
# A program that calls f for ever: its text, f's first line, the lines a Finish out of f may stand on.
CALLS_FOR_EVER = {
    "gdb-cli": (C_CALLS, 4, (9, 10)), "gdb-mi": (C_CALLS, 4, (9, 10)), "pdb": (PY_CALLS, 4, (8, 9)),
    "jdb": (JAVA_CALLS, 4, (8, 9)), "dlv": (GO_CALLS, 7, (13, 14)), "rust-lldb": (RUST_CALLS, 4, (8, 9)),
    "rust-gdb": (RUST_CALLS, 4, (8, 9)),
}
C_CRASH = "int main(void)\n{\n  volatile int *p = 0;\n  *p = 1;\n  return 0;\n}\n"
RUST_CRASH = ("fn main() {\n    println!(\"start\");\n    let p = std::ptr::null_mut::<i32>();\n"
              "    unsafe { std::ptr::write_volatile(p, 1); }\n}\n")
JAVA_CRASH = "public class P {\n  public static void main(String[] a) {\n    int n = 0;\n    n = 1 / n;\n  }\n}\n"
# A program that crashes: its text, a line before the crash, and what the stop says of it.
CRASHES = {
    "gdb-cli": (C_CRASH, 3, "SIGSEGV"), "gdb-mi": (C_CRASH, 3, "SIGSEGV"),
    "pdb": ("n = 1\nn = 2\nraise ValueError('boom')\n", 2, "Uncaught ValueError: boom"),
    "jdb": (JAVA_CRASH, 3, "Uncaught exception: java.lang.ArithmeticException"),
    "dlv": ("package main\n\nfunc main() {\n\tprintln(\"start\")\n\tpanic(\"boom\")\n}\n", 4, "Program stopped: panic"),
    "rust-lldb": (RUST_CRASH, 2, "SIGSEGV"), "rust-gdb": (RUST_CRASH, 2, "SIGSEGV"),
}
C_ENDS = "int main(void)\n{\n  return 3;\n}\n"
RUST_ENDS = "fn main() {\n    println!(\"start\");\n}\n"
# A program that ends: its text and a line of it.
ENDS = {
    "gdb-cli": (C_ENDS, 3), "gdb-mi": (C_ENDS, 3), "pdb": ("n = 1\nn = 2\n", 2),
    "jdb": ("public class P {\n  public static void main(String[] a) {\n    int n = 0;\n  }\n}\n", 3),
    "dlv": ("package main\n\nfunc main() {\n\tprintln(\"start\")\n}\n", 4),
    "rust-lldb": (RUST_ENDS, 2), "rust-gdb": (RUST_ENDS, 2),
}


class RunHold(StepHold):
    """The hold of every stop outside F7 and F8, with the count of the stops let go so far."""

    def __init__(self, tmp_path):
        super().__init__(tmp_path, HOLD_RUN)
        self.gone = 0

    def waits(self):
        return wait_trace_count(self) > self.gone

    def let_go(self):
        self.gone += 1
        self.release()


def _row(w):
    return w.display()[-1]


def _open(tmp_path, debugger, text):
    filename, tools, env = DEBUGGERS[debugger]
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    hold = RunHold(tmp_path)
    return hold, WpeSession(str(tmp_path), text, filename=filename, wait=2.0, env_extra=hold.env(env))


def _until(w, hold, shown, what):
    """Let every held stop go until @shown."""
    def shown_or_let_go():
        if shown():
            return True
        if hold.waits():
            hold.let_go()
        return False

    assert wait_until(w, shown_or_let_go, PAUSE_START_S, what=what), "%s:\n%s" % (what, _text(w))


def _pause_at_the_held_stop(w, hold, presses=1):
    assert wait_until(w, hold.waits, PAUSE_START_S, what="a stop that is held"), _text(w)
    for _ in range(presses):
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: PAUSING in _row(w) or "Pause asked" in _row(w), PAUSE_STOP_S,
                          what="the row that says Pausing"), _text(w)


def _toggle_breakpoint(w, line):
    _go_to_line(w, line)
    w.key(CTRL_G, "b", delay=0.5)


def _run_to_the_breakpoint(w, hold, line):
    _toggle_breakpoint(w, line)
    w.key(CTRL_G, "r")
    _until(w, hold, lambda: w.mark_line() == line, "the first stop at the breakpoint")


# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(DEBUGGERS))
def test_pause_at_a_held_stop_of_continue_is_the_stops(tmp_path, debugger):
    """Pressed twice at a Continue's breakpoint: the line is marked under "Paused".  The next Continue is not paused,
    and a Pause of the program that runs still stops it."""
    text, line, _after = CALLS_FOR_EVER[debugger]
    hold, session = _open(tmp_path, debugger, text)
    with session as w:
        _run_to_the_breakpoint(w, hold, line)
        w.key(CTRL_G, "r")
        _pause_at_the_held_stop(w, hold, presses=2)
        _until(w, hold, lambda: w.mark_line() == line and "Paused" in _row(w), "the breakpoint, paused")
        w.key(CTRL_G, "r")
        assert wait_until(w, hold.waits, PAUSE_STOP_S, what="the stop of the next Continue"), _text(w)
        _until(w, hold, lambda: w.mark_line() == line and "Paus" not in _row(w), "the breakpoint of the next Continue")
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: NOTHING_TO_PAUSE in _row(w), PAUSE_STOP_S, what="a stopped program"), _text(w)
        _toggle_breakpoint(w, line)
        w.key(CTRL_G, "r", delay=1.0)
        assert not hold.waits(), "the program stopped with no breakpoint:\n" + _text(w)
        w.key(CTRL_G, "i")
        _until(w, hold, lambda: w.mark_line() is not None and "Paused" in _row(w), "the Pause of a running program")


# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(DEBUGGERS))
def test_pause_at_a_held_stop_of_finish_is_the_stops(tmp_path, debugger):
    """At the stop of a Finish: his line after the call under "Paused".  F8 pressed before the stop is shown is refused
    with a line and does not take the Pause away; F8 after it steps."""
    text, line, after = CALLS_FOR_EVER[debugger]
    hold, session = _open(tmp_path, debugger, text)
    with session as w:
        _run_to_the_breakpoint(w, hold, line)
        w.key(CTRL_G, "f")
        _pause_at_the_held_stop(w, hold)
        w.key(F8)
        assert wait_until(w, lambda: "The program is running" in _row(w), PAUSE_STOP_S, what="F8 refused"), _text(w)
        _until(w, hold, lambda: w.mark_line() is not None and "Paused" in _row(w), "the Finish, paused")
        assert w.mark_line() in after, _text(w)
        w.key(F8)
        _until(w, hold, lambda: w.mark_line() is not None and "Paus" not in _row(w), "the step after the Pause")


# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(DEBUGGERS))
def test_pause_at_the_held_first_stop_does_not_run_on_to_the_breakpoint(tmp_path, debugger):
    text, line, _after = CALLS_FOR_EVER[debugger]
    hold, session = _open(tmp_path, debugger, text)
    with session as w:
        _toggle_breakpoint(w, line)
        w.key(CTRL_G, "r")
        _pause_at_the_held_stop(w, hold)
        _until(w, hold, lambda: w.mark_line() is not None and "Paused" in _row(w), "the first stop, paused")
        assert hold.gone == 1, "the program ran on behind the Pause:\n" + _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(DEBUGGERS))
def test_pause_at_a_held_crash_leaves_the_words_of_the_crash(tmp_path, debugger):
    text, line, words = CRASHES[debugger]
    hold, session = _open(tmp_path, debugger, text)
    with session as w:
        _run_to_the_breakpoint(w, hold, line)
        w.key(CTRL_G, "r")
        _pause_at_the_held_stop(w, hold)
        _until(w, hold, lambda: words in "\n".join(w.display()), "the words of the crash")
        w._drain(1.0)                       # what the end of the stop writes comes behind the words
        assert words in "\n".join(w.display()) and "Paus" not in _row(w), _text(w)
        if words not in _row(w):
            w.key(ESC, delay=1.0)           # the box; its end shows the row of the stop
            assert "Paus" not in _row(w), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(DEBUGGERS))
def test_pause_at_the_held_end_is_not_kept_for_the_next_run(tmp_path, debugger):
    text, line = ENDS[debugger]
    hold, session = _open(tmp_path, debugger, text)
    with session as w:
        _run_to_the_breakpoint(w, hold, line)
        w.key(CTRL_G, "r")
        _pause_at_the_held_stop(w, hold)
        _until(w, hold, lambda: "Program exited" in _text(w), "the end of the program")
        assert wait_until(w, lambda: "Paus" not in _row(w), PAUSE_STOP_S, what="the row of an ended session"), _text(w)
        w.key(CTRL_G, "r")
        _until(w, hold, lambda: w.mark_line() == line, "the breakpoint of the next Run")
        w._drain(1.0)
        assert "Paus" not in _row(w), _text(w)


JAVA_TIMER = ("import java.util.*;\npublic class P {\n  static long n;\n  public static void main(String[] a) {\n"
              "    new Timer().schedule(new TimerTask() {\n      public void run() {\n        n++;\n      }\n"
              "    }, 4000, 4000);\n    System.out.println(\"R\" + \"DY\");\n  }\n}\n")
JAVA_TIMER_LINE = 7


# @scenario SC-debug-172
def test_a_kept_pause_does_not_repeat_what_an_earlier_one_met(tmp_path):
    """A Pause between two turns of a timer finds no line of his.  The one kept at the timer's breakpoint later has a
    line marked, and does not say that there is none."""
    hold, session = _open(tmp_path, "jdb", JAVA_TIMER)
    with session as w:
        _run_to_the_breakpoint(w, hold, JAVA_TIMER_LINE - 2)
        w.key(CTRL_G, "r")
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_STOP_S, what="the program's word"), _text(w)
        w.key(CTRL_G, "i")
        _until(w, hold, lambda: "Paused" in _row(w), "the Pause between two turns")
        assert w.mark_line() is None and "Paused:" in _row(w), _text(w)
        _toggle_breakpoint(w, JAVA_TIMER_LINE)
        w.key(CTRL_G, "r")
        _pause_at_the_held_stop(w, hold)
        _until(w, hold, lambda: w.mark_line() == JAVA_TIMER_LINE and "Paused" in _row(w), "the timer's breakpoint")
        assert "Paused:" not in _row(w), _text(w)
