"""Go source-level debugging via the Debug Adapter Protocol (dlv dap), in wpe.

A `.go` file is built and debugged by the adapter, not by xwpe's compiler/gdb
pipeline: e_start_debug detects the extension and routes to the DAP bridge
(we_debug.c), which opens a reverse-TCP `dlv dap` session, stops at main.main,
and maps Ctrl-G R / F8 / the Watches window onto DAP continue/next/evaluate.

This pins the end-to-end editor flow: Ctrl-G R stops on a source line, F8
advances it through the DWARF line table, and a watch RE-EVALUATES on each step
(the same refresh-on-stop contract the text backends honour).

Requires `dlv` (delve) and `go`.  Skips otherwise.
"""
import os
import re
import shutil

import pytest
from host_tools import needs

from wpe_driver import WpeSession, cols_for, expect_until, wait_screen, wait_trace, wait_until

QUIET_LINE = "a second of silence is over"      # the editor's line when a box has had its second

DLV_LINE_TAIL = 80  # "Got a connection, launched process", the program's own name and its number
ENTRY_WAIT_S = 120 # dlv compiles Go's library and the package, then stops in main
STEP_WAIT_S = 20    # dlv answers a step, or a watch, by then

# Iterative factorial: `fact` grows 1 -> 1 -> 2 -> 6 -> 24 -> 120 as the loop
# runs, so a watch on it shows several distinct values while stepping.
PROG = (
    "package main\n"
    "\n"
    "import \"fmt\"\n"
    "\n"
    "func main() {\n"
    "\tn := 5\n"
    "\tfact := 1\n"
    "\tfor i := 1; i <= n; i++ {\n"
    "\t\tfact = fact * i\n"
    "\t}\n"
    "\tfmt.Println(\"result:\", fact)\n"
    "}\n"
)

CTRL_G = "\x07"
F6 = "\033[17~"     # the file and Messages, in turn
F8 = "\033[19~"     # Step (over)

pytestmark = needs("dlv", "go")


def _text(w):
    return "\n".join(w.display())


def _status_line_no(w):
    """The line number shown in the status bar (display row 20), or -1."""
    m = re.search(r"(\d+):", w.display()[20])
    return int(m.group(1)) if m else -1


def _mark_line(w):
    """The source line carrying the current-line mark, or None."""
    return w.mark_line()


def _watch_val(w, name):
    """Current value shown for the named watch in the Watches window, or None."""
    pat = re.compile(re.escape(name) + r":\s*(-?\d+)")
    for line in w.display():
        m = pat.search(line)
        if m:
            return int(m.group(1))
    return None


def _write_go_module(tmp_path):
    """dlv builds the package, so the source dir needs a go.mod (Go >= 1.16)."""
    (tmp_path / "go.mod").write_text("module dapdemo\n\ngo 1.21\n")


def _run_to_the_entry(w):
    """Ctrl-G R, and wait until dlv has built the package and stopped in main.

    Each row has a home of its own, so dlv compiles Go's own library for the
    first time in it: seconds on an idle machine, much longer on a busy one.
    The row waits for the stop itself, never for a time."""
    w.key(CTRL_G, "r", delay=1.0)
    expect_until(w, lambda: _mark_line(w) is not None, tmo=ENTRY_WAIT_S, what="the entry stop dlv reports")


def _step(w):
    """F8, and wait until the stop it makes is drawn.  Return: the line."""
    before = _mark_line(w)
    w.key(F8, delay=0.2)
    expect_until(w, lambda: _mark_line(w) not in (None, before), tmo=STEP_WAIT_S, what="the stop after the step")
    return _mark_line(w)


# @scenario SC-debug-22
def test_go_dap_run_and_step(tmp_path):
    """Ctrl-G R starts dlv on the Go package; F8 advances the source line."""
    _write_go_module(tmp_path)
    with WpeSession(str(tmp_path), PROG, filename="main.go", wait=2.0) as w:
        _run_to_the_entry(w)
        assert w.alive(), "wpe died starting dlv dap on the Go package"
        start = _status_line_no(w)
        # The cursor was still on line 1 when Run was pressed, so a stop
        # inside main is a line the editor did not already have.
        assert start > 1, \
            "DAP should stop inside main, past the cursor's line 1 " \
            "(status:\n%s)" % _text(w)
        assert _mark_line(w) == start, \
            "the current-line mark should sit on the line dlv stopped at " \
            "(%d):\n%s" % (start, _text(w))

        _step(w)                             # step over one source line
        assert w.alive(), "wpe died stepping the Go program under dlv"
        stepped = _status_line_no(w)
        assert stepped > start, \
            "F8 should advance to a later source line (%d -> %d):\n%s" \
            % (start, stepped, _text(w))
        assert _mark_line(w) == stepped, \
            "the mark should move with the step (%d -> %d):\n%s" \
            % (start, stepped, _text(w))
        # Adapter chatter (dlv's "Type 'dlv help' ..." banner, DAP "console"
        # category) must NOT leak into Messages -- only the debuggee's own
        # stdout/stderr should.  Regression for the "looks like it failed" report.
        assert "dlv help" not in _text(w), \
            "dlv adapter banner leaked into Messages:\n%s" % _text(w)


def test_go_dap_watch_before_run_uses_dap(tmp_path):
    """Adding a watch BEFORE pressing Run must still route .go to the DAP path.

    Regression: the watch opens a "Watches" window, which is also a text window,
    so e_start_debug's focus-based source scan settled on it instead of main.go;
    the .go detection then failed and the session fell through to the gdb path
    (Messages showed "go build" + "Starting program: .../main" and a gdb
    "syntax error near )fflush(0)").  The detection now scans all windows for the
    .go source regardless of focus."""
    _write_go_module(tmp_path)
    with WpeSession(str(tmp_path), PROG, filename="main.go", wait=2.0) as w:
        # Add the watch FIRST (this opens the Watches window), THEN run -- the
        # order that exposed the mis-routing.  No line breakpoint needed: merely
        # having the Watches window topmost was enough to fool the source scan.
        w.key(CTRL_G, "w", delay=1.0)         # Make Watch dialog
        for ch in "fact":
            w.key(ch, delay=0.05)
        w.key("\r", delay=1.0)
        _run_to_the_entry(w)                  # run -> entry stop (DAP)
        for _ in range(4):                    # step into main so fact is in scope
            _step(w)
        shown = wait_until(w, lambda: _watch_val(w, "fact") is not None, tmo=STEP_WAIT_S,
                           what="the watch's value")
        text = _text(w)
        assert w.alive(), "wpe died starting the Go DAP session"
        # The gdb fallback would show these; the DAP path must not.
        assert "fflush" not in text and "go build" not in text, \
            "watch-before-run fell through to the gdb path:\n%s" % text
        assert "proc.go" not in text and "/runtime/" not in text, \
            "did not stay in user code:\n%s" % text
        assert shown, \
            "the watch on fact shows no value -- DAP path not taken:\n%s" % text


# What dlv's helper on macOS writes to the terminal dlv was started on.
HELPER_LINE = "Got a connection, launched process __debug_bin (pid = 1)."


def _dlv_whose_helper_speaks(tmp_path):
    """The PATH of a session whose dlv has its helper's line written before it starts."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    dlv = bindir / "dlv"
    dlv.write_text("#!/bin/sh\necho '%s'\nexec '%s' \"$@\"\n" % (HELPER_LINE, shutil.which("dlv")))
    dlv.chmod(0o755)
    return "%s:%s" % (bindir, os.environ["PATH"])


def test_go_dap_a_watch_made_before_the_run_is_in_view_when_messages_opens(tmp_path):
    """Messages opens at the first stop for a line of dlv's helper, in the strip the
    Watches window is in.  The user asked for the watch, so its value is in view at
    the stop, and Messages has the line."""
    _write_go_module(tmp_path)
    # Messages is two rows high here: dlv's own line names the program by its whole path, and keeps to one of them.
    with WpeSession(str(tmp_path), PROG, filename="main.go", wait=2.0,
                    cols=cols_for(str(tmp_path), tail=DLV_LINE_TAIL),
                    env_extra={"PATH": _dlv_whose_helper_speaks(tmp_path)}) as w:
        w.key(CTRL_G, "w", delay=1.0)         # Make Watch dialog
        w.key(*"fact", delay=0.05)
        w.key("\r", delay=1.0)
        _run_to_the_entry(w)
        for _ in range(4):
            _step(w)
        shown = wait_until(w, lambda: _watch_val(w, "fact") is not None, tmo=STEP_WAIT_S,
                           what="the watch's value")
        assert shown, "the watch on fact is out of sight:\n%s" % _text(w)
        w.key(F6, delay=0.5)                  # Messages, from the file
        assert wait_until(w, lambda: HELPER_LINE in _text(w), tmo=STEP_WAIT_S, what="the helper's line"), \
            "Messages does not have the line that was printed:\n%s" % _text(w)


def test_go_dap_step_past_end_exits_cleanly(tmp_path):
    """Stepping (F8) off the end of main() must finish the program, not wander
    into the language runtime.  Regression: "step over" at main's return lands in
    runtime/proc.go under GOROOT, so the editor jumped around in unfamiliar Go
    runtime source.  The bridge now runs on to program exit instead, and never
    paints a non-user file."""
    _write_go_module(tmp_path)
    with WpeSession(str(tmp_path), PROG, filename="main.go", wait=2.0) as w:
        _run_to_the_entry(w)                 # entry stop (no breakpoint)
        exited = False
        for _ in range(20):
            w.key(F8, delay=1.6)
            scr = _text(w)
            # We must never be shown the Go runtime source.
            assert "proc.go" not in scr and "/runtime/" not in scr, \
                "stepping wandered into the Go runtime:\n%s" % scr
            if "Program exited" in scr or "result: 120" in scr:
                exited = True
                break
        assert w.alive(), "wpe died stepping past the end of main"
        assert exited, \
            "stepping past main() never reached program exit:\n%s" % _text(w)


def test_go_dap_program_output_in_messages(tmp_path):
    """The debuggee's stdout reaches Messages, while the adapter's own console
    chatter is filtered out.  The two presses of Run are what a user makes:
    the first starts the session (dlv builds the package, then stops at the
    entry), the second continues to the end, where the program prints."""
    _write_go_module(tmp_path)
    with WpeSession(str(tmp_path), PROG, filename="main.go", wait=2.0) as w:
        _run_to_the_entry(w)                 # start: dlv builds, stops at main
        w.key(CTRL_G, "r", delay=1.0)        # continue to the program's end
        assert wait_screen(w, "result: 120", tmo=30), \
            "program stdout (result: 120) did not reach Messages:\n%s" \
            % _text(w)
        assert w.alive(), "wpe died running the Go program to completion"
        text = _text(w)
        assert "dlv help" not in text, \
            "dlv adapter banner leaked into Messages:\n%s" % text


def test_go_dap_watch_updates_on_step(tmp_path):
    """A watch must RE-EVALUATE on every Step via DAP evaluate(context=watch),
    not stay frozen at its add-time value.  Same contract as the gdb/ga68
    watch-refresh regression, exercised through the DAP bridge."""
    _write_go_module(tmp_path)
    with WpeSession(str(tmp_path), PROG, filename="main.go", wait=2.0) as w:
        _run_to_the_entry(w)
        assert w.alive(), "wpe died starting dlv dap"
        w.key(CTRL_G, "w", delay=1.0)         # Make Watch dialog
        for ch in "fact":
            w.key(ch, delay=0.05)
        w.key("\r", delay=1.0)                # confirm
        w._drain(1.0)
        seen = set()
        for _ in range(12):                   # step through the whole loop
            w.key(F8, delay=1.2)
            w._drain(0.6)
            v = _watch_val(w, "fact")
            if v is not None:
                seen.add(v)
        assert w.alive(), "wpe died stepping with a watch set"
        assert any(v > 1 for v in seen), \
            "watch on `fact` never updated past its initial value (saw %s) -- " \
            "the Watches window is not refreshing on Step via DAP" % sorted(seen)


# A line the compiler refuses: nn is no name.  The breakpoint is on it.
BROKEN = (
    "package main\n"
    "\n"
    "func main() {\n"
    "\tn := 1\n"
    "\tprintln(n)\n"
    "\tnn := 2\n"
    "\tn = nn2 + 1\n"
    "\tprintln(n)\n"
    "}\n"
)
BROKEN_LINE = 7
COMPILER_SAID = "undefined: nn2"
ALT_T = "\033t"                 # Next Error
BUILD_ANSWER_S = 60            # dlv builds, fails, and refuses the launch


NO_GO_MOD_SAID = "go.mod file not found"
BOX_SAID = "The program was not built, so it was not started"
CTRL_HOME = "\033[1;5H"


@pytest.mark.parametrize("module,said", [(True, COMPILER_SAID), (False, NO_GO_MOD_SAID)],
                         ids=["go-mod", "no-go-mod"])
def test_a_go_build_that_fails_is_told_in_messages(tmp_path, module, said):
    """dlv says the compiler's words (or go's, when there is no go.mod) in an
    output event and then refuses the launch with a pointer to a debug console
    the editor has none of.  The user reads those words in Messages, as for C;
    no word of a debug console is shown to him."""
    if module:
        _write_go_module(tmp_path)
    with WpeSession(str(tmp_path), BROKEN, filename="main.go", wait=2.0) as w:
        for _ in range(BROKEN_LINE - 1):
            w.key("\033[B", delay=0.1)
        w.key(CTRL_G, "b", delay=0.4)
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: said in _text(w), BUILD_ANSWER_S,
                          what="the build's words in Messages"), _text(w)
        assert "debug console" not in _text(w), _text(w)
        assert wait_until(w, lambda: BOX_SAID in _text(w), BUILD_ANSWER_S,
                          what="the box that says what to do"), _text(w)


def test_next_error_goes_to_the_line_a_go_build_refused(tmp_path):
    """The compiler's line in Messages is one Next Error can read: from the top
    of the file it goes to the line dlv's build refused."""
    _write_go_module(tmp_path)
    trace = tmp_path / "ui.trace"
    with WpeSession(str(tmp_path), BROKEN, filename="main.go", wait=2.0,
                    env_extra={"XWPE_UI_TRACE": str(trace)}) as w:
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, lambda: COMPILER_SAID in _text(w), BUILD_ANSWER_S,
                          what="the compiler's words in Messages"), _text(w)
        assert wait_until(w, lambda: BOX_SAID in _text(w), BUILD_ANSWER_S,
                          what="the box that says what to do"), _text(w)
        assert wait_trace(w, str(trace), QUIET_LINE, BUILD_ANSWER_S), "the box's second never ended"
        w.key("\r", delay=0.6)                  # the box's Ok
        w.key(CTRL_HOME, delay=0.4)
        assert _status_line_no(w) == 1, _text(w)
        w.key(ALT_T, delay=0.8)
        assert _status_line_no(w) == BROKEN_LINE, _text(w)
