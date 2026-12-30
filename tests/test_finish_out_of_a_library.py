"""Finish function under a debug adapter returns from the function the mark stands in.

A program asks and waits in a library call of his function; Pause marks his line.  The frames of the library lie
inside it, and Finish function looked at the innermost one of them only: it said "not meaningful in the outermost
frame" in a function that main had called, and did nothing.  What he expects: he answers, HIS function returns, and
the mark stands on the line that called it, however many functions of the library return on the way.  In main, paused
in the same way, there is no caller, and the line that says so is right.  The same for a function of his that a
library calls (a sort's comparison): his caller is the next line of his below the library.

Nothing here is timed: the program waits for what the row types in Messages.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_finish_out_of_a_library.py
"""
import os
import re

import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
DOWN = "\033OB"
F8 = "\033[19~"
OUTERMOST = "Finish function: not meaningful in the outermost frame."
START_S, STOP_S = 90, 20

GO = ("package main\n\nimport \"fmt\"\n\nfunc waits() int {\n\tvar s string\n\tfmt.Scanln(&s)\n\treturn len(s)\n}\n\n"
      "func main() {\n\tn := waits()\n\tfmt.Println(\"after\", n)\n}\n")
GO_MAIN = "package main\n\nimport \"fmt\"\n\nfunc main() {\n\tvar s string\n\tfmt.Scanln(&s)\n\tfmt.Println(\"after\", len(s))\n}\n"
GO_SORT = ("package main\n\nimport (\n\t\"fmt\"\n\t\"sort\"\n)\n\n"
           "func main() {\n\ta := []int{2, 1}\n\tsort.Slice(a, func(i, j int) bool {\n\t\tx := a[i] < a[j]\n\t\treturn x\n\t})\n"
           "\tfmt.Println(\"after\", a)\n}\n")
# The C library's read, called as it is: read_line goes through a generic of Rust's library that is compiled into the
# program without its lines, and lldb never stops when it steps out into such a function (F8 is the same there).
RUST = ("extern \"C\" { fn read(fd: i32, buf: *mut u8, n: usize) -> isize; }\nfn waits() -> isize {\n    let mut b = [0u8; 64];\n"
        "    let n = unsafe { read(0, b.as_mut_ptr(), 64) };\n    n - 1\n}\nfn main() {\n    let n = waits();\n"
        "    println!(\"after {}\", n);\n}\n")
RUST_MAIN = ("extern \"C\" { fn read(fd: i32, buf: *mut u8, n: usize) -> isize; }\nfn main() {\n    let mut b = [0u8; 64];\n"
             "    let n = unsafe { read(0, b.as_mut_ptr(), 64) };\n    println!(\"after {}\", n - 1);\n}\n")
RUST_SORT = ("fn main() {\n    let mut a = vec![2, 1];\n    a.sort_by(|x, y| {\n        let o = x.cmp(y);\n        o\n    });\n"
             "    println!(\"after {:?}\", a);\n}\n")

ADAPTERS = {"dlv": ("main.go", ("dlv", "go"), {}),
            "gdb-dap": ("main.rs", ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
            "lldb-dap": ("main.rs", ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"})}
# The source; the line the program waits on, or the callback's; and the lines the mark may stand on after Finish: the
# call's, or the one behind it for an adapter whose step out ends at the end of the call's line.
WAITS = {"go": (GO, 7, (12, 13)), "rs": (RUST, 4, (8, 9))}
IN_MAIN = {"go": (GO_MAIN, 7, ()), "rs": (RUST_MAIN, 4, ())}
SORTS = {"go": (GO_SORT, 11, (10, 14)), "rs": (RUST_SORT, 4, (3, 7))}
# inner() at the breakpoint, middle() that called it five lines below, and main.
GO_NESTED = ("package main\n\nimport \"fmt\"\n\nfunc inner(n int) int {\n\tn++\n\treturn n\n}\n\nfunc middle(n int) int {\n"
             "\tm := inner(n)\n\treturn m * 2\n}\n\nfunc main() {\n\tr := middle(1)\n\tfmt.Println(\"after\", r)\n}\n")
RUST_NESTED = ("fn inner(n: i32) -> i32 {\n    let m = n + 1;\n    m\n}\n\nfn middle(n: i32) -> i32 {\n    let m = inner(n);\n"
               "    m * 2\n}\n\nfn main() {\n    let r = middle(1);\n    println!(\"after {}\", r);\n}\n")
NESTED = {"go": (GO_NESTED, 6, (16, 17)), "rs": (RUST_NESTED, 2, (12, 13))}
MIDDLE_IS_BELOW = 5
# up() calls the library on a line of its own, and he steps into that call.  What the call gives back goes to the caller's
# caller, so the instruction it returns to has no line of its own in rustc's table; the mark stands on the call or behind.
GO_CALLS = ("package main\n\nimport (\n\t\"fmt\"\n\t\"strings\"\n)\n\nfunc up(s string) string {\n\tt := strings.ToUpper(s)\n\treturn t\n}\n\n"
            "func main() {\n\tu := up(\"abc\")\n\tfmt.Println(\"after\", u)\n}\n")
RUST_CALLS = ("fn up(s: &str) -> String {\n    let t = s.to_uppercase();\n    t\n}\nfn main() {\n    let u = up(\"abc\");\n"
              "    println!(\"after {}\", u);\n}\n")
CALLS = {"go": (GO_CALLS, 9, (9, 10)), "rs": (RUST_CALLS, 2, (2, 3, 4))}
# The library's own read, a function of the library that is in the program without its lines.
RUST_READS = ("use std::io::BufRead;\nfn waits() -> usize {\n    let mut s = String::new();\n"
              "    std::io::stdin().lock().read_line(&mut s).unwrap();\n    s.len()\n}\nfn main() {\n    let n = waits();\n"
              "    println!(\"after {}\", n);\n}\n")
READS = {"rs": (RUST_READS, 4, (8, 9))}
F7 = "\x1b[18~"
EACH = pytest.mark.parametrize("adapter", list(ADAPTERS))


def _text(w):
    return "\n".join(w.display())


def _session(tmp_path, adapter, programs):
    """The editor on the adapter's program, the line of interest and the caller's lines."""
    filename, tools, env = ADAPTERS[adapter]
    require(*tools)
    source, line, callers = programs[filename.rsplit(".", 1)[1]]
    if filename.endswith(".go"):
        (tmp_path / "go.mod").write_text("module waits\n\ngo 1.21\n")
    return WpeSession(str(tmp_path), source, filename=filename, wait=2.0, env_extra=env, rows=40), line, callers


def _runs(w):
    return "Pause" in w.display()[-1] and w.mark_line() is None


def _paused_where_it_waits(w, line):
    """Past the stop at the start of main until the program runs, and Pause: his own @line is marked."""
    w.key(CTRL_G, "r", delay=0.5)
    assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the stop at the start"), _text(w)
    w.key(CTRL_G, "r", delay=0.5)

    def paused():
        """Pressed while it was still on its way to the wait, Pause stops elsewhere: it goes on, and once more."""
        if w.mark_line() == line and "Paused" in w.display()[-1]:
            return True
        w.key(CTRL_G, "i" if _runs(w) else "r", delay=0.7)
        return False
    assert wait_until(w, paused, STOP_S, what="Paused on line %d" % line), _text(w)


def _stopped_at_his_breakpoint(w, line):
    for _ in range(line - 1):
        w.key(DOWN, delay=0.05)
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "r", delay=0.5)
    assert wait_until(w, lambda: w.mark_line() is not None, START_S, what="the first stop"), _text(w)
    if w.mark_line() != line:
        w.key(CTRL_G, "r", delay=0.5)
    assert wait_until(w, lambda: w.mark_line() == line, STOP_S, what="his breakpoint"), _text(w)


# @scenario SC-debug-181
@EACH
def test_finish_after_a_pause_returns_from_his_own_function(tmp_path, adapter):
    session, line, callers = _session(tmp_path, adapter, WAITS)
    with session as w:
        _paused_where_it_waits(w, line)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: _runs(w), STOP_S, what="the program to run on"), _text(w)
        assert OUTERMOST not in _text(w), _text(w)
        w.key(CTRL_G, "p", delay=0.5)                  # Messages, where he answers
        w.key("four\r", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() in callers, STOP_S, what="the mark on the caller"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "after 4" in _text(w), STOP_S, what="the program to go on"), _text(w)


# @scenario SC-debug-181
@EACH
def test_finish_after_a_pause_in_main_says_it_is_the_outermost(tmp_path, adapter):
    session, line, _ = _session(tmp_path, adapter, IN_MAIN)
    with session as w:
        _paused_where_it_waits(w, line)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: OUTERMOST in _text(w), STOP_S, what="the line that says so"), _text(w)
        assert w.mark_line() == line, _text(w)


# @scenario SC-debug-181
@EACH
def test_finish_returns_from_the_frame_chosen_in_the_stack_window(tmp_path, adapter):
    """inner() is stopped, he chooses middle() in the Stack window and the mark goes there: middle() returns, to main."""
    session, line, callers = _session(tmp_path, adapter, NESTED)
    with session as w:
        _stopped_at_his_breakpoint(w, line)
        w.key(CTRL_G, "k", delay=0.5)
        assert wait_until(w, lambda: " Stack " in _text(w), STOP_S, what="the Stack window"), _text(w)
        w.key(DOWN, delay=0.3)
        w.key("\r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == line + MIDDLE_IS_BELOW, STOP_S, what="the mark in middle()"), _text(w)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in callers, STOP_S, what="the mark in main"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-181
@pytest.mark.parametrize("adapter", ["dlv"])
def test_finish_in_a_library_he_stepped_into_goes_back_to_his_line(tmp_path, adapter):
    """Go's library is on the disk.  Rust's is not: F7 comes back by itself there (test_stop_without_source.py)."""
    session, line, callers = _session(tmp_path, adapter, CALLS)
    with session as w:
        _stopped_at_his_breakpoint(w, line)
        w.key(F7, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() != line and not _runs(w), STOP_S, what="the library"), _text(w)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in callers, STOP_S, what="the mark in his function"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-181
@pytest.mark.parametrize("adapter", ["gdb-dap", "lldb-dap"])
def test_finish_out_of_the_librarys_read_returns_from_his_function(tmp_path, adapter):
    session, line, callers = _session(tmp_path, adapter, READS)
    with session as w:
        _paused_where_it_waits(w, line)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: _runs(w), STOP_S, what="the program to run on"), _text(w)
        w.key(CTRL_G, "p", delay=0.5)
        w.key("four\r", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() in callers, STOP_S, what="the mark on the caller"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-181
@EACH
def test_finish_in_a_function_a_library_calls_goes_to_his_own_caller(tmp_path, adapter):
    session, line, callers = _session(tmp_path, adapter, SORTS)
    with session as w:
        _stopped_at_his_breakpoint(w, line)
        w.key(CTRL_G, "b", delay=0.4)                 # no second stop in it
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in callers, STOP_S, what="the mark on his caller"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))
        assert OUTERMOST not in _text(w), _text(w)


# A function that calls itself: every call goes on at the same instruction, and the deepest gets there first.  The second
# one runs below 80 more calls, so the stack is longer than the editor reads.
RUST_SUM = ("fn sum(n: u64) -> u64 {\n    if n == 0 {\n        return 0;\n    }\n    let r = sum(n - 1);\n    r + n\n}\n")
RUST_DEEP = RUST_SUM + "fn main() {\n    let s = sum(150);\n    println!(\"after {}\", s);\n}\n"
RUST_BELOW = RUST_SUM + ("fn wrap(k: u64) -> u64 {\n    if k == 0 {\n        return sum(6);\n    }\n    let r = wrap(k - 1);\n    r + 1\n}\n"
                         "fn main() {\n    let s = wrap(80);\n    println!(\"after {}\", s);\n}\n")
SUM_CALLS_ITSELF = 5
RECURSIONS = {"150-calls": (RUST_DEEP, 150), "below-80-calls": (RUST_BELOW, 6)}
RUST_ADAPTERS = pytest.mark.parametrize("adapter", ["gdb-dap", "lldb-dap"])
# middle() is stopped before it calls inner(), which has a breakpoint of its own.
RUST_CUT = ("fn inner(n: i32) -> i32 {\n    let m = n + 1;\n    m\n}\n\nfn middle(n: i32) -> i32 {\n    let k = n * 2;\n"
            "    let m = inner(k);\n    m * 2\n}\n\nfn main() {\n    let r = middle(1);\n    println!(\"after {}\", r);\n}\n")
CUT_INNER, CUT_MIDDLE = 2, 7
# The thread he finishes turn() in waits there until main() has returned from it three times, to the same instruction.
RUST_THREADS = ("use std::sync::atomic::{AtomicBool, Ordering::SeqCst};\nstatic READY: AtomicBool = AtomicBool::new(false);\n"
                "static DONE: AtomicBool = AtomicBool::new(false);\nfn turn(id: u32) -> u32 {\n    if id == 1 {\n"
                "        READY.store(true, SeqCst);\n        while !DONE.load(SeqCst) { std::thread::yield_now(); }\n    }\n    id\n}\n"
                "fn work(id: u32) -> u32 {\n    let r = turn(id);\n    r + 1\n}\nfn main() {\n    let h = std::thread::spawn(|| work(1));\n"
                "    while !READY.load(SeqCst) { std::thread::yield_now(); }\n    for _ in 0..3 { work(0); }\n"
                "    DONE.store(true, SeqCst);\n    println!(\"after {}\", h.join().unwrap());\n}\n")
THREAD_STOP, THREAD_CALLERS = 6, (12, 13)


# Functions the compiler puts into their caller: nothing returns from them, and Finish leaves them all the same.  Each
# has the line of the breakpoint and the lines of the mark after each Finish that follows its second stop.
RUST_H = "#[inline(never)]\nfn h(n: i64) -> i64 {\n    let k = n * 2;\n    k + 1\n}\n"
RUST_THREE = "    let p = f(1);\n    let q = f(p);\n    let r = f(q);\n    println!(\"after {}\", r);\n}\n"
INLINED = {
    "in-one-another": (RUST_H + "#[inline(always)]\nfn g(n: i64) -> i64 {\n    let b = h(n);\n    b + 1\n}\n#[inline(always)]\n"
                       "fn f(n: i64) -> i64 {\n    let c = g(n);\n    c * 3\n}\nfn main() {\n" + RUST_THREE, (8, 13, 18)),
    "as-its-last-call": (RUST_H + "#[inline(always)]\nfn f(n: i64) -> i64 {\n    h(n + 1)\n}\nfn main() {\n" + RUST_THREE, (12,)),
    "in-a-recursion": ("#[inline(never)]\nfn d(n: i64) -> i64 {\n    if n == 0 { return 1; }\n    let r = g(n - 1);\n    r + 1\n}\n"
                       "#[inline(always)]\nfn g(n: i64) -> i64 {\n    let b = d(n);\n    b + 1\n}\n"
                       "fn main() {\n    let p = d(5);\n    println!(\"after {}\", p);\n}\n", (9, 4, 13)),
    "in-the-library": (RUST_H + "fn main() {\n    let v: Vec<i64> = vec![1, 2, 3];\n    let w: Vec<i64> = v.iter().map(|x| {\n"
                       "        let y = h(*x);\n        y + 1\n    }).collect();\n    println!(\"after {:?}\", w);\n}\n", (9, 11))}
INLINED_STOP = 3
# A Finish that passes some ten thousand deeper calls, so it lasts a while.
RUST_FIB = ("fn fib(n: u32) -> u64 {\n    if n < 2 { return 1; }\n    let a = fib(n - 1);\n    let b = fib(n - 2);\n    a + b\n}\n"
            "fn main() {\n    let s = fib(24);\n    println!(\"after {}\", s);\n}\n")
FIB_CALLS = 3


def _watched(w, name):
    """The number the Watches window shows for @name, at the start of a row of its own."""
    found = (re.match(re.escape(name) + r": (\d+)\s", row[1:]) for row in w.display())
    return next((m.group(1) for m in found if m), None)


def _breakpoint_off_and_watch(w, name, value):
    w.key(CTRL_G, "b", delay=0.4)
    w.key(CTRL_G, "w", delay=0.8)
    w.key(name + "\r", delay=0.5)
    assert wait_until(w, lambda: _watched(w, name) == value, STOP_S, what="the watch"), _text(w)


# @scenario SC-debug-181
@RUST_ADAPTERS
@pytest.mark.parametrize("which", list(RECURSIONS))
def test_finish_in_a_recursion_returns_to_the_call_that_made_it(tmp_path, adapter, which):
    source, first = RECURSIONS[which]
    session, _, _ = _session(tmp_path, adapter, {"rs": (source, SUM_CALLS_ITSELF, ())})
    with session as w:
        _stopped_at_his_breakpoint(w, SUM_CALLS_ITSELF)
        w.key(CTRL_G, "r", delay=1.0)                 # once more: the second call
        assert wait_until(w, lambda: w.mark_line() == SUM_CALLS_ITSELF, STOP_S, what="the second call"), _text(w)
        _breakpoint_off_and_watch(w, "n", str(first - 1))
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: _watched(w, "n") == str(first) and w.mark_line() is not None, STOP_S,
                          what="the mark in the first call"), _text(w)
        assert w.mark_line() in (SUM_CALLS_ITSELF, SUM_CALLS_ITSELF + 1), _text(w)
        assert "not yours" not in _text(w), _text(w)


# @scenario SC-debug-181
@RUST_ADAPTERS
@pytest.mark.parametrize("which", list(INLINED))
def test_finish_leaves_functions_that_are_put_into_their_caller(tmp_path, adapter, which):
    source, marks = INLINED[which]
    session, _, _ = _session(tmp_path, adapter, {"rs": (source, INLINED_STOP, ())})
    with session as w:
        _stopped_at_his_breakpoint(w, INLINED_STOP)
        w.key(CTRL_G, "r", delay=1.0)                 # once more: the program has returned into them before
        assert wait_until(w, lambda: w.mark_line() == INLINED_STOP, STOP_S, what="the second stop"), _text(w)
        w.key(CTRL_G, "b", delay=0.4)
        for line in marks:
            w.key(CTRL_G, "f", delay=0.5)
            assert wait_until(w, lambda: w.mark_line() == line, STOP_S, what="the mark on line %d" % line), \
                "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-181
def test_pause_stops_a_finish_that_passes_many_deeper_calls(tmp_path):
    session, _, _ = _session(tmp_path, "lldb-dap", {"rs": (RUST_FIB, FIB_CALLS, ())})
    with session as w:
        _stopped_at_his_breakpoint(w, FIB_CALLS)
        w.key(CTRL_G, "r", delay=1.0)
        _breakpoint_off_and_watch(w, "n", "23")
        w.key(CTRL_G, "f", delay=1.5)
        assert _runs(w), "the Finish was over before he paused:\n%s" % _text(w)
        w.key(CTRL_G, "i", delay=0.2)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() is not None, STOP_S, what="Paused"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)                 # and he is stopped once only
        assert wait_until(w, lambda: "Program exited" in _text(w), STOP_S, what="the program's end"), _text(w)


# @scenario SC-debug-181
def test_pause_typed_with_finish_stops_where_he_stood(tmp_path):
    session, _, _ = _session(tmp_path, "lldb-dap", {"rs": (RUST_NESTED, NESTED["rs"][1], ())})
    with session as w:
        _stopped_at_his_breakpoint(w, NESTED["rs"][1])
        w.key(CTRL_G + "f" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], STOP_S, what="Paused"), _text(w)
        assert w.mark_line() == NESTED["rs"][1], _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "Program exited" in _text(w), STOP_S, what="the program's end"), _text(w)


# @scenario SC-debug-181
def test_after_a_finish_cut_short_by_a_breakpoint_run_goes_to_the_end(tmp_path):
    session, _, _ = _session(tmp_path, "lldb-dap", {"rs": (RUST_CUT, CUT_INNER, ())})
    with session as w:
        for _ in range(CUT_INNER - 1):
            w.key(DOWN, delay=0.05)
        w.key(CTRL_G, "b", delay=0.4)
        for _ in range(CUT_MIDDLE - CUT_INNER):
            w.key(DOWN, delay=0.05)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == CUT_MIDDLE, START_S, what="the stop in middle()"), _text(w)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == CUT_INNER, STOP_S, what="the breakpoint on the way"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "after 6" in _text(w), STOP_S, what="the program's end"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-181
def test_after_a_step_over_cut_short_by_a_breakpoint_run_goes_to_the_end(tmp_path):
    """F8 over a call with a breakpoint in it stops there; Run then goes to the program's end, and
    does not stop again where the step would have ended."""
    session, _, _ = _session(tmp_path, "lldb-dap", {"rs": (RUST_CUT, CUT_INNER, ())})
    with session as w:
        for _ in range(CUT_INNER - 1):
            w.key(DOWN, delay=0.05)
        w.key(CTRL_G, "b", delay=0.4)
        for _ in range(CUT_MIDDLE - CUT_INNER):
            w.key(DOWN, delay=0.05)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == CUT_MIDDLE, START_S, what="the stop in middle()"), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == CUT_MIDDLE + 1, STOP_S, what="the call of inner()"), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == CUT_INNER, STOP_S, what="the breakpoint on the way"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "after 6" in _text(w), STOP_S, what="the program's end"), \
            "the mark stands on %s:\n%s" % (w.mark_line(), _text(w))


# @scenario SC-debug-181
def test_finish_in_a_thread_does_not_stop_where_another_thread_returns(tmp_path):
    session, _, _ = _session(tmp_path, "lldb-dap", {"rs": (RUST_THREADS, THREAD_STOP, ())})
    with session as w:
        _stopped_at_his_breakpoint(w, THREAD_STOP)
        _breakpoint_off_and_watch(w, "id", "1")
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in THREAD_CALLERS, STOP_S, what="the mark in work()"), _text(w)
        assert wait_until(w, lambda: _watched(w, "id") == "1", STOP_S, what="his own thread"), _text(w)


# A way out of a library's code that takes long: F8 off the comparison a sort calls goes out of the sort, and the sort
# calls the comparison again, which waits.  The wait is the program's own, on a fifo the row writes to; no clock.
LEAVING = "Still leaving the library's code: Pause stops it"
QUIET_S = 3                      # longer than the 2 s after which the line is said
RUST_LONG = ("fn main() {\n    let mut v = vec![3, 1, 2];\n    let mut calls = 0;\n    v.sort_by(|a, b| {\n"
             "        calls += 1;\n        if calls == WAITS_AT {\n            std::fs::read(GATE).unwrap();\n"
             "        }\n        a.cmp(b)\n    });\n    println!(\"after {:?}\", v);\n}\n")
GO_LONG = ("package main\n\nimport (\n\t\"fmt\"\n\t\"os\"\n\t\"sort\"\n)\n\nfunc main() {\n\tv := []int{3, 1, 2}\n"
           "\tcalls := 0\n\tsort.Slice(v, func(i, j int) bool {\n\t\tcalls++\n\t\tif calls == WAITS_AT {\n"
           "\t\t\tos.ReadFile(GATE)\n\t\t}\n\t\treturn v[i] < v[j]\n\t})\n\tfmt.Println(\"after\", v)\n}\n")
# The source and its end, which holds the fifo's name, and the comparison's last line.
LONG = {"go": (GO_LONG, "const GATE = \"%s\"\n", 17), "rs": (RUST_LONG, "const GATE: &str = \"%s\";\n", 9)}
LONG_NEVER = 0                   # a comparison that never waits: the way out is short
F8_UNTIL_IT_LEAVES = 4


def _long_way(tmp_path, adapter, waits_at):
    """The editor on the sort's program, its fifo, and the comparison's last line."""
    filename, tools, env = ADAPTERS[adapter]
    require(*tools)
    source, end, line = LONG[filename.rsplit(".", 1)[1]]
    gate = str(tmp_path / "gate")
    os.mkfifo(gate)
    if filename.endswith(".go"):
        (tmp_path / "go.mod").write_text("module waits\n\ngo 1.21\n")
    source = source.replace("WAITS_AT", str(waits_at)) + end % gate
    return WpeSession(str(tmp_path), source, filename=filename, wait=2.0, env_extra=env, rows=40), gate, line


def _opened_and_closed(gate):
    """The waiting read gets its end of file; False while the program has not reached it."""
    try:
        os.close(os.open(gate, os.O_WRONLY | os.O_NONBLOCK))
    except OSError:
        return False
    return True


def _f8_into_the_long_way(w):
    """F8 line by line in the comparison, until the one that leaves it has taken long enough to say so."""
    for _ in range(F8_UNTIL_IT_LEAVES):
        before = w.mark_line()
        w.key(F8, delay=0.3)
        assert wait_until(w, lambda: LEAVING in _text(w) or w.mark_line() not in (None, before), STOP_S,
                          what="the step's end, or the row"), _text(w)
        if LEAVING in _text(w):
            return
    raise AssertionError("never left the comparison:\n" + _text(w))


# @scenario SC-debug-181
@EACH
def test_a_long_way_out_of_a_library_says_so_until_the_stop(tmp_path, adapter):
    session, gate, line = _long_way(tmp_path, adapter, 2)
    with session as w:
        _stopped_at_his_breakpoint(w, line)
        _f8_into_the_long_way(w)
        assert LEAVING in w.display()[-1] or LEAVING in w.display()[-2], _text(w)
        assert wait_until(w, lambda: _opened_and_closed(gate), STOP_S, what="the program's wait")
        assert wait_until(w, lambda: w.mark_line() == line, STOP_S, what="the next comparison"), _text(w)
        assert LEAVING not in _text(w), _text(w)


# @scenario SC-debug-181
@pytest.mark.parametrize("keys", [(CTRL_G, "i"), (CTRL_G, "q")], ids=["pause", "quit"])
def test_pause_and_quit_take_the_long_way_row_away(tmp_path, keys):
    session, _, line = _long_way(tmp_path, "gdb-dap", 2)
    with session as w:
        _stopped_at_his_breakpoint(w, line)
        _f8_into_the_long_way(w)
        w.key(*keys, delay=0.5)
        assert wait_until(w, lambda: LEAVING not in _text(w), STOP_S, what="the row to go"), _text(w)
        w._read_for(QUIET_S, 0)
        assert LEAVING not in _text(w), _text(w)


# @scenario SC-debug-181
@EACH
def test_a_short_way_out_of_a_library_says_nothing(tmp_path, adapter):
    session, _, line = _long_way(tmp_path, adapter, LONG_NEVER)
    with session as w:
        _stopped_at_his_breakpoint(w, line)
        for _ in range(F8_UNTIL_IT_LEAVES):
            w.key(F8, delay=0.3)
            assert wait_until(w, lambda: w.mark_line() is not None, STOP_S, what="the step's end"), _text(w)
        w._read_for(QUIET_S, 0)
        assert LEAVING not in _text(w), _text(w)
