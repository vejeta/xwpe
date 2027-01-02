"""Pause while the program waits stands on the user's own line.

The program is asleep, or waits for a channel or for a key, so the debugger
stops it in the language's runtime or the C library, which have no source here
or none the user wrote.  What the user expects is what a crash in library code
shows: the mark on the innermost line that is his own, and the Stack window for
the rest.  When no frame is his, the status row says so and nothing is marked.
"""
import os
import pathlib
import re
import shutil
import signal
import sys

import pytest

import gui_owner
import program_gate
from host_tools import STUBS_DIR, gdb_program, gdb_stub_path, require, stand_in_head
from wpe_driver import WpeSession, active_window_title, wait_trace, wait_until

QUIET_LINE = "a second of silence is over"      # the editor's line when a box has had its second

CTRL_G = "\x07"
CTRL_W = "\x17"
CTRL_Y = "\x19"            # delete the line
CTRL_F2 = "\033[1;5Q"     # Quit the debugger, asked with y
DOWN = "\x1b[B"
PAUSE_START_S = 90         # a build, an adapter and the program's first words
PAUSE_STOP_S = 15          # the stop after Pause
RUN_TO_THE_WAIT_S = 4.0    # the program reaches the call it waits in by then
PLAIN_PYTHON_S = 30        # a script of a few lines, run by python3 alone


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


def _asleep_s(seconds):
    """How long a program of a row sleeps: whole seconds, stretched as the row's own waits before its Pause are, so the
    program is still asleep when the key comes."""
    return round(gui_owner.scaled(seconds))


# A call that waits (sleep, read) goes on after a debugger stopped the program in it.  FreeBSD's and OpenBSD's kernels
# end it (EINTR), and NetBSD's does for the signal of a Pause, which goes to the program there.
A_STOPPED_WAIT_GOES_ON = not sys.platform.startswith(("freebsd", "netbsd", "openbsd"))


def _run_by_this_python(source):
    """The text of a stand-in, run by the Python the tests run under: NetBSD has no program called python3."""
    return source.replace("#!/usr/bin/env python3\n", "#!%s -I\n" % sys.executable, 1)


# A script's calls that wait, by name: the source and the line of the call.
PY_WAITS = {
    "sleep": ("import time\nprint('R' + 'DY', flush=True)\ntime.sleep(3600)\nprint('after')\n", 3),
    "read": ("import os\nr, w = os.pipe()\nprint('R' + 'DY', flush=True)\nos.read(r, 1)\n", 4),
    "input": ("print('R' + 'DY', flush=True)\ns = input('name? ')\nprint('got', s)\n", 2),
    # the main thread waits for one that works
    "join": ("import threading\n\ndef work():\n    while True:\n        pass\n\n"
             "t = threading.Thread(target=work, daemon=True)\nt.start()\nprint('R' + 'DY', flush=True)\nt.join()\n", 10),
}
PYTHON_ASKED = "Pause asked: Python stops when it reaches its next line"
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


# The shell gets the SIGINT; gdb never hears of it.  A call of a function of his at a signal's stop, the second one,
# ends it, as a Pause's ends NetBSD's gdb: the second call must come behind the calls forbidden and allowed again.
# The trap is a command, not '': a program started under an ignored SIGINT ignores it too, and FreeBSD's kernel then
# never tells gdb of one.
GDB_THAT_LOSES_INTERRUPTS = r"""#!/bin/sh
trap : INT
calls=0
told=
while IFS= read -r line; do
  case $line in
    *'may-call-functions off'*) told=off ;;
    *'may-call-functions on'*) told=$told-on ;;
    *fflush*) calls=$((calls + 1)); [ $calls -eq 2 ] && [ "$told" != off-on ] && exit 1 ;;
  esac
  printf '%%s\n' "$line"
done | '%s' "$@"%s
"""
# After such a stop NetBSD's gdb gives no reason for the end of a finish.  Read by lines, so for MI alone, whose
# prompt ends its line.
NO_REASON_FOR_A_FINISH = " | sed -u 's/reason=\"function-finished\",//'"


def _netbsds_gdb(tmp_path, interface):
    """The environment of an editor whose gdb behaves as NetBSD's does with signals."""
    held = tmp_path / "bin"
    held.mkdir()
    stand_in = held / gdb_program()
    after = NO_REASON_FOR_A_FINISH if interface == "mi" else ""
    stand_in.write_text(GDB_THAT_LOSES_INTERRUPTS % (shutil.which(gdb_program()), after))
    stand_in.chmod(0o755)
    return {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-loses-interrupts:1",
            "PATH": "%s:%s" % (held, os.environ["PATH"])}


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["cli", "mi"])
def test_pause_and_a_new_breakpoint_reach_a_program_whose_gdb_loses_interrupts(tmp_path, interface):
    """NetBSD's gdb does not hand an interrupt on to its program, and spins for ever on the first one.  The program is
    sent it there: Pause marks his line, and a breakpoint set while the program waits is met when it goes on."""
    require("gcc", "gdb")
    env = _netbsds_gdb(tmp_path, interface)
    ws = tmp_path / "ws"
    ws.mkdir()
    with WpeSession(str(ws), C_READS, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_START_S, what="the program's words"), _text(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == C_READS_LINE, PAUSE_STOP_S, what="the mark after Pause"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)                     # on: it waits in the same call
        w.key("\033OB", delay=0.2)
        w.key(CTRL_G, "b", delay=1.0)                     # the line behind the read, while the program waits
        w.key(CTRL_G, "p", delay=0.4)
        w.key("x\r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == C_READS_LINE + 1, PAUSE_STOP_S, what="the breakpoint"), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("breakpoint_set", [False, True], ids=["free", "traced"])
@pytest.mark.parametrize("name", list(PY_WAITS))
def test_one_pause_stops_a_script_inside_the_call_it_waits_in(tmp_path, name, breakpoint_set):
    """The script waits in a call and reaches no next line: one Pause stands on
    the line that made the call, which is not over, and no KeyboardInterrupt
    goes into the script.  With a breakpoint set Python traces the script."""
    require("python3")
    source, line = PY_WAITS[name]
    with WpeSession(str(tmp_path), source, filename="p.py", wait=2.0) as w:
        if breakpoint_set:
            w.key(CTRL_G, "b", delay=0.5)                 # line 1
            w.key(CTRL_G, "r", delay=1.0)
            assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S, what="the breakpoint"), _text(w)
        _script_waits(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == line,
                          PAUSE_STOP_S, what="the stop on the line that waits"), _text(w)
        assert "KeyboardInterrupt" not in _text(w) and "Traceback" not in _text(w), _text(w)


STARTS_A_THREAD = """import _thread, signal
def work():
    print('DEAF', signal.SIGURG in signal.pthread_sigmask(signal.SIG_BLOCK, []), flush=True)
    done.release()
class Starter: start = _thread.start_new_thread      # a built-in takes no self there
done = _thread.allocate_lock(); done.acquire(); start = Starter().start
start(work, ())
done.acquire()
print('over')
"""


# @scenario SC-debug-172
def test_a_step_over_the_start_of_a_thread_stays_in_his_script(tmp_path):
    """The threads of a script leave the signal of Pause to the main one, which is the one Python stops; F7 on the
    line that starts one shows nothing of how that is done, and a class of his may keep the starter."""
    require("python3")
    with WpeSession(str(tmp_path), STARTS_A_THREAD, filename="p.py", wait=2.0) as w:
        for _ in range(6):
            w.key("\033OB", delay=0.1)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 7, PAUSE_START_S, what="the breakpoint"), _text(w)
        w.key(F7, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 8, PAUSE_STOP_S, what="the next line of his"), _text(w)
        assert wait_until(w, lambda: "DEAF True" in _text(w), PAUSE_STOP_S, what="the thread's word"), _text(w)


# @scenario SC-debug-172
def test_a_thread_that_cannot_start_stops_on_his_line(tmp_path):
    """A start that fails ends the script on the user's line, as it does outside the editor."""
    require("python3")
    script = "import _thread\nx = 1\n_thread.start_new_thread(print, 5)\n"
    with WpeSession(str(tmp_path), script, filename="p.py", wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Uncaught TypeError" in _text(w), PAUSE_START_S, what="the crash"), _text(w)
        assert wait_until(w, lambda: w.mark_line() == 3, PAUSE_STOP_S, what="the mark on his line"), _text(w)
        w.key(CTRL_G, "k", delay=1.0)
        assert wait_until(w, lambda: " Stack " in _text(w), PAUSE_STOP_S, what="the Stack window"), _text(w)
        assert re.search(r"#0 +<module> at p\.py:3", _text(w)), _text(w)


# One call into C that goes back to its wait after the first signal, and is over at the second.  A call of Python's
# own does so when the signal comes after Python has looked for one and before the call sleeps again.
WAITS_ON_AFTER_A_SIGNAL = """import ctypes
c = ctypes.CDLL(None)
c.bsearch.restype = None
print('R' + 'DY', flush=True)
c.bsearch(b'', b'xxx', ctypes.c_size_t(3), ctypes.c_size_t(1), c.pause)
print('over')
print('after')
"""


# @scenario SC-debug-172
def test_one_pause_is_enough_when_the_wait_slept_through_its_signal(tmp_path):
    """The first signal wakes nothing.  He presses Pause once, and the editor
    asks again until the script stands on a line of his."""
    require("python3")
    with WpeSession(str(tmp_path), WAITS_ON_AFTER_A_SIGNAL, filename="p.py", wait=2.0) as w:
        _script_waits(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in (5, 6),
                          PAUSE_STOP_S, what="the stop at the call or behind it"), _text(w)


# The keys after a Pause in a call that waits.  The call goes on with each, and the script is in it again.
WAITS_ON_KEYS = {"into": ("\033[18~",), "over": ("\033[19~",), "into-twice": ("\033[18~", "\033[18~")}


# @scenario SC-debug-172
@pytest.mark.parametrize("name", list(WAITS_ON_KEYS))
def test_each_pause_of_a_script_stepped_in_the_call_it_waits_in_stops_it(tmp_path, name):
    """F7 or F8 at a Pause in a call that waits takes the wait up again, and
    the next Pause stops it there with one press, as the first did."""
    require("python3")
    source, line = PY_WAITS["sleep"]
    with WpeSession(str(tmp_path), source, filename="p.py", wait=2.0) as w:
        _script_waits(w)
        for step in (None,) + WAITS_ON_KEYS[name]:
            if step:
                w.key(step, delay=0.5)
                assert wait_until(w, lambda: w.mark_line() is None, PAUSE_STOP_S, what="the wait again"), _text(w)
                w._drain(1.0)
            w.key(CTRL_G, "i", delay=0.5)
            assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == line,
                              PAUSE_STOP_S, what="the stop on the line that waits"), _text(w)


# @scenario SC-debug-172
def test_pause_stops_a_script_that_f7_took_into_a_call_that_waits(tmp_path):
    """F7 on the line of a sleep goes into nothing of his: the script sleeps,
    and one Pause stops it there, not an hour later."""
    require("python3")
    source, line = PY_WAITS["sleep"]
    with WpeSession(str(tmp_path), source, filename="p.py", wait=2.0) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S, what="the first stop"), _text(w)
        _step_to(w, F8, (line,))
        w.key(F7, delay=1.0)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == line,
                          PAUSE_STOP_S, what="the stop on the line that waits"), _text(w)


# pdb says that it goes on, and shows its next stop, in one write with the prompt: a signal the editor sends when it
# reads the first always finds pdb at that prompt, whatever file the stop is in.
SAYS_BOTH_AT_THE_PROMPT = """import os, pdb
write, loop, held = os.write, pdb.Pdb.cmdloop, []
def late(fd, data):
    if data.startswith(b'(pdb goes on)') and os.path.exists('armed'):
        held.append(data.decode())
        return len(data)
    return write(fd, data)
def cmdloop(self, *a, **k):
    plain = self.prompt
    if held:
        self.prompt = held.pop() + plain
    real = self.precmd
    def precmd(line):
        if not line.startswith('_pdbcmd'):       # Python 3.13's own, which prints the place before the prompt
            self.prompt = plain
        return real(line)
    self.precmd = precmd
    try:
        return loop(self, *a, **k)
    finally:
        self.precmd, self.prompt = real, plain
os.write, pdb.Pdb.cmdloop = late, cmdloop
"""
PY_WAITS_IN_A_LIBRARY = "import threading\ne = threading.Event()\ne.wait()\nprint('after')\n"


# @scenario SC-debug-172
def test_a_pause_that_meets_pdb_at_a_prompt_in_a_library_stops_on_his_line(tmp_path):
    """F7 went into the library's file, and the signal of his Pause reaches
    pdb at that prompt: he is stopped at once on his own line, and the next
    Run and Pause work as ever."""
    require("python3")
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(SAYS_BOTH_AT_THE_PROMPT)
    with WpeSession(str(tmp_path), PY_WAITS_IN_A_LIBRARY, filename="p.py", wait=2.0,
                    env_extra={"PYTHONPATH": str(tmp_path / "patch")}) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S, what="the first stop"), _text(w)
        _step_to(w, F8, (3,))
        (tmp_path / "armed").write_text("")
        for keys in (F7 + CTRL_G + "i", CTRL_G + "r" + CTRL_G + "i"):
            w.key(keys, delay=0.5)
            assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == 3,
                              PAUSE_STOP_S, what="the stop on the line that waits"), _text(w)
            (tmp_path / "armed").unlink(missing_ok=True)      # a Run into the wait shows no prompt to say it at


PY_BLOCKS_THE_SIGNAL = (
    "import signal\n"                                                # 1
    "U = {signal.SIGURG}\n"                                          # 2
    "signal.pthread_sigmask(signal.SIG_BLOCK, U)\n"                  # 3
    "open('go').read()\n"                                            # 4 a FIFO: waits for the row
    "n = 1\n"                                                       # 5
    "signal.pthread_sigmask(signal.SIG_UNBLOCK, U)\n"                # 6
    "print('R' + 'DY', flush=True)\n"
    "input()\n"
)


# A system that keeps a blocked signal once for each time it was sent, as FreeBSD does (Linux keeps one): the first
# one taken leaves another.
KEEPS_EACH_SIGNAL = """import os, signal
take, left = signal.sigwait, [1]
def sigwait(signals):
    taken = take(signals)
    if left:
        left.clear()
        os.kill(os.getpid(), taken)
    return taken
signal.sigwait = sigwait
"""


# @scenario SC-debug-172
@pytest.mark.parametrize("keeps", ["as-here", "each"])
def test_a_pause_a_script_blocked_does_not_stop_it_again_after_run(tmp_path, keeps):
    """The script blocks the signal of Pause while F8 is on its way to the next
    line: that stop is the Pause's, and Run goes on past the unblocking, also
    where the system keeps the signal twice."""
    require("python3")
    os.mkfifo(str(tmp_path / "go"))
    env = {}
    if keeps == "each":
        (tmp_path / "patch").mkdir()
        (tmp_path / "patch" / "sitecustomize.py").write_text(KEEPS_EACH_SIGNAL)
        env["PYTHONPATH"] = str(tmp_path / "patch")
    with WpeSession(str(tmp_path), PY_BLOCKS_THE_SIGNAL, filename="p.py", wait=2.0, env_extra=env) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S, what="the first stop"), _text(w)
        _step_to(w, F8, (4,))
        w.key(F8, delay=0.3)
        w.key(CTRL_G, "i", delay=0.3)
        assert wait_until(w, lambda: PYTHON_ASKED in w.display()[-1], PAUSE_STOP_S, what="the Pause asked"), _text(w)
        (tmp_path / "go").write_text("on")
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == 5,
                          PAUSE_STOP_S, what="the stop of F8"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_STOP_S, what="the script's words after Run"), _text(w)
        assert w.mark_line() is None, _text(w)


def _script_waits(w):
    """Run the script on until it has said its first words and is in the call it waits in."""
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_START_S, what="the script's words"), _text(w)
    w._drain(RUN_TO_THE_WAIT_S)


# @scenario SC-debug-172
def test_a_script_paused_in_input_takes_the_answer_after_run(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_WAITS["input"][0], filename="p.py", wait=2.0) as w:
        _script_waits(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S, what="the Pause"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        w.key(CTRL_G, "p", delay=0.8)                     # Messages, where the script asks
        w.key("bob\r", delay=0.5)
        assert wait_until(w, lambda: "got bob" in _text(w), PAUSE_STOP_S, what="the script's answer"), _text(w)


# A script in a call of Python's own that takes no signal and does not return.
PY_BLOCKED = "import itertools\nprint('R' + 'DY', flush=True)\nmax(itertools.repeat(1))\n"


# @scenario SC-debug-172
def test_pause_in_a_python_call_that_does_not_return_names_the_way_out(tmp_path):
    """Python takes a signal between two steps of its own, and a built-in
    function that computes for ever has none: the row that says what Python
    waits for also names ^F2 Quit, which ends it."""
    require("python3")
    with WpeSession(str(tmp_path), PY_BLOCKED, filename="p.py", wait=2.0) as w:
        _script_waits(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: PYTHON_ASKED in w.display()[-1] and "^F2 Quit" in w.display()[-1],
                          PAUSE_STOP_S, what="the words that name the way out"), _text(w)
        w.key(CTRL_F2, "y", delay=1.0)
        assert wait_until(w, lambda: not w.running("python3"), PAUSE_STOP_S, what="the end of the script"), _text(w)


PY_COUNTS = "n = 0\nwhile True:\n    n += 1\n"


C_COUNTS = "int main(void)\n{\n  volatile long n = 0;\n  while (1)\n    n++;\n}\n"
JAVA_COUNTS = ("public class P {\n  public static void main(String[] a) {\n    long n = 0;\n    while (true)\n"
               "      n++;\n  }\n}\n")
# Its first statement is a call: dlv takes the loop itself for the start of a main that only counts.
GO_COUNTS = "package main\n\nfunc main() {\n\tprintln(\"start\")\n\tn := 0\n\tfor {\n\t\tn++\n\t}\n}\n"
A68_COUNTS = "INT n := 0;\nWHILE TRUE DO\n  n := n + 1;\n  IF n > 1000 THEN n := 0 FI\nOD\n"
# A program that counts for ever: its file, its text, the lines its start stands on, the line of the count, its tools.
COUNTS = {
    "pdb": ("p.py", PY_COUNTS, (1,), 3, ["python3"]),
    "gdb": ("p.c", C_COUNTS, (2, 3), 5, ["gcc", "gdb"]),
    "jdb": ("P.java", JAVA_COUNTS, (3,), 5, ["javac", "jdb"]),
    "dlv": ("p.go", GO_COUNTS, (3, 4), 7,["dlv", "go"]),
    "a68g": ("p.a68", A68_COUNTS, (1,), 3, ["a68g"]),
}


def _counting_program(tmp_path, debugger):
    """The row of COUNTS for @debugger, its tools there and its folder ready (Go builds a module)."""
    filename, source, start, count, tools = COUNTS[debugger]
    require(*tools)
    if debugger == "dlv":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    return filename, source, start, count


def _breakpoint_on(w, line):
    """From the first line of the file: down to @line, and a breakpoint there."""
    for _ in range(line - 1):
        w.key(DOWN, delay=0.2)
    w.key(CTRL_G, "b", delay=0.4)


# Pause pressed right behind the Run that starts the session: the program stops where it starts, on a marked
# line, and not at a breakpoint further on; Run then goes on as from any Pause.
# @scenario SC-debug-172
@pytest.mark.parametrize("mark", [False, True], ids=["plain", "breakpoint"])
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_pause_in_one_write_with_the_run_that_starts_the_session_stops_at_the_start(tmp_path, debugger, mark):
    filename, source, start, count = _counting_program(tmp_path, debugger)
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        if mark:
            _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in start, PAUSE_START_S,
                          what="the Pause's stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        if not mark:
            w._drain(RUN_TO_THE_WAIT_S)
            assert w.mark_line() is None, _text(w)
            w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is not None and w.mark_line() not in start, PAUSE_STOP_S,
                          what="the next stop"), _text(w)


# Go to cursor with Pause right behind it: the program stands at its start and does not go on to the cursor.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_pause_in_one_write_with_go_to_cursor_stops_at_the_start(tmp_path, debugger):
    filename, source, start, count = _counting_program(tmp_path, debugger)
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        for _ in range(count - 1):
            w.key(DOWN, delay=0.2)
        w.key(CTRL_G + "u" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in start, PAUSE_START_S,
                          what="the Pause's stop at the start"), _text(w)
        w._drain(QUIET_AFTER_THE_STOP_S)
        assert w.mark_line() in start, _text(w)


QUIET_AFTER_THE_STOP_S = 2.0      # a program that went on would have reached the cursor's line by then


# A Run that the compiler refuses takes the Pause pressed behind it along: the next Run, pressed alone, goes to
# the breakpoint and nothing says "Paused".
# @scenario SC-debug-172
def test_a_pause_behind_a_run_that_does_not_compile_is_forgotten(tmp_path):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), "nonsense;;(\n" + C_COUNTS, filename="p.c", wait=1.5) as w:
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "error" in _text(w), PAUSE_START_S, what="the compiler's error"), _text(w)
        assert wait_until(w, lambda: "as soon as it starts" not in w.display()[-1], PAUSE_STOP_S,
                          what="the row without the promise of a stop"), _text(w)
        w.key(CTRL_Y, delay=0.6)                  # the cursor stands on the line of the error
        _breakpoint_on(w, COUNTS["gdb"][3])
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the breakpoint"), _text(w)
        assert w.mark_line() == COUNTS["gdb"][3] and "Paused" not in w.display()[-1], _text(w)


PAUSE_PROMISE = "as soon as it starts"            # what the row says while a Pause waits for the start


def _runs_to_the_count(w, count):
    """The Run just pressed ends at the breakpoint on the line of the count, and is nobody's Pause."""
    assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the breakpoint"), _text(w)
    assert w.mark_line() == count and "Paused" not in w.display()[-1], _text(w)


# Run, Pause, Run in one write: the last key counts, so the Pause is taken back and the program runs on to
# the breakpoint.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_a_run_pressed_behind_the_pause_takes_it_back(tmp_path, debugger):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "i" + CTRL_G + "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == count, PAUSE_START_S, what="the breakpoint"), _text(w)
        assert "Paused" not in w.display()[-1], _text(w)


# A tool that does not go on before the file `free` is there: the build or the debugger's start lasts until then.
HELD_TOOL = '#!/bin/sh\n[ -e "%s" ] || read _ < "%s"\nexec "%s" "$@"\n'


def _called(tool):
    """The name @tool goes by on this system."""
    return gdb_program() if tool == "gdb" else tool


def _path_with(tmp_path, tool, script):
    """The PATH of an editor for which @tool is @script."""
    folder = tmp_path / "held"
    folder.mkdir()
    (folder / tool).write_text(script)
    (folder / tool).chmod(0o755)
    return {"PATH": "%s:%s" % (folder, os.environ["PATH"])}


# Esc while the program is built (gcc) or the debugger starts ends the start and takes the Pause along: the row
# promises no stop any more, and the next Run, pressed alone, goes to the breakpoint.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger,held", [("gdb", "gcc"), ("gdb", "gdb"), ("jdb", "jdb"), ("dlv", "dlv"),
                                           ("a68g", "a68g"), ("pdb", "python3")])
def test_esc_in_the_start_forgets_the_pause(tmp_path, debugger, held):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    free, gate = tmp_path / "free", tmp_path / "gate"
    os.mkfifo(str(gate))
    held = _called(held)
    env = _path_with(tmp_path, held, HELD_TOOL % (free, gate, shutil.which(held)))
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5, env_extra=env) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: PAUSE_PROMISE in w.display()[-1], PAUSE_STOP_S, what="the kept Pause"), _text(w)
        w.key("\033", delay=0.5)
        assert wait_until(w, lambda: PAUSE_PROMISE not in w.display()[-1], PAUSE_STOP_S,
                          what="the row without the promise of a stop"), _text(w)
        free.write_text("")
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, count)


# F8 or F7 as the first key stands on the program's first line under a68g, as under the other debuggers; the
# program does not run off.
# @scenario SC-debug-172
@pytest.mark.parametrize("step", ["\033[19~", "\033[18~"], ids=["over", "into"])
def test_the_first_step_of_an_algol_68_program_stands_on_its_first_line(tmp_path, step):
    filename, source, start, _ = _counting_program(tmp_path, "a68g")
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        w.key(step, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in start, PAUSE_STOP_S, what="the first line"), _text(w)
        assert "Paused" not in w.display()[-1], _text(w)
        w.key(step, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is not None and "Pause " not in w.display()[-1], PAUSE_STOP_S,
                          what="the step's stop"), _text(w)


# A build the user asked for himself (F9) leads to no session: Pause says so and is not kept for the next Run.
# @scenario SC-debug-172
def test_pause_in_a_build_of_his_own_says_there_is_no_session(tmp_path):
    filename, source, _, count = _counting_program(tmp_path, "gdb")
    free, gate = tmp_path / "free", tmp_path / "gate"
    os.mkfifo(str(gate))
    env = _path_with(tmp_path, "gcc", HELD_TOOL % (free, gate, shutil.which("gcc")))
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5, env_extra=env) as w:
        _breakpoint_on(w, count)
        w.key("\033[20~", delay=0.5)
        w.key(CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "No debug session" in w.display()[-1], PAUSE_STOP_S, what="the refusal"), _text(w)
        w.key("\033", delay=0.5)
        free.write_text("")
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, count)


# Quit behind Run and Pause ends the start, and the Pause with it.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_quit_behind_the_pause_forgets_it(tmp_path, debugger):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "i" + CTRL_F2, delay=0.5)
        assert wait_until(w, lambda: PAUSE_PROMISE not in w.display()[-1], PAUSE_STOP_S,
                          what="the row without the promise of a stop"), _text(w)
        assert w.mark_line() is None, _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, count)


# A debugger that ends as it starts refuses the session: the Pause goes with it, and the next Run is not paused.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", ["gdb", "jdb", "dlv", "a68g"])
def test_a_pause_behind_a_refused_start_is_forgotten(tmp_path, debugger):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    free = tmp_path / "free"
    tool = _called(debugger)
    env = _path_with(tmp_path, tool, '#!/bin/sh\n[ -e "%s" ] || exit 1\nexec "%s" "$@"\n' % (free, shutil.which(tool)))
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5, env_extra=env) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        w._drain(QUIET_AFTER_THE_STOP_S)
        assert PAUSE_PROMISE not in w.display()[-1] and w.mark_line() is None, _text(w)
        w.key("\033", delay=0.5)                  # the box that names the refusal, where there is one
        free.write_text("")
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, count)


# What a start needs beside the debugger, for a PATH that holds nothing else.
BESIDE = {"gdb": ["sh", "gcc", "as", "ld"], "jdb": ["sh", "javac", "java"], "dlv": ["sh", "go"], "a68g": ["sh"],
          "pdb": ["sh"]}


# A debugger that is not installed: the Pause behind that Run goes with the refusal, and once the debugger is
# there the next Run, pressed alone, goes to the breakpoint.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_a_pause_behind_a_run_with_no_debugger_is_forgotten(tmp_path, debugger):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    tool = "python3" if debugger == "pdb" else debugger
    # the box of a debugger, or the line in Messages of one that also checks the source before the start
    refusals = ("'%s' not in P" % tool, "Error at Command:  %s" % tool)
    only = tmp_path / "only"
    only.mkdir()
    for name in BESIDE[debugger]:
        os.symlink(shutil.which(name), str(only / name))
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5, env_extra={"PATH": str(only)}) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: any(words in _text(w) for words in refusals)
                          and PAUSE_PROMISE not in w.display()[-1], PAUSE_START_S,
                          what="the refusal that names the debugger"), _text(w)
        assert w.mark_line() is None, _text(w)
        w.key("\033", delay=0.5)
        os.symlink(shutil.which(_called(tool)), str(only / _called(tool)))
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, count)


# Run pressed twice at once: the program starts one time and stands at the breakpoint, nothing is refused.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_a_second_run_at_once_does_not_disturb_the_first(tmp_path, debugger):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_G + "r", delay=0.5)
        _runs_to_the_count(w, count)
        w._drain(QUIET_AFTER_THE_STOP_S)
        assert w.mark_line() == count, _text(w)


# Java's program leads the terminal the editor gave it: Pause stops it there, Quit ends it, and Run pressed
# behind the Quit starts it again.
# @scenario SC-debug-172
def test_quit_ends_a_java_program_that_was_paused_and_run_starts_it_again(tmp_path):
    filename, source, _, count = _counting_program(tmp_path, "jdb")
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, count)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is None, PAUSE_STOP_S, what="the program running"), _text(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S, what="the Pause"), _text(w)
        assert w.running_beside("java", "jdb"), _text(w)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_F2, delay=1.5)
        w.key("y", delay=0.1)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in (4, 5) and "Paused" not in w.display()[-1], PAUSE_START_S,
                          what="the breakpoint of the new session"), _text(w)
        assert len(w.running_beside("java", "jdb")) == 1, _text(w)
        w.key(CTRL_F2, delay=1.5)
        w.key("y", delay=0.5)
        assert wait_until(w, lambda: not w.running_beside("java", "jdb"), PAUSE_STOP_S, what="the end of the program"), _text(w)


# Quit in a start and Run behind it, at the pace of a hand: the program is started again.
# @scenario SC-debug-172
@pytest.mark.parametrize("debugger", list(COUNTS))
def test_run_behind_a_quit_in_the_start_starts_again(tmp_path, debugger):
    filename, source, _, count = _counting_program(tmp_path, debugger)
    with WpeSession(str(tmp_path), source, filename=filename, wait=1.5) as w:
        _breakpoint_on(w, count)
        w.key(CTRL_G + "r" + CTRL_F2, delay=0.3)
        w.key(CTRL_G, "r", delay=0.3)
        _runs_to_the_count(w, count)


# A source with no main does not link: the Pause behind that Run is forgotten too.
# @scenario SC-debug-172
def test_a_pause_behind_a_run_with_no_main_is_forgotten(tmp_path):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), "#define main other\n" + C_COUNTS, filename="p.c", wait=1.5) as w:
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "undefined" in _text(w), PAUSE_START_S, what="the linker's error"), _text(w)
        assert wait_until(w, lambda: PAUSE_PROMISE not in w.display()[-1], PAUSE_STOP_S,
                          what="the row without the promise of a stop"), _text(w)
        w.key("\033" + "1", delay=0.6)            # from Messages to the source, its cursor on the first line
        w.key(CTRL_Y, delay=0.6)
        _breakpoint_on(w, COUNTS["gdb"][3])
        w.key(CTRL_G, "r", delay=0.5)
        _runs_to_the_count(w, COUNTS["gdb"][3])


# The program ends at once: Pause pressed behind the Run still finds it at its start, and the end takes the
# Pause along, so that the Run after it says nothing of one.
# @scenario SC-debug-172
def test_a_pause_of_a_program_that_ends_at_once_is_not_kept_for_the_next_run(tmp_path):
    require("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), "package main\n\nfunc main() {}\n", filename="p.go", wait=1.5) as w:
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == 3, PAUSE_START_S,
                          what="the Pause's stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is None, PAUSE_STOP_S, what="the end"), _text(w)
        w._drain(QUIET_AFTER_THE_STOP_S)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 3, PAUSE_START_S, what="the start of main"), _text(w)
        assert "Paused" not in w.display()[-1], _text(w)


# Run and Pause typed faster than pdb reads them stop the script all the same.  pdb is held still while
# the two keys arrive, so both are there before it has read either.
# @scenario SC-debug-172
def test_pause_that_reaches_pdb_before_the_run_does_stops_the_script(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_COUNTS, filename="p.py", wait=2.0) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        pdb = w.running("python3")[0]
        os.kill(pdb, signal.SIGSTOP)
        try:
            w.key(CTRL_G + "r" + CTRL_G + "i", delay=1.0)
        finally:
            os.kill(pdb, signal.SIGCONT)
        # pdb now and then loses an interrupt that reaches it in its own code: press again, as the
        # manual says.
        w._drain(RUN_TO_THE_WAIT_S)
        if "Paused" not in w.display()[-1]:
            w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() is not None,
                          PAUSE_STOP_S, what="the Pause's stop on a marked line"), _text(w)


PY_STOPS_ITSELF = ("def forever():\n    n = 0\n    while True:\n        n += 1\n\n"
                   "%s\npass\nforever()\n")
STOPS_ITSELF_LINES = (6, 7)      # where it stands: the call's own line (3.14) or the one after
CALL_OF_FOREVER = 8
FOREVER_LINES = range(1, 5)


# A script that stops itself, by breakpoint() or a debugger object of its own, can still be paused after it.
# @scenario SC-debug-172
@pytest.mark.parametrize("stops_itself", [
    "breakpoint()", "import pdb; pdb.Pdb().set_trace()",
    "import pdb; type('Q', (pdb.Pdb,), {'postloop': lambda s: None})().set_trace()",
    "import pdb; type('Q', (pdb.Pdb,), {'postcmd': lambda s, stop, line: stop})().set_trace()",
], ids=["breakpoint", "own_pdb", "own_postloop", "own_postcmd"])
@pytest.mark.parametrize("go", [CTRL_G + "r", "\033[19~"], ids=["run", "f8"])
def test_pause_still_works_after_the_script_stopped_itself_under_pdb(tmp_path, stops_itself, go):
    require("python3")
    with WpeSession(str(tmp_path), PY_STOPS_ITSELF % stops_itself, filename="p.py", wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() in STOPS_ITSELF_LINES, PAUSE_START_S,
                          what="the stop the script asked for"), _text(w)
        for _ in range(CALL_OF_FOREVER - STOPS_ITSELF_LINES[0]):
            if w.mark_line() == CALL_OF_FOREVER:
                break
            w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == CALL_OF_FOREVER, PAUSE_STOP_S,
                          what="the step to the call"), _text(w)
        w.key(go, delay=1.0)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in FOREVER_LINES,
                          PAUSE_STOP_S, what="the Pause's stop in the loop"), _text(w)


# A python3 whose pdb waits at one place (@patch's %s) until the row opens its gate, so a key can be
# pressed exactly there.
def _python_held(tmp_path, patch):
    gate = program_gate.ProgramGate(tmp_path)
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(
        "import os, pdb, time\n" + patch % gate.line("py", fixed_pass=1).lstrip())
    return {"PYTHONPATH": str(tmp_path / "patch")}, gate


def _pdb_waits_there(w, gate):
    assert wait_until(w, lambda: gate.has_arrived(1), PAUSE_STOP_S,
                      what="pdb at the gate"), _text(w)


HELD_BEFORE_IT_GOES_ON = ("real = pdb.Pdb.postloop\n"
                          "def held(self):\n"
                          "    %s\n"
                          "    real(self)\n"
                          "pdb.Pdb.postloop = held\n")
PY_COUNTS_LINES = range(1, 4)      # line 1 when the signal stops it before it has moved


# A Pause that lands while pdb is still putting its prompt away stops the script too.
# @scenario SC-debug-172
def test_pause_while_pdb_is_between_the_command_and_the_script_stops_it(tmp_path):
    require("python3")
    env, gate = _python_held(tmp_path, HELD_BEFORE_IT_GOES_ON)
    with WpeSession(str(tmp_path), PY_COUNTS, filename="p.py", wait=2.0, env_extra=env) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        _pdb_waits_there(w, gate)
        w._drain(RUN_TO_THE_WAIT_S)                 # the Pause is taken while pdb waits
        gate.open(1)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in PY_COUNTS_LINES,
                          PAUSE_STOP_S, what="the Pause's stop on a marked line"), _text(w)


# A second signal comes while pdb writes its words about the first, and Python's writer allows no second call.
PRESSED_WHILE_IT_IS_TAKEN = """import os, pdb, signal
real, writes = pdb.Pdb.message, []
def message(self, text, *a, **k):
    if 'interrupted' not in str(text):
        return real(self, text, *a, **k)
    if writes:
        raise RuntimeError('reentrant call')
    writes.append(1)
    try:
        os.kill(os.getpid(), signal.SIGURG)
        return real(self, text, *a, **k)
    finally:
        writes.clear()
pdb.Pdb.message = message
"""


# Pause pressed again at once is the same Pause: the script stops and stays alive.
# @scenario SC-debug-172
def test_a_second_press_while_the_first_is_taken_does_not_end_the_script(tmp_path):
    require("python3")
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(PRESSED_WHILE_IT_IS_TAKEN)
    with WpeSession(str(tmp_path), PY_COUNTS, filename="p.py", wait=2.0,
                    env_extra={"PYTHONPATH": str(tmp_path / "patch")}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in PY_COUNTS_LINES,
                          PAUSE_STOP_S, what="the stop"), _text(w)
        stood = w.mark_line()
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() not in (None, stood), PAUSE_STOP_S, what="the step after it"), _text(w)


HELD_ON_ITS_WAY_OUT = ("real = pdb.Pdb.user_line\n"
                       "def held(self, frame):\n"
                       "    real(self, frame)\n"
                       "    if os.path.exists('armed'):\n"
                       "        os.remove('armed')\n"
                       "        %s\n"
                       "pdb.Pdb.user_line = held\n")


# One press stops the script when it lands after pdb has said it goes on and before it has left the
# stop: Python 3.14 makes nothing of a signal it takes there.
# @scenario SC-debug-172
def test_pause_while_pdb_is_on_its_way_out_of_a_stop_stops_the_script(tmp_path):
    require("python3")
    env, gate = _python_held(tmp_path, HELD_ON_ITS_WAY_OUT)
    with WpeSession(str(tmp_path), PY_COUNTS, filename="p.py", wait=2.0, env_extra=env) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        (tmp_path / "armed").write_text("")
        w.key(CTRL_G + "r", delay=0.2)
        _pdb_waits_there(w, gate)
        w.key(CTRL_G, "i", delay=0.5)
        w._drain(RUN_TO_THE_WAIT_S)                 # the signal reaches pdb there
        gate.open(1)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in PY_COUNTS_LINES,
                          PAUSE_STOP_S, what="the Pause's stop on a marked line"), _text(w)


HELD_OUT_OF_ITS_LOOP = ("real = pdb.Pdb.cmdloop\n"
                        "def held(self, *a):\n"
                        "    real(self, *a)\n"
                        "    %s\n"
                        "pdb.Pdb.cmdloop = held\n")


# A Pause that lands after pdb has said it goes on is never answered at its prompt: the script is not
# shown as stopped while it runs, and a Pause stops it.  (If the first press has not stopped it by the
# time the gate is past, a second one must.)
# @scenario SC-debug-172
def test_pause_as_pdb_leaves_its_loop_never_shows_a_running_script_as_stopped(tmp_path):
    require("python3")
    env, gate = _python_held(tmp_path, HELD_OUT_OF_ITS_LOOP)
    with WpeSession(str(tmp_path), PY_COUNTS, filename="p.py", wait=2.0, env_extra=env) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G + "r" + CTRL_G + "i", delay=0.5)
        _pdb_waits_there(w, gate)
        w._drain(RUN_TO_THE_WAIT_S)                 # the signal reaches pdb there
        assert "did not stop" not in w.display()[-1], _text(w)
        gate.open(1)
        w._drain(RUN_TO_THE_WAIT_S)
        if "Paused" not in w.display()[-1]:
            w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in PY_COUNTS_LINES,
                          PAUSE_STOP_S, what="the Pause's stop on a marked line"), _text(w)


# The signal of a Pause, or of a breakpoint set while the script runs, reaches pdb when it has begun a stop
# of the script's own and has not shown its prompt.  That stop is the user's: his script gets no
# KeyboardInterrupt, the row does not say that his script handles the signal, the breakpoint holds.
HELD_BEFORE_ITS_PROMPT = ("real = pdb.Pdb.setup\n"
                          "def held(self, *a):\n"
                          "    if os.path.exists('armed'):\n"
                          "        %s\n"
                          "    real(self, *a)\n"
                          "pdb.Pdb.setup = held\n")
PY_FOUR_LINES = "a = 1\nb = 2\nc = 3\nd = 4\n"
FOUR_STOP_LINE = 2
FOUR_LATER_LINE = 3


# @scenario SC-debug-172
@pytest.mark.parametrize("why", ["pause", "breakpoint"])
def test_an_interrupt_before_pdbs_prompt_leaves_the_scripts_own_stop(tmp_path, why):
    require("python3")
    env, gate = _python_held(tmp_path, HELD_BEFORE_ITS_PROMPT)
    with WpeSession(str(tmp_path), PY_FOUR_LINES, filename="p.py", wait=2.0, env_extra=env) as w:
        w.key(DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.3)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S, what="the first stop"), _text(w)
        (tmp_path / "armed").write_text("")
        w.key(CTRL_G, "r", delay=0.5)
        _pdb_waits_there(w, gate)
        w.key("\033[1;5H", *[DOWN] * (FOUR_LATER_LINE - 1), delay=0.3)
        w.key(CTRL_G, "i" if why == "pause" else "b", delay=1.0)     # the signal reaches pdb there
        (tmp_path / "armed").unlink()
        gate.open(1)
        assert wait_until(w, lambda: w.mark_line() == FOUR_STOP_LINE, PAUSE_STOP_S,
                          what="the script's own stop"), _text(w)
        w._drain(1.0)
        assert "KeyboardInterrupt" not in _text(w) and "itself" not in w.display()[-1], _text(w)
        w.key(F8 if why == "pause" else CTRL_G + "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == FOUR_LATER_LINE, PAUSE_STOP_S,
                          what="the next line, by the new breakpoint or a step"), _text(w)


# A breakpoint of his with commands of its own (pdb's "commands", set in a .pdbrc) that go on by themselves: pdb
# shows no prompt there, and a Pause that lands while they run must not be lost with that stop.
PY_COMMANDS_FMT = ("import os, sys, time\ndef hold():\n    %s\n"
                   "p = sys._getframe()\nwhile not hasattr(p.f_locals.get('self'), 'cmdqueue'): p = p.f_back\n"
                   "p = p.f_locals['self']\np.set_break(__file__, 15, cond='%s')\n"
                   "k = len(__import__('bdb').Breakpoint.bpbynumber) - 1\np.commands[k] = ['!hold()', 'continue']\n"
                   "if hasattr(p, 'commands_silent'): p.commands_silent[k], p.commands_doprompt[k] = True, False\n"
                   "print('R' + 'DY', flush=True)\n"
                   "n = 0\nwhile True:\n    n += 1\n    m = n\n")
COMMANDS_LOOP_LINES = (13, 14, 15)
MET_ONCE = 'os.path.exists("go") and not os.remove("go")'


# @scenario SC-debug-172
def test_pause_while_a_breakpoints_own_commands_run_stops_the_script(tmp_path):
    """The breakpoint is met after a first Pause: pdb follows the script from there, also where he has no
    breakpoint of the editor's, and Python 3.13 and later look at each instruction and not each line."""
    require("python3")
    gate = program_gate.ProgramGate(tmp_path)
    text = PY_COMMANDS_FMT % (gate.line("py", fixed_pass=1).strip(), MET_ONCE)
    with WpeSession(str(tmp_path), text, filename="p.py", wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_START_S, what="the script's words"), _text(w)
        w.key(CTRL_G, "i", delay=0.5)
        _paused_on_a_line_of(w, COMMANDS_LOOP_LINES)
        (tmp_path / "go").write_text("")
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: gate.has_arrived(1), PAUSE_START_S, what="the commands"), _text(w)
        w.key(CTRL_G, "i", delay=0.5)
        w._drain(RUN_TO_THE_WAIT_S)                  # the signal reaches pdb while they run
        gate.open(1)
        _paused_on_a_line_of(w, COMMANDS_LOOP_LINES)
        assert "KeyboardInterrupt" not in _text(w), _text(w)


def _paused_on_a_line_of(w, lines):
    assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() in lines, PAUSE_STOP_S,
                      what="the Pause's stop on a line of his"), _text(w)


# pdb's prompt stands in a thread of the script's when the signal of a Pause comes: Python runs the handler in the main
# thread, which must not get a KeyboardInterrupt.
HELD_AT_ITS_PROMPT = ("real = pdb.Pdb.preloop\n"
                      "def held(self):\n"
                      "    if os.path.exists('armed'):\n"
                      "        %s\n"
                      "    real(self)\n"
                      "pdb.Pdb.preloop = held\n")
PY_STOPS_IN_A_THREAD = ("import threading\n\ndef f():\n    open('armed', 'w').close()\n    breakpoint()\n"
                        "    print('thread ' + 'on')\n\nt = threading.Thread(target=f)\nt.start()\n"
                        "try:\n    while t.is_alive(): t.join(0.05)\n    print('main ' + 'well')\n"
                        "except KeyboardInterrupt:\n    print('main ' + 'hit')\n")
THREAD_STOP_LINES = (5, 6)


# @scenario SC-debug-172
def test_a_pause_at_a_stop_in_a_thread_leaves_the_main_thread_alone(tmp_path):
    require("python3")
    env, gate = _python_held(tmp_path, HELD_AT_ITS_PROMPT)
    with WpeSession(str(tmp_path), PY_STOPS_IN_A_THREAD, filename="p.py", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        _pdb_waits_there(w, gate)
        w.key(CTRL_G, "i", delay=0.5)
        w._drain(RUN_TO_THE_WAIT_S)
        (tmp_path / "armed").unlink()
        gate.open(1)
        assert wait_until(w, lambda: w.mark_line() in THREAD_STOP_LINES, PAUSE_STOP_S,
                          what="the thread's own stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "main well" in _text(w) or "main hit" in _text(w), PAUSE_STOP_S,
                          what="the script's last words"), _text(w)
        assert "main hit" not in _text(w), _text(w)


# A library (below a site-packages folder) that calls his function once and then waits for ever.
SERVES = "def serve(f):\n    f()\n    while True:\n        pass\n\n\ndef spin():\n    while True:\n        pass\n"
CALLS_A_SERVER = ("import sys\nsys.path.insert(0, 'site-packages')\nimport helper\n\n"
                  "def mine():\n    a = 1\n\nhelper.serve(mine)\n")
SERVE_CALL_LINE = 8
HELD_AS_IT_SAYS_WHERE = ("real = pdb.Pdb.do_where\n"
                         "def held(self, arg):\n"
                         "    if os.path.exists('armed'):\n"
                         "        %s\n"
                         "    return real(self, arg)\n"
                         "pdb.Pdb.do_w = pdb.Pdb.do_bt = pdb.Pdb.do_where = held\n")


def _server(tmp_path):
    (tmp_path / "site-packages").mkdir()
    (tmp_path / "site-packages" / "helper.py").write_text(SERVES)


def _paused_on(w, line):
    return wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == line,
                      PAUSE_STOP_S, what="the Pause's stop on line %d" % line)


# F8 or F7 off the end of a function of his that a library's endless loop called: Pause still stops it.
# @scenario SC-debug-172
@pytest.mark.parametrize("step", ["\033[19~", "\033[18~"], ids=["over", "into"])
def test_pause_after_a_step_off_a_callback_of_an_endless_library_loop_marks_his_call(tmp_path, step):
    require("python3")
    _server(tmp_path)
    with WpeSession(str(tmp_path), CALLS_A_SERVER, filename="p.py", wait=2.0) as w:
        _stop_on_line(w, CALLBACK_LINE)
        w.key(step, delay=1.5)
        w.key(step, delay=1.5)
        w.key(CTRL_G, "i", delay=0.5)
        assert _paused_on(w, SERVE_CALL_LINE), _text(w)


# A Pause pressed while pdb is asked how to leave the library is not lost.
# @scenario SC-debug-172
def test_pause_while_pdb_is_asked_the_way_out_of_a_library_is_kept(tmp_path):
    require("python3")
    _server(tmp_path)
    env, gate = _python_held(tmp_path, HELD_AS_IT_SAYS_WHERE)
    with WpeSession(str(tmp_path), CALLS_A_SERVER, filename="p.py", wait=2.0, env_extra=env) as w:
        _stop_on_line(w, CALLBACK_LINE)
        w.key(F8, delay=4.0)                       # the "--Return--" of mine, its own "where" done
        (tmp_path / "armed").write_text("")
        w.key(F8, delay=0.2)
        _pdb_waits_there(w, gate)
        w.key(CTRL_G, "i", delay=0.5)
        gate.open(1)
        assert _paused_on(w, SERVE_CALL_LINE), _text(w)


# Run, Pause, F8, Pause in a library's endless loop: each Pause marks his own call.
# @scenario SC-debug-172
def test_pause_again_after_f8_from_a_pause_in_a_library_loop(tmp_path):
    require("python3")
    _server(tmp_path)
    seed = ("import sys\nsys.path.insert(0, 'site-packages')\nimport helper\n"
            "print('R' + 'DY', flush=True)\nhelper.spin()\n")
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=2.0) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_START_S,
                          what="the script's words before the library's loop"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=0.5)
        assert _paused_on(w, 5), _text(w)
        w.key(F8, delay=1.5)
        w.key(CTRL_G, "i", delay=0.5)
        assert _paused_on(w, 5), _text(w)


# A script of his that lies in a folder named like the interpreter's library (lib/python3) is his: the
# Pause marks its line, as for a script anywhere else.
# @scenario SC-debug-172
def test_pause_in_a_script_below_a_folder_named_lib_python_marks_his_line(tmp_path):
    require("python3")
    (tmp_path / "lib" / "python3").mkdir(parents=True)
    with WpeSession(str(tmp_path), PY_IN_SUBPROCESS, filename="lib/python3/p.py", wait=2.0) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        w._drain(RUN_TO_THE_WAIT_S)                       # the script waits in the library
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 2, PAUSE_STOP_S,
                          what="the mark on the line that calls the library"), _text(w)
        assert "subprocess.py" not in _text(w), _text(w)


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
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), LIBC_CRASH, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter,
                               "XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: " OK " in _text(w), PAUSE_START_S,
                          what="the box of the crash"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, PAUSE_START_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        assert wait_until(w, lambda: STEPPING_KEYS in w.display()[-1], PAUSE_STOP_S,
                          what="the stepping bar of a stopped program"), _text(w)


# Pause while pdb runs a step: nothing may reach the user's program as a KeyboardInterrupt.
F7 = "\033[18~"
F8 = "\033[19~"
STEP_SCRIPT = (
    "import time\n"                                    # 1
    "def note(x):\n"                                   # 2
    "    open('saw', 'a').write(x + '\\n')\n"          # 3
    "def f():\n"                                       # 4
    "    time.sleep(%d)\n"                             # 5 the wait
    "    note('after')\n"                              # 6
    "%s"                                               # call of f, 7..
    "note('end')\n"
)
CALLS = {
    "bare": "f()\n",
    "caught": "try:\n    f()\nexcept KeyboardInterrupt:\n    note('KI')\n",
}
STEP_WAIT_LINE = 5
STEP_COMMANDS = {
    "over": (F8,),
    "into": (F7,),
    "finish": (CTRL_G, "f"),
    "to-cursor": (CTRL_G, "u"),      # after the cursor was put on the last line
}
LAST_LINE = 8


def _walk_to_the_wait(w):
    """Start under pdb and walk, by F8 and F7 into f, to the line of the wait."""
    w.key(F8, delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the first stop")
    for _ in range(12):
        if w.mark_line() == STEP_WAIT_LINE:
            return
        was = w.mark_line()
        w.key(F7, delay=0.3)
        assert wait_until(w, lambda: w.mark_line() != was, PAUSE_STOP_S, what="a step")
    assert w.mark_line() == STEP_WAIT_LINE, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("command", sorted(STEP_COMMANDS))
@pytest.mark.parametrize("call", sorted(CALLS))
def test_pause_while_python_runs_a_step_sends_no_interrupt(tmp_path, call, command):
    """Over, into, Finish or Go to cursor on a wait, then Pause: the script
    lives on and never enters its own KeyboardInterrupt handler."""
    text = STEP_SCRIPT % (_asleep_s(5), CALLS[call])
    with WpeSession(str(tmp_path), text, filename="p.py", wait=1.5) as w:
        _walk_to_the_wait(w)
        if command == "to-cursor":
            w.key("\033s", delay=0.5)           # Search > Go to Line
            w.key("g", delay=0.6)
            w.key(str(LAST_LINE))
            w.key("\r", delay=0.6)
        w.key(*STEP_COMMANDS[command], delay=1.0)
        w.key(CTRL_G, "i", delay=0.8)
        assert wait_until(w, lambda: PYTHON_ASKED in _text(w) or "Paused" in _text(w),
                          PAUSE_STOP_S, what="the words of Pause"), _text(w)
        # A step stops at its next line, as it would have; Go to cursor runs under a
        # continue, which pdb stops for the Pause itself, so it says Paused.
        assert wait_until(w, lambda: (w.mark_line() not in (None, STEP_WAIT_LINE)
                                      or "Paused" in _text(w))
                          and PYTHON_ASKED not in _text(w),
                          PAUSE_STOP_S, what="the stop after the wait"), _text(w)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the row that says his Pause was taken"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: (tmp_path / "saw").exists()
                          and "end" in (tmp_path / "saw").read_text().split(),
                          PAUSE_STOP_S, what="the script's own end"), _text(w)
        saw = (tmp_path / "saw").read_text().split()
        assert "KI" not in saw, saw
        assert "after" in saw or command in ("finish", "to-cursor"), saw


# F7 into a call whose first lines are the library's (a frozen module): the step goes on to the
# script's own next line, with no box about a file the editor cannot open.
PY_INTO_LIBRARY = ("import codecs\nf = codecs.open(__file__, encoding='utf-8')\n"
                   "f.close()\nprint('done')\n")
PY_INTO_IMPORT = "import sys\nimport http.client\nprint(sys.argv)\nprint('done')\n"
CANT_FIND_FILE = "Can't find file"


# @scenario SC-debug-45
@pytest.mark.parametrize("seed,call_line,next_line",
                         [(PY_INTO_LIBRARY, 2, 3), (PY_INTO_IMPORT, 2, 3)],
                         ids=["codecs-open", "import-http"])
def test_f7_into_a_line_that_runs_library_code_ends_on_the_scripts_own_line(
        tmp_path, seed, call_line, next_line):
    """F7 on a call, or on an import, that runs frozen and library code: the
    step goes on to the script's own next line and shows no library file."""
    require("python3")
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == call_line, PAUSE_STOP_S,
                          what="the line that runs library code"), _text(w)
        w.key(F7, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == next_line, PAUSE_STOP_S,
                          what="the script's next line"), _text(w)
        assert CANT_FIND_FILE not in _text(w), _text(w)
        assert "p.py" in _text(w).split("\n")[1], _text(w)


PY_IN_SUBPROCESS = "import subprocess\nsubprocess.run(['sleep', '60'], timeout=90)\nprint('x')\n"
PY_EXIT_WORDS = "Program exited with code %d"
# Each script raises where nothing catches it: in frozen code, in his own code, in a missing
# import, and inside the library's Python (json): (script, his line, the exception's name).
PY_RAISES = {
    "frozen-codec": ("import codecs\nf = codecs.open('/no/such/file', encoding='utf-8')\n"
                     "print('not reached')\n", 2, "FileNotFoundError"),
    "his-own-line": ("x = 1\ny = 1 / 0\nprint('not reached')\n", 2, "ZeroDivisionError"),
    "missing-import": ("import sys\nimport nosuchmodule\nprint('not reached')\n", 2,
                       "ModuleNotFoundError"),
    "json-library": ("import json\njson.loads('{')\nprint('not reached')\n", 2, "JSONDecodeError"),
    # A chain is named by the exception that ended the script, not by its cause.
    "chain-from": ("try:\n    1 / 0\nexcept ZeroDivisionError as e:\n"
                   "    raise ValueError('the second') from e\n", 4, "ValueError"),
    "chain-implicit": ("try:\n    1 / 0\nexcept ZeroDivisionError:\n"
                       "    raise ValueError('the second')\n", 4, "ValueError"),
    "chain-from-none": ("try:\n    1 / 0\nexcept ZeroDivisionError:\n"
                        "    raise ValueError('the second') from None\n", 4, "ValueError"),
    # An exception whose own repr fails still stops on his line and is named by its class.
    "bad-repr": ("class E(Exception):\n    def __repr__(self):\n"
                 "        raise RuntimeError('no repr')\nraise E()\n", 4, "E"),
}
PY_RAISES_CAUGHT = ("import codecs\ntry:\n    codecs.open('/no/such/file', encoding='utf-8')\n"
                    "except OSError:\n    pass\nprint('on')\n")
PY_EXITS = "import sys\nprint('about to exit')\nsys.exit(%d)\n"


def _run_pdb_to_its_end(w):
    """F8 to the first stop, then Ctrl-G R."""
    w.key(F8, delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                      what="the first stop"), _text(w)
    w.key(CTRL_G, "r", delay=1.0)


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(PY_RAISES))
def test_an_uncaught_exception_stops_on_his_line_and_ends_with_code_1(tmp_path, name):
    """The script raises and nothing catches it: the stop is the script's own line (also when the
    exception was raised in frozen or library code), the row and Messages name the exception, and
    Continue ends the session with the code Python gives, never "exited with code 0"."""
    require("python3")
    script, line, exception = PY_RAISES[name]
    with WpeSession(str(tmp_path), script, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S,
                          what="his line"), _text(w)
        assert wait_until(w, lambda: "Uncaught" in _text(w) and exception in _text(w), PAUSE_STOP_S,
                          what="the exception named"), _text(w)
        assert "exited with code 0" not in _text(w), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 1 in _text(w), PAUSE_STOP_S,
                          what="the end with the code of a crash"), _text(w)


# An exception whose text is longer than a pipe or a terminal holds is a stop like any other.
# @scenario SC-debug-45
@pytest.mark.parametrize("size", [20000, 200000])
def test_an_uncaught_exception_with_a_very_long_text_stops_on_his_line(tmp_path, size):
    require("python3")
    script = "def f():\n    raise ValueError('z' * %d)\nf()\n" % size
    with WpeSession(str(tmp_path), script, filename="p.py", wait=1.5) as w:
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 2, PAUSE_START_S,
                          what="his line"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 1 in _text(w), PAUSE_STOP_S,
                          what="the end with the code of a crash"), _text(w)


# @scenario SC-debug-45
def test_an_exception_that_is_caught_is_no_stop(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_RAISES_CAUGHT, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the script"), _text(w)
        assert "Uncaught" not in _text(w), _text(w)


# @scenario SC-debug-45
def test_sys_exit_with_a_text_says_the_text_and_code_1(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), "import sys\nsys.exit('the reason')\n", filename="p.py",
                    wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 1 in _text(w) and "the reason" in _text(w),
                          PAUSE_STOP_S, what="the text and the code"), _text(w)


# @scenario SC-debug-45
@pytest.mark.parametrize("code", [0, 3])
def test_sys_exit_says_its_own_code_under_pdb(tmp_path, code):
    require("python3")
    with WpeSession(str(tmp_path), PY_EXITS % code, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: PY_EXIT_WORDS % code in _text(w), PAUSE_STOP_S,
                          what="the script's own code"), _text(w)


# What the editor says of a script that ends by sys.exit(x) or by an exception nothing caught is
# what plain python3 does with the same script: the status from the process, the text from
# traceback's own format_exception_only.
HIS_NAMES = ("def print(*a, **k):\n    open('his-print-ran', 'w').write('x')\n"
             "repr = str = exceptions = sys = 5\n")
BAD_REPR = ("class E(Exception):\n    def __repr__(self):\n        raise RuntimeError('no repr')\n")
BAD_STR = ("class E(Exception):\n    def __str__(self):\n        raise RuntimeError('no str')\n")
ENDINGS = {
    "exit-bare": "import sys\nsys.exit()\n",
    "exit-none": "import sys\nsys.exit(None)\n",
    "exit-0": "import sys\nsys.exit(0)\n",
    "exit-3": "import sys\nsys.exit(3)\n",
    "exit-text": "import sys\nsys.exit('text')\n",
    "exit-tuple": "import sys\nsys.exit((1, 2))\n",
    "exit-true": "import sys\nsys.exit(True)\n",
    "exit-empty-text": "import sys\nsys.exit('')\n",
    "exit-text-after-a-newline": "import sys\nsys.exit('\\nlead')\n",
    "exit-number-after-a-blank": "import sys\nsys.exit(' 3')\n",
    "exit-number-after-a-tab": "import sys\nsys.exit('\\t3')\n",
    "exit-number-after-a-return": "import sys\nsys.exit('\\r3')\n",
    "raise-text": "raise ValueError('boom')\n",
    "raise-bare": "raise ValueError\n",
    "raise-two-lines": "raise ValueError('first\\nsecond')\n",
    "raise-from": "try:\n    1 / 0\nexcept ZeroDivisionError as e:\n    raise KeyError('k') from e\n",
    "raise-from-none": "try:\n    1 / 0\nexcept ZeroDivisionError:\n    raise KeyError('k') from None\n",
    "raise-group": "raise ExceptionGroup('g', [ValueError('x')])\n",
    "raise-bad-repr": BAD_REPR + "raise E('x')\n",
    "raise-bad-str": BAD_STR + "raise E('x')\n",
    "his-print": HIS_NAMES + "raise ValueError('his names')\n",
    "his-names-exit": HIS_NAMES.replace(" = sys = 5", " = 5") + "import sys\nsys.exit(4)\n",
}
PLAIN_FIRST_LINE = (
    "import runpy, sys, traceback\n"
    "try:\n    runpy.run_path(sys.argv[1], run_name='__main__')\n"
    "except SystemExit:\n    pass\n"
    "except BaseException as e:\n"
    "    print(''.join(traceback.format_exception_only(type(e), e)).splitlines()[0])\n")


# Longer than a line the editor holds, and than pdb's answer; the last one ends in pdb's own words.
LONG_EXIT_TEXTS = {"6000": "'q' * 6000", "20000": "'q' * 20000",
                   "ends_like_pdb": "'q' * 9000 + 'Exit status: 0'"}


# @scenario SC-debug-45
@pytest.mark.parametrize("text", list(LONG_EXIT_TEXTS.values()), ids=list(LONG_EXIT_TEXTS))
def test_sys_exit_with_a_very_long_text_keeps_the_code_and_says_it_is_cut(tmp_path, text):
    """A text too long to show whole still ends the session with code 1: Messages holds its
    start and a line that says it is cut."""
    require("python3")
    seed = "import sys\nsys.exit(%s)\n" % text
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 1 in _text(w), PAUSE_START_S,
                          what="the end of the program with its code"), _text(w)
        assert "qqqqqqqq" in _text(w) and "the line above is cut" in _text(w), _text(w)


# Texts that begin like a status and are none.
TEXTS_LIKE_A_STATUS = ("404 not found", "None of them", "True story", "False alarm")


# @scenario SC-debug-45
@pytest.mark.parametrize("text", TEXTS_LIKE_A_STATUS, ids=["number", "none", "true", "false"])
def test_sys_exit_with_a_text_that_begins_like_a_status_says_the_text(tmp_path, text):
    require("python3")
    first, rest = text.split(" ", 1)
    seed = "import sys\nsys.exit(' '.join(['%s', '%s']))\n" % (first, rest)
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 1 in _text(w), PAUSE_START_S,
                          what="the end of the program with its code"), _text(w)
        assert text in _text(w), _text(w)


# Lines of his that hold the words pdb ends a program with.
PY_SPEAKS_LIKE_PDB = ("rc = 3\nprint('Exit status: ', rc)\n"
                      "print('The program finished')\nprint('on')\n")


# A step onto such a line is a stop like any other.
# @scenario SC-debug-45
def test_a_line_of_his_with_pdbs_end_words_does_not_end_the_session(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_SPEAKS_LIKE_PDB, filename="p.py", wait=2.0) as w:
        w.key("\033[19~", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S,
                          what="the first stop"), _text(w)
        for line in (2, 3, 4):
            w.key("\033[19~", delay=1.0)
            assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S,
                              what="the step to line %d" % line), _text(w)


# A script's exit functions: they run when the script is over, and what they print is above the line
# that says the program ended.
PY_ATEXIT = {
    "one_line": ("import atexit\natexit.register(print, 'AT' + 'EXIT-ONE')\n", ["ATEXIT-ONE"]),
    "many_lines": ("import atexit\ndef out():\n    for i in range(5000):\n        print('AT%04d' % i)\n"
                   "atexit.register(out)\n", ["AT4999"]),
    "raises": ("import atexit\natexit.register(print, 'AT' + 'EXIT-ONE')\n"
               "atexit.register(lambda: 1 / 0)\n", ["ZeroDivisionError", "ATEXIT-ONE"]),
    "after_sys_exit": ("import atexit, sys\natexit.register(print, 'AT' + 'EXIT-ONE')\nsys.exit()\n",
                       ["ATEXIT-ONE"]),
}


def _shown_before_the_end(w, texts):
    screen = _text(w)
    end = screen.find(PY_EXIT_WORDS % 0)
    return end >= 0 and all(0 <= screen.find(text) < end for text in texts)


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(PY_ATEXIT))
def test_what_an_exit_function_prints_is_shown_before_the_end_under_pdb(tmp_path, name):
    require("python3")
    seed, texts = PY_ATEXIT[name]
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: _shown_before_the_end(w, texts), PAUSE_STOP_S,
                          what="the exit function's words, then the end"), _text(w)


PY_HELD_AT_EXIT = ("import atexit, os, threading, time\n"
                   "def last():\n%s\n    print('AT' + 'EXIT-LATE')\n"
                   "atexit.register(last)\n") % program_gate.MARKER
PY_HELD_THREAD = ("import atexit, os, threading, time\n"
                  "def work():\n%s\n    print('THREAD-' + 'LATE')\n"
                  "atexit.register(print, 'AT' + 'EXIT-LATE')\n"
                  "threading.Thread(target=work).start()\n") % program_gate.MARKER


# The end is said only once the script's threads and exit functions are done.
# @scenario SC-debug-45
@pytest.mark.parametrize("program,texts", [(PY_HELD_AT_EXIT, ["ATEXIT-LATE"]),
                                           (PY_HELD_THREAD, ["THREAD-LATE", "ATEXIT-LATE"])],
                         ids=["exit_function", "thread"])
def test_the_end_under_pdb_waits_for_what_runs_after_the_script(tmp_path, program, texts):
    require("python3")
    gate = program_gate.ProgramGate(tmp_path)
    with WpeSession(str(tmp_path), gate.fill(program, "py", fixed_pass=1), filename="p.py",
                    wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: gate.has_arrived(1), PAUSE_STOP_S,
                          what="the script's last work, held"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        assert PY_EXIT_WORDS % 0 not in _text(w), _text(w)
        gate.open(1)
        assert wait_until(w, lambda: _shown_before_the_end(w, texts), PAUSE_STOP_S,
                          what="the last words, then the end"), _text(w)


# An exit function that leaves by os._exit takes pdb with it: the words before are shown and the
# session is over.
# @scenario SC-debug-45
def test_an_exit_function_that_calls_os_exit_ends_the_session(tmp_path):
    require("python3")
    seed = ("import atexit, os\natexit.register(os._exit, 3)\n"
            "atexit.register(print, 'AT' + 'EXIT-ONE')\n")
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: "ATEXIT-ONE" in _text(w) and "ended unexpectedly" in _text(w),
                          PAUSE_STOP_S, what="the words and the end of pdb"), _text(w)


# A watched value may read like pdb's own words.  The source splits them, so that only the value
# can put them on the screen whole.
PY_TALKS_LIKE_PDB = ("import atexit, threading\n"
                     "class Prog:\n"
                     "    def __repr__(self):\n"
                     "        return 'The program ' + 'counter'\n"
                     "x = Prog()\n"
                     "atexit.register(lambda: open('log.txt', 'a').write('ATEXIT RAN'))\n"
                     "%s"
                     "print('on')\n"
                     "print('again')\n")
TALKS_LIKE_PDB_THREADS = {"no-thread": "",
                          "thread": "threading.Thread(target=threading.Event().wait).start()\n"}


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(TALKS_LIKE_PDB_THREADS))
def test_a_watch_that_reads_like_pdbs_own_words_does_not_end_the_script(tmp_path, name):
    require("python3")
    seed = PY_TALKS_LIKE_PDB % TALKS_LIKE_PDB_THREADS[name]
    line = seed.splitlines().index("print('on')") + 1
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        w.key(*[DOWN] * (line - 1), delay=0.3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == line, PAUSE_START_S,
                          what="the stop at the breakpoint"), _text(w)
        w.key(CTRL_G, "w", delay=0.8)
        w.key("x", delay=0.2)
        w.key("\r", delay=0.5)
        assert wait_until(w, lambda: "The program counter" in _text(w), PAUSE_STOP_S,
                          what="the value"), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == line + 1, PAUSE_STOP_S,
                          what="a step behind the watch"), _text(w)
        assert not (tmp_path / "log.txt").exists()


# What python3 does after an exception nothing caught: the script's threads, then its exit
# functions.  Each leaves a line in the file 'cleaned', which tells that it ran, and once.
PY_CLEANS_UP = ("import atexit, os, threading, time\n"
                "def last():\n"
                "    print('AT' + 'EXIT-LATE')\n"
                "    open('cleaned', 'a').write('exit function\\n')\n"
                "def held():\n%s\n    last()\n"
                "atexit.register(%s)\n"
                "%s"
                "1 / 0\n") % (program_gate.MARKER, "%s", "%s")
CLEAN_UPS = {
    "exit-function": ("last", "", None),
    "slow-exit-function": ("held", "", 1),
    "thread": ("last", "threading.Thread(target=held).start()\n", 1),
}


# @scenario SC-debug-45
@pytest.mark.parametrize("key", [(CTRL_G, "r"), (F8,)], ids=["run", "step"])
@pytest.mark.parametrize("name", sorted(CLEAN_UPS))
def test_the_clean_up_after_an_uncaught_exception_is_done_under_pdb(tmp_path, name, key):
    require("python3")
    exit_function, more, held = CLEAN_UPS[name]
    gate = program_gate.ProgramGate(tmp_path)
    seed = gate.fill(PY_CLEANS_UP % (exit_function, more), "py", fixed_pass=1)
    cleaned = tmp_path / "cleaned"
    with WpeSession(str(tmp_path), seed, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: "Uncaught" in _text(w), PAUSE_STOP_S,
                          what="the exception's stop"), _text(w)
        w.key(*key, delay=1.0)
        if held:
            assert wait_until(w, lambda: gate.has_arrived(1), PAUSE_STOP_S,
                              what="the clean up, held"), _text(w)
            w._drain(RUN_TO_THE_WAIT_S)
            assert PY_EXIT_WORDS % 1 not in _text(w), _text(w)
            gate.open(1)
        screen = lambda: _text(w)
        assert wait_until(w, lambda: 0 <= screen().find("ATEXIT-LATE")
                          < screen().find(PY_EXIT_WORDS % 1),
                          PAUSE_STOP_S, what="the last words, then the end"), _text(w)
        assert cleaned.read_text().count("exit function") == (2 if name == "thread" else 1)


# A Pause in an exit function turns pdb's tracing on behind the script's end.  Finish function
# then walked on into the code that says the end, and pdb's quit met it traced: a BdbQuit
# traceback, which the editor read or not, as it happened to be quick.  So the row asks pdb where
# it stopped, which does not depend on that.  The exit function waits for the file 'go', so Pause
# and Finish both find it there.
RECORDS_STOPS = ("import os, pdb\n"
                 "def recording(real):\n"
                 "    def stop(self, frame, *a):\n"
                 "        if os.path.exists('go'):\n"
                 "            open('stops', 'a').write(frame.f_code.co_name + '\\n')\n"
                 "        return real(self, frame, *a)\n"
                 "    return stop\n"
                 "pdb.Pdb.user_line = recording(pdb.Pdb.user_line)\n"
                 "pdb.Pdb.user_return = recording(pdb.Pdb.user_return)\n")
# pdb.py's main and what the editor gave pdb to say the end with.
END_CODE_NAMES = {"main", "say", "crash"}
# A Pause inside a function of a library marks his line that called it, and Finish leaves his function, not
# the library's.
LIBRARY_TURNS = "import os\ndef turns():\n    while not os.access('go', 0):\n        pass\n    return True\n"
PY_CALLS_LIBRARY = "import spinlib\ndef mine():\n    n = 1\n    spinlib.turns()\n    n = 2\n    return n\nx = mine()\ny = 1\n"
LIBRARY_CALL_LINE, HIS_CALLER_LINE = 4, 7


# @scenario SC-debug-45
def test_finish_after_a_pause_in_a_library_function_leaves_his_own_function(tmp_path):
    require("python3")
    library = tmp_path / "lib" / "python3" / "site-packages"
    library.mkdir(parents=True)
    (library / "spinlib.py").write_text(LIBRARY_TURNS)
    with WpeSession(str(tmp_path), PY_CALLS_LIBRARY, filename="p.py", wait=1.5,
                    env_extra={"PYTHONPATH": str(library)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=0.5)
        _paused_on_a_line_of(w, (LIBRARY_CALL_LINE,))
        (tmp_path / "go").write_text("")
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() not in (None, LIBRARY_CALL_LINE), PAUSE_STOP_S,
                          what="the stop after Finish"), _text(w)
        assert w.mark_line() == HIS_CALLER_LINE, _text(w)


PY_PAUSED_AT_EXIT = ("import atexit, os\n"
                     "def last():\n"
                     "    open('arrived', 'w').close()\n"
                     "    while not os.path.exists('go'):\n"
                     "        pass\n"
                     "    print('BY' + 'E')\n"
                     "atexit.register(last)\n"
                     "%s\n")
EXIT_WAIT_LINES = (4, 5)
PAUSED_ENDS = {"normal": ("print('LAST')", 0), "crash": ("1 / 0", 1)}


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(PAUSED_ENDS))
def test_finish_after_a_pause_in_an_exit_function_reaches_the_end(tmp_path, name):
    require("python3")
    last_line, code = PAUSED_ENDS[name]
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(RECORDS_STOPS)
    with WpeSession(str(tmp_path), PY_PAUSED_AT_EXIT % last_line, filename="p.py", wait=1.5,
                    env_extra={"PYTHONPATH": str(tmp_path / "patch")}) as w:
        _run_pdb_to_its_end(w)
        if code:
            assert wait_until(w, lambda: "Uncaught" in _text(w), PAUSE_STOP_S,
                              what="the exception's stop"), _text(w)
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: (tmp_path / "arrived").exists(), PAUSE_STOP_S,
                          what="the exit function, waiting"), _text(w)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1]
                          and w.mark_line() in EXIT_WAIT_LINES,
                          PAUSE_STOP_S, what="the stop in the exit function"), _text(w)
        (tmp_path / "go").write_text("")
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: PY_EXIT_WORDS % code in _text(w), PAUSE_STOP_S,
                          what="the end of the script"), _text(w)
        assert "BdbQuit" not in _text(w), _text(w)
        stops = (tmp_path / "stops").read_text().split()
        assert "last" in stops and not END_CODE_NAMES.intersection(stops), stops


# A pdb.py that names its end otherwise, as another Python's may: the copy of this machine's
# pdb.py with one of its names changed, ahead of the real one.  The session still runs to its end.
CHANGED_PDB_NAMES = {
    "main": ((("def main():", "def _main():"), ("    pdb.main()", "    pdb._main()")),
             "print('on')\n", 0),
    "_user_requested_quit": ((("_user_requested_quit", "_asked_to_quit"),), "1 / 0\n", 1),
}


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(CHANGED_PDB_NAMES))
def test_a_pdb_without_a_name_the_editor_reads_still_ends_the_session(tmp_path, name):
    require("python3")
    changes, script, code = CHANGED_PDB_NAMES[name]
    asked = gui_owner.run_tool(["python3", "-c", "import pdb; print(pdb.__file__)"],
                               PLAIN_PYTHON_S, cwd=str(tmp_path))
    source = pathlib.Path(asked.stdout.decode().strip()).read_text(encoding="utf-8")
    for old, new in changes:
        assert old in source, old
        source = source.replace(old, new)
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "pdb.py").write_text(source, encoding="utf-8")
    with WpeSession(str(tmp_path), script, filename="p.py", wait=1.5,
                    env_extra={"PYTHONPATH": str(tmp_path / "patch")}) as w:
        _run_pdb_to_its_end(w)
        if code:
            assert wait_until(w, lambda: "Uncaught" in _text(w), PAUSE_STOP_S,
                              what="the exception's stop"), _text(w)
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % code in _text(w), PAUSE_STOP_S,
                          what="the end of the script"), _text(w)
        assert "AttributeError" not in _text(w), _text(w)


# A breakpoint in an exit function stops there however the script ends; Finish goes on into the
# exit function that runs next, twice, and the script ends with its own code.  A child the script
# forked runs its copies of them free.
PY_STOPPED_AT_EXIT = ("import atexit, os\n"
                      "def last():\n"
                      "    n = 1\n"
                      "    open('last%%d' %% os.getpid(), 'w').close()\n"
                      "def first():\n"
                      "    n = 2\n"
                      "    open('first%%d' %% os.getpid(), 'w').close()\n"
                      "atexit.register(last)\n"
                      "atexit.register(first)\n"
                      "%s\n")
STOPPED_ENDS = {"normal": ("print('LAST')", 0), "crash": ("1 / 0", 1), "exit": ("raise SystemExit(3)", 3),
                "fork": ("if os.fork(): os.wait()", 0)}


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(STOPPED_ENDS))
def test_a_breakpoint_in_an_exit_function_is_reached_under_pdb(tmp_path, name):
    require("python3")
    last_line, code = STOPPED_ENDS[name]
    with WpeSession(str(tmp_path), PY_STOPPED_AT_EXIT % last_line, filename="p.py", wait=1.5) as w:
        w.key(DOWN, DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(DOWN, DOWN, DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        if name == "crash":
            assert wait_until(w, lambda: "Uncaught" in _text(w), PAUSE_START_S,
                              what="the exception's stop"), _text(w)
            w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_START_S,
                          what="the breakpoint in the exit function that runs first"), _text(w)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 3, PAUSE_STOP_S,
                          what="the breakpoint in the next exit function"), _text(w)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: PY_EXIT_WORDS % code in _text(w), PAUSE_STOP_S,
                          what="the end of the script"), _text(w)
        processes = 2 if name == "fork" else 1
        for done in ("first*", "last*"):
            assert len(list(tmp_path.glob(done))) == processes, _text(w)


# F8 off the end of an exit function goes into the next one, line by line.
# @scenario SC-debug-45
def test_f8_goes_from_one_exit_function_into_the_next_under_pdb(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_STOPPED_AT_EXIT % "print('LAST')", filename="p.py",
                    wait=1.5) as w:
        w.key(DOWN, DOWN, DOWN, DOWN, DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_START_S,
                          what="the breakpoint in the exit function"), _text(w)
        for line in (7, 7, 2, 3, 4):          # 7 twice: its line, then its return
            w.key(F8, delay=1.0)
            assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S,
                              what="line %d" % line), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the script"), _text(w)


# An exit function that never ends does not hold Debug > Quit, and pdb goes.
# @scenario SC-debug-45
def test_quit_ends_an_exit_function_that_never_ends_under_pdb(tmp_path):
    require("python3")
    gate = program_gate.ProgramGate(tmp_path)
    seed = ("import atexit, os, time\ndef last():\n    open('pid', 'w').write(str(os.getpid()))\n"
            "%s\natexit.register(last)\n") % program_gate.MARKER
    with WpeSession(str(tmp_path), gate.fill(seed, "py", fixed_pass=1), filename="p.py",
                    wait=1.5) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: gate.has_arrived(1), PAUSE_STOP_S,
                          what="the exit function, held"), _text(w)
        pid = (tmp_path / "pid").read_text()
        w.key(CTRL_G, "q", delay=1.0)
        assert wait_until(w, lambda: not gui_owner.process_running(int(pid)), PAUSE_STOP_S,
                          what="pdb and its script gone"), _text(w)


def _plain_python_says(tmp_path, script):
    """The status of the script under plain python3, and the first line of the exception it dies
    of ('' when it exits by sys.exit)."""
    path = tmp_path / "plain.py"
    path.write_text(script)
    status = gui_owner.run_tool(["python3", str(path)], PLAIN_PYTHON_S, cwd=str(tmp_path)).returncode
    told = gui_owner.run_tool(["python3", "-c", PLAIN_FIRST_LINE, str(path)], PLAIN_PYTHON_S,
                              cwd=str(tmp_path))
    first = told.stdout.decode("utf-8", "replace").strip()
    (tmp_path / "his-print-ran").unlink(missing_ok=True)
    return status, first


# @scenario SC-debug-45
@pytest.mark.parametrize("name", sorted(ENDINGS))
def test_a_script_that_ends_is_told_as_plain_python_ends_it(tmp_path, name):
    require("python3")
    script = ENDINGS[name]
    status, first = _plain_python_says(tmp_path, script)
    with WpeSession(str(tmp_path), script, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        if first:
            assert wait_until(w, lambda: "Uncaught " + first.split("\n")[0] in _text(w),
                              PAUSE_STOP_S, what="the exception as Python writes it"), \
                "wanted 'Uncaught %s':\n%s" % (first, _text(w))
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % status in _text(w), PAUSE_STOP_S,
                          what="the status plain python3 gives"), \
            "wanted status %d:\n%s" % (status, _text(w))
        assert not (tmp_path / "his-print-ran").exists(), "a function of his was called"


# A python3 whose pdb does what Python's own did up to 3.12: a SyntaxError is printed and pdb itself ends with status 1,
# where a later pdb stops in the post mortem.
PDB_ENDS_ITSELF_SOURCE = r'''#!%s
import os
import sys

if sys.argv[1:3] != ["-m", "pdb"]:
    os.execv(sys.executable, [sys.executable] + sys.argv[1:])
import pdb
import traceback


def run_or_end(self, target, run=pdb.Pdb._run, os=os, sys=sys, traceback=traceback):   # pdb empties __main__
    try:
        run(self, target)
    except SyntaxError:
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)


pdb.Pdb._run = run_or_end
sys.argv = [pdb.__file__] + sys.argv[3:]
pdb.main()
''' % sys.executable


# @scenario SC-debug-45
@pytest.mark.parametrize("pdb", ["this-pdb", "pdb-that-ends-itself"])
def test_a_module_of_his_that_does_not_parse_is_named_by_its_class(tmp_path, pdb):
    """A SyntaxError begins with the file and line rows: the row says the line with the class, also when pdb ended with
    it (Python up to 3.12), and never that pdb ended unexpectedly."""
    require("python3")
    (tmp_path / "hismod.py").write_text("x = =\n")
    env = {}
    if pdb == "pdb-that-ends-itself":
        stand_in = tmp_path / "bin" / "python3"
        stand_in.parent.mkdir()
        stand_in.write_text(PDB_ENDS_ITSELF_SOURCE)
        stand_in.chmod(0o755)
        env["PATH"] = str(stand_in.parent) + ":" + os.environ.get("PATH", "")
    with WpeSession(str(tmp_path), "import hismod\n", filename="p.py", wait=1.5, env_extra=env) as w:
        _run_pdb_to_its_end(w)
        assert wait_until(w, lambda: "Uncaught SyntaxError: invalid syntax (hismod.py, line 1)"
                          in w.display()[-1], PAUSE_STOP_S, what="the class and the place on the row"), \
            _text(w)
        assert "ended unexpectedly" not in _text(w), _text(w)
        # what Python printed stays in Messages: the row of the file, or, one line more below it, the row under that
        ends_itself = pdb == "pdb-that-ends-itself" or sys.version_info < (3, 13)
        shown = "    x = =" if ends_itself else '  File "'
        assert wait_until(w, lambda: shown in _text(w), PAUSE_STOP_S,
                          what="the file and line in Messages"), _text(w)


# @scenario SC-debug-45
def test_pause_where_the_library_waits_marks_his_line_not_the_librarys(tmp_path):
    """The script waits inside subprocess.run: the Pause marks the script's line
    that called it, never a line of subprocess.py."""
    require("python3")
    with WpeSession(str(tmp_path), PY_IN_SUBPROCESS, filename="p.py", wait=1.5) as w:
        _run_pdb_to_its_end(w)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 2, PAUSE_STOP_S,
                          what="the mark on his line"), _text(w)
        assert "subprocess.py" not in _text(w), _text(w)


C_CRASH_IN_LIBC = ('#include <string.h>\n\nint main(void)\n{\n  const char *p = 0;\n'
                   '  return (int)strlen(p);\n}\n')
PROGRAM_ENDED_WORDS = "terminated with signal"


# @scenario SC-debug-45
def test_enter_on_a_library_frame_in_the_stack_window_never_runs_the_program(tmp_path):
    """C under gdb crashes in strlen (libc, no source here).  Enter on that frame in the Stack
    window only selects it and says its source is not here; the crashed program stays."""
    require("gcc", "gdb")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), C_CRASH_IN_LIBC, filename="p.c", wait=2.0,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "SIGSEGV" in _text(w), PAUSE_START_S,
                          what="the box that names the signal"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, PAUSE_START_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        w.key(CTRL_G, "k", delay=1.0)
        assert wait_until(w, lambda: " Stack " in _text(w), PAUSE_STOP_S,
                          what="the Stack window"), _text(w)
        w.key("\r", delay=0.5)
        assert wait_until(w, lambda: "Can't find file" in _text(w) or "no source" in _text(w).lower(),
                          PAUSE_STOP_S, what="the words about the missing source"), _text(w)
        assert PROGRAM_ENDED_WORDS not in _text(w), _text(w)


# Every key of the Stack window, at a stop, leaves the stopped program stopped: looking at a frame
# (a library's included) never runs it.
STACK_KEYS = {
    "enter": "\r", "up": "\033[A", "down": "\033[B", "pgup": "\033[5~", "pgdn": "\033[6~",
    "home": "\033[H", "end": "\033[F", "space": " ", "tab": "\t", "delete": "\033[3~",
}
C_PLAIN = "int f(int x)\n{\n  return x + 1;\n}\n\nint main(void)\n{\n  return f(1);\n}\n"
RUST_PLAIN = "fn f(x: i32) -> i32 {\n    x + 1\n}\n\nfn main() {\n    std::process::exit(f(1));\n}\n"
GO_PLAIN = ("package main\n\nimport \"time\"\n\nfunc f(x int) int {\n\treturn x + 1\n}\n\n"
            "func main() {\n\t_ = f(1)\n\ttime.Sleep(time.Hour)\n}\n")
JAVA_PLAIN = ("public class T {\n  static int f(int x) {\n    return x + 1;\n  }\n\n"
              "  public static void main(String[] a) {\n    int r = f(1);\n"
              "    System.out.println(r);\n  }\n}\n")
PY_PLAIN = "def f(x):\n    return x + 1\n\n\nr = f(1)\nprint(r)\n"
# (id, file, text, start key, tools, env)
STACK_BACKENDS = [
    ("gdb-c", "p.c", C_PLAIN, (CTRL_G, "r"), ("gcc", "gdb"), {}),
    ("lldb-rust", "main.rs", RUST_PLAIN, (CTRL_G, "r"), ("rustc", "lldb-dap"),
     {"XWPE_DAP_ADAPTER": "lldb"}),
    ("dlv-go", "main.go", GO_PLAIN, (CTRL_G, "r"), ("dlv", "go"), {}),
    ("pdb-python", "p.py", PY_PLAIN, (F8,), ("python3",), {}),
    ("jdb-java", "T.java", JAVA_PLAIN, (F8,), ("javac", "jdb"), {}),
]
STACK_ENDED_WORDS = ("Program exited", "terminated with", "End of Debugging")


# @scenario SC-debug-45
@pytest.mark.parametrize("name,filename,text,start,tools,env",
                         [pytest.param(*b[0:], id=b[0]) for b in STACK_BACKENDS])
def test_no_key_of_the_stack_window_runs_a_stopped_program(tmp_path, name, filename, text, start,
                                                           tools, env):
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0, env_extra=env) as w:
        w.key(*start, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        _every_stack_key_keeps_it_stopped(w)


def _every_stack_key_keeps_it_stopped(w):
    """Open the Stack window and press each of its keys: the stopped program stays stopped."""
    w.key(CTRL_G, "k", delay=1.0)
    assert wait_until(w, lambda: " Stack " in _text(w), PAUSE_STOP_S,
                      what="the Stack window"), _text(w)
    for key_name in sorted(STACK_KEYS):
        w.key(STACK_KEYS[key_name], delay=0.6)
        assert not any(words in _text(w) for words in STACK_ENDED_WORDS), \
            "the key %s ended the program:\n%s" % (key_name, _text(w))
        assert "Pause" not in w.display()[-1], \
            "the key %s left the program running (the bar names Pause):\n%s" % (key_name, _text(w))


# The same at a crash, where frame #0 is a library's and has no source here.
CRASH_BACKENDS = [
    ("gdb-c", "p.c", C_CRASH_IN_LIBC, ("gcc", "gdb"), {}),
    ("gdb-rust", "main.rs", LIBC_CRASH, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    ("lldb-rust", "main.rs", LIBC_CRASH, ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
]


# @scenario SC-debug-45
@pytest.mark.parametrize("name,filename,text,tools,env",
                         [pytest.param(*b, id=b[0]) for b in CRASH_BACKENDS])
def test_no_key_of_the_stack_window_runs_a_crashed_program(tmp_path, name, filename, text, tools,
                                                           env):
    require(*tools)
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0,
                    env_extra=dict(env, XWPE_UI_TRACE=str(trace))) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: " OK " in _text(w), PAUSE_START_S,
                          what="the box of the crash"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, PAUSE_START_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        _every_stack_key_keeps_it_stopped(w)


# The main thread has ended (only libc is left of it) and a worker sleeps in libc under his loop:
# Pause marks his line, and F8 from there leaves the library and stops in his code, instead of
# running the program on from a stop inside the library.
RUST_WORKER = (
    'extern "C" {\n'
    '    fn pthread_create(t: *mut u64, a: *const u8, f: extern "C" fn(*mut u8) -> *mut u8,\n'
    '                      d: *mut u8) -> i32;\n'
    '    fn syscall(n: i64, c: i64) -> i64;\n}\n'
    'extern "C" fn worker(_d: *mut u8) -> *mut u8 {\n'
    '    let mut n = 0u64;\n'
    '    loop {\n'
    '        n += 1;\n'
    '        std::thread::sleep(std::time::Duration::from_millis(5));\n'
    '    }\n}\n'
    'fn main() {\n'
    '    let mut t = 0u64;\n'
    '    unsafe { pthread_create(&mut t, std::ptr::null(), worker, std::ptr::null_mut()); }\n'
    '    unsafe { syscall(60, 0); }\n}\n'
)
RUST_WORKER_LINES = (8, 9, 10)


# With the C library's debug symbols (the package gdb recommends) its frames name a file and a line;
# without them they name neither.  F8 leaves the library the same in both.
NO_SYMBOLS_STUB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                   "stubs", "gdb-no-library-symbols")
AS_IT_IS, NO_SYMBOLS = "as-it-is", "no-symbols"
SYMBOLS = (AS_IT_IS, NO_SYMBOLS)


def _under_symbols(symbols, env):
    """@env, with the gdb that finds no symbols of a library in front when @symbols says so."""
    if symbols != NO_SYMBOLS:
        return env
    under = dict(env, PATH=gdb_stub_path(NO_SYMBOLS_STUB_DIR) + ":" + os.environ.get("PATH", ""))
    if "XWPE_DAP_ADAPTER" not in env:
        under["XWPE_STUB_REAL_GDB"] = shutil.which(gdb_program()) or ""
    return under


# @scenario SC-debug-172
@pytest.mark.parametrize("step", [F8, F7], ids=["over", "into"])
@pytest.mark.parametrize("adapter,tool,symbols", [("lldb", "lldb-dap", AS_IT_IS), ("gdb", "gdb", AS_IT_IS),
                                                  ("gdb", "gdb", NO_SYMBOLS)])
def test_a_step_from_a_pause_inside_a_library_stops_in_his_code(tmp_path, adapter, tool, symbols, step):
    require("rustc", tool)
    with WpeSession(str(tmp_path), RUST_WORKER, filename="main.rs", wait=2.0,
                    env_extra=_under_symbols(symbols, {"XWPE_DAP_ADAPTER": adapter})) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() in RUST_WORKER_LINES, PAUSE_STOP_S,
                          what="the mark on the worker's loop"), _text(w)
        w.key(step, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in RUST_WORKER_LINES
                          and "Pause" not in w.display()[-1], PAUSE_STOP_S,
                          what="the step's own stop in the worker's code"), _text(w)


# As RUST_WORKER, with a thread that waits in libc only started before the worker: Pause stops on
# that one, and the editor has to look for the thread that runs his code among those there are now.
RUST_IDLE_AND_WORKER = RUST_WORKER.replace(
    "    fn syscall(", "    fn pause();\n    fn syscall(").replace(
    "    unsafe { pthread_create(&mut t,",
    "    let idle: extern \"C\" fn(*mut u8) -> *mut u8 =\n"
    "        unsafe { std::mem::transmute(pause as *const ()) };\n"
    "    unsafe { pthread_create(&mut t, std::ptr::null(), idle, std::ptr::null_mut()); }\n"
    "    unsafe { pthread_create(&mut t,")
RUST_IDLE_AND_WORKER_LINES = tuple(line + 1 for line in RUST_WORKER_LINES)
STEPS_IN_THE_WORKER = 4
STOP_SHOWN = "stop shown line"                 # the editor's line when a stop has been shown


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter,tool", [("lldb", "lldb-dap"), ("gdb", "gdb")])
def test_steps_in_a_thread_pause_found_mark_each_stop(tmp_path, adapter, tool):
    """Pause stops a thread with no line of his, the editor marks the line of
    the thread that runs his code, and every F8 from there marks where that
    thread stands: not the stopped thread's old signal, and not nothing."""
    require("rustc", tool)
    trace = tmp_path / "ui.trace"
    loop_lines = RUST_IDLE_AND_WORKER_LINES[1:]          # the two statements of the loop
    with WpeSession(str(tmp_path), RUST_IDLE_AND_WORKER, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter,
                               "XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() in RUST_IDLE_AND_WORKER_LINES, PAUSE_STOP_S,
                          what="the mark on the worker's loop"), _text(w)
        marks = []
        for _ in range(STEPS_IN_THE_WORKER):
            shown = trace.read_text().count(STOP_SHOWN)
            w.key(F8, delay=0.5)
            assert wait_trace(w, str(trace), STOP_SHOWN, PAUSE_STOP_S, count=shown + 1), \
                "no stop shown after F8:\n" + _text(w)
            assert wait_until(w, lambda: w.mark_line() in loop_lines, PAUSE_STOP_S,
                              what="the step's own stop in the worker's loop"), _text(w)
            marks.append(w.mark_line())
        assert set(marks) == set(loop_lines), "the steps stood on %s:\n%s" % (marks, _text(w))


# A function of his that computes and never returns: a step out of it is never over.
RUST_SPINS = ("fn spins() {\n    let mut n = 0u64;\n    loop {\n        n += 1;\n        if n > 1000 {\n            n = 0;\n"
              "        }\n    }\n}\n\nfn main() {\n    spins();\n}\n")
RUST_SPINS_LINES = (3, 4, 5, 6, 7, 8)
BETWEEN_LINES_STUB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                      "stubs", "gdb-dap-pause-between-lines")


# @scenario SC-debug-172
@pytest.mark.parametrize("step", [F8, F7], ids=["over", "into"])
def test_a_step_from_a_pause_between_two_lines_of_his_function_stays_in_it(tmp_path, step):
    """The place has no line, but it is in his own function: the step goes to its next line, not out of it."""
    require("rustc", "gdb")
    env = {"XWPE_DAP_ADAPTER": "gdb", "PATH": BETWEEN_LINES_STUB_DIR + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), RUST_SPINS, filename="main.rs", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(1.5)                                # it is in the loop
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the Pause's stop"), _text(w)
        w.key(step, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in RUST_SPINS_LINES, PAUSE_STOP_S,
                          what="the next line of the function"), _text(w)


# Built without debug information, the program has no line anywhere: neither the library it waits in nor his
# own functions below it name one.  With a second thread the C library waits in a function it exports no name of,
# and there gdb refuses a step by lines ("Cannot find bounds of current function").
NO_LINE_OF_HIS = "Paused: no line of your own is on the stack"
RUST_OPTIONS_WITHOUT_LINES = "[Language/Rust]\nCompilerOptions : -C debuginfo=0\n"
RUST_WAITS_ON = ("extern \"C\" {\n    fn pause() -> i32;\n}\n\nfn turns() {\n    loop {\n        unsafe { pause(); }\n    }\n}\n\n"
                 "fn main() {\n    std::thread::spawn(turns);\n    turns();\n}\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("step", [F8, F7], ids=["over", "into"])
def test_a_step_from_a_pause_with_no_line_on_the_whole_stack_leaves_a_run_he_can_pause(tmp_path, step):
    """There is no line of his to stop on, so the program runs on; it does run, and the next Pause stops it."""
    require("rustc", "gdb")
    config = tmp_path / ".xwpe"
    config.mkdir()
    (config / "xwperc").write_text(RUST_OPTIONS_WITHOUT_LINES)
    with WpeSession(str(tmp_path), RUST_WAITS_ON,filename="main.rs", wait=2.0,
                    env_extra=_under_symbols(NO_SYMBOLS, {"XWPE_DAP_ADAPTER": "gdb"})) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "F8 Step" in w.display()[-1], PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        for _ in range(2):                         # the second Pause is the one that hung
            w._drain(RUN_TO_THE_WAIT_S)
            w.key(CTRL_G, "i", delay=1.0)
            assert wait_until(w, lambda: NO_LINE_OF_HIS in w.display()[-1], PAUSE_STOP_S,
                              what="the Pause's stop"), _text(w)
            w.key(step, delay=1.0)
            assert wait_until(w, lambda: "^Brk Pause" in w.display()[-1], PAUSE_STOP_S,
                              what="the program runs on"), _text(w)


# F8 off the end of his comparator, called by the library's sort, leaves the library and stands in
# his code again; it never runs the program on.
SORT_RUST = ("fn main() {\n    let mut v = vec![3, 1, 2];\n    v.sort_by(|a, b| {\n"
             "        a.cmp(b)\n    });\n    println!(\"{:?}\", v);\n}\n")
SORT_GO = ("package main\n\nimport \"sort\"\n\nfunc main() {\n\tv := []int{3, 1, 2}\n"
           "\tsort.Slice(v, func(i, j int) bool {\n\t\treturn v[i] < v[j]\n\t})\n\tprintln(len(v))\n}\n")
SORT_CASES = [
    ("rust-gdb", "main.rs", SORT_RUST, 4, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    ("rust-lldb", "main.rs", SORT_RUST, 4, ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
    ("go-dlv", "main.go", SORT_GO, 8, ("dlv", "go"), {}),
]


def _go_to_line(w, line):
    w.key("\033s", delay=0.5)           # Search > Go to Line
    w.key("g", delay=0.6)
    w.key(str(line))
    w.key("\r", delay=0.6)


# `worker` calls wake() over and over, `other` spins until wake() has counted and then comes to its
# own line.  F8 over wake() ends about when `other` reaches its breakpoint, often at the same stop.
TWO_MEET = """use std::sync::atomic::{AtomicU64, Ordering::SeqCst};
static GO: AtomicU64 = AtomicU64::new(0);
#[inline(never)]
fn wake() {
    GO.fetch_add(1, SeqCst);
}
fn worker() {
    loop {
        wake();
        for _ in 0..3000000 { std::hint::spin_loop(); }
    }
}
fn other() {
    let mut met = 0u64;
    loop {
        while GO.load(SeqCst) == met { std::hint::spin_loop(); }
        met += 1;
        std::hint::black_box(met);
    }
}
fn main() {
    let a = std::thread::spawn(FIRST);
    let b = std::thread::spawn(SECOND);
    a.join().unwrap();
    b.join().unwrap();
}
"""
TWO_MEET_WAKE, TWO_MEET_AFTER, TWO_MEET_MET = 9, 10, 17
TWO_MEET_ROUNDS = 5


# @scenario SC-debug-172
@pytest.mark.parametrize("first,second", [("worker", "other"), ("other", "worker")],
                         ids=["worker-first", "other-first"])
def test_a_breakpoint_another_thread_meets_during_a_step_is_shown(tmp_path, first, second):
    """F8 over a call that lets another thread come to a breakpoint: that hit is
    shown, at the F8 or at the next Run.  lldb tells it once, also when the step
    ends at the same stop, and a hit passed by there is lost."""
    require("rustc", "lldb-dap")
    trace = tmp_path / "ui.trace"
    source = TWO_MEET.replace("FIRST", first).replace("SECOND", second)
    with WpeSession(str(tmp_path), source, filename="main.rs", wait=2.0, rows=50,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb", "XWPE_UI_TRACE": str(trace)}) as w:
        for line in (TWO_MEET_WAKE, TWO_MEET_MET):
            _go_to_line(w, line)
            w.key(CTRL_G, "b", delay=0.5)

        def stop_after(*keys):
            shown = trace.read_text().count(STOP_SHOWN) if trace.exists() else 0
            w.key(*keys, delay=0.3)
            assert wait_trace(w, str(trace), STOP_SHOWN, PAUSE_START_S, count=shown + 1), \
                "no stop shown:\n" + _text(w)
            assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_STOP_S, what="the mark"), _text(w)
            return w.mark_line()

        line = stop_after(CTRL_G, "r")           # `other` waits for wake(): its call comes first
        for _ in range(TWO_MEET_ROUNDS):
            assert line == TWO_MEET_WAKE, "not on the call of wake():\n" + _text(w)
            line = stop_after(F8)
            if line == TWO_MEET_AFTER:          # the step ended first: the hit is still to come
                line = stop_after(CTRL_G, "r")
            assert line == TWO_MEET_MET, "F8 over wake() lost the other thread's breakpoint:\n" + _text(w)
            line = stop_after(F8)               # the thread shown is the one a step goes to
            assert line == TWO_MEET_MET + 1, "F8 did not step the thread shown:\n" + _text(w)
            line = stop_after(CTRL_G, "r")




# Each round the two threads wait for each other and come to the same line together.  `v` tells the
# round and the thread apart: ten times the round, plus who.
BOTH_MEET = """use std::sync::atomic::{AtomicU64, Ordering::SeqCst};
static AT: AtomicU64 = AtomicU64::new(0);
fn run(who: u64) {
    let mut n = 0u64;
    loop {
        AT.fetch_add(1, SeqCst);
        while AT.load(SeqCst) < 2 * (n + 1) { std::hint::spin_loop(); }
        n += 1;
        let v = std::hint::black_box(n * 10 + who);
        std::hint::black_box(v);
    }
}
fn main() {
    let a = std::thread::spawn(|| run(0));
    let b = std::thread::spawn(|| run(1));
    a.join().unwrap();
    b.join().unwrap();
}
"""
BOTH_MEET_LINE = 10
BOTH_MEET_RUNS = 9
WATCHED_V = re.compile(r"^.v: (\d+)\b", re.M)    # a row of the Watches window, behind its frame


# @scenario SC-debug-172
def test_run_shows_the_hit_of_each_of_two_threads_that_meet_a_breakpoint_together(tmp_path):
    """Two threads come to one breakpoint at the same moment: Run shows the stop
    of one and then of the other, so no round of either is passed by."""
    require("rustc", "lldb-dap")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), BOTH_MEET, filename="main.rs", wait=2.0, rows=50,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb", "XWPE_UI_TRACE": str(trace)}) as w:
        _go_to_line(w, BOTH_MEET_LINE)
        w.key(CTRL_G, "b", delay=0.5)

        def stop_after_run():
            shown = trace.read_text().count(STOP_SHOWN) if trace.exists() else 0
            w.key(CTRL_G, "r", delay=0.3)
            assert wait_trace(w, str(trace), STOP_SHOWN, PAUSE_START_S, count=shown + 1), \
                "no stop shown:\n" + _text(w)

        def watched():
            found = WATCHED_V.search(_text(w))
            return int(found.group(1)) if found else None

        stop_after_run()
        w.key(CTRL_G, "w", delay=0.7)
        w.key("v\r", delay=0.8)
        seen = []
        for _ in range(BOTH_MEET_RUNS):
            assert wait_until(w, lambda: watched() is not None and watched() not in seen,
                              PAUSE_STOP_S, what="v of a new stop"), "v after %s:\n%s" % (seen, _text(w))
            seen.append(watched())
            stop_after_run()
        rounds = range(min(seen) // 10 + 1, max(seen) // 10)       # the ends may be half seen
        passed_by = [r * 10 + who for r in rounds for who in (0, 1) if r * 10 + who not in seen]
        assert rounds and not passed_by, "passed by %s, shown %s:\n%s" % (passed_by, seen, _text(w))


# Three threads meet and come to the line in turn(), a function Finish can leave.
THREE_MEET = """use std::sync::atomic::{AtomicU64, Ordering::SeqCst};
static AT: AtomicU64 = AtomicU64::new(0);
#[inline(never)]
fn turn(n: u64, who: u64) -> u64 {
    let v = std::hint::black_box(n * 10 + who);
    std::hint::black_box(v)
}
fn run(who: u64) {
    let mut n = 0u64;
    loop {
        AT.fetch_add(1, SeqCst);
        while AT.load(SeqCst) < 3 * (n + 1) { std::hint::spin_loop(); }
        n += 1;
        let r = turn(n, who);
        std::hint::black_box(r);
    }
}
fn main() {
    let all: Vec<_> = (0..3).map(|who| std::thread::spawn(move || run(who))).collect();
    for one in all { one.join().unwrap(); }
}
"""
THREE_MEET_LINE = 6
THREE_MEET_KEYS = "frfffrfrffrrfrf"      # Finish and Run, in turn and in a row


# @scenario SC-debug-181
def test_finish_shows_the_hit_of_a_thread_that_met_the_breakpoint_together(tmp_path):
    """Three threads come to one breakpoint at the same moment: Finish lets them all run, so it
    shows the stop of the others first and no round of any thread is passed by."""
    require("rustc", "lldb-dap")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), THREE_MEET, filename="main.rs", wait=2.0, rows=50,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb", "XWPE_UI_TRACE": str(trace)}) as w:
        _go_to_line(w, THREE_MEET_LINE)
        w.key(CTRL_G, "b", delay=0.5)

        def stop_after(key):
            shown = trace.read_text().count(STOP_SHOWN) if trace.exists() else 0
            w.key(CTRL_G, key, delay=0.3)
            assert wait_trace(w, str(trace), STOP_SHOWN, PAUSE_START_S, count=shown + 1), \
                "no stop shown:\n" + _text(w)
            assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_STOP_S, what="the mark"), _text(w)

        def watched():
            found = WATCHED_V.search(_text(w))
            return int(found.group(1)) if found else None

        stop_after("r")
        w.key(CTRL_G, "w", delay=0.7)
        w.key("v\r", delay=0.8)
        seen = []
        for key in THREE_MEET_KEYS:
            if w.mark_line() == THREE_MEET_LINE:
                assert wait_until(w, lambda: watched() is not None and watched() not in seen,
                                  PAUSE_STOP_S, what="v of a new stop"), "v after %s:\n%s" % (seen, _text(w))
                seen.append(watched())
            stop_after(key)
        rounds = range(min(seen) // 10 + 1, max(seen) // 10)       # the ends may be half seen
        passed_by = [r * 10 + who for r in rounds for who in (0, 1, 2) if r * 10 + who not in seen]
        assert rounds and not passed_by, "passed by %s, shown %s:\n%s" % (passed_by, seen, _text(w))


HELD_FOR_HIT = "Not gone on yet: another thread is at a breakpoint too"
HELD_TRIES = 9


# @scenario SC-debug-181
@pytest.mark.parametrize("step", [F8, F7], ids=["F8", "F7"])
def test_a_step_shows_the_hit_of_a_thread_that_met_the_breakpoint_together(tmp_path, step):
    """Three threads come to one breakpoint at the same moment: the step key shows the stop of the
    next one, the row says that the program has not gone on, and the key steps once each was shown."""
    require("rustc", "lldb-dap")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), THREE_MEET, filename="main.rs", wait=2.0, rows=50,
                    env_extra={"XWPE_DAP_ADAPTER": "lldb", "XWPE_UI_TRACE": str(trace)}) as w:
        _go_to_line(w, THREE_MEET_LINE)
        w.key(CTRL_G, "b", delay=0.5)

        def stop_after(*keys):
            shown = trace.read_text().count(STOP_SHOWN) if trace.exists() else 0
            w.key(*keys, delay=0.3)
            assert wait_trace(w, str(trace), STOP_SHOWN, PAUSE_START_S, count=shown + 1), \
                "no stop shown:\n" + _text(w)
            assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_STOP_S, what="the mark"), _text(w)

        stop_after(CTRL_G, "r")
        held = 0
        for _ in range(HELD_TRIES):          # until a stop had more than one hit
            stop_after(step)
            while w.mark_line() == THREE_MEET_LINE and HELD_FOR_HIT in _text(w):
                held += 1
                stop_after(step)
            if held:
                break
            stop_after(CTRL_G, "r")
        assert held, "no step showed another thread's hit and said so:\n" + _text(w)
        assert HELD_FOR_HIT not in _text(w), "the row still says so after the step:\n" + _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("name,filename,text,line,tools,env",
                         [pytest.param(*c, id=c[0]) for c in SORT_CASES])
def test_f8_off_the_end_of_his_callback_stands_in_his_code(tmp_path, name, filename, text, line,
                                                         tools, env):
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0, env_extra=env) as w:
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        if w.mark_line() != line:
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == line, PAUSE_START_S,
                          what="the stop in his callback"), _text(w)
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)    # no breakpoint left: only F8 decides where it stops
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() is not None and "Pause" not in w.display()[-1]
                          and PY_EXIT_WORDS % 0 not in _text(w), PAUSE_STOP_S,
                          what="a stop in his code after F8"), _text(w)


# C under gdb: F8 off the end of the comparator that qsort calls leaves the library and stands in
# his code (on the line of the qsort call or the next), and does not run the program to its end.
# The comparator has two returns: clang gives the closing brace a line only where the returns meet there.
C_QSORT = ("#include <stdlib.h>\n\nstatic int cmp(const void *a, const void *b)\n{\n"
           "  if (a == b) return 0; return *(const int *)a - *(const int *)b;\n}\n\nint main(void)\n{\n"
           "  int v[3] = {3, 1, 2};\n  qsort(v, 3, sizeof v[0], cmp);\n  return v[0];\n}\n")
C_QSORT_CMP_LINE = 5


# @scenario SC-debug-172
@pytest.mark.parametrize("symbols", SYMBOLS)
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_f8_off_the_end_of_his_comparator_under_gdb_stands_in_his_code(tmp_path, interface, symbols):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_QSORT, filename="p.c", wait=2.0,
                    env_extra=_under_symbols(symbols, {"XWPE_GDB_INTERFACE": interface})) as w:
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        if w.mark_line() != C_QSORT_CMP_LINE:
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE, PAUSE_START_S,
                          what="the stop in the comparator"), _text(w)
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)             # no breakpoint left
        w.key(F8, delay=1.0)                       # to the closing brace of the comparator
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(F8, delay=1.0)                       # out of it, through the library, to his main
        assert wait_until(w, lambda: w.mark_line() in (11, 12), PAUSE_STOP_S,
                          what="his main after the sort"), _text(w)
        assert "exited" not in _text(w), _text(w)
        seen = [w.mark_line()]
        for _ in range(3):                         # and on: no line of his passes without a stop
            if seen[-1] >= 12:
                break
            was = seen[-1]
            w.key(F8, delay=1.0)
            assert wait_until(w, lambda: w.mark_line() not in (None, was), PAUSE_STOP_S,
                              what="his next line"), _text(w)
            seen.append(w.mark_line())
        assert 12 in seen, "the line after the sort was passed without a stop: %r" % seen


# The list of a stop inside the library, nested deeper than the editor reads: its innermost frame has no line of his.
STACK_TOO_DEEP_IN_THE_LIBRARY = ("#!/bin/sh\n'%s' \"$@\" | sed -u '/stack=.frame={level=\"0\"[^}]*file=\"p[.]c\"/!"
                                 "s/stack=\\[frame=/stack=[" + "[" * 40 + "frame=/'\n")


# @scenario SC-debug-172
def test_a_stack_that_could_not_be_read_is_not_taken_for_one_without_his_code(tmp_path):
    """F8 off the end of his comparator: who called the library is not known, so it is left by a finish."""
    require("gcc", "gdb")
    held = tmp_path / "bin"
    held.mkdir()
    stand_in = held / gdb_program()
    stand_in.write_text(STACK_TOO_DEEP_IN_THE_LIBRARY % shutil.which(gdb_program()))
    stand_in.chmod(0o755)
    with WpeSession(str(tmp_path), C_QSORT, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": "mi", "PATH": "%s:%s" % (held, os.environ["PATH"])}) as w:
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE, PAUSE_START_S,
                          what="the stop in the comparator"), _text(w)
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)             # no breakpoint left
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() in (11, 12), PAUSE_STOP_S,
                          what="his main after the sort"), _text(w)


# A function of his that runs before main asks the library, and a breakpoint of his .gdbinit stops there: the
# session's first stop is in the library, below a line of his, and nothing of his was shown before.
C_BEFORE_MAIN = ("#include <stdlib.h>\n#include <stdio.h>\n\n__attribute__((constructor)) static void early(void)\n{\n"
                 "  volatile int any = rand();\n  (void)any;\n}\n\nint main(void)\n{\n"
                 "  puts(\"in main\");\n  return 0;\n}\n")
# A function no C library calls for itself as it starts: FreeBSD's calls getenv there, with no line of his below it.
STOP_IN_THE_LIBRARY = "set breakpoint pending on\nbreak rand\n"
C_EARLY_CALL_LINE = 6


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_first_stop_in_the_library_marks_the_line_of_his_that_called_it(tmp_path, interface):
    """None of his code was reached yet, so there is nothing to step out to: the stop is shown on his call."""
    require("gcc", "gdb")
    (tmp_path / ".gdbinit").write_text(STOP_IN_THE_LIBRARY)
    with WpeSession(str(tmp_path), C_BEFORE_MAIN, filename="p.c", wait=2.0,
                    env_extra=_under_symbols(NO_SYMBOLS, {"XWPE_GDB_INTERFACE": interface})) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        assert w.mark_line() == C_EARLY_CALL_LINE, _text(w)


C_BEFORE_MAIN_LAST_LINE = 8
C_BEFORE_MAIN_MAIN_LINE = 12
NO_CALLER_OF_HIS = "not meaningful in the outermost frame"


# @scenario SC-debug-172
@pytest.mark.parametrize("key,presses", [pytest.param((CTRL_G, "f"), 1, id="finish"), pytest.param((F8,), 3, id="over")])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_the_way_out_of_a_function_that_runs_before_main_ends_at_main(tmp_path, interface, key, presses):
    """Only the system's own start called it: the program ran to its end, past main.  Where gdb lists that start as a
    library's (OpenBSD), Finish may say instead that no caller is his, and the program stays."""
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_BEFORE_MAIN, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        _go_to_line(w, C_EARLY_CALL_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_EARLY_CALL_LINE, PAUSE_START_S,
                          what="the stop before main"), _text(w)
        for _ in range(presses):                     # a compiler may give the closing brace no line
            was = w.mark_line()
            w.key(*key)
            assert wait_until(w, lambda: w.mark_line() not in (None, was) or NO_CALLER_OF_HIS in _text(w), PAUSE_STOP_S,
                              what="the next stop"), _text(w)
            if w.mark_line() > C_BEFORE_MAIN_LAST_LINE:
                break
        stays = NO_CALLER_OF_HIS in _text(w)
        assert w.mark_line() == (C_EARLY_CALL_LINE if stays else C_BEFORE_MAIN_MAIN_LINE), _text(w)


# Two functions that run before main and two that run after it, the last of which calls main once more.
C_ROUND_MAIN = ("#include <stdio.h>\nstatic volatile int at;\nint main(void);\n"
                "__attribute__((constructor(201))) static void one(void) {\n  at = 1; }\n"
                "__attribute__((constructor(202))) static void two(void) {\n  at = 2; }\n"
                "__attribute__((destructor(202))) static void three(void) {\n  at = 3; }\n"
                "__attribute__((destructor(201))) static void four(void) {\n  at = 4; main(); }\n"
                "int main(void) {\n  return puts(\"in main\") < 0; }\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("first,then", [pytest.param(5, 7, id="before"), pytest.param(9, 11, id="after")])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_way_out_that_met_another_stop_leaves_none_at_main(tmp_path, interface, first, then):
    """The stop at main belongs to the way out: his own breakpoint ended it, and Continue passes main."""
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_ROUND_MAIN, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        for line in (then, first):
            _go_to_line(w, line)
            w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == first, PAUSE_START_S, what="the first stop"), _text(w)
        w.key(F8, delay=0.5)                         # the one line of the function ends it
        assert wait_until(w, lambda: w.mark_line() == then, PAUSE_STOP_S, what="his next breakpoint"), _text(w)
        w.key(CTRL_G, "r", delay=0.5)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the program"), _text(w)


# A library that says its lines, and whose source is on no disk of his: OpenBSD's C library, and any with its debug
# symbols installed.  Its breakpoint is met below a line of his, or with no frame of his at all.
LIBRARY_WITH_LINES = ("static volatile int ran;\nvoid taken(void)\n{\n  ran++;\n}\n\n"
                      "__attribute__((constructor)) static void at_load(void)\n{\n  ran = 1;\n}\n")
C_LOADS_IT_EARLY = ("#include <dlfcn.h>\n#include <stdio.h>\n\n__attribute__((constructor)) static void early(void)\n{\n"
                    "  ((void (*)(void))dlsym(dlopen(LIB, RTLD_NOW), \"taken\"))();\n}\n\nint main(void)\n{\n"
                    "  puts(\"in main\");\n  return 0;\n}\n")
C_MAIN_LINE = 11


def _his_folder_beside_a_library(tmp_path, debug="-g"):
    """His folder, whose gdb stops in the library beside it, which is built with @debug and whose source is gone."""
    away, his = tmp_path / "away", tmp_path / "his"
    away.mkdir()
    his.mkdir()
    (away / "lib.c").write_text(LIBRARY_WITH_LINES)
    gui_owner.run_tool(["gcc", debug, "-shared", "-fPIC", "-o", str(away / "lib.so"), str(away / "lib.c")], PAUSE_START_S)
    (away / "lib.c").unlink()
    (his / ".gdbinit").write_text("set breakpoint pending on\nbreak taken\n")
    return his


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_first_stop_in_a_library_that_says_its_lines_marks_his_call(tmp_path, interface):
    """The line interface went past his breakpoint and on to main."""
    require("gcc", "gdb")
    his = _his_folder_beside_a_library(tmp_path)
    with WpeSession(str(his), C_LOADS_IT_EARLY.replace("LIB", '"../away/lib.so"'), filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        assert w.mark_line() == C_EARLY_CALL_LINE, _text(w)
        w.key(CTRL_G, "r", delay=1.0)                # the program goes on from there
        assert wait_until(w, lambda: w.mark_line() == C_MAIN_LINE or "in main" in _text(w), PAUSE_START_S,
                          what="his program after the library"), _text(w)


# His early call with a local to watch; %s is what the program does before it.
C_EARLY_WITH_A_LOCAL = ("__attribute__((constructor)) static void early(void)\n{\n  int mine = 42; %s\n"
                        "  ((void (*)(void))dlsym(dlopen(\"../away/lib.so\", RTLD_NOW), \"taken\"))();\n  mine++;\n}\n")
C_EARLY_INCLUDES = "#include <dlfcn.h>\n#include <stdio.h>\n#include <unistd.h>\n"
C_THEN_MAIN = "int main(void)\n{\n  puts(\"in main\");\n  return 0;\n}\n"
C_LOCAL_CALL_LINE = 7        # the call, below the three includes
C_MAIN_BELOW_THE_HEADER = 7


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_first_stop_in_a_library_marks_his_call_in_a_window_whose_file_is_gone(tmp_path, interface):
    """His source is still in the window, so the mark has a line to go to."""
    require("gcc", "gdb")
    his = _his_folder_beside_a_library(tmp_path)
    source = C_EARLY_INCLUDES + C_EARLY_WITH_A_LOCAL % "unlink(\"p.c\");" + C_THEN_MAIN
    with WpeSession(str(his), source, filename="p.c", wait=2.0, env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        assert w.mark_line() == C_LOCAL_CALL_LINE, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_first_stop_in_a_library_nothing_of_his_called_goes_on_to_main(tmp_path, interface):
    """The machine interface made a box of it, and the program stood where there is nothing to see."""
    require("gcc", "gdb")
    his = _his_folder_beside_a_library(tmp_path)
    (his / ".gdbinit").write_text("set startup-with-shell off\nset breakpoint pending on\nbreak at_load\n"
                                  "set environment LD_PRELOAD %s\n" % (tmp_path / "away" / "lib.so"))
    with WpeSession(str(his), C_THEN_MAIN.replace("int main", "#include <stdio.h>\nint main"), filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="main"), _text(w)
        assert w.mark_line() == 4, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_first_stop_below_a_source_of_his_that_is_gone_names_it_and_stands(tmp_path, interface):
    """The program ran on to main: his call is in a header that is on the disk no more.  Where the line interface names
    the header without its folder (clang) it could be the library's own, and the program goes on to main."""
    require("gcc", "gdb")
    his = _his_folder_beside_a_library(tmp_path)
    (his / "h.h").write_text(C_EARLY_WITH_A_LOCAL % "unlink(\"h.h\");")
    with WpeSession(str(his), C_EARLY_INCLUDES + "#include \"%s\"\n" % (his / "h.h") + C_THEN_MAIN, filename="p.c",
                    wait=2.0, env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None or "Stopped in h.h:4" in _text(w), PAUSE_START_S,
                          what="the first stop"), _text(w)
        told = gui_owner.run_tool([gdb_program(), "-q", "-batch", "-ex", "info line early", str(his / "p.e")],
                                  PAUSE_STOP_S).stdout
        assert b"h.h\"" in told, told
        if interface == "mi" or b"/h.h\"" in told:
            assert "Stopped in h.h:4" in _text(w), _text(w)
            assert w.mark_line() is None, _text(w)
        else:
            assert w.mark_line() == C_MAIN_BELOW_THE_HEADER, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("debug", ["-g", "-g0"])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_the_watches_read_his_locals_at_a_first_stop_in_a_library(tmp_path, interface, debug):
    """The mark is on his call, so a watch is read there, whether the library says its lines or not."""
    require("gcc", "gdb")
    his = _his_folder_beside_a_library(tmp_path, debug=debug)
    source = C_EARLY_INCLUDES + C_EARLY_WITH_A_LOCAL % "" + C_THEN_MAIN
    with WpeSession(str(his), source, filename="p.c", wait=2.0, env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_LOCAL_CALL_LINE, PAUSE_START_S,
                          what="the first stop on his call"), _text(w)
        w.key(CTRL_G, "w", delay=1.0)
        w.key("mine", delay=0.5)
        w.key("\r", delay=0.5)
        assert wait_until(w, lambda: "mine: " in _text(w), PAUSE_STOP_S, what="the watch"), _text(w)
        assert "mine: 42" in _text(w), _text(w)
        w.key(F8, delay=0.5)                         # out of the library, to his next line
        assert wait_until(w, lambda: w.mark_line() == C_LOCAL_CALL_LINE + 1, PAUSE_STOP_S,
                          what="his next line"), _text(w)


# A sort so long that the leave out of the library reaches its bound under gdb's line interface:
# the row says where he stands and which key goes on (not a dead end), and the key the row names
# starts the run on, whose row names Pause.
C_QSORT_BIG = C_QSORT.replace("int v[3] = {3, 1, 2};", "static int v[1000000];\n  int i;\n"
                              "  for (i = 0; i < 1000000; i++)\n    v[i] = (i * 7919) % 1000003;"
                              ).replace("qsort(v, 3,", "qsort(v, 1000000,")
STILL_OUTSIDE = "Still in code that is not yours: F8 steps on"
AFTER_BIG_SORT = (14, 15)  # the line of the qsort call, or the one after it
BIG_SORT_ROW_S = 120      # the leave out of a sort of a million, in a few presses


# @scenario SC-debug-172
def test_f8_off_a_long_sort_says_where_he_stands_and_goes_on(tmp_path):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_QSORT_BIG, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": "cli"}) as w:
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE, PAUSE_START_S * 2,
                          what="the stop in the comparator"), _text(w)
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)             # no breakpoint left
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: STILL_OUTSIDE in w.display()[-1]
                          or w.mark_line() in AFTER_BIG_SORT, BIG_SORT_ROW_S,
                          what="the row that says where he stands"), _text(w)
        if w.mark_line() in AFTER_BIG_SORT:
            return                                # a fast machine: the sort ended in the bound
        w.key(F8, delay=1.0)                      # the key the row names: the sort runs on
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_STOP_S,
                          what="the row that names Pause while the sort runs"), _text(w)


# The usual size: F8 off the end of the comparator of a sort of a thousand stands on his line in one
# press, under gdb's line interface, without the bound of the finishes ever being reached.
C_QSORT_USUAL = C_QSORT_BIG.replace("1000000", "1000").replace("1000003", "1003")


# @scenario SC-debug-172
def test_f8_off_the_comparator_of_a_usual_sort_stands_in_his_code_in_one_press(tmp_path):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_QSORT_USUAL, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": "cli"}) as w:
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE, PAUSE_START_S,
                          what="the stop in the comparator"), _text(w)
        _go_to_line(w, C_QSORT_CMP_LINE)
        w.key(CTRL_G, "b", delay=0.5)             # no breakpoint left
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(F8, delay=1.0)                      # one press: out of the sort
        assert wait_until(w, lambda: w.mark_line() in AFTER_BIG_SORT
                          or STILL_OUTSIDE in w.display()[-1], PAUSE_STOP_S * 2,
                          what="his line, or the word of the bound"), _text(w)
        assert STILL_OUTSIDE not in w.display()[-1], _text(w)
        assert w.mark_line() in AFTER_BIG_SORT, _text(w)


# One state for his step: it begins at his F8, before the first request is sent, and ends where the
# stop is shown to him.  A Pause pressed inside it while no request runs is kept, says "Pausing" at
# once and the stop is shown as the Pause's; a Pause at the end of it says what a Pause at a stopped
# program says.  The editor holds a stop it has read, before it is judged or shown, until the row
# writes to the fifo (XWPE_UI_HOLD=debug-step-stop-quiet=<fifo>), so no clock decides the moment.
HOLD_STEP = "debug-step-stop"
HOLD_RUN = "debug-run-stop"       # the same for a stop outside F7 and F8: of Run, Continue, Finish
PAUSING = "Pausing"
NOTHING_TO_PAUSE = "Nothing to pause"


class StepHold:
    """The fifo that lets a held stop go, and the trace that says it is held."""

    def __init__(self, tmp_path, what=HOLD_STEP):
        self.what = what
        self.fifo = str(tmp_path.parent / (tmp_path.name + ".step"))
        self.trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
        os.mkfifo(self.fifo)

    def env(self, more=None):
        return dict(more or {}, XWPE_UI_TRACE=self.trace,
                    XWPE_UI_HOLD="%s-quiet=%s" % (self.what, self.fifo))

    def held(self, w, count=1):
        return wait_trace(w, self.trace, "hold debug-step-stop", PAUSE_STOP_S, count=count)

    def release(self):
        fd = os.open(self.fifo, os.O_RDWR)
        try:
            os.write(fd, b"x")
        finally:
            os.close(fd)


HOLDS_MAX = 6                 # the stops of one step the row lets go before it gives up


def wait_trace_count(hold):
    """How many stops the editor has held so far."""
    return gui_owner.trace_text(hold.trace).count("hold " + hold.what)


def _gdb_to_the_comparator(w, text_line=C_QSORT_CMP_LINE):
    """Run to the comparator's first line and leave no breakpoint, so only F8 decides where it stops."""
    _go_to_line(w, text_line)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() == text_line, PAUSE_START_S * 2,
                      what="the stop in the comparator"), _text(w)
    _go_to_line(w, text_line)
    w.key(CTRL_G, "b", delay=0.5)


def _pause_kept_then_shown(w, hold, line_ok):
    """Pause while a stop is held: the row says Pausing, and once the stop goes the Pause's stop
    stands on a line @line_ok accepts, under "Paused"."""
    w.key(CTRL_G, "i")
    assert wait_until(w, lambda: PAUSING in w.display()[-1], PAUSE_STOP_S,
                      what="the row that says Pausing"), _text(w)
    def shown():
        return line_ok(w.mark_line()) and "Paused" in w.display()[-1]

    let_go = [wait_trace_count(hold)]         # the stops let go so far: every one the step holds goes

    def shown_or_let_go():
        if shown():
            return True
        if wait_trace_count(hold) > let_go[0]:
            let_go[0] += 1
            hold.release()
        return False

    hold.release()
    assert wait_until(w, shown_or_let_go, PAUSE_STOP_S * HOLDS_MAX,
                      what="the Pause on his line"), _text(w)


# @scenario SC-debug-172
def test_pause_at_the_stop_of_his_f8_is_kept_under_gdb(tmp_path):
    """The stop of the F8 itself, read and not judged: a Pause there is the stop's."""
    require("gcc", "gdb")
    hold = StepHold(tmp_path)
    with WpeSession(str(tmp_path), C_QSORT, filename="p.c", wait=2.0,
                    env_extra=hold.env({"XWPE_GDB_INTERFACE": "cli"})) as w:
        _gdb_to_the_comparator(w)
        w.key(F8)
        assert hold.held(w), "the stop of F8 was not held"
        _pause_kept_then_shown(w, hold, lambda line: line == C_QSORT_CMP_LINE + 1)


# @scenario SC-debug-172
def test_pause_at_the_stop_of_f8_in_a_library_is_kept_under_gdb(tmp_path):
    """F8 off the comparator ends in the library; the Pause kept there shows his line, not the finish."""
    require("gcc", "gdb")
    hold = StepHold(tmp_path)
    with WpeSession(str(tmp_path), C_QSORT_BIG, filename="p.c", wait=2.0,
                    env_extra=hold.env({"XWPE_GDB_INTERFACE": "cli"})) as w:
        _gdb_to_the_comparator(w)
        w.key(F8)
        assert hold.held(w), "the stop of the first F8 was not held"
        hold.release()
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(F8)
        assert hold.held(w, 2), "the library stop of the second F8 was not held"
        _pause_kept_then_shown(w, hold, lambda line: line in AFTER_BIG_SORT)


# @scenario SC-debug-172
@pytest.mark.parametrize("symbols", SYMBOLS)
def test_pause_between_the_finishes_of_a_way_out_is_kept_under_gdb(tmp_path, symbols):
    """Between two finishes of the way out the stop is judged and not shown: the Pause kept there wins."""
    require("gcc", "gdb", "fact:qsort-nests")
    hold = StepHold(tmp_path)
    with WpeSession(str(tmp_path), C_QSORT_BIG, filename="p.c", wait=2.0,
                    env_extra=hold.env(_under_symbols(symbols, {"XWPE_GDB_INTERFACE": "cli"}))) as w:
        _gdb_to_the_comparator(w)
        w.key(F8)
        assert hold.held(w), "the stop of the first F8 was not held"
        hold.release()
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(F8)
        assert hold.held(w, 2), "the library stop was not held"
        hold.release()
        assert hold.held(w, 3), "the stop between two finishes was not held:\n" + _text(w)
        _pause_kept_then_shown(w, hold, lambda line: line in AFTER_BIG_SORT)


# @scenario SC-debug-172
@pytest.mark.parametrize("name,filename,text,line,tools,env",
                         [pytest.param(*c, id=c[0]) for c in SORT_CASES])
def test_pause_at_the_stop_of_his_f8_is_kept_under_an_adapter(tmp_path, name, filename, text, line,
                                                              tools, env):
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    hold = StepHold(tmp_path)
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0,
                    env_extra=hold.env(env)) as w:
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        if w.mark_line() != line:
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == line, PAUSE_START_S,
                          what="the stop in his callback"), _text(w)
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(F8)
        assert hold.held(w), "the stop of F8 was not held"
        _pause_kept_then_shown(w, hold, lambda mark: mark is not None)


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_pause_after_a_step_ended_says_the_program_is_stopped_under_gdb(tmp_path, interface):
    """The end of the step: a Pause at the stop says what it says at any stopped program, and the
    next F8 is not turned into a Pause nobody asked for."""
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_QSORT, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        _gdb_to_the_comparator(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == C_QSORT_CMP_LINE + 1, PAUSE_STOP_S,
                          what="the end of the comparator"), _text(w)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: NOTHING_TO_PAUSE in w.display()[-1], PAUSE_STOP_S,
                          what="the word of a Pause at a stopped program"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() in (11, 12), PAUSE_STOP_S,
                          what="his line after the sort"), _text(w)
        assert "Paused" not in w.display()[-1], _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("name,filename,text,line,tools,env",
                         [pytest.param(*c, id=c[0]) for c in SORT_CASES])
def test_pause_after_a_step_ended_says_the_program_is_stopped_under_an_adapter(
        tmp_path, name, filename, text, line, tools, env):
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0, env_extra=env) as w:
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        if w.mark_line() != line:
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == line, PAUSE_START_S,
                          what="the stop in his callback"), _text(w)
        _go_to_line(w, line)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None and "Pause" not in w.display()[-1],
                          PAUSE_STOP_S, what="a stop in his code after F8"), _text(w)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: NOTHING_TO_PAUSE in w.display()[-1], PAUSE_STOP_S,
                          what="the word of a Pause at a stopped program"), _text(w)


# A Pause while a request RUNS goes out as an interrupt, whatever the step before it was: the program
# waits for good in a library call (read, sleep), Pause stops it, F8 runs on (a finish that never
# returns), and the second Pause stops it again.  A Pause is kept only when no request runs.
# The programs ask again after an interrupted read: on FreeBSD a call that waits ends with EINTR when gdb stopped the
# program in it and lets it go on; on Linux it goes on waiting.
C_READS = ("#include <errno.h>\n#include <unistd.h>\n#include <stdio.h>\n\nint main(void)\n{\n  char c;\n  long n;\n"
           "  printf(\"R\" \"DY\\n\");\n  fflush(stdout);\n  while ((n = read(0, &c, 1)) < 0 && errno == EINTR) continue;\n"
           "  printf(\"%ld\\n\", n);\n  return 0;\n}\n")
C_READS_LINE = 11
PAUSE_AGAIN_CASES = [
    ("gdb-cli", "p.c", C_READS, {"XWPE_GDB_INTERFACE": "cli"}, ("gcc", "gdb")),
    ("gdb-mi", "p.c", C_READS, {"XWPE_GDB_INTERFACE": "mi"}, ("gcc", "gdb")),
    ("dlv", "main.go", GO_SLEEP, {}, ("dlv", "go")),
]


# @scenario SC-debug-172
@pytest.mark.parametrize("name,filename,text,env,tools",
                         [pytest.param(*c, id=c[0]) for c in PAUSE_AGAIN_CASES])
def test_a_second_pause_stops_the_program_a_step_let_run_on(tmp_path, name, filename, text, env, tools):
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: ("RDY" in _text(w) or filename != "p.c")
                          and "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program waits in its call"), _text(w)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the first Pause's stop"), _text(w)
        w.key(F8)                                     # runs on: the call never returns
        assert wait_until(w, lambda: "Pause" in w.display()[-1] and "Paused" not in w.display()[-1],
                          PAUSE_STOP_S, what="the step runs"), _text(w)
        w.key(CTRL_G, "i")                            # a request runs: the interrupt goes out
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the second Pause's stop"), _text(w)


# FreeBSD's gdb (15.1): a Pause cuts a step short, and the first function of the program called at that stop meets the
# rest of the step, a SIGTRAP inside the function; a Continue ends in that SIGTRAP after one instruction.  This one ends
# at such a call, answers such a Continue as gdb does there, and writes down every other call.
GDB_THAT_TRAPS_A_CALL = r'''#!%(python)s -I
import os, re, select, signal, subprocess, sys
CLI_TRAP = (b"Continuing.\n\nProgram received signal SIGTRAP, Trace/breakpoint trap.\nTrace trap.\n"
            b"waits () at p.c:8\n8\t  read\n(gdb) ")
MI_TRAP = (b'TOKEN^running\n*running,thread-id="all"\n(gdb) \n*stopped,reason="signal-received",signal-name="SIGTRAP",'
           b'signal-meaning="Trace/breakpoint trap",sigcode-meaning="Trace trap",frame={addr="0x1",func="waits",'
           b'args=[],line="8"},thread-id="1",stopped-threads="all"\n(gdb) \n')
STEPS = re.compile(rb"^\d*(-exec-(next|step|finish)|n|s|finish)\b", re.M)
RUNS_ON = re.compile(rb"^\d*(-exec-continue|c)\b", re.M)
read_end, write_end = os.pipe()
signal.signal(signal.SIGINT, lambda *_: os.write(write_end, b"i"))
gdb = subprocess.Popen(["%(gdb)s"] + sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
calls = os.open("%(calls)s", os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)      # one letter a call
in_a_step = cut_short = False
while True:
    ready = select.select([0, gdb.stdout, read_end], [], [])[0]
    if read_end in ready:
        os.read(read_end, 1)
        cut_short = in_a_step
        gdb.send_signal(signal.SIGINT)
    if gdb.stdout in ready:
        said = os.read(gdb.stdout.fileno(), 65536)
        if not said:
            sys.exit(gdb.wait())
        os.write(1, said)
    if 0 in ready:
        command = os.read(0, 65536)
        if not command:
            gdb.stdin.close()
            sys.exit(gdb.wait())
        if b"fflush" in command:
            if cut_short:
                gdb.kill()
                sys.exit(1)
            os.write(calls, b"c")
        if RUNS_ON.search(command) and cut_short:
            cut_short = False
            os.write(calls, b"t")
            token = re.match(rb"\d*", command).group()
            os.write(1, MI_TRAP.replace(b"TOKEN", token) if token else CLI_TRAP)
            continue
        if STEPS.search(command) or RUNS_ON.search(command):
            in_a_step, cut_short = bool(STEPS.search(command)), False
        gdb.stdin.write(command)
'''


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_no_function_of_his_is_called_where_a_pause_cut_a_step_short(tmp_path, interface):
    """F8 on a read that waits, then Pause: he is paused there with the session alive, on FreeBSD too, where a call at
    that stop brought a box about SIGTRAP.  At the stop of a Pause in a Run his program's functions are called again,
    so what it has written without a line end is shown."""
    require("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    calls, bindir, ws = tmp_path / "calls", tmp_path / "bin", tmp_path / "ws"
    bindir.mkdir()
    ws.mkdir()
    stand_in = bindir / gdb_program()
    stand_in.write_text(GDB_THAT_TRAPS_A_CALL % {
        "python": sys.executable, "gdb": shutil.which(gdb_program()), "calls": calls})
    stand_in.chmod(0o755)
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-traps-a-call:1",
           "PATH": "%s:%s" % (bindir, os.environ["PATH"])}

    def paused_on_the_read():
        return w.mark_line() == WAITS_READ_LINE and "Paused" in w.display()[-1]
    with WpeSession(str(ws), C_WAITS_IN_A_FUNCTION, filename="p.c", wait=2.0, env_extra=env) as w:
        _to_the_read_in_his_function(w)
        w.key(F8, delay=1.0)
        w.key(CTRL_G, "i")
        assert wait_until(w, paused_on_the_read, PAUSE_STOP_S, what="Paused in the step"), _text(w)
        w._drain(1.0)
        before = calls.read_text()
        w.key(CTRL_G, "r", delay=1.0)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: paused_on_the_read() and len(calls.read_text()) > len(before) + 1, PAUSE_STOP_S,
                          what="Paused in the run, with his output fetched"), _text(w)
        assert calls.read_text()[len(before):].startswith("t"), "the trap of the cut step never came"


# A function of his whose name holds sigsuspend, where gdb is asked nothing more of the program: what stands behind
# the name on Linux, where a call in the real sigsuspend works.
C_NAMED_SIGSUSPEND = ("#include <stdio.h>\n\nvolatile long n;\n\nvoid my_sigsuspend(void)\n{\n"
                      "  for (;;) {\n    n++;\n    n--;\n  }\n}\n\nint main(void)\n{\n"
                      "  printf(\"HALF\" \"LINE\");\n  my_sigsuspend();\n  return 0;\n}\n")
NAMED_SIGSUSPEND_LINES = (7, 8, 9)


# @scenario SC-debug-172
@pytest.mark.parametrize("sleeps_on", [
    pytest.param(True, id="sleeps-on"),
    pytest.param(False, id="elsewhere", marks=pytest.mark.skipif(
        sys.platform.startswith("freebsd"), reason="a call sleeps on here: the other half is this system's"))])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_no_function_of_his_is_called_where_it_would_go_back_to_sleep(tmp_path, interface, sleeps_on):
    """Pause in a program that waits in pause(): under FreeBSD a function gdb calls there never begins, and the editor
    waited for gdb until he gave up.  None is called there, so what the program wrote without a line end comes later;
    everywhere else it is shown at the Pause."""
    require("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    env = {"XWPE_GDB_INTERFACE": interface}
    if sleeps_on:
        env["XWPE_TEST_FAULT"] = "gdb-call-sleeps-on:1"
    with WpeSession(str(tmp_path), C_NAMED_SIGSUSPEND, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is None, PAUSE_STOP_S, what="the program running"), _text(w)
        w._drain(0.5)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: w.mark_line() in NAMED_SIGSUSPEND_LINES and "Paused" in w.display()[-1],
                          PAUSE_STOP_S, what="the Pause"), _text(w)
        w._drain(1.0)
        assert ("HALFLINE" in _text(w).split("Messages")[-1]) == (not sleeps_on), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in NAMED_SIGSUSPEND_LINES, PAUSE_STOP_S, what="F8 after it"), _text(w)


# The same function two calls deep in a library without line numbers, as in the system's pause(): F8 there chooses the
# outer one in gdb to leave both, and a Pause typed right behind it finds it chosen.
C_SLEEPS_IN_A_LIBRARY = ("volatile long n;\nvoid my_sigsuspend(void)\n{\n  for (;;) {\n    n++;\n    n--;\n  }\n}\n"
                         "void my_pause(void)\n{\n  my_sigsuspend();\n  n++;\n}\n")
C_CALLS_THE_LIBRARY = ("#include <dlfcn.h>\n#include <stdio.h>\n\nint main(void)\n{\n"
                       "  void *l = dlopen(\"%s\", RTLD_NOW);\n"
                       "  void (*nap)(void) = (void (*)(void))dlsym(l, \"my_pause\");\n"
                       "  printf(\"R%%s\\n\", \"DY\");\n  fflush(stdout);\n  nap();\n  return 0;\n}\n")
NAP_LINE = 10
STEP_NOT_APPLIED = "Paused; not applied: Step over"


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_pause_that_cuts_a_step_out_of_the_sleep_calls_nothing_there(tmp_path, interface):
    """Pause in a long sleep, then F8 and Pause typed at once, twice: the program stands in the sleep as before, so no function of it is
    called, whatever frame the F8 had chosen.  Under FreeBSD the editor waited for gdb until he gave up."""
    require("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    calls, bindir, ws, library = tmp_path / "calls", tmp_path / "bin", tmp_path / "ws", tmp_path / "libnap.so"
    bindir.mkdir()
    ws.mkdir()
    (tmp_path / "nap.c").write_text(C_SLEEPS_IN_A_LIBRARY)
    gui_owner.run_tool(["gcc", "-shared", "-fPIC", "-o", str(library), str(tmp_path / "nap.c")], PLAIN_PYTHON_S,
                       check=True)
    stand_in = bindir / gdb_program()
    stand_in.write_text(GDB_THAT_TRAPS_A_CALL % {
        "python": sys.executable, "gdb": shutil.which(gdb_program()), "calls": calls})
    stand_in.chmod(0o755)
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_TEST_FAULT": "gdb-call-sleeps-on:1",
           "PATH": "%s:%s" % (bindir, os.environ["PATH"])}

    def paused_in_the_sleep():
        return w.mark_line() == NAP_LINE and "Paused" in w.display()[-1]
    with WpeSession(str(ws), C_CALLS_THE_LIBRARY % library, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_STOP_S, what="the program's word"), _text(w)
        before = calls.read_text()
        w.key(CTRL_G, "i")
        assert wait_until(w, paused_in_the_sleep, PAUSE_STOP_S, what="the first Pause"), _text(w)
        w._drain(1.0)
        w.key((F8 + CTRL_G + "i") * 2)               # the row names the second F8, so both pairs have been read
        assert wait_until(w, lambda: paused_in_the_sleep() and STEP_NOT_APPLIED in w.display()[-1], PAUSE_STOP_S,
                          what="the Pause of the F8"), _text(w)
        w._drain(1.0)
        assert "c" not in calls.read_text()[len(before):], "a function of his was called in the sleep"


# Two waits on one line: F8 out of the first one goes on with a step of its own, and that step waits in the second.
C_TWO_WAITS = ("#include <unistd.h>\n#include <stdio.h>\n\nint main(void)\n{\n  sleep(%d); sleep(3600);\n"
               "  return 0;\n}\n" % _asleep_s(6))
C_TWO_WAITS = program_gate.sleeping_program(C_TWO_WAITS, "the sleeps are what the two Pauses interrupt")
TWO_WAITS_LINE = 6


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_pause_reaches_the_step_that_follows_the_way_out_of_a_call(tmp_path, interface):
    """Pause, F8, and the rest of his line waits: the next Pause stops the program there too.  On FreeBSD the read of a
    program that asks again after EINTR is such a line, for a Pause ends the call it met."""
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_TWO_WAITS, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface, "XWPE_UI_TRACE": str(tmp_path / "ui")}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == TWO_WAITS_LINE, PAUSE_START_S, what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S, what="Paused in the first"), _text(w)
        w.key(F8)
        w._drain(_asleep_s(8))                         # the first wait is over and the second one has begun
        assert w.mark_line() is None, _text(w)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: "Paused" in w.display()[-1] and w.mark_line() == TWO_WAITS_LINE, PAUSE_STOP_S,
                          what="Paused in the second"), _text(w)


# The first press is enough, whatever gdb does at that moment.  gdb takes an interrupt for itself in two ways, and
# says "Quit" for both: it has not read the command yet (the program is about to run, with no interrupt left), or it
# was reading it (the command is gone and nothing runs).  The stand-in makes each of them happen: it holds one command
# that lets the program go on until the editor's interrupt has reached gdb, then hands it on ("unread") or not ("cut").
# After a cut the editor asks whether anything runs and interrupts once more: gdb answers the question before that
# interrupt reaches it ("question-first"), or takes the interrupt at its prompt and then reads it ("interrupt-first").
# "answered" is the step that was over first: its stop is read with the interrupt out, and gdb takes that at its prompt.
GDB_THAT_QUITS = r'''#!%(python)s -I
import os, re, select, signal, subprocess, sys
sys.path.insert(0, "%(stubs)s")
from stand_in_signals import StandInSignals
RESUMES = re.compile(rb"^\d*(-exec-(next|step|continue)|n|s|c)\b")
came = os.open("%(armed)s.came", os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)      # one letter an interrupt
signals = StandInSignals({signal.SIGINT: None})                      # taken one by one below, at the moment of the row
signal.signal(signal.SIGINT, lambda *_: os.write(came, b"i"))
gdb= subprocess.Popen(["%(gdb)s"] + sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

def answer():
    said = os.read(gdb.stdout.fileno(), 65536)
    if not said:
        sys.exit(gdb.wait())
    os.write(1, said)
    return said

def stands(said):
    if b"*running" in said:                    # the first prompt of MI is the one of the command, not of its stop
        said = said.partition(b"*stopped")[2]
    return b"(gdb)" in said

def interrupt():
    gdb.send_signal(signals.next())

while True:
    # The next interrupt is the armed command's and is read behind it.  A loaded machine shows both at once: taken
    # here, the interrupt was waited for once more and gdb's answer never read.
    armed = os.path.exists("%(armed)s")
    ready = select.select([0, gdb.stdout] + [signals] * (not armed), [], [])[0]
    if signals in ready and os.path.exists("%(armed)s"):
        continue
    if signals in ready:
        interrupt()
    if gdb.stdout in ready:
        answer()
    if 0 not in ready:
        continue
    command = os.read(0, 65536)
    if not command:
        gdb.stdin.close()
        sys.exit(gdb.wait())
    if os.path.exists("%(armed)s") and RESUMES.match(command):
        os.unlink("%(armed)s")
        signals.next()
        if "%(when)s" != "answered":
            gdb.send_signal(signal.SIGINT)
        else:
            gdb.stdin.write(command)
        said = b""
        while not stands(said):
            said += answer()
        if "%(when)s" == "answered":
            gdb.send_signal(signal.SIGINT)
        if "%(when)s" in ("question-first", "interrupt-first"):
            question = os.read(0, 65536)
            signals.next()
            if "%(when)s" == "interrupt-first":
                gdb.send_signal(signal.SIGINT)
            else:
                gdb.stdin.write(question)
            while b"(gdb)" not in answer():
                pass
            if "%(when)s" == "interrupt-first":
                gdb.stdin.write(question)
            else:
                gdb.send_signal(signal.SIGINT)
        if "%(when)s" != "unread":
            continue
    gdb.stdin.write(command)
'''
# c is static: with the address of a local taken, a compiler that guards the stack by default (Ubuntu's) puts its check
# on the "{", and the step into the function ends there.
C_WAITS_IN_A_FUNCTION = ("#include <errno.h>\n#include <unistd.h>\n#include <stdio.h>\n\nlong waits(void)\n{\n"
                         "  static char c; long n;\n while ((n = read(0, &c, 1)) < 0 && errno == EINTR) continue;\n"
                         "  return n;\n}\n\n"
                         "int main(void)\n{\n  long n = waits();\n  printf(\"%ld\\n\", n);\n  return 0;\n}\n")
WAITS_READ_LINE = 8
GO_ON_KEYS = {"F8": F8, "F7": "\033[18~", "Run": CTRL_G + "r"}


def _gdb_that_quits(tmp_path, interface, when):
    """The stand-in in front of gdb: the environment that finds it, and the file that arms it for one command."""
    armed, bindir = tmp_path / "armed", tmp_path / "bin"
    bindir.mkdir()
    stand_in = bindir / gdb_program()
    stand_in.write_text(GDB_THAT_QUITS % {
        "python": sys.executable, "gdb": shutil.which(gdb_program()), "armed": armed, "when": when,
        "stubs": STUBS_DIR})
    stand_in.chmod(0o755)
    return {"XWPE_GDB_INTERFACE": interface, "PATH": "%s:%s" % (bindir, os.environ["PATH"])}, armed


# A signal that comes just before a read that waits: the interpreter has noted it, and the read does not end for it.
# That moment is made to last here: a thread takes the signal, and the main one, which would run a handler, has it
# blocked and waits for input that never comes.  Each interrupt goes out when the one before was passed on; the first
# few may still find a step of the script between them.
STAND_IN_THAT_WAITS = r'''
import os, signal, threading
from stand_in_signals import StandInSignals
passed_on = threading.Semaphore(0)
signals = StandInSignals({signal.SIGINT: passed_on.release})

def interrupts():
    for _ in range(200):
        os.kill(os.getpid(), signal.SIGINT)
        passed_on.acquire()
    os.write(1, b"all passed on")
    os._exit(0)

threading.Thread(target=interrupts, daemon=True).start()
if sys.argv[1] == "serve":
    signals.serve()
signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT})
silent, _ = os.pipe()
if sys.argv[1] == "serve":
    os.read(silent, 1)
else:
    signals.wait([silent])
'''


# @scenario SC-debug-172
@pytest.mark.parametrize("how", ["serve", "wait"])
def test_an_interrupt_reaches_a_stand_in_that_already_waits_for_input(tmp_path, how):
    script = tmp_path / "stand_in.py"
    script.write_text(stand_in_head() + STAND_IN_THAT_WAITS)
    done = gui_owner.run_tool([sys.executable, str(script), how], PAUSE_STOP_S)      # one that is kept never ends
    assert "all passed on" in str(done.stdout), done


C_LINES_THAT_END_IN_QUIT = ("int main(void)\n{\n  int n = 0;\n  n++; // Quit\n  n++; // Quit\n  n++; // Quit\n"
                            "  n++; // Quit\n  return 0;\n}\n")


# gdb shows the line a step ended on: a line of his that ends in gdb's word for a taken interrupt is a stop all the same.
# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_line_of_his_that_ends_in_quit_is_a_stop(tmp_path, interface):
    require("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    env, armed = _gdb_that_quits(tmp_path, interface, "answered")
    with WpeSession(str(tmp_path), C_LINES_THAT_END_IN_QUIT, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 3, PAUSE_START_S, what="the first stop"), _text(w)
        w.key(F8)
        assert wait_until(w, lambda: w.mark_line() == 4, PAUSE_STOP_S, what="the first step"), _text(w)
        armed.write_text("")
        w.key(F8 + CTRL_G + "i")
        assert wait_until(w, lambda: w.mark_line() == 5 and "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="Paused where the step ended"), _text(w)
        for line in (6, 7):                           # each F8 goes on, none is lost to an interrupt left over
            w.key(F8)
            assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S, what="line %d" % line), _text(w)
        # a second one would meet the next F8 now and then, which then does nothing
        came = (tmp_path / "armed.came").read_text()
        assert came == "i", "one press of Pause sent %d interrupts" % len(came)


def _to_the_read_in_his_function(w):
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the first stop"), _text(w)
    w.key(GO_ON_KEYS["F7"])
    assert wait_until(w, lambda: w.mark_line() == WAITS_READ_LINE, PAUSE_STOP_S,
                      what="F7 into his function"), _text(w)


def _bar_after_a_key(w):
    """The bottom row once a key has taken the words of the Pause off it."""
    w.key("\033OA", delay=0.2)
    return w.display()[-1]


def _paused_on_the_read(w):
    return w.mark_line() == WAITS_READ_LINE and "Paused" in w.display()[-1]


# @scenario SC-debug-172
@pytest.mark.parametrize("when", ["unread", "cut", "question-first", "interrupt-first"])
@pytest.mark.parametrize("key", sorted(GO_ON_KEYS))
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_the_first_pause_stops_him_when_gdb_took_the_interrupt_for_itself(tmp_path, interface, key, when):
    require("gcc", "gdb", "fact:gdb-gets-the-interrupt")
    env, armed = _gdb_that_quits(tmp_path, interface, when)
    with WpeSession(str(tmp_path), C_WAITS_IN_A_FUNCTION, filename="p.c", wait=2.0, env_extra=env) as w:
        _to_the_read_in_his_function(w)
        armed.write_text("")
        w.key(GO_ON_KEYS[key] + CTRL_G + "i")         # the key and one Pause behind it, in one write
        assert wait_until(w, lambda: not armed.exists() and _paused_on_the_read(w), PAUSE_STOP_S,
                          what="Paused on his line"), _text(w)
        w.key(CTRL_G, "r")                            # no stop is owed: it runs until the next Pause
        assert wait_until(w, lambda: "^Brk Pause" in w.display()[-1], PAUSE_STOP_S,
                          what="the bar of a program that runs"), _text(w)
        w._drain(1.0)
        assert w.mark_line() is None, _text(w)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: _paused_on_the_read(w), PAUSE_STOP_S, what="the next Pause"), _text(w)


# gdb is asked something before the command goes out (the frames for Finish, the frame to leave for a step from inside
# the library): Pause pressed in that time stops him as well.
# @scenario SC-debug-172
@pytest.mark.parametrize("key,inside", [("Finish", False), ("Finish", True), ("F8", True)],
                         ids=["finish", "finish-in-the-library", "f8-in-the-library"])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_a_pause_before_the_command_went_out_stops_him(tmp_path, interface, key, inside):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_WAITS_IN_A_FUNCTION, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        _to_the_read_in_his_function(w)
        if inside:
            w.key(CTRL_G, "r", delay=1.0)
            w.key(CTRL_G, "i")
            assert wait_until(w, lambda: _paused_on_the_read(w), PAUSE_STOP_S, what="Paused in the read"), _text(w)
            w.key("\033OA", delay=0.3)                # the row's last words go
        assert "Paused" not in w.display()[-1], _text(w)
        w.key((CTRL_G + "f" if key == "Finish" else F8) + CTRL_G + "i")
        assert wait_until(w, lambda: _paused_on_the_read(w), PAUSE_STOP_S, what="Paused on his line"), _text(w)


# Impatient presses: one of them may wait in the program after its stop.  The editor's own call at the stop must not
# meet it, and no stop is owed when he goes on.  Several rounds, for it is a race inside gdb.
# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_four_presses_of_pause_stop_once(tmp_path, interface):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_WAITS_IN_A_FUNCTION, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        _to_the_read_in_his_function(w)
        for turn in range(6):
            w.key(CTRL_G + "r" + (CTRL_G + "i") * 4)
            assert wait_until(w, lambda: w.mark_line() == WAITS_READ_LINE and "F8 Step" in _bar_after_a_key(w),
                              PAUSE_STOP_S, what="the stop of round %d" % turn), _text(w)
            w.key(CTRL_G, "r")
            assert wait_until(w, lambda: "^Brk Pause" in w.display()[-1], PAUSE_STOP_S,
                              what="the bar of a program that runs"), _text(w)
            w._drain(1.0)
            assert w.mark_line() is None, "a stop he did not ask for, round %d:\n%s" % (turn, _text(w))
            w.key(CTRL_G, "i")
            assert wait_until(w, lambda: _paused_on_the_read(w), PAUSE_STOP_S, what="the next Pause"), _text(w)


# The second key waits for gdb's answers to the first; the Pause typed behind it must not go past it.
C_SLEEPS_ON = ("#include <stdio.h>\n#include <unistd.h>\n\nint main(void)\n{\n    int m = 0;\n"
               "    printf(\"R%s\\n\", \"DY\");\n    fflush(stdout);\n    while (1) {\n        m++;\n"
               "        pause();\n        m++;\n    }\n    return 0;\n}\n")
SLEEPS_ON_LINE = 11
# A second Run is refused at once, for the program runs; a step still asks gdb first, and the next one waits.
KEYS_THEN_PAUSE = {"into": ("\033[18~", "Paused; not applied: Trace into"), "over": (F8, "Paused; not applied: Step over"),
                   "run": (CTRL_G + "r", "Paused")}


# @scenario SC-debug-172
@pytest.mark.parametrize("key", list(KEYS_THEN_PAUSE))
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_the_last_pause_of_a_quick_key_pause_key_pause_stands(tmp_path, interface, key):
    """F7 Pause F7 Pause typed at once at a program in a long sleep: it stands
    at the end, his line is marked, and the row names the key not applied."""
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_SLEEPS_ON, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "RDY" in _text(w), PAUSE_STOP_S, what="the program's word"), _text(w)
        w._drain(1.0)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: w.mark_line() == SLEEPS_ON_LINE, PAUSE_STOP_S, what="the first Pause"), _text(w)
        w._drain(1.0)
        keys, words = KEYS_THEN_PAUSE[key]
        w.key((keys + CTRL_G + "i") * 2)
        assert wait_until(w, lambda: w.mark_line() == SLEEPS_ON_LINE and words in w.display()[-1],
                          PAUSE_STOP_S, what="the stop of the last Pause"), _text(w)
        w._drain(1.5)
        assert w.mark_line() == SLEEPS_ON_LINE, "it ran on:\n" + _text(w)
        w.key(CTRL_G, "r")
        assert wait_until(w, lambda: w.mark_line() is None, PAUSE_STOP_S, what="the run"), _text(w)
        w._drain(1.0)
        w.key(CTRL_G, "i")
        assert wait_until(w, lambda: w.mark_line() == SLEEPS_ON_LINE and "Paused" in w.display()[-1],
                          PAUSE_STOP_S, what="the next Pause"), _text(w)


# He presses Pause during a short step and the step's own stop comes first: he is stopped, and the row
# says "Paused" (not that the interrupt missed); no second stop is owed, the next F8 is one line.
C_SHORT_STEPS = ("#include <stdio.h>\n\nint main(void)\n{\n  long n = 0;\n  n++;\n  n++;\n  n++;\n"
                 "  printf(\"%ld\\n\", n);\n  return 0;\n}\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_pause_during_a_short_step_says_paused_and_owes_no_stop(tmp_path, interface):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_SHORT_STEPS, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        first = w.mark_line()
        w.key(F8 + CTRL_G + "i")                      # the step and a Pause behind it, in one write
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the row that says Paused"), _text(w)
        # the step's line, or the one he stood on when the Pause came before the step had gone out
        assert w.mark_line() in (first, first + 1), _text(w)
        assert "did not stop" not in w.display()[-1], _text(w)
        stopped_on = w.mark_line()
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == stopped_on + 1, PAUSE_STOP_S,
                          what="one line more, no stop owed"), _text(w)


# Where his mark stands above frame 0 (Pause in a sleep, a signal in raise()), the next F8 stops on
# the very next line of his: it never passes one without a stop.
C_SLEEPS = ("#include <unistd.h>\n#include <stdio.h>\n\nint main(void)\n{\n  sleep(%d);\n"
            "  printf(\"one\\n\");\n  printf(\"two\\n\");\n  return 0;\n}\n" % _asleep_s(10))
C_RAISES = ("#include <signal.h>\n#include <stdio.h>\n\nstatic void h(int s)\n{\n  (void)s;\n}\n\n"
            "int main(void)\n{\n  signal(SIGUSR1, h);\n  raise(SIGUSR1);\n  printf(\"one\\n\");\n"
            "  printf(\"two\\n\");\n  return 0;\n}\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_f8_after_pause_in_a_sleep_stops_on_the_next_line_of_his(tmp_path, interface):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_SLEEPS, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(1.5)                                # it is in sleep(10)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_STOP_S,
                          what="the mark on the sleep"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 7, PAUSE_START_S,   # the sleep goes on first
                          what="the next line, which is the first printf"), _text(w)


# Two statements on the line he paused on: the finish ends where the second one starts.  gcc 12 (NetBSD 11.1) also
# writes a line twice whose call has its result stored.  The assembler is told of line 6 a second time, so the line has
# two entries whatever the compiler makes of it; is_stmt, for clang's assembler takes over what the entry before said.
SECOND_ENTRY = '__asm__(".loc 1 7 1 is_stmt 1\\n\\t.loc 1 6 60 is_stmt 1");'
C_SLEEP_THEN_MORE = C_SLEEPS.replace(");\n  printf(\"one", "); " + SECOND_ENTRY + " puts(\"zero\");\n  printf(\"one", 1)
C_SLEEP_THEN_A_BLOCK = C_SLEEPS.replace(
    ");\n  printf(\"one", "); " + SECOND_ENTRY + " { volatile int z = 1; z++; puts(\"zero\"); }\n  printf(\"one", 1)


# @scenario SC-debug-172
@pytest.mark.parametrize("gdb", ["this-gdb", "as-netbsds"])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_f8_after_pause_does_not_stop_on_the_line_he_is_on(tmp_path, interface, gdb):
    """One F8 runs the rest of the line he paused on, however many statements it has."""
    require("gcc", "gdb")
    env = _netbsds_gdb(tmp_path, interface) if gdb == "as-netbsds" else {"XWPE_GDB_INTERFACE": interface}
    with WpeSession(str(tmp_path), C_SLEEP_THEN_MORE, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(1.5)                                # it is in sleep
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_STOP_S,
                          what="the mark on the sleep"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 7, PAUSE_START_S,   # the sleep goes on first
                          what="the next line, which is the first printf"), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("interface,threads", [("mi", False), ("cli", False), ("cli", True)],
                         ids=["mi", "cli", "cli-of-threads"])
def test_f8_after_pause_stops_at_his_breakpoint_on_the_same_line(tmp_path, interface, threads):
    """The finish ends where he has just set a breakpoint, on the second statement of the line: that stop is his, and
    the rest of the line waits for his next key.  gdb names the thread first in a program that has more than one."""
    require("gcc", "gdb")
    env = {"XWPE_GDB_INTERFACE": interface}
    if threads:
        stand_in = tmp_path / "bin" / gdb_program()
        stand_in.parent.mkdir()
        stand_in.write_text(_gdb_in_other_words(OF_THREADS, english=()))
        stand_in.chmod(0o755)
        env.update(XWPE_REAL_GDB=shutil.which(gdb_program()), PATH="%s:%s" % (stand_in.parent, os.environ["PATH"]))
    with WpeSession(str(tmp_path), C_SLEEP_THEN_A_BLOCK, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(1.5)                                # it is in sleep
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_STOP_S,
                          what="the mark on the sleep"), _text(w)
        w.key(CTRL_G, "b", delay=1.0)
        w.key(F8, delay=0.2)
        if A_STOPPED_WAIT_GOES_ON:
            assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                              what="the sleep goes on"), _text(w)
        assert wait_until(w, lambda: "F8 Step" in w.display()[-1], PAUSE_START_S, what="the stop"), _text(w)
        assert w.mark_line() == 6, "F8 ran past his breakpoint:\n" + _text(w)
        w.key(F8)                                    # one more leaves the line: the first one did stop there
        assert wait_until(w, lambda: w.mark_line() == 7, PAUSE_STOP_S, what="the next line"), _text(w)


# The call of sleep is not the last of its line: the finish out of it ends in the middle of line 6.
C_SLEEP_MID = ("#include <unistd.h>\n#include <stdio.h>\n\nint main(void)\n{\n"
               "  volatile unsigned left = sleep(%d);\n"
               "  printf(\"one %%u\\n\", left);\n  printf(\"two\\n\");\n  return 0;\n}\n" % _asleep_s(10))
C_SLEEP_MID = program_gate.sleeping_program(C_SLEEP_MID, "the sleep is what the Pause interrupts")

# A stand-in gdb that speaks MI: it runs the real gdb behind pipes and holds back gdb's answer to
# the first "info line" until the row creates the release file, and says it holds it by creating
# a file of its own, so no clock decides the moment.  What the editor asks gdb after a finish that
# ended in the middle of a line, before it sends the step that follows.
HELD_INFO_LINE_SOURCE = r'''#!/usr/bin/env python3
import os
import select
import signal
import subprocess
import sys

REAL = os.environ["XWPE_REAL_GDB"]
HELD = os.environ["XWPE_HOLD_MARK"]
GO = os.environ["XWPE_HOLD_GO"]
POLL_S = 0.05
gdb = subprocess.Popen([REAL] + sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
signal.signal(signal.SIGINT, lambda sig, frame: os.kill(gdb.pid, signal.SIGINT))
holding = False
held = b""
stdin_open = True
out_fd = gdb.stdout.fileno()
while True:
    wanted = [out_fd] + ([0] if stdin_open else [])
    ready = select.select(wanted, [], [], POLL_S)[0]
    if holding and os.path.exists(GO):
        os.write(1, held)
        held = b""
        holding = False
    if 0 in ready:
        data = os.read(0, 65536)
        if not data:
            stdin_open = False
            gdb.stdin.close()
        else:
            if b"info line" in data and not os.path.exists(HELD):
                holding = True
                open(HELD, "w").close()
            os.write(gdb.stdin.fileno(), data)
    if out_fd in ready:
        data = os.read(out_fd, 65536)
        if not data:
            break
        if holding:
            held += data
        else:
            os.write(1, data)
sys.exit(gdb.wait())
'''
HELD_INFO_LINE_SOURCE = program_gate.sleeping_program(
    HELD_INFO_LINE_SOURCE, "the stand-in polls for the row's release file, which is its subject")


# @scenario SC-debug-172
@pytest.mark.parametrize("symbols", SYMBOLS)
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_f8_after_pause_in_a_call_in_the_middle_of_a_line_goes_on_to_the_next(tmp_path, interface, symbols):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_SLEEP_MID, filename="p.c", wait=2.0,
                    env_extra=_under_symbols(symbols, {"XWPE_GDB_INTERFACE": interface})) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(1.5)                                # it is in sleep(10)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_STOP_S,
                          what="the mark on the sleep"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 7, PAUSE_START_S,   # the sleep goes on first
                          what="the line after the sleep, with one F8"), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("symbols", SYMBOLS)
def test_pause_while_the_follow_up_after_a_finish_is_asked_stops_before_the_step(tmp_path, symbols):
    """Pause, then F8: the finish runs out of the library and ends in the middle of his line, and
    the editor asks gdb whether it stands at a line start before the step goes out.  A Pause
    pressed while gdb has not answered is the stop's: it stands on that line under "Paused" and
    the step does not run, so no line he has not seen is run."""
    require("gcc", "gdb")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    stand_in = bindir / gdb_program()
    stand_in.write_text(_run_by_this_python(HELD_INFO_LINE_SOURCE))
    stand_in.chmod(0o755)
    held, go = tmp_path / "held", tmp_path / "go"
    behind = shutil.which(gdb_program(), path=_under_symbols(symbols, os.environ).get("PATH"))
    env = {"XWPE_GDB_INTERFACE": "mi", "XWPE_REAL_GDB": behind,
           "XWPE_STUB_REAL_GDB": shutil.which(gdb_program()),       # the first gdb on PATH is this row's own
           "XWPE_HOLD_MARK": str(held), "XWPE_HOLD_GO": str(go),
           "PATH": str(bindir) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), C_SLEEP_MID, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(1.5)                                # it is in sleep(10)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_STOP_S,
                          what="the mark on the sleep"), _text(w)
        w.key(F8)
        assert wait_until(w, held.exists, PAUSE_START_S,
                          what="gdb asked where the finish ended"), _text(w)
        w.key(CTRL_G, "i")                           # the row says what gdb is asked meanwhile
        assert NOTHING_TO_PAUSE not in w.display()[-1], _text(w)
        go.write_text("go")                          # gdb answers now
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the Pause's stop"), _text(w)
        assert w.mark_line() == 6, "the step ran on to a line he did not see:\n" + _text(w)


# A stand-in gdb that answers in German unless the language of its messages is C: it runs the real gdb
# behind pipes and, when LC_ALL (which wins), else LC_MESSAGES, else LANG names another language,
# says "exited normally" and "exited with code" in other words, as a translated gdb does.
TRANSLATING_GDB_SOURCE = r'''
import os
import signal
import subprocess
import sys

from stand_in_signals import StandInSignals

REAL = os.environ["XWPE_REAL_GDB"]
TABLE = @@TABLE@@
ENGLISH = @@ENGLISH@@


def messages_are_english():
    for name in ("LC_ALL", "LC_MESSAGES", "LANG"):
        value = os.environ.get(name)
        if value:
            return value in ENGLISH
    return True


def translated(data):
    if messages_are_english():
        return data
    for english, other in TABLE:
        data = data.replace(english, other)
    return data


gdb = subprocess.Popen([REAL] + sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
signals = StandInSignals({signal.SIGINT: lambda: gdb.send_signal(signal.SIGINT)})
out_fd = gdb.stdout.fileno()
stdin_open = True
while True:
    ready = signals.wait([out_fd] + ([0] if stdin_open else []))
    if 0 in ready:
        data = os.read(0, 65536)
        if data:
            os.write(gdb.stdin.fileno(), data)
        else:
            stdin_open = False
            gdb.stdin.close()
    if out_fd in ready:
        data = os.read(out_fd, 65536)
        if not data:
            break
        os.write(1, translated(data))
sys.exit(gdb.wait())
'''
GERMAN = ((b"exited normally", b"wurde normal beendet"), (b"exited with code", b"beendet mit Code"))
OF_THREADS = ((b"\nBreakpoint 2", b"\nThread 2 \"p.e\" hit Breakpoint 2"),)


def _gdb_in_other_words(table, english=("C", "POSIX")):
    """The stand-in that says the words of @table in another way, unless the language of its messages is @english."""
    return stand_in_head() + (TRANSLATING_GDB_SOURCE.replace("@@TABLE@@", repr(table))
                              .replace("@@ENGLISH@@", repr(english)))


C_LOCALE_PRINT = ("#include <stdio.h>\n#include <stdlib.h>\n\nstatic const char *v(const char *n)\n{\n"
                  "  const char *s = getenv(n);\n  return s ? s : \"-\";\n}\n\nint main(void)\n{\n"
                  "  printf(\"LC=%s|%s|%s\\n\", v(\"LC_ALL\"), v(\"LC_MESSAGES\"), v(\"LC_CTYPE\"));\n"
                  "  return 0;\n}\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_gdb_speaks_c_and_his_program_keeps_his_language(tmp_path, interface):
    """gdb is started with its messages in C, whatever his locale says, so the editor reads its
    words; the program gdb starts gets his own LC_ALL and LC_MESSAGES back, and none he did not set."""
    require("gcc", "gdb")
    bindir = tmp_path / "bin"
    bindir.mkdir()
    stand_in = bindir / gdb_program()
    stand_in.write_text(_gdb_in_other_words(GERMAN))
    stand_in.chmod(0o755)
    env = {"XWPE_GDB_INTERFACE": interface, "XWPE_REAL_GDB": shutil.which(gdb_program()),
           "LC_ALL": "de_DE.UTF-8", "LC_MESSAGES": "fr_FR.UTF-8", "LC_CTYPE": None,
           "PATH": str(bindir) + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), C_LOCALE_PRINT, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)             # on to the end of the program
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_START_S,
                          what="the end of the program, read in gdb's words"), _text(w)
        assert "LC=de_DE.UTF-8|fr_FR.UTF-8|-" in _text(w), \
            "his program should see his own locale variables:\n" + _text(w)


LOCALE_ROWS = {
    # his own ~/.gdbinit sets LC_ALL: that is his, and his program sees it
    "init": ({}, "set environment LC_ALL C.UTF-8\n", "LC=C.UTF-8|-|-", False),
    # a value with a newline is no command of gdb's: it is not sent, and the program keeps what gdb holds
    "newline": ({"LC_MESSAGES": "de\nshell touch HARM"}, "", "LC=-|C|-", True),
}


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
@pytest.mark.parametrize("name", sorted(LOCALE_ROWS))
def test_gdb_locale_set_up_leaves_his_own_gdbinit_and_sends_no_command_of_his_values(
        tmp_path, interface, name):
    require("gcc", "gdb")
    user, init, wanted, harm_is_watched = LOCALE_ROWS[name]
    home = tmp_path / "home"
    home.mkdir()
    (home / ".gdbinit").write_text(init)
    env = {"XWPE_GDB_INTERFACE": interface, "HOME": str(home),
           "LC_ALL": None, "LC_MESSAGES": None, "LC_CTYPE": None}
    env.update(user)
    with WpeSession(str(tmp_path), C_LOCALE_PRINT, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_START_S,
                          what="the end of the program"), _text(w)
        assert wanted in _text(w), "his program should see %s:\n%s" % (wanted, _text(w))
    assert not (tmp_path / "HARM").exists(), "a value of his ran as a command of gdb's"


# @scenario SC-debug-172
@pytest.mark.parametrize("gdb", ["this-gdb", "as-netbsds"])
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_f8_after_a_signal_in_raise_stops_on_the_next_line_of_his(tmp_path, interface, gdb):
    """As NetBSD's gdb: a function called at the signal's stop would have the signal come once more."""
    require("gcc", "gdb")
    trace = tmp_path / "ui.trace"
    env = _netbsds_gdb(tmp_path, interface) if gdb == "as-netbsds" else {"XWPE_GDB_INTERFACE": interface}
    env["XWPE_UI_TRACE"] = str(trace)
    with WpeSession(str(tmp_path), C_RAISES, filename="p.c", wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "SIGUSR1" in _text(w), PAUSE_START_S,
                          what="the box that names the signal"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, PAUSE_START_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        assert wait_until(w, lambda: w.mark_line() == 12, PAUSE_STOP_S,
                          what="the mark on raise"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 13, PAUSE_STOP_S,
                          what="the next line, which is the first printf"), _text(w)


# F8 from the closing brace of main, under gdb's two interfaces: the program goes on to its end
# with its words, and no box says that a source is missing.
C_HELLO = "#include <stdio.h>\n\nint main(void)\n{\n  printf(\"hi\\n\");\n  return 0;\n}\n"


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_f8_off_the_closing_brace_of_main_under_gdb_goes_on_to_the_exit(tmp_path, interface):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_HELLO, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        for _ in range(6):
            if "Program exited" in _text(w):
                break
            w.key(F8, delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the program"), _text(w)
        assert "No Source-Code" not in _text(w), _text(w)


# F8 after the last line of a script ends the program as Python ends it: a stop in a file of the
# interpreter's library (a weak reference's callback, run as the script's frame is let go) is not
# a line he has, and no line of it is marked in his window.
PY_FOUR_LINES = "a = 1\nb = 2\nc = a + b\nprint(c)\n"
PY_LINES = 4


# @scenario SC-debug-172
def test_f8_after_the_last_line_of_a_script_ends_the_program_under_pdb(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_FOUR_LINES, filename="s.py", wait=2.0) as w:
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 1, PAUSE_START_S,
                          what="the first line"), _text(w)
        seen = [w.mark_line()]
        for _ in range(PY_LINES + 2):
            if PY_EXIT_WORDS % 0 in _text(w):
                break
            w.key(F8, delay=1.0)
            seen.append(w.mark_line())
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the program"), _text(w)
        # one step a line, one onto the end of the script, and the next ends the program
        assert seen == list(range(1, PY_LINES + 1)) + [PY_LINES, None], seen


# A value only a library's weak dictionary still knows goes as his function returns, and the library's
# own code runs then: F8 stays in his script and reaches its end.
PY_LETS_A_WEAK_VALUE_GO = ("import weakref\nclass T: pass\nd = weakref.WeakValueDictionary()\n"
                           "def mine():\n    t = T()\n    d[1] = t\nmine()\nprint('done')\n")
WEAK_LAST_LINE = 8


# @scenario SC-debug-172
def test_f8_past_a_return_that_runs_a_librarys_callback_stays_in_his_script(tmp_path):
    require("python3")
    with WpeSession(str(tmp_path), PY_LETS_A_WEAK_VALUE_GO, filename="s.py", wait=2.0) as w:
        _stop_on_line(w, 6)
        for _ in range(8):
            if PY_EXIT_WORDS % 0 in _text(w):
                break
            w.key(F8, delay=1.5)
            assert "weakref.py" not in _text(w), _text(w)
            assert (w.mark_line() or 0) <= WEAK_LAST_LINE, _text(w)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the program"), _text(w)


# A library of his machine (below a site-packages folder) that calls his function, and a script that
# hands it one twice.
LIBRARY_HELPER = "def run(f):\n    f()\n    x = 1\n    return x\n"
LIBRARY_HELPER_LINES = (1, 2)          # where F7 into run() stands: its "def", or its first line
CALLS_A_LIBRARY = ("import sys\nsys.path.insert(0, 'site-packages')\nimport helper\n\n"
                   "def mine():\n    a = 1\n\nhelper.run(mine)\nhelper.run(mine)\nprint('done')\n")
CALLBACK_LINE = 6                      # "a = 1", in his function
CALL_LINE = 8                          # the first "helper.run(mine)"
STEPS_OUT_OF_THE_CALLBACK = 6


def _library(tmp_path):
    (tmp_path / "site-packages").mkdir()
    (tmp_path / "site-packages" / "helper.py").write_text(LIBRARY_HELPER)


ACTIVE_TITLE = "\u2715"                # the close button: only the active window's title has it


def _active_title(w):
    return "".join(row for row in w.display(drain=0) if ACTIVE_TITLE in row)


def _stop_on_line(w, line):
    """A breakpoint on @line of the script, and the program run to it."""
    w.key(*([DOWN] * (line - 1)), delay=0.3)
    w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() == line, PAUSE_START_S,
                      what="the stop on line %d" % line), _text(w)


# F8 off the end of a function of his that a library called goes through the library to his own
# line: the library's file is not opened in his editor.
# @scenario SC-debug-172
def test_f8_off_his_function_a_library_called_ends_on_his_line_under_pdb(tmp_path):
    require("python3")
    _library(tmp_path)
    with WpeSession(str(tmp_path), CALLS_A_LIBRARY, filename="p.py", wait=2.0) as w:
        _stop_on_line(w, CALLBACK_LINE)
        for _ in range(STEPS_OUT_OF_THE_CALLBACK):
            if w.mark_line() in (CALL_LINE, CALL_LINE + 1):
                break
            w.key(F8, delay=1.5)
            assert "p.py" in _active_title(w), _text(w)   # no window of the library's came up
        assert wait_until(w, lambda: w.mark_line() in (CALL_LINE, CALL_LINE + 1), PAUSE_STOP_S,
                          what="the mark back on his own call"), _text(w)


# A python3 that, asked where its libraries are (it is asked isolated, -I), names one folder of its
# own; everything else is the python3 of the machine.
PYTHON_WITH_ITS_OWN_FOLDERS = ('#!/bin/sh\n[ "$1" = -I ] && { printf \'%%s\\n\' \'%s\'; exit 0; }\n'
                               'exec %s "$@"\n')


# A library is known by the folders the interpreter names, not only by their usual names, wherever
# they lie: an interpreter installed below the folder he works in is one.
# @scenario SC-debug-172
@pytest.mark.parametrize("place", ["interpreter-lib", "work/miniconda3/interpreter-lib"],
                         ids=["outside_his_folder", "below_his_folder"])
def test_f8_goes_through_a_library_the_interpreter_names_under_pdb(tmp_path, place):
    require("python3")
    work, library, tools = tmp_path / "work", tmp_path / place, tmp_path / "tools"
    for folder in (work, library, tools):
        folder.mkdir(parents=True, exist_ok=True)
    (library / "helper.py").write_text(LIBRARY_HELPER)
    (tools / "python3").write_text(PYTHON_WITH_ITS_OWN_FOLDERS % (library, shutil.which("python3")))
    (tools / "python3").chmod(0o755)
    seed = CALLS_A_LIBRARY.replace("'site-packages'", "'%s'" % library)
    with WpeSession(str(work), seed, filename="p.py", wait=2.0,
                    env_extra={"PATH": "%s:%s" % (tools, os.environ["PATH"])}) as w:
        _stop_on_line(w, CALLBACK_LINE)
        for _ in range(STEPS_OUT_OF_THE_CALLBACK):
            if w.mark_line() in (CALL_LINE, CALL_LINE + 1):
                break
            w.key(F8, delay=1.5)
            assert "p.py" in _active_title(w), _text(w)   # no window of the library's came up
        assert wait_until(w, lambda: w.mark_line() in (CALL_LINE, CALL_LINE + 1), PAUSE_STOP_S,
                          what="the mark back on his own call"), _text(w)


ENVIRONMENT_S = 40       # python making an environment without pip is far inside this


# A library folder the interpreter reaches through a link is known by the name it resolves to as well:
# pdb may name the file by either.
# @scenario SC-debug-172
def test_f8_goes_through_a_library_folder_kept_behind_a_link_under_pdb(tmp_path):
    require("python3")
    work, kept, env = tmp_path / "work", tmp_path / "kept", tmp_path / "env"
    work.mkdir()
    gui_owner.run_tool([shutil.which("python3"), "-m", "venv", "--without-pip", str(env)],
                       ENVIRONMENT_S, check=True)
    named = next(env.glob("lib*/python*/site-packages"))
    named.rename(kept)
    named.symlink_to(kept)
    (kept / "helper.py").write_text(LIBRARY_HELPER)
    seed = CALLS_A_LIBRARY.replace("'site-packages'", "'%s'" % kept)
    with WpeSession(str(work), seed, filename="p.py", wait=2.0,
                    env_extra={"PATH": "%s:%s" % (env / "bin", os.environ["PATH"])}) as w:
        _stop_on_line(w, CALLBACK_LINE)
        for _ in range(STEPS_OUT_OF_THE_CALLBACK):
            if w.mark_line() in (CALL_LINE, CALL_LINE + 1):
                break
            w.key(F8, delay=1.5)
            assert "p.py" in _active_title(w), _text(w)   # no window of the library's came up
        assert wait_until(w, lambda: w.mark_line() in (CALL_LINE, CALL_LINE + 1), PAUSE_STOP_S,
                          what="the mark back on his own call"), _text(w)


# The interpreter is asked for its folders outside his project's folder.
PYTHON_THAT_SAYS_WHERE_IT_IS_ASKED = ('#!/bin/sh\n[ "$1" = -I ] && { pwd -P > \'%s\'; exit 0; }\n'
                                      'exec %s "$@"\n')


# @scenario SC-debug-172
def test_the_interpreter_is_asked_for_its_folders_outside_the_project(tmp_path):
    require("python3")
    work, tools, asked = tmp_path / "work", tmp_path / "tools", tmp_path / "asked"
    work.mkdir()
    tools.mkdir()
    (tools / "python3").write_text(PYTHON_THAT_SAYS_WHERE_IT_IS_ASKED % (asked, shutil.which("python3")))
    (tools / "python3").chmod(0o755)
    with WpeSession(str(work), "x = 1\ny = 2\n", filename="p.py", wait=2.0,
                    env_extra={"PATH": "%s:%s" % (tools, os.environ["PATH"])}) as w:
        w.key(DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.5)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: asked.exists() and asked.read_text().strip(), PAUSE_START_S,
                          what="the interpreter asked for its folders"), _text(w)
    assert asked.read_text().strip() == "/"


# A library file he opened himself is stepped through as any file of his, and so is a breakpoint he
# set in it after he closed it again.
# @scenario SC-debug-172
def test_f7_into_a_library_file_he_has_open_shows_it_under_pdb(tmp_path):
    require("python3")
    _library(tmp_path)
    with WpeSession(str(tmp_path), CALLS_A_LIBRARY, filename="p.py", wait=2.0,
                    args=["site-packages/helper.py"]) as w:
        _stop_on_line(w, CALL_LINE)
        w.key(F7, delay=1.5)
        assert wait_until(w, lambda: "helper.py" in _active_title(w)
                          and w.mark_line() in LIBRARY_HELPER_LINES,
                          PAUSE_STOP_S, what="the stop inside the library file"), _text(w)
        w.key(DOWN, DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.5)                     # in the library, below the stop
        w.key(CTRL_W, delay=0.8)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "helper.py" in _active_title(w)
                          and w.mark_line() == 3, PAUSE_STOP_S,
                          what="the stop on his breakpoint in the library"), _text(w)


# Esc while a watch is asked: the wait is given up with a line that names the expression, and the
# session goes on once gdb has answered.
SLOW_WATCH_S = 6.0       # the sleep of slow() in C_SLOW_WATCH
C_SLOW_WATCH = ("#include <unistd.h>\n\nint slow(void)\n{\n  sleep(6);\n  return 1;\n}\n\n"
                "int main(void)\n{\n  int x = 1;\n  x++;\n  return x;\n}\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("interface", ["mi", "cli"])
def test_esc_while_a_watch_is_asked_gives_up_the_wait_and_the_session_goes_on(tmp_path, interface):
    require("gcc", "gdb")
    with WpeSession(str(tmp_path), C_SLOW_WATCH, filename="p.c", wait=2.0,
                    env_extra={"XWPE_GDB_INTERFACE": interface}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        w.key(CTRL_G, "w", delay=1.0)
        w.key("slow()", delay=0.3)
        w.key("\r", delay=0.5)
        assert wait_until(w, lambda: "Esc cancels" in w.display()[-1], PAUSE_STOP_S,
                          what="the wait for gdb's answer"), _text(w)
        w.key("\033", delay=0.5)
        assert wait_until(w, lambda: "slow()" in w.display()[-1] and "Esc cancels" not in
                          w.display()[-1], PAUSE_STOP_S, what="the line that names the watch"), \
            _text(w)
        w._drain(SLOW_WATCH_S + 1.0)                 # gdb still answers what was given up on
        w.key(F8, delay=0.5)                         # asks the watch again: six seconds
        assert wait_until(w, lambda: w.mark_line() == 12 and "Esc cancels" not in w.display()[-1],
                          PAUSE_START_S, what="the step after the wait"), _text(w)


# What a stop after F8 means (see the table in we_debug.c): a panic is shown whatever command ran
# (a), the end of main goes on to the exit (d).
STEP_PANIC_RUST = ("fn boom() {\n    panic!(\"x\");\n}\n\nfn main() {\n    boom();\n"
                   "    println!(\"after\");\n}\n")
END_OF_MAIN = {
    "main.rs": "fn main() {\n    let x = 1 + 1;\n    println!(\"{}\", x);\n}\n",
    "main.go": "package main\n\nfunc main() {\n\tx := 1\n\tprintln(x)\n}\n",
}
STEP_CASES = [("rust-gdb", "main.rs", ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
              ("rust-lldb", "main.rs", ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
              ("go-dlv", "main.go", ("dlv", "go"), {})]


# @scenario SC-debug-172
@pytest.mark.parametrize("name,filename,tools,env", [pytest.param(*c, id=c[0]) for c in STEP_CASES])
def test_f8_off_the_end_of_main_goes_on_to_the_exit(tmp_path, name, filename, tools, env):
    require(*tools)
    if filename == "main.go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), END_OF_MAIN[filename], filename=filename, wait=2.0,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        for _ in range(8):
            if "Program exited" in _text(w):
                break
            w.key(F8, delay=1.2)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w), PAUSE_STOP_S,
                          what="the end of the program"), _text(w)
        assert "Can't find file" not in _text(w), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("name,filename,tools,env", [pytest.param(*c, id=c[0]) for c in STEP_CASES[:2]])
def test_f8_over_a_call_that_panics_stops_at_the_panic(tmp_path, name, filename, tools, env):
    require(*tools)
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), STEP_PANIC_RUST, filename=filename, wait=2.0,
                    env_extra=dict(env, XWPE_UI_TRACE=str(trace))) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: "panicked" in _text(w), PAUSE_START_S,
                          what="the words of the panic"), _text(w)
        assert PY_EXIT_WORDS % 101 not in _text(w), _text(w)


# A file he enters with F7 is his until the session ends, wherever it lies: F8 steps through its
# lines and does not leave it at the next press.
OUTSIDE_RS = ("pub fn work() -> i32 {\n    let a = 1;\n    let b = a + 1;\n    let c = b + 1;\n"
              "    c\n}\n")
OUTSIDE_GO = ("package other\n\nfunc Work() int {\n\ta := 1\n\tb := a + 1\n\tc := b + 1\n"
              "\treturn c\n}\n")
OUTSIDE_PY = "def work():\n    a = 1\n    b = a + 1\n    c = b + 1\n    return c\n"


def _outside_case(tmp_path, lang):
    """Lays the program and a module outside its folder: (file, text, tools, env, module file)."""
    prog = tmp_path / "prog"
    other = tmp_path / "other"
    prog.mkdir()
    other.mkdir()
    if lang == "rust":
        (other / "m.rs").write_text(OUTSIDE_RS)
        # The path stands below the first line: the row reads the module's name from the screen's row 2, where a short
        # path would show it before the module is entered.
        text = ('// the program\n#[path = "%s"]\nmod m;\n\nfn main() {\n    let x = m::work();\n'
                '    std::process::exit(x - 3);\n}\n' % (other / "m.rs"))
        return "prog/main.rs", text, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}, "m.rs"
    if lang == "go":
        (other / "go.mod").write_text("module other\n\ngo 1.21\n")
        (other / "other.go").write_text(OUTSIDE_GO)
        (prog / "go.mod").write_text("module dapdemo\n\ngo 1.21\n\nrequire other v0.0.0\n\n"
                                     "replace other => ../other\n")
        text = ('package main\n\nimport "other"\n\nfunc main() {\n\tx := other.Work()\n'
                '\tprintln(x)\n}\n')
        return "prog/main.go", text, ("dlv", "go"), {}, "other.go"
    (other / "m.py").write_text(OUTSIDE_PY)
    return "prog/p.py", "import m\n\nx = m.work()\nprint(x)\n", ("python3",), \
        {"PYTHONPATH": str(other)}, "m.py"

# @scenario SC-debug-172
@pytest.mark.parametrize("lang", ["rust", "go", "python"])
def test_a_file_entered_with_f7_is_stepped_through_wherever_it_lies(tmp_path, lang):
    filename, text, tools, env, module = _outside_case(tmp_path, lang)
    require(*tools)
    with WpeSession(str(tmp_path), text, filename=filename, wait=2.0, env_extra=env) as w:
        def in_the_module():
            """The window in front is the module's: its title says so.  The first line of main.rs holds the path too."""
            return module in active_window_title(w.display(drain=0)).text

        w.key(F8 if lang == "python" else CTRL_G + "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        for _ in range(4):                          # to the call and into the module
            if in_the_module():
                break
            w.key(F7, delay=1.0)
        assert wait_until(w, in_the_module, PAUSE_STOP_S,
                          what="the module he entered"), _text(w)
        for _ in range(2):
            line = w.mark_line()
            w.key(F8, delay=1.0)
            assert wait_until(w, lambda: w.mark_line() is not None and w.mark_line() != line,
                              PAUSE_STOP_S, what="a step inside the module"), _text(w)
            assert in_the_module(), "F8 left the file he entered:\n%s" % _text(w)


# A stop that a panic made is never taken for entering a file: F7 on a line that panics stays on his
# line, not in the runtime's own source.
GO_PANICS = "package main\n\nfunc main() {\n\tpanic(\"no way\")\n}\n"


# @scenario SC-debug-172
def test_f7_on_a_line_that_panics_in_go_stays_on_his_line(tmp_path):
    require("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), GO_PANICS, filename="main.go", wait=2.0,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        if w.mark_line() != 4:
            w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 4, PAUSE_STOP_S,
                          what="his panic line"), _text(w)
        w.key(F7, delay=1.0)
        assert wait_until(w, lambda: "panic" in _text(w).lower(), PAUSE_STOP_S,
                          what="the words of the panic"), _text(w)
        w._drain(1.5)
        assert w.mark_line() == 4 and "panic.go" not in _text(w), _text(w)


# A function of his called rust_panic is no panic: a breakpoint on the runtime's entry of that name
# must not take his function for it.
HIS_RUST_PANIC = ("fn rust_panic() -> i32 {\n    7\n}\n\nfn main() {\n    let x = rust_panic();\n"
                  "    std::process::exit(x - 7);\n}\n")


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter,tool", [("lldb", "lldb-dap"), ("gdb", "gdb")])
def test_a_function_of_his_called_rust_panic_is_no_panic(tmp_path, adapter, tool):
    require("rustc", tool)
    with WpeSession(str(tmp_path), HIS_RUST_PANIC, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % 0 in _text(w) or "panicked" in _text(w),
                          PAUSE_START_S, what="the end or a panic"), _text(w)
        assert "panicked" not in _text(w), _text(w)


# A Rust panic stops the program on the line that panicked, as a Go panic does, and Run goes on.
RUST_PANICS = ("fn main() {\n    let v: Vec<i32> = Vec::new();\n"
               "    println!(\"{}\", v[3]);\n}\n")
RUST_PANICS_LINE = 3
RUST_CATCHES = ("fn main() {\n    let r = std::panic::catch_unwind(|| {\n"
                "        panic!(\"caught\");\n    });\n    println!(\"{}\", r.is_err());\n}\n")
RUST_CATCHES_LINE = 3
PANIC_CASES = [("uncaught", RUST_PANICS, RUST_PANICS_LINE, 101),
               ("caught", RUST_CATCHES, RUST_CATCHES_LINE, 0)]


# @scenario SC-debug-172
@pytest.mark.parametrize("adapter,tool", [("lldb", "lldb-dap"), ("gdb", "gdb")])
@pytest.mark.parametrize("name,text,line,code", PANIC_CASES, ids=[c[0] for c in PANIC_CASES])
def test_a_rust_panic_stops_on_the_line_that_panicked(tmp_path, adapter, tool, name, text, line,
                                                      code):
    require("rustc", tool)
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), text, filename="main.rs", wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": adapter, "XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "panicked" in _text(w), PAUSE_START_S,
                          what="the words of the panic"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, PAUSE_START_S), "the box's second never ended"
        w.key("\r", delay=0.6)
        # lldb-dap gives a closure's frame no source line: the call into it is then his deepest line.
        lines = (line - 1, line) if (adapter == "lldb" and name == "caught") else (line,)
        assert wait_until(w, lambda: w.mark_line() in lines, PAUSE_STOP_S,
                          what="the mark on the line that panicked"), _text(w)
        assert PY_EXIT_WORDS % code not in _text(w), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: PY_EXIT_WORDS % code in _text(w), PAUSE_STOP_S,
                          what="the end after the panic"), _text(w)


# After a session through an adapter, Run starts the file on top, not the earlier Rust or Go one.
OTHER_FIRST = {
    "rust-gdb": ("main.rs", RUST_SLEEP, ("rustc", "gdb"), {"XWPE_DAP_ADAPTER": "gdb"}),
    "go": ("main.go", GO_SLEEP, ("dlv", "go"), {}),
}
RAN_RS = ('fn main() {\n    std::fs::write("ran", "rust").unwrap();\n'
          '    std::thread::sleep(std::time::Duration::from_secs(30));\n}\n')
RAN_GO = ('package main\n\nimport (\n\t"os"\n\t"time"\n)\n\nfunc main() {\n'
          '\tos.WriteFile("ran", []byte("go"), 0644)\n\ttime.Sleep(30 * time.Second)\n}\n')
RAN_PY = "import time\nopen('ran', 'w').write('python')\ntime.sleep(30)\n"
RAN_C = ('#include <stdio.h>\n#include <unistd.h>\nint main(void)\n{\n'
         '  FILE *f = fopen("ran", "w");\n  fputs("c", f);\n  fclose(f);\n  sleep(30);\n  return 0;\n}\n')
_RAN_WHY = "the program stays alive after it wrote its mark: the row proves which file Run started"
RAN_RS = program_gate.sleeping_program(RAN_RS, _RAN_WHY)
RAN_GO = program_gate.sleeping_program(RAN_GO, _RAN_WHY)
RAN_PY = program_gate.sleeping_program(RAN_PY, _RAN_WHY)
RAN_C = program_gate.sleeping_program(RAN_C, _RAN_WHY)
# (id, the first file, the files opened over it in order, the one that must run, tools, env)
# The fifth is the debugger's own program that must be running: the adapter of the
# language's session, or none for Python (pdb under the editor's own python).
NOT_SOURCES = [
    ("cargo-toml-over-rust", ("main.rs", RAN_RS), [("Cargo.toml", "[package]\n")], "rust",
     "lldb-dap", ("rustc", "lldb-dap"), {"XWPE_DAP_ADAPTER": "lldb"}),
    ("readme-over-go", ("main.go", RAN_GO), [("go.mod", "module dapdemo\n\ngo 1.21\n"),
                                             ("README.md", "# x\n")], "go", "dlv",
     ("dlv", "go"), {}),
    ("notes-over-python-over-rust", ("main.rs", RAN_RS), [("p.py", RAN_PY), ("notes.txt", "n\n")],
     "python", None, ("rustc", "python3"), {"XWPE_DAP_ADAPTER": "lldb"}),
    ("header-over-c", ("main.c", RAN_C), [("main.h", "int x;\n")], "c", "gdb", ("gcc", "gdb"), {}),
]


# @scenario SC-debug-172
@pytest.mark.parametrize("first,others,expected,adapter,tools,env",
                         [pytest.param(*n[1:], id=n[0]) for n in NOT_SOURCES])
def test_run_starts_the_topmost_file_that_is_a_source(tmp_path, first, others, expected, adapter,
                                                      tools, env):
    """A file that is no program's source (Cargo.toml, README.md, notes.txt, a
    header) in front of a source does not decide what Run starts."""
    require(*tools)
    for name, text in others:
        (tmp_path / name).write_text(text)
    with WpeSession(str(tmp_path), first[1], filename=first[0], wait=2.0, env_extra=env) as w:
        for name, _text_of in others:
            w.key(F3_FILES, delay=0.5)
            w.key(name, delay=0.6)
            w.key("\r", delay=1.2)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None or (tmp_path / "ran").exists(),
                          PAUSE_START_S, what="the first stop"), _text(w)
        if not (tmp_path / "ran").exists():
            w.key(CTRL_G, "r", delay=1.0)             # past the stop at the start
        assert wait_until(w, lambda: (tmp_path / "ran").exists(), PAUSE_START_S,
                          what="the program of the topmost source"), _text(w)
        assert (tmp_path / "ran").read_text() == expected, _text(w)
        if adapter:
            assert w.running(_called(adapter)), "the session of %s should be %s" % (expected, adapter)


SECOND_PY = "import time\nopen('ran_python', 'w').write('x')\ntime.sleep(30)\n"
F3_FILES = "\033OR"


# @scenario SC-debug-172
@pytest.mark.parametrize("first", sorted(OTHER_FIRST))
def test_run_after_an_adapter_session_starts_the_file_on_top(tmp_path, first):
    """A Rust or Go session, ended; a Python file opened and on top; Run: the
    Python script runs, not the program of the older file."""
    name, source, tools, env = OTHER_FIRST[first]
    require(*tools)
    (tmp_path / "p.py").write_text(SECOND_PY)
    if first == "go":
        (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), source, filename=name, wait=2.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first session's stop"), _text(w)
        w.key(CTRL_G, "q", delay=2.5)
        w.key(F3_FILES, delay=0.5)
        w.key("p.py", delay=0.6)
        w.key("\r", delay=1.2)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: (tmp_path / "ran_python").exists(), PAUSE_START_S,
                          what="the Python file on top running"), _text(w)


# Pause that caught a thread with only the C library on its stack, while another thread runs his code.
RUST_TWO_THREADS = (
    'extern "C" {\n'
    "    fn pthread_create(t: *mut u64, a: *const u8, f: extern \"C\" fn(*mut u8) -> *mut u8, d: *mut u8) -> i32;\n"
    "    fn pause() -> i32;\n}\n"
    "fn main() {\n    let mut t = 0u64;\n"
    "    let f: extern \"C\" fn(*mut u8) -> *mut u8 = unsafe { std::mem::transmute(pause as *const ()) };\n"
    "    unsafe { pthread_create(&mut t, std::ptr::null(), f, std::ptr::null_mut()); }\n"
    "    loop {\n        std::thread::sleep(std::time::Duration::from_millis(1));\n    }\n}\n"
)
C_LOOP_LINES = (9, 10)       # the loop of main, which is the thread that runs his code
PAUSE_THREAD_STUB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                     "stubs", "gdb-dap-pause-thread")
OTHER_THREAD_WORDS = "shows another thread than the one stopped"


# @scenario SC-debug-172
def test_pause_that_caught_a_thread_with_no_line_of_his_shows_the_thread_that_runs_it(tmp_path):
    """Thread 2 has only the C library on its stack (the stand-in adapter says
    it is the one Pause stopped); thread 1 runs his loop.  The mark is on his
    loop, the Stack window shows that thread, and the status row says the
    thread shown is not the one that was stopped."""
    require("rustc", "gdb")
    env = {"XWPE_DAP_ADAPTER": "gdb",
           "PATH": PAUSE_THREAD_STUB_DIR + ":" + os.environ.get("PATH", "")}
    with WpeSession(str(tmp_path), RUST_TWO_THREADS, filename="main.rs", wait=2.0,
                    env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the stop at the start"), _text(w)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S,
                          what="the program runs"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() in C_LOOP_LINES, PAUSE_STOP_S,
                          what="the mark on the loop of the thread that runs his code"), _text(w)
        assert wait_until(w, lambda: OTHER_THREAD_WORDS in _text(w), PAUSE_STOP_S,
                          what="the words that another thread is shown"), _text(w)


# Pause that catches his goroutine inside Go's runtime, where dlv leaves his frame out of the stack.
GO_COMPUTES = ("package main\n\nimport \"fmt\"\n\nfunc main() {\n\tn := 0\n"
               "\tfor i := 0; i >= 0; i++ {\n\t\tn += i % 7\n\t}\n\tfmt.Println(\"after\", n)\n}\n")
GO_COMPUTES_LINES = (7, 8, 9)
# It computes until the file `open` is there, and then comes to a stop of its own.
GO_THEN = ("package main\n\nimport (\n\t\"fmt\"\n\t\"os\"\n)\n\nfunc main() {\n\tn := 0\n\tfor {\n\t\tn++\n"
           "\t\tif n%%100000 == 0 {\n\t\t\tif _, err := os.Stat(\"open\"); err == nil {\n\t\t\t\tbreak\n\t\t\t}\n\t\t}\n\t}\n"
           "\t%s\n\tfmt.Println(\"last\")\n}\n")
GO_THEN_LINE = 18
OWN_STOPS = [("breakpoint", "fmt.Println(\"opened\")", GO_THEN_LINE, None),
             ("panic", "panic(\"boom\")", GO_THEN_LINE, "boom"),
             ("end", "fmt.Println(\"opened\")", None, PY_EXIT_WORDS % 0)]
RUNTIME_PAUSE_STUB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stubs", "dlv-pause-runtime")
NO_LINE_OF_HIS_WORDS = "no line of your own is on the stack"
PAUSES_AGAIN_MAX = 20        # E_D_DAP_PAUSES_AGAIN_MAX
GO_SLEEP_LINE = 10


def _go_session(tmp_path, source, pauses, **more):
    """The editor on a Go program whose first @pauses Pauses are caught in the runtime, and what it asked dlv."""
    require("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    asked = tmp_path / "asked"
    env = {"XWPE_STUB_RUNTIME_PAUSES": str(pauses), "XWPE_STUB_ASKED": str(asked),
           "PATH": RUNTIME_PAUSE_STUB_DIR + ":" + os.environ.get("PATH", "")}
    if "XWPE_STUB_PREEMPTED" in more:
        env["GODEBUG"] = "asyncpreemptoff=1"    # the interrupt is the stand-in's: a real one leaves no frame to change
    env.update(more)
    w = WpeSession(str(tmp_path), source, filename="main.go", wait=2.0, env_extra=env)
    return w, lambda what: asked.read_text().split().count(what)


def _go_runs(w):
    """Past the stop at the start: the program runs."""
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the stop at the start"), _text(w)
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S, what="the program runs"), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("pauses,marked", [(2, True), (1000, False)], ids=["for-a-moment", "for-ever"])
def test_pause_that_caught_go_in_its_runtime_goes_on_to_his_line(tmp_path, pauses, marked):
    """The real dlv, whose stack at the first Pauses has no frame of his: the
    program runs on and is paused again, he presses once, and the mark is on his
    loop.  When no stop ever has a line of his the words that say so come."""
    session, asked = _go_session(tmp_path, GO_COMPUTES, pauses)
    with session as w:
        _go_runs(w)
        w.key(CTRL_G, "i", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() is not None or NO_LINE_OF_HIS_WORDS in _text(w), PAUSE_STOP_S,
                          what="the stop of the Pause"), _text(w)
        assert (w.mark_line() in GO_COMPUTES_LINES) == marked, _text(w)
        assert (NO_LINE_OF_HIS_WORDS in _text(w)) != marked, _text(w)
        assert asked("pause") <= 1 + PAUSES_AGAIN_MAX
        if marked:
            line = w.mark_line()
            assert asked("pause") >= 1 + pauses        # more when Go's runtime was met for real too
            w.key(F8, delay=0.5)                       # the stop is his: a step goes on from it
            assert wait_until(w, lambda: w.mark_line() not in (None, line), PAUSE_STOP_S, what="the step"), _text(w)


# The functions Go's interrupt puts above the goroutine's own frames, on the way in, in the handler
# and on the way out, and the one that preempts it.
GO_INTERRUPTS = [("runtime.isAsyncSafePoint,runtime.doSigPreempt,runtime.sighandler", "sighandler"),
                 ("runtime.asyncPreempt", "asyncPreempt"),
                 ("runtime.sigtramp", "sigtramp"),
                 ("runtime.sigreturn", "sigreturn")]
PREEMPTED_WORDS = "Paused in Go's own interrupt: the program may be past the line marked"
HIDDEN_CALL_WORDS = "Paused in a call of the line marked: Go's own interrupt hides where"


# @scenario SC-debug-172
@pytest.mark.parametrize("handler", [pytest.param(h[0], id=h[1]) for h in GO_INTERRUPTS])
def test_pause_that_caught_go_being_preempted_goes_on_to_a_stop_of_its_own(tmp_path, handler):
    """The stop has the signal handler's frames above his function: dlv gives his
    frame the line before the one he is on, and F8 from the handler can run the
    program to its end.  It is not shown: the program runs on, is paused again,
    and the mark is on his loop, where F8 steps."""
    session, asked = _go_session(tmp_path, GO_COMPUTES, 2, XWPE_STUB_PREEMPTED=handler)
    with session as w:
        _go_runs(w)
        w.key(CTRL_G, "i", delay=0.3)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_STOP_S, what="the stop of the Pause"), _text(w)
        assert w.mark_line() in GO_COMPUTES_LINES, _text(w)
        assert 3 <= asked("pause") <= 1 + PAUSES_AGAIN_MAX, "paused %d times" % asked("pause")


GO_SPINS = ("package main\n\nfunc spin() {\n\tn := 0\n\tfor i := 0; i >= 0; i++ {\n\t\tn += i % 7\n\t}\n"
            "\tprintln(n)\n}\n\nfunc main() {\n\tspin()\n}\n")
GO_SPINS_CALL = 12


# @scenario SC-debug-172
def test_pause_during_a_step_never_lets_the_program_run_on(tmp_path):
    """F8 over a call that computes, then Pause meets Go's runtime: the program
    stays where it was stopped.  Let go on, a program that ends soon would be
    gone from the line he was stepping."""
    session, asked = _go_session(tmp_path, GO_SPINS, 1)
    with session as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the stop at the start"), _text(w)
        if w.mark_line() != GO_SPINS_CALL:
            w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == GO_SPINS_CALL, PAUSE_STOP_S, what="the call"), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S, what="the step runs"), _text(w)
        w.key(CTRL_G, "i", delay=0.3)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S, what="the stop of the Pause"), _text(w)
        assert (asked("continue"), asked("pause")) == (0, 1), _text(w)


GO_SPINS_LOOP = (5, 6)
GO_SPINS_BEFORE_LOOP = 4       # what the stand-in calls his line: the loop never is there


def _pause_in_the_step_over_spin(w, call=GO_SPINS_CALL):
    """F8 over the call of spin(), and Pause while it computes."""
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S, what="the stop at the start"), _text(w)
    if w.mark_line() != call:
        w.key(F8, delay=0.5)
    assert wait_until(w, lambda: w.mark_line() == call, PAUSE_STOP_S, what="the call"), _text(w)
    w.key(F8, delay=0.5)
    assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S, what="the step runs"), _text(w)
    w.key(CTRL_G, "i", delay=0.3)


# @scenario SC-debug-172
@pytest.mark.parametrize("handler", [pytest.param(h[0], id=h[1]) for h in GO_INTERRUPTS])
def test_pause_during_a_step_that_met_gos_interrupt_marks_the_line_of_the_instruction(tmp_path, handler):
    """dlv names the line before his in the stack, and the right one for the
    instruction he was interrupted at: the mark is on that one."""
    session, asked = _go_session(tmp_path, GO_SPINS, 1, XWPE_STUB_PREEMPTED=handler,
                                 XWPE_STUB_HIS_LINE=str(GO_SPINS_BEFORE_LOOP))
    with session as w:
        _pause_in_the_step_over_spin(w)
        assert wait_until(w, lambda: "Paused" in w.display()[-1], PAUSE_STOP_S, what="the stop of the Pause"), _text(w)
        assert w.mark_line() in GO_SPINS_LOOP, _text(w)
        assert PREEMPTED_WORDS not in _text(w), _text(w)
        assert (asked("continue"), asked("pause")) == (0, 1), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("handler", [pytest.param(h[0], id=h[1]) for h in GO_INTERRUPTS])
def test_pause_during_a_step_that_met_gos_interrupt_says_the_line_is_not_exact(tmp_path, handler):
    """A step's Pause is never gone on from, so where it met Go's interrupt and
    dlv does not say which line the instruction is on, the mark stays on the
    line of the stack, and the words say it may be behind."""
    session, asked = _go_session(tmp_path, GO_SPINS, 1, XWPE_STUB_PREEMPTED=handler,
                                 XWPE_STUB_HIS_LINE=str(GO_SPINS_BEFORE_LOOP), XWPE_STUB_NO_DISASSEMBLE="1")
    with session as w:
        _pause_in_the_step_over_spin(w)
        assert wait_until(w, lambda: PREEMPTED_WORDS in _text(w), PAUSE_STOP_S, what="the words"), _text(w)
        assert w.mark_line() == GO_SPINS_BEFORE_LOOP, _text(w)
        assert (asked("continue"), asked("pause")) == (0, 1), _text(w)


# @scenario SC-debug-172
def test_pause_where_dlv_lost_the_function_says_it_is_in_a_call_of_the_line(tmp_path):
    """On the way into Go's handler dlv does not know the function it met: the
    mark is on the line that called it, and the words say so."""
    session, asked = _go_session(tmp_path, GO_SPINS, 1, XWPE_STUB_LOST_FUNCTION="1",
                                 XWPE_STUB_PREEMPTED="runtime.sigtramp,runtime.sigreturn__sigaction")
    with session as w:
        _pause_in_the_step_over_spin(w)
        assert wait_until(w, lambda: HIDDEN_CALL_WORDS in _text(w), PAUSE_STOP_S, what="the words"), _text(w)
        assert w.mark_line() == GO_SPINS_CALL, _text(w)
        assert (asked("continue"), asked("pause")) == (0, 1), _text(w)


# spin() returns once the file beside the program is there.
GO_SPINS_TILL_TOLD = ("package main\n\nimport \"os\"\n\nfunc spin() int {\n\tfor n := 0; ; n++ {\n"
                      "\t\tif _, err := os.Stat(\"go\"); err == nil {\n\t\t\treturn n\n\t\t}\n\t}\n}\n\n"
                      "func main() {\n\tn := spin()\n\tprintln(\"alive\", n)\n}\n")
GO_TOLD_CALL = 14


# @scenario SC-debug-172
@pytest.mark.parametrize("keys", [pytest.param(k, id=i) for i, k in
                                  (("f7", ("\033[18~",)), ("f8", (F8,)), ("finish", (CTRL_G, "f")))])
def test_a_step_from_a_call_gos_interrupt_hides_comes_back_to_the_line_that_made_it(tmp_path, keys):
    """dlv's own step out stops in Go's handler there and steps through its end kill the program: the three keys run
    to the call's return, and the program goes on from there."""
    session, asked = _go_session(tmp_path, GO_SPINS_TILL_TOLD, 1, XWPE_STUB_LOST_FUNCTION="1",
                                 XWPE_STUB_PREEMPTED="runtime.sigtramp,runtime.sigreturn__sigaction")
    with session as w:
        _pause_in_the_step_over_spin(w, GO_TOLD_CALL)
        assert wait_until(w, lambda: HIDDEN_CALL_WORDS in _text(w), PAUSE_STOP_S, what="the words"), _text(w)
        w.key(*keys, delay=0.5)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_STOP_S, what="the function runs on"), _text(w)
        (tmp_path / "go").write_text("")
        assert wait_until(w, lambda: w.mark_line() == GO_TOLD_CALL and "Pause" not in w.display()[-1],
                          PAUSE_STOP_S, what="the line of the call"), _text(w)
        assert HIDDEN_CALL_WORDS not in _text(w) and asked("stepOut") == 0, _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == GO_TOLD_CALL + 1, PAUSE_STOP_S, what="the next line"), _text(w)


GO_TILL_TOLD = "\t\tif _, err := os.Stat(\"go\"); err == nil {\n\t\t\tbreak\n\t\t}\n\t}\n"
# wait() gives nothing back, so it returns to the first instruction of the next line.
GO_GIVES_NOTHING = ("package main\nimport \"os\"\nvar x int\nfunc main() {\n\twait()\n\tx++\n\tprintln(x)\n}\n"
                    "func wait() {\n\tfor {\n" + GO_TILL_TOLD + "}\n")
# The call that waits is the second of four, and the two inside it return to the same place first.
GO_CALLS_ITSELF = ("package main\nimport \"os\"\nfunc main() {\n\tn := rec(3)\n\tprintln(n)\n}\n"
                   "func rec(n int) (m int) {\n\tfor n == 2 {\n" + GO_TILL_TOLD +
                   "\tif n > 0 {\n\t\tm = rec(n - 1)\n\t}\n\treturn m + 1\n}\n")
GO_BY_A_LIBRARY = ("package main\nimport \"os\"\nimport \"sort\"\nfunc main() {\n\tsort.Slice([]int{2, 1}, less)\n"
                   "\tprintln(\"alive\")\n}\nfunc less(i, j int) bool {\n\tfor {\n" + GO_TILL_TOLD + "\treturn i < j\n}\n")
# the source, the line stepped over, the one marked at the Pause, his breakpoint, where the keys end, and two F8 later
GO_HIDDEN_CALLS = [pytest.param(GO_GIVES_NOTHING, 5, 5, 6, 6, None, id="his-breakpoint-where-it-returns"),
                   pytest.param(GO_CALLS_ITSELF, 4, 14, None, 14, (16, 4), id="a-deeper-call-returns-first"),
                   pytest.param(GO_BY_A_LIBRARY, 5, 5, None, 6, None, id="a-library-made-the-call")]


# @scenario SC-debug-172
@pytest.mark.parametrize("keys", [pytest.param(k, id=i) for i, k in
                                  (("f7", ("\033[18~",)), ("f8", (F8,)), ("finish", (CTRL_G, "f")))])
@pytest.mark.parametrize("source,call,paused,stop,ends,then", GO_HIDDEN_CALLS)
def test_a_step_from_a_hidden_call_ends_where_that_very_call_returns(tmp_path, source, call, paused, stop, ends, then,
                                                                     keys):
    """Also where dlv refuses a second breakpoint beside his own, where the function calls itself, and where a library
    called it."""
    session, asked = _go_session(tmp_path, source, 1, XWPE_STUB_LOST_FUNCTION="1",
                                 XWPE_STUB_PREEMPTED="runtime.sigtramp,runtime.sigreturn__sigaction")
    with session as w:
        _pause_in_the_step_over_spin(w, call)
        assert wait_until(w, lambda: HIDDEN_CALL_WORDS in _text(w), PAUSE_STOP_S, what="the words"), _text(w)
        assert w.mark_line() == paused, _text(w)
        if stop:
            _go_to_line(w, stop)
            w.key(CTRL_G, "b", delay=0.5)
        w.key(*keys, delay=0.5)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_STOP_S, what="the function runs on"), _text(w)
        (tmp_path / "go").write_text("")
        assert wait_until(w, lambda: w.mark_line() == ends and "Pause" not in w.display()[-1],
                          PAUSE_STOP_S, what="the end of the call"), _text(w)
        assert asked("stepOut") == 0 or then, _text(w)
        for line in then or ():
            w.key(F8, delay=0.5)
            assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S, what="the line after"), _text(w)


# work() computes for good beside goroutines that do the same elsewhere, so a Pause stops whichever.
GO_BESIDE = ("package main\n\nimport \"fmt\"\n\nfunc work() int {\n\tn := 0\n\tfor i := 0; i < 1<<62; i++ {\n"
             "\t\tn += i % 7\n\t\tn ^= i\n\t}\n\treturn n\n}\n\nfunc spin() {\n\tm := 0\n\tfor {\n\t\tm++\n\t}\n}\n\n"
             "func main() {\n\tgo spin()\n\tgo spin()\n\tgo spin()\n\tn := work()\n\tfmt.Println(\"after\", n)\n}\n")
GO_BESIDE_CALL = 25
GO_BESIDE_WORK_LINES = tuple(range(5, 13))
GO_BESIDE_SPIN_LINES = tuple(range(14, 20))
GO_BESIDE_ROUNDS = 4
GO_BESIDE_ROWS = 50            # the whole file in the window: mark_line() counts screen rows
OTHER_GOROUTINE_WORDS = "shows another goroutine than the one you stepped"


def _into_work(tmp_path, w, trace):
    """Past the call: the program is stopped in work(), with no breakpoint left."""
    def stop_after(seconds, *keys):
        shown = trace.read_text().count(STOP_SHOWN) if trace.exists() else 0
        w.key(*keys, delay=0.3)
        assert wait_trace(w, str(trace), STOP_SHOWN, seconds, count=shown + 1), "no stop shown:\n" + _text(w)

    _go_to_line(w, GO_BESIDE_CALL)
    w.key(CTRL_G, "b", delay=0.5)
    stop_after(PAUSE_START_S, CTRL_G, "r")
    if "%s %d\n" % (STOP_SHOWN, GO_BESIDE_CALL) not in trace.read_text():
        stop_after(PAUSE_STOP_S, CTRL_G, "r")
    w.key(CTRL_G, "b", delay=0.5)    # the line's breakpoint goes: only the step and Pause stop it now
    stop_after(PAUSE_STOP_S, F7)
    assert wait_until(w, lambda: w.mark_line() in GO_BESIDE_WORK_LINES, PAUSE_STOP_S, what="work()"), _text(w)
    return stop_after


def _go_beside(tmp_path, **more):
    require("dlv", "go")
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")
    trace = tmp_path / "ui.trace"
    env = {"XWPE_UI_TRACE": str(trace)}
    env.update(more)
    return WpeSession(str(tmp_path), GO_BESIDE, filename="main.go", wait=2.0, rows=GO_BESIDE_ROWS,
                      env_extra=env), trace


# @scenario SC-debug-172
def test_pause_during_a_finish_marks_the_goroutine_he_was_stepping(tmp_path):
    """Finish in work() while other goroutines compute, then Pause: the mark is
    in work(), where he was, not in whichever goroutine dlv stopped.  Where dlv
    lost the function it is on the line that called work(), and the row says so."""
    session, trace = _go_beside(tmp_path)
    with session as w:
        stop_after = _into_work(tmp_path, w, trace)

        def marked():
            return (w.mark_line() in GO_BESIDE_WORK_LINES
                    or w.mark_line() == GO_BESIDE_CALL and HIDDEN_CALL_WORDS in _text(w))

        for _ in range(GO_BESIDE_ROUNDS):
            w.key(CTRL_G, "f", delay=0.5)
            assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S, what="Finish runs"), _text(w)
            stop_after(PAUSE_STOP_S, CTRL_G, "i")
            assert wait_until(w, marked, PAUSE_STOP_S, what="the mark in the goroutine he was stepping"), _text(w)
            assert OTHER_GOROUTINE_WORDS not in _text(w), _text(w)


# @scenario SC-debug-172
def test_pause_that_shows_another_goroutine_than_the_one_stepped_says_so(tmp_path):
    """The goroutine stepped is in Go's runtime with no line of his: the mark is
    in another one that runs his code, and the status row says it is another."""
    session, trace = _go_beside(tmp_path, XWPE_STUB_BLIND_STEPPED="1", XWPE_STUB_RUNTIME_PAUSES="0",
                                PATH=RUNTIME_PAUSE_STUB_DIR + ":" + os.environ.get("PATH", ""))
    with session as w:
        stop_after = _into_work(tmp_path, w, trace)
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: "Pause" in w.display()[-1], PAUSE_START_S, what="Finish runs"), _text(w)
        stop_after(PAUSE_STOP_S, CTRL_G, "i")
        assert wait_until(w, lambda: OTHER_GOROUTINE_WORDS in _text(w), PAUSE_STOP_S, what="the words"), _text(w)
        assert wait_until(w, lambda: w.mark_line() in GO_BESIDE_SPIN_LINES, PAUSE_STOP_S,
                          what="the mark in another goroutine"), _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("name,then,line,words", [pytest.param(*s, id=s[0]) for s in OWN_STOPS])
def test_a_stop_of_the_program_before_the_second_pause_is_shown_as_itself(tmp_path, name, then, line, words):
    """Let go on from Go's runtime, the program comes to his breakpoint, panics
    or ends before it is paused again: that is what he sees, and it is not run past."""
    session, asked = _go_session(tmp_path, GO_THEN % then, 1, XWPE_STUB_THEN=str(tmp_path / "open"))
    with session as w:
        if name == "breakpoint":
            _go_to_line(w, line)
            w.key(CTRL_G, "b", delay=0.5)
        _go_runs(w) if name != "breakpoint" else w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: "Pause" in w.display()[-1] and asked("continue"), PAUSE_START_S,
                          what="the program runs"), _text(w)
        went_on = asked("continue") + 1                # from the runtime, and never again
        w.key(CTRL_G, "i", delay=0.5)
        if line:
            assert wait_until(w, lambda: w.mark_line() == line, PAUSE_STOP_S, what="its own stop"), _text(w)
            assert "Pause" not in w.display()[-1], _text(w)
        if words:
            assert wait_until(w, lambda: words in _text(w), PAUSE_STOP_S, what="its own words"), _text(w)
        assert asked("continue") == went_on, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("pauses", [0, 3], ids=["his-line", "the-runtime"])
@pytest.mark.parametrize("key,verb", [("\x1b[19~", "next"), (CTRL_G + "q", "disconnect")], ids=["f8", "quit"])
def test_a_key_typed_behind_pause_does_the_same_when_go_was_in_its_runtime(tmp_path, pauses, key, verb):
    """F8 or Quit in one write with Pause: what he gets is the same whether the
    Pause met his line at once or only after the runtime."""
    session, asked = _go_session(tmp_path, GO_COMPUTES, pauses)
    with session as w:
        _go_runs(w)
        w.key(CTRL_G + "i" + key, delay=0.5)
        if verb == "disconnect":
            assert wait_until(w, lambda: asked(verb) == 1 and "Pause" not in w.display()[-1]
                              and not w.running("dlv"), PAUSE_STOP_S, what="the end of the session"), _text(w)
            assert w.mark_line() is None, _text(w)
            return
        assert wait_until(w, lambda: w.mark_line() in GO_COMPUTES_LINES, PAUSE_STOP_S, what="the mark"), _text(w)
        w._drain(RUN_TO_THE_WAIT_S)
        assert w.mark_line() in GO_COMPUTES_LINES and asked(verb) <= 1, _text(w)


# @scenario SC-debug-172
def test_pause_in_a_wait_of_his_is_not_run_on(tmp_path):
    """The program sleeps in a call of his: his line is on the stack, so one
    Pause is one stop and the program is not let go on."""
    session, asked = _go_session(tmp_path, GO_SLEEP, 0)
    with session as w:
        _go_runs(w)
        w._drain(RUN_TO_THE_WAIT_S)
        ran = asked("continue")
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == GO_SLEEP_LINE, PAUSE_STOP_S, what="the line of the sleep"), _text(w)
        assert (asked("continue"), asked("pause")) == (ran, 1), _text(w)


# A session of each language, ended, and a start of each other: the file on top starts, its
# line is marked, and Pause says its own words.  The first file lives in a folder of its own,
# so a Go package never holds the C file and the other way round.
LANGUAGES = {
    "rust": ("main.rs", RAN_RS, ("rustc", "gdb"), ""),
    "go": ("main.go", RAN_GO, ("dlv", "go"), "module dapdemo\n\ngo 1.21\n"),
    "python": ("p.py", RAN_PY, ("python3",), ""),
    "c": ("main.c", RAN_C, ("gcc", "gdb"), ""),
}
SESSION_PAIRS = [(a, b) for a in sorted(LANGUAGES) for b in sorted(LANGUAGES) if a != b]
NO_LINE_WORDS = "no line of your own"


def _write_first(tmp_path, lang):
    """The first language's file in a folder of its own (with its go.mod); returns its name."""
    name, text, _tools, module = LANGUAGES[lang]
    folder = tmp_path / (lang + "src")
    folder.mkdir()
    if module:
        (folder / "go.mod").write_text(module)
    return lang + "src/" + name


# @scenario SC-debug-172
@pytest.mark.parametrize("first,second", SESSION_PAIRS,
                         ids=["%s-then-%s" % p for p in SESSION_PAIRS])
def test_a_session_of_one_language_then_a_start_of_another(tmp_path, first, second):
    """The first session ends; the second file is opened and on top; Run starts
    it (its program runs), and Pause in it says its own words, never those of
    the session before."""
    for tool in LANGUAGES[first][2] + LANGUAGES[second][2]:
        require(tool)
    name = _write_first(tmp_path, first)
    second_name, second_text, _t, _m = LANGUAGES[second]
    (tmp_path / second_name).write_text(second_text)
    if LANGUAGES[second][3]:
        (tmp_path / "go.mod").write_text(LANGUAGES[second][3])
    ran = tmp_path / "ran"
    with WpeSession(str(tmp_path), LANGUAGES[first][1], filename=name, wait=2.0,
                    env_extra={"XWPE_DAP_ADAPTER": "gdb"}) as w:
        if first == "python":
            w.key(F8, delay=1.0)                       # pdb starts at the script's first line
        else:
            w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first session's stop"), _text(w)
        w.key(CTRL_G, "q", delay=2.5)
        w.key(F3_FILES, delay=0.5)
        w.key(second_name, delay=0.6)
        w.key("\r", delay=1.2)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None or ran.exists(),
                          PAUSE_START_S, what="the second start's stop"), _text(w)
        if not ran.exists():
            w.key(CTRL_G, "r", delay=1.0)            # past the stop at the start
        assert wait_until(w, ran.exists, PAUSE_START_S,
                          what="the program of the file on top"), _text(w)
        assert ran.read_text() == second, _text(w)
        w.key(CTRL_G, "i", delay=1.0)
        assert wait_until(w, lambda: "Paused" in _text(w) or PYTHON_ASKED in _text(w),
                          PAUSE_STOP_S, what="Pause's own words"), _text(w)
        assert NO_LINE_WORDS not in _text(w), _text(w)


# A loop that never ends, entered by a call: pdb runs it to the end of the call for Step Over,
# Finish and Go to cursor, so only Pause brings the user back.  Both headers are two lines.
PY_SPIN = "%sdef f():\n    n = 0\n    while True:\n        n += 1\nf()\nprint('never')\n"
SPIN_HEADERS = {
    "plain": "import sys\nimport os\n",
    "own-handler": "import signal\nsignal.signal(2, lambda *a: open('handled', 'w'))\n",
}
SPIN_CALL_LINE = 7
SPIN_LOOP_LINES = (5, 6)
SPIN_AFTER_LINE = 8
SPINNING_S = 1.5          # the command is well inside the loop by then


def _step_to(w, key, lines):
    """Press @key until the mark is on one of @lines."""
    for _ in range(12):
        if w.mark_line() in lines:
            return
        was = w.mark_line()
        w.key(key, delay=0.3)
        assert wait_until(w, lambda: w.mark_line() != was, PAUSE_STOP_S, what="a step"), _text(w)
    assert w.mark_line() in lines, _text(w)


# @scenario SC-debug-172
@pytest.mark.parametrize("command", ["over", "finish", "to-cursor"])
@pytest.mark.parametrize("header", sorted(SPIN_HEADERS))
def test_pause_brings_back_a_python_loop_that_a_step_runs_through(tmp_path, header, command):
    """Step Over, Finish or Go to cursor into an endless loop, then Pause: pdb
    stops on a line of the loop, the script gets no KeyboardInterrupt, its own
    Ctrl-C handler is not run, and it can be stepped on from there."""
    require("python3")
    with WpeSession(str(tmp_path), PY_SPIN % SPIN_HEADERS[header], filename="p.py",
                    wait=1.5) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        _step_to(w, F8, (SPIN_CALL_LINE,))
        if command == "over":
            w.key(F8, delay=0.3)
        elif command == "finish":
            _step_to(w, F7, SPIN_LOOP_LINES)
            w.key(CTRL_G, "f", delay=0.3)
        else:
            w.key("\033s", delay=0.5)           # Search > Go to Line
            w.key("g", delay=0.6)
            w.key(str(SPIN_AFTER_LINE))
            w.key("\r", delay=0.6)
            w.key(CTRL_G, "u", delay=0.3)
        w._drain(SPINNING_S)
        w.key(CTRL_G, "i", delay=0.5)
        assert wait_until(w, lambda: "Paused" in w.display()[-1]
                          and w.mark_line() in SPIN_LOOP_LINES,
                          PAUSE_STOP_S, what="the stop inside the loop"), _text(w)
        was = w.mark_line()
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() in SPIN_LOOP_LINES and w.mark_line() != was,
                          PAUSE_STOP_S, what="the next step in the loop"), _text(w)
        assert "KeyboardInterrupt" not in _text(w), _text(w)
        assert not (tmp_path / "handled").exists()


# The interrupt reaches pdb inside its own line tracer, the moment the row above meets now and then.
# Python 3.13's pdb then went on tracing opcodes, and every other step stayed on its line.
# Only 3.13 does: under another Python this row cannot go red, so it runs under python3.13 where
# the machine has one.
OPCODE_TRACING_PYTHON = "python3.13"
INTERRUPTED_IN_THE_TRACER = ("import bdb, os, signal\n"
                             "real = bdb.Bdb.stop_here\n"
                             "def stop_here(self, frame):\n"
                             "    if frame.f_code.co_name == 'f' and os.path.exists('armed'):\n"
                             "        os.unlink('armed')\n"
                             "        signal.raise_signal(signal.SIGURG)\n"
                             "    return real(self, frame)\n"
                             "bdb.Bdb.stop_here = stop_here\n")


# @scenario SC-debug-172
def test_every_step_moves_after_an_interrupt_that_reached_pdb_in_its_tracer(tmp_path):
    require("python3")
    (tmp_path / "patch").mkdir()
    (tmp_path / "patch" / "sitecustomize.py").write_text(INTERRUPTED_IN_THE_TRACER)
    env = {"PYTHONPATH": str(tmp_path / "patch")}
    python = shutil.which(OPCODE_TRACING_PYTHON)
    if python:
        (tmp_path / "bin").mkdir()
        (tmp_path / "bin" / "python3").symlink_to(python)
        env["PATH"] = str(tmp_path / "bin") + os.pathsep + os.environ["PATH"]
    with WpeSession(str(tmp_path), PY_SPIN % SPIN_HEADERS["plain"], filename="p.py", wait=1.5,
                    env_extra=env) as w:
        w.key(F8, delay=1.0)
        assert wait_until(w, lambda: w.mark_line() is not None, PAUSE_START_S,
                          what="the first stop"), _text(w)
        _step_to(w, F8, (SPIN_CALL_LINE,))
        _step_to(w, F7, SPIN_LOOP_LINES)
        (tmp_path / "armed").write_text("")
        w.key(CTRL_G, "f", delay=0.5)
        assert wait_until(w, lambda: not (tmp_path / "armed").exists()
                          and w.mark_line() in SPIN_LOOP_LINES,
                          PAUSE_STOP_S, what="the interrupt's stop in the loop"), _text(w)
        for _ in range(4):
            was = w.mark_line()
            w.key(F8, delay=0.5)
            assert wait_until(w, lambda: w.mark_line() in SPIN_LOOP_LINES and w.mark_line() != was,
                              PAUSE_STOP_S, what="the next step in the loop"), _text(w)


# The real jdb behind a stand-in that puts the first step's end and the answer to the "suspend" that met it
# in one given order.  jdb reports the end in one thread and answers in another: both orders were read from it.
JDB_IN_ORDER = '''#!%(python)s
import os, re, select, subprocess, sys
real = subprocess.Popen(["%(jdb)s"] + sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
OUT, ORDER, WHOLE = real.stdout.fileno(), "%(order)s", re.compile(rb"\\n\\n[^\\n]*\\[1\\] $")
ENDED = re.compile(rb"Step completed: (.*\\n.*\\n)\\n.*\\[1\\] $", re.S)

def say(data):
    os.write(1, data)

def answer(whole=re.compile(rb"(> |\\[\\d+\\] )$")):
    got = b""
    while not whole.search(got):
        more = os.read(OUT, 65536)
        if not more:
            sys.exit(0)
        got += more
    return got

def ask(line):
    real.stdin.write(line)
    return answer()

def line():
    got = b""
    while not got.endswith(b"\\n"):
        more = os.read(0, 1)
        if not more:
            real.stdin.close()
            sys.exit(0)
        got += more
    return got

def mixed():
    """The step is over: hold its words back, and say them in the order asked for."""
    place = ENDED.search(answer(ENDED)).group(1)
    assert line() == b"suspend\\n"
    ask(b"suspend\\n")
    if ORDER == "answer inside the end":
        say(b"All threads suspended.\\n\\nStep completed: > ")
        select.select([], [], [], 0.5)     # the editor reads this much and no more
        say(place + b"\\nmain[1] ")
        return
    say(b"All threads suspended.\\n> ")
    say(ask(line()) + b"\\nStep completed: ")
    say(ask(line()))                       # the end waits for no more: jdb writes it by itself
    say(b"No frames on the current call stack\\n\\nmain[1] ")

while True:
    ready = select.select([0, OUT], [], [])[0]
    if OUT in ready:
        got = os.read(OUT, 65536)
        if not got:
            sys.exit(real.wait())
        say(got)
        continue
    asked = line()
    real.stdin.write(asked)
    if asked == b"next\\n" and ORDER:
        say(b"> ")
        mixed()
        ORDER = ""
'''

JAVA_STEPS = """public class p {
    static volatile long n;
    public static void main(String[] a) {
        n = 1;
        n = 2;
        n = 3;
        n = 4;
    }
}
"""


@pytest.mark.parametrize("order", ["answer inside the end", "end among the answers"])
def test_a_pause_that_meets_the_end_of_a_java_step_marks_the_line(tmp_path, order):
    """F8 and Pause in one write under jdb: whatever way jdb mixes the step's end with its answers, the row
    says "Paused", the line the step ended on is marked, and the next F8 steps on from there."""
    require("jdb")
    tools = tmp_path / "jdk"
    tools.mkdir()
    jdb = tools / "jdb"
    jdb.write_text(JDB_IN_ORDER % {"python": sys.executable, "jdb": shutil.which("jdb"), "order": order})
    jdb.chmod(0o755)
    (tools / "java").symlink_to(shutil.which("java"))
    env = {"PATH": "%s:%s" % (tools, os.environ["PATH"])}
    with WpeSession(str(tmp_path), JAVA_STEPS, filename="p.java", wait=1.0, env_extra=env) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: w.mark_line() == 4, PAUSE_START_S, what="the stop at the start"), _text(w)
        w.key(F8 + CTRL_G + "i", delay=0.1)
        assert wait_until(w, lambda: w.mark_line() == 5 and "Paused" in w.display()[-1], PAUSE_STOP_S,
                          what="the step's line, paused"), _text(w)
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: w.mark_line() == 6, PAUSE_STOP_S, what="the next step"), _text(w)
