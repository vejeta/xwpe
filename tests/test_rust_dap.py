"""Rust source-level debugging via gdb over DAP (stdio transport), in wpe.

A .rs file is compiled by xwpe (rustc -g) and then debugged through the DAP
bridge driving `gdb --interpreter=dap` -- gdb is a first-class Rust debugger
(rust-gdb IS gdb).  This is the stdio-transport counterpart to the Go/Delve
(reverse-TCP) slice: same editor keys (Ctrl-G B/R/W, F8), program output and
adapter chatter handled the same way.

Requires `rustc` and `gdb`.  Skips otherwise.
"""
import re
import time

import pytest

from host_tools import needs
from program_gate import ProgramGate
from wpe_driver import WpeSession, expect_until

# Iterative factorial; `fact` grows 1 -> 2 -> 6 -> 24 -> 120.  The breakpoint
# goes on line 6 (the multiply), reached every loop iteration.
PROG = (
    "fn main() {\n"
    "    let n = 5;\n"
    "    let mut fact = 1;\n"
    "    let mut i = 1;\n"
    "    while i <= n {\n"
    "        fact = fact * i;\n"        # line 6: breakpoint
    "        i = i + 1;\n"
    "    }\n"
    "    println!(\"result: {}\", fact);\n"
    "}\n"
)

CTRL_G = "\x07"
CTRL_N = "\x0e"     # Emacs "down a line" -- pyte delivers it reliably (unlike \033[B)

# rustc and gdb must run, not just be on PATH.
pytestmark = needs("rustc", "gdb")


def _text(w):
    return "\n".join(w.display())


def _status_line_no(w):
    m = re.search(r"(\d+):", w.display()[20])
    return int(m.group(1)) if m else -1


def _watch_val(w, name):
    pat = re.compile(re.escape(name) + r":\s*(-?\d+)")
    for line in w.display():
        m = pat.search(line)
        if m:
            return int(m.group(1))
    return None


def test_rust_dap_run_step_watch(tmp_path):
    """rustc compiles, gdb/DAP stops at the breakpoint, and a watch updates as
    the loop runs.  Also guards that gdb's pending-breakpoint chatter ("No source
    file ... pending", category stdout) does NOT leak into Messages."""
    with WpeSession(str(tmp_path), PROG, filename="main.rs", wait=2.0) as w:
        for _ in range(5):                 # move the cursor to line 6
            w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=1.0)      # breakpoint on line 6
        w.key(CTRL_G, "r", delay=10.0)     # compile (rustc) + launch gdb -> stop
        time.sleep(2.0)
        w._drain(2.0)
        assert w.alive(), "wpe died compiling/starting the Rust DAP session"
        text = _text(w)
        assert "No source file" not in text and "pending" not in text, \
            "gdb pending-breakpoint chatter leaked into Messages:\n%s" % text
        assert _status_line_no(w) == 6, \
            "DAP should stop at the breakpoint on line 6 (status:\n%s)" % text

        w.key(CTRL_G, "w", delay=1.0)      # Make Watch dialog
        for ch in "fact":
            w.key(ch, delay=0.05)
        w.key("\r", delay=1.0)
        w._drain(1.0)
        assert _watch_val(w, "fact") is not None, \
            "the watch on fact shows no value:\n%s" % _text(w)

        # continue around the loop; fact must grow past 1.
        seen = set()
        for _ in range(6):
            w.key(CTRL_G, "r", delay=1.5)
            w._drain(0.8)
            v = _watch_val(w, "fact")
            if v is not None:
                seen.add(v)
        assert w.alive(), "wpe died continuing the Rust program"
        assert any(v > 1 for v in seen), \
            "watch on `fact` never grew past 1 (saw %s)" % sorted(seen)


# A program that starts another one and prints: gdb has its own words for both
# the child and a breakpoint set during the session.
SPAWNING_PROG = (
    "fn main() {\n"
    "    let mut n = 1;\n"                                        # line 2
    "    println!(\"program says {}\", n);\n"                     # line 3
    "    let _ = std::process::Command::new(\"true\").status();\n"
    "    n = n + 1;\n"                                            # line 5
    "    println!(\"result: {}\", n);\n"
    "}\n"
)
SPAWN_FIRST_LINE, SPAWN_SECOND_LINE = 2, 5
SPAWN_START_S = 90
# What gdb says of itself: a breakpoint it set, a child it let go.
GDB_OWN_WORDS = ("Breakpoint ", "Detaching")


# @scenario SC-debug-01
def test_gdbs_own_words_are_not_shown_as_the_programs(tmp_path):
    """A breakpoint set at a stop and a child the program starts: Messages
    shows what the program printed and none of gdb's own lines."""
    with WpeSession(str(tmp_path), SPAWNING_PROG, filename="main.rs", wait=2.0) as w:
        for _ in range(SPAWN_FIRST_LINE - 1):
            w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: w.mark_line() == SPAWN_FIRST_LINE, SPAWN_START_S,
                     "the stop at the first breakpoint")
        for _ in range(SPAWN_SECOND_LINE - SPAWN_FIRST_LINE):
            w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: w.mark_line() == SPAWN_SECOND_LINE
                     and "program says 1" in _text(w), SPAWN_START_S,
                     "the stop at the second breakpoint with the program's line")
        w._drain(1.0)
        leaked = [line for line in w.display() if any(word in line for word in GDB_OWN_WORDS)]
        assert not leaked, "gdb's own words stand in Messages:\n%s" % _text(w)


# More rows than one read of a pipe takes, then a last text.
TAIL_ROWS = 3000
TAIL_PROG = (
    "fn main() {\n"
    "    let rows = %d;\n"                                        # line 2
    "    for i in 0..rows {\n"
    "        println!(\"row {}\", i);\n"
    "    }\n"
    "    print!(\"%%s\", \"%%s\");\n"
    "}\n"
) % TAIL_ROWS
TAIL_FIRST_LINE = 2
NO_PTY = {"XWPE_TEST_FAULT": "openpty:9"}      # every try for a terminal fails
END_LINE = "Program exited with code 0"
END_S = 90


def _rows_above_the_end_line(w, count):
    """The text of the @count rows of Messages above the program's end line."""
    disp = list(w.display(drain=0))
    at = max(i for i, row in enumerate(disp) if END_LINE in row)
    return [row[1:-1].rstrip() for row in disp[at - count:at]]


# @scenario SC-debug-05
@pytest.mark.parametrize("adapter", [
    "gdb", pytest.param("lldb", marks=needs("lldb-dap"))])
@pytest.mark.parametrize("last_text,shown", [
    ("the-tail", ["row %d" % (TAIL_ROWS - 1), "the-tail"]),
    ("the-tail\\n", ["row %d" % (TAIL_ROWS - 1), "the-tail"]),
], ids=["no-line-end", "line-end"])
def test_a_rust_program_with_no_terminal_keeps_its_last_text(tmp_path, adapter, last_text, shown):
    """With no pty to be had the adapter carries what the program prints: the
    text it ends on is shown, with a line end or without, and no empty row
    stands between it and the end line."""
    env = dict(NO_PTY, XWPE_DAP_ADAPTER=adapter)
    with WpeSession(str(tmp_path), TAIL_PROG % ("{}", last_text), filename="main.rs",
                    wait=2.0, env_extra=env) as w:
        w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: w.mark_line() == TAIL_FIRST_LINE, END_S, "the stop at the breakpoint")
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: END_LINE in _text(w), END_S, "the program's end line")
        assert _rows_above_the_end_line(w, len(shown)) == shown, \
            "the program's last text is not above its end line:\n%s" % _text(w)


def _messages(w):
    """The text from Messages' frame down, "" while it is not on the screen."""
    text = _text(w)
    at = text.find(" Messages ")
    return text[at:] if at >= 0 else ""


# A prompt with no line end, and a stop after it.  Rust keeps such a text to
# itself until it is told to write it (eprint! writes at once).
PROMPT_PROG = (
    "fn main() {\n"
    "    let n = 1;\n"
    "    eprint!(\"name? \");\n"
    "    let m = n + 1;\n"                                        # line 4
    "    eprint!(\"age? \");\n"
    "    let k = m + 1;\n"                                        # line 6
    "    println!(\"{}\", k);\n"
    "}\n"
)
PROMPT_STOP_LINE = 4
F8 = "\x1b[19~"


# @scenario SC-debug-05
@pytest.mark.parametrize("adapter", [
    "gdb", pytest.param("lldb", marks=needs("lldb-dap"))])
def test_a_prompt_with_no_line_end_shows_at_the_stop(tmp_path, adapter):
    """With no pty to be had, what the program asked before it stopped is in
    Messages at that stop, and at the stop after a step the next text goes on
    in the same row."""
    env = dict(NO_PTY, XWPE_DAP_ADAPTER=adapter)
    with WpeSession(str(tmp_path), PROMPT_PROG, filename="main.rs", wait=2.0, env_extra=env) as w:
        for _ in range(PROMPT_STOP_LINE - 1):
            w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: w.mark_line() == PROMPT_STOP_LINE, END_S, "the stop at the breakpoint")
        expect_until(w, lambda: "name?" in _messages(w), END_S, "the prompt, at the stop")
        w.key(F8, delay=0.5)
        expect_until(w, lambda: w.mark_line() == PROMPT_STOP_LINE + 1, END_S, "the first step")
        w.key(F8, delay=0.5)
        expect_until(w, lambda: w.mark_line() == PROMPT_STOP_LINE + 2, END_S, "the second step")
        expect_until(w, lambda: "name? age?" in _messages(w), END_S, "the next prompt in the same row")


# Bytes that are not UTF-8, a NUL, a child process, and a text left unfinished
# by the line that is stepped over while a breakpoint is set.
RAW_PROG = (
    "use std::io::Write;\n"
    "fn main() {\n"
    "    let mut o = std::io::stdout();\n"
    "    o.write_all(b\"one\\ncaf\\xe9\\ntwo\\na\\0b \").unwrap(); o.flush().unwrap();\n"
    "    let _ = (std::process::Command::new(\"true\").status(), std::thread::spawn(|| 0).join());\n"
    "    hold();\n"                                                                   # line 6
    "    eprintln!(\" end\");\n"
    "    let last = 1;\n"                                                             # line 8
    "    let _ = last;\n"
    "}\n"
    "fn hold() {\n"
    "    eprint!(\"start\");\n"
    "@@GATE@@\n"
    "}\n"
)
RAW_STOP_LINE = 6
RAW_SET_LINE = 8


# @scenario SC-debug-05
def test_a_program_with_no_terminal_is_shown_as_it_wrote(tmp_path):
    """With no pty to be had gdb reads the program's output itself: bytes that
    are not text do not silence it, a NUL cuts nothing off, gdb's words for a
    child it lets go and for a breakpoint set during a step are not shown."""
    env = dict(NO_PTY, XWPE_DAP_ADAPTER="gdb")
    gate = ProgramGate(tmp_path)
    prog = gate.fill(RAW_PROG, "rust", fixed_pass=1)
    with WpeSession(str(tmp_path), prog, filename="main.rs", wait=2.0, env_extra=env) as w:
        for _ in range(RAW_STOP_LINE - 1):
            w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        expect_until(w, lambda: w.mark_line() == RAW_STOP_LINE, END_S, "the stop at the breakpoint")
        expect_until(w, lambda: "ab " in _messages(w), END_S, "what was written before the stop")
        assert "two" in _messages(w), _text(w)
        assert "Detaching" not in _messages(w) and "Thread" not in _messages(w), _text(w)
        w.key(F8, delay=0.5)
        for _ in range(RAW_SET_LINE - RAW_STOP_LINE):
            w.key(CTRL_N, delay=0.12)
        w.key(CTRL_G, "b", delay=0.5)
        gate.open(1)
        expect_until(w, lambda: w.mark_line() == RAW_STOP_LINE + 1, END_S, "the step")
        expect_until(w, lambda: "start" in _messages(w), END_S, "the text the step left")
        w.key(F8, delay=0.5)
        expect_until(w, lambda: "start end" in _messages(w), END_S, "the rest of the line")
        assert "Breakpoint " not in _messages(w), _text(w)
