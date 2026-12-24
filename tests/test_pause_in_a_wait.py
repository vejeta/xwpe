"""Pause while the program waits stands on the user's own line.

The program is asleep, or waits for a channel or for a key, so the debugger
stops it in the language's runtime or the C library, which have no source here
or none the user wrote.  What the user expects is what a crash in library code
shows: the mark on the innermost line that is his own, and the Stack window for
the rest.  When no frame is his, the status row says so and nothing is marked.
"""
import pytest

from host_tools import require
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
PAUSE_START_S = 90         # a build, an adapter and the program's first words
PAUSE_STOP_S = 15          # the stop after Pause
RUN_TO_THE_WAIT_S = 4.0    # the program reaches the call it waits in by then

GO_SLEEP = (
    "package main\n\nimport (\n\t\"fmt\"\n\t\"time\"\n)\n\n"
    "func main() {\n\tfmt.Println(\"R\" + \"DY\")\n\ttime.Sleep(time.Hour)\n}\n"
)
GO_CHANNEL = (
    "package main\n\nimport (\n\t\"fmt\"\n\t\"time\"\n)\n\n"
    "func main() {\n\tgo func() {\n\t\tfor {\n\t\t\ttime.Sleep(time.Second)\n\t\t}\n\t}()\n"
    "\tfmt.Println(\"R\" + \"DY\")\n\t<-make(chan int)\n}\n"
)
GO_SYSCALL = (
    "package main\n\nimport (\n\t\"fmt\"\n\t\"os\"\n)\n\n"
    "func main() {\n\tfmt.Println(\"R\" + \"DY\")\n\tos.Stdin.Read(make([]byte, 1))\n}\n"
)
C_READ = (
    "#include <stdio.h>\n#include <unistd.h>\n\nint main(void)\n{\n  char c;\n"
    "  printf(\"R%s\\n\", \"DY\");\n  fflush(stdout);\n  read(0, &c, 1);\n  return 0;\n}\n"
)
PY_SLEEP = ("import time\nprint('R' + 'DY', flush=True)\ntime.sleep(%d)\nprint('after')\n"
            % 8)
PY_SLEEP_LINE = 3
PYTHON_ASKED = "Pause asked: Python stops when it reaches its next line"
PYTHON_SLEEP_S = 8        # the sleep of PY_SLEEP
RUST_SLEEP = (
    "fn main() {\n    println!(\"R{}\", \"DY\");\n"
    "    std::thread::sleep(std::time::Duration::from_secs(3600));\n}\n"
)

# (id, file name, source, the line the program waits on, tools it needs, environment)
WAITS = [
    ("go-sleep", "main.go", GO_SLEEP, 10, ("dlv", "go"), {}),
    ("go-channel", "main.go", GO_CHANNEL, 15, ("dlv", "go"), {}),
    ("go-syscall", "main.go", GO_SYSCALL, 10, ("dlv", "go"), {}),
    ("c-read-gdb", "p.c", C_READ, 9, ("gcc", "gdb"), {}),
    ("rust-sleep-gdb", "main.rs", RUST_SLEEP, 3, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    ("rust-sleep-lldb-dap", "main.rs", RUST_SLEEP, 3, ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
]
# Known and filed, not hidden: the row is red until the finding is closed, and strict, so the
# day it passes the mark here is removed.
PARAMS = [pytest.param(*w[1:], id=w[0]) for w in WAITS]


def _text(w):
    return "\n".join(w.display())


# @scenario SC-debug-172
@pytest.mark.parametrize("filename,source,line,tools,env", PARAMS)
def test_pause_in_a_wait_marks_the_users_own_line(tmp_path, filename, source, line, tools, env):
    """The program is asleep, or reads, or waits on a channel: Pause marks
    the line of his source where it waits, not a line of the runtime."""
    require(*tools)
    if filename.endswith(".go"):
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), source, filename=filename, wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)                     # the start's stop at the entry
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)                     # on: the program prints and waits
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the bar that names Pause while the program runs"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S,
                          what="the mark on the line the program waits on"), \
            "mark on %s, not on line %d:\n%s" % (w.mark_line(), line, _text(w))


# @scenario SC-debug-172
def test_pause_in_a_python_sleep_says_python_stops_at_its_next_line(tmp_path):
    """Python's pdb stops a script when its handler runs, which in time.sleep is
    a moment after the key: the status row says at once that Python stops when
    it reaches its next line, never a KeyboardInterrupt into the script, and the
    stop marks the line of the sleep and says Paused."""
    require("python3")
    with WpeSession(str(tmp_path), PY_SLEEP, filename="p.py", wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)                     # the session opens
        assert wait_until(w, lambda: "pdb" in _text(w), PAUSE_START_S,
                          what="the session under pdb"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)                       # the script is in its sleep
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: PYTHON_ASKED in w.display()[-1] or w.mark_line() is not None,
                          PAUSE_STOP_S, what="the words that say Python stops at its next line"), _text(w)
        assert wait_until(w, lambda: w.mark_line() == PY_SLEEP_LINE, PAUSE_STOP_S,
                          what="the mark on the line of the sleep"), _text(w)
        assert "KeyboardInterrupt" not in _text(w) and "Traceback" not in _text(w), _text(w)


# A crash on a thread whose whole stack is libc's (abort is its start routine): no line is his.
LIBC_CRASH = '''use std::arch::asm;
extern "C" { fn pthread_create(t: *mut u64, a: *const u8, f: extern "C" fn(*mut u8) -> *mut u8, d: *mut u8) -> i32; fn abort() -> !; fn syscall(n: i64, c: i64) -> i64; }
fn main() {
    let mut t = 0u64;
    println!("RDY");
    let f: extern "C" fn(*mut u8) -> *mut u8 = unsafe { std::mem::transmute(abort as *const ()) };
    unsafe { asm!("nop"); pthread_create(&mut t, std::ptr::null(), f, std::ptr::null_mut()); syscall(60, 0); }
}
'''
STEPPING_KEYS = "F8 Step"


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter,tool", [("gdb", "gdb"), ("lldb", "lldb-dap")])
def test_a_stop_with_no_line_of_his_keeps_the_stepping_bar(tmp_path, adapter, tool):
    """A crash on a thread that has only libc on its stack leaves no line of
    his to mark: the program is stopped all the same, so the bar names the
    stepping keys and not the keys of a program that runs."""
    require("rustc", tool)
    with WpeSession(str(tmp_path), LIBC_CRASH, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: " OK " in _text(w), PAUSE_START_S,
                          what="the box of the crash"), _text(w)
        w._drain(1.2)
        w.key("\r", delay=0.6)
        assert wait_until(w, lambda: STEPPING_KEYS in w.display()[-1], PAUSE_STOP_S,
                          what="the stepping bar of a stopped program"), _text(w)
