"""What the crash rows of the terminal and of the two graphical suites share."""
import os
import signal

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

# kind: (the signal the editor dies of, whether the file holds the trace)
CRASHES = {
    "heap": (signal.SIGABRT, True),
    "stack": (signal.SIGSEGV, True),
    "nested": (signal.SIGSEGV, False),
    "hang": (signal.SIGSEGV, False),
    "thread": (signal.SIGSEGV, True),
    "thread-stack": (signal.SIGSEGV, True),
}


def assert_released_then_said(raw, release):
    """@release (bytes) gives the terminal back, and behind it comes the one line about the crash: text on the
    shell's own screen, no control sequence."""
    _, released, said = raw.rpartition(release)
    assert released, "the release string was not written:\n%r" % raw[-260:]
    line = said.decode().replace("\r\n", "\n")
    assert any(line.startswith(one.split("%s")[0]) for one in CRASH_LINES), "not the line about the crash:\n%r" % said
    assert line.count("\n") == 1 and line.endswith("\n") and line[:-1].isprintable(), \
        "more than one line of text behind the release string:\n%r" % said


def assert_crash_left(tmp_path, state, pid, kind, source, text=SEED):
    """The crash file says what happened and the text on disk is as it was."""
    sig, traced = CRASHES[kind]
    crash = os.path.join(state, "xwpe", "crash-%d.txt" % pid)
    with open(crash) as fh:
        lines = fh.read().splitlines()
    assert lines and lines[0] == "CRASH: signal %d" % sig, lines
    if traced:
        assert lines[-1].startswith("MAXSLNS=") and len(lines) >= TRACE_LINES + 2, \
            "the file does not hold the trace:\n" + "\n".join(lines)
    with open(source) as fh:
        assert fh.read() == text
    left = [n for n in os.listdir(str(tmp_path)) if n.endswith(".ESV")]
    assert not left, "a crash wrote %s" % left
