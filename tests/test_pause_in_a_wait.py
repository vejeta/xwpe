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
PY_SLEEP = "import time\nprint('R' + 'DY', flush=True)\ntime.sleep(3600)\n"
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
    ("python-sleep", "p.py", PY_SLEEP, 3, ("python3",), {}),
    ("rust-sleep-gdb", "main.rs", RUST_SLEEP, 3, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    ("rust-sleep-lldb-dap", "main.rs", RUST_SLEEP, 3, ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
]
# Known and filed, not hidden: the row is red until the finding is closed, and strict, so the
# day it passes the mark here is removed.
KNOWN_RED = {
    "python-sleep": "pdb's SIGINT handler only asks for a stop at the next line, and time.sleep "
                    "goes on: FINDINGS PAUSE-PDB-IN-A-SLEEP",
}
PARAMS = [pytest.param(*w[1:], id=w[0],
                       marks=[pytest.mark.xfail(strict=True, reason=KNOWN_RED[w[0]])]
                       if w[0] in KNOWN_RED else [])
          for w in WAITS]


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
