"""What the editor's key reader makes of ESC and a letter written apart.

The same two writes as tests/test_keymap_terminal.py::_esc_then_letter, at
gaps of 0 to 45 ms, a few times each, with the editor's own account of the
keys it read (XWPE_UI_TRACE) printed for the last run of each gap.  A pair
read as Alt-O opens the Options menu; read as two keys, the "o" is typed into
the file.  Prints facts and always exits 0.

Run with the suite's interpreter, WPE_BIN set, from any folder.
"""
import itertools
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests"))

GAPS_S = (0.0, 0.015, 0.025, 0.045)     # a smaller sweep: it must end within the runner's limit
REPEATS = 4
RUN_NUMBER = itertools.count()
MENU_WORD = "Adjust Colors"
TYPED_WORD = "oline one"


def read_trace(path):
    """The lines the editor wrote to its trace file, [] when it wrote none."""
    try:
        with open(path, encoding="utf-8", errors="replace") as fh:
            return fh.read().splitlines()
    except (OSError, TypeError):
        return []


def one_run(folder, gap_s):
    """(what the screen showed, the editor's key trace) for one pair."""
    from wpe_driver import WpeSession
    trace_path = os.path.join(folder, "ui-%d.trace" % next(RUN_NUMBER))
    with WpeSession(folder, "line one\nline two\n", filename="t.c",
                    env_extra={"XWPE_UI_TRACE": trace_path}) as w:
        os.write(w.master_fd, b"\x1b")
        time.sleep(gap_s)              # the gap under test, not a wait
        os.write(w.master_fd, b"o")
        w._drain(1.0)
        text = "\n".join(w.display(drain=0))
        trace = read_trace(trace_path)
    if MENU_WORD in text:
        return "menu", trace
    if TYPED_WORD in text:
        return "typed", trace
    return "other", trace


def main():
    with tempfile.TemporaryDirectory(prefix="esc-editor-") as folder:
        for gap in GAPS_S:
            seen = {"menu": 0, "typed": 0, "other": 0}
            trace = []
            for _ in range(REPEATS):
                kind, trace = one_run(folder, gap)
                seen[kind] += 1
            print("gap %2.0f ms: %s; the last run's key trace: %s"
                  % (gap * 1000, seen, " | ".join(trace[-6:])))
            sys.stdout.flush()


if __name__ == "__main__":
    main()
