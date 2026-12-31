"""What the crash rows of the terminal and of the two graphical suites share."""
import os
import signal
import sys

import procinfo

SEED = "int x;\n"
TYPED = "not saved "
CRASH_KEY = "~"
END_S = 10          # seconds the editor gets to be gone; the handler's own bound is shorter
# Frames a whole trace has at the very least: the handler and what called it.
TRACE_LINES = 3
# The one line the shell's screen gets after a crash, the file's path in it.
CRASH_SAID = "xwpe crashed.  What is known of it is in %s\n"
CRASH_NOT_WRITTEN = "xwpe crashed, and its crash file could not be written whole: %s\n"
CRASH_NOT_FINISHED = "xwpe crashed, and its crash file is not finished yet: %s\n"
CRASH_LINES = (CRASH_SAID, CRASH_NOT_WRITTEN, CRASH_NOT_FINISHED)

# The guard page below a second thread's stack is mapped without access, and
# macOS reports a touch of such a page as SIGBUS.  Only the main thread's
# stack gets SIGSEGV there.
THREAD_STACK_SIGNAL = signal.SIGBUS if procinfo.IS_MACOS else signal.SIGSEGV

# kind: (the signal the editor dies of, whether the file holds the trace)
CRASHES = {
    "heap": (signal.SIGABRT, True),
    "stack": (signal.SIGSEGV, True),
    "nested": (signal.SIGSEGV, False),
    "hang": (signal.SIGSEGV, False),
    "thread": (signal.SIGSEGV, True),
    "thread-stack": (THREAD_STACK_SIGNAL, True),
}


def _holds_the_trace(lines):
    """True when the crash file @lines carry a trace and run to their end.

    OpenBSD's backtrace() gives one frame without a name from the crash
    handler, so there one frame is what the user can be given."""
    if sys.platform.startswith("openbsd"):
        frames = [line for line in lines if line.startswith("0x") and " at " in line]
        return lines[-1].startswith("MAXSLNS=") and len(frames) >= 1
    return lines[-1].startswith("MAXSLNS=") and len(lines) >= TRACE_LINES + 2


def assert_crash_left(tmp_path, state, pid, kind, source, text=SEED):
    """The crash file says what happened and the text on disk is as it was."""
    sig, traced = CRASHES[kind]
    crash = os.path.join(state, "xwpe", "crash-%d.txt" % pid)
    with open(crash) as fh:
        lines = fh.read().splitlines()
    assert lines and lines[0] == "CRASH: signal %d" % sig, lines
    if traced:
        assert _holds_the_trace(lines), "the file does not hold the trace:\n" + "\n".join(lines)
    with open(source) as fh:
        assert fh.read() == text
    left = [n for n in os.listdir(str(tmp_path)) if n.endswith(".ESV")]
    assert not left, "a crash wrote %s" % left
