"""Debugger watchdog: xwpe must never busy-loop on a dead or runaway debugger.

A debugger backend can die abnormally mid-session (a68g, for instance, can fall
into an abend->io_write_string recursion that floods its output until it
SIGSEGVs).  Before the watchdog, xwpe's synchronous read loops would spin on
that flood -- a tight CPU loop that hangs the editor (observed: a session stuck
at ~100% CPU for many minutes).  The design rule is to never leave xwpe in a
busy loop.

This test stands a FAKE debugger on PATH that floods its output forever and
never prints a prompt, drives xwpe into a debug session, and asserts that xwpe
stays responsive (low CPU / not in the run state) instead of spinning.  No real
debugger is needed, so it always runs.
"""
import os
import signal

import pytest

import gui_owner
import procinfo
from wpe_driver import TURN_S, WpeSession, wait_until

A68 = (
    "PROC factorial = (INT n) INT:\n"
    "  IF n <= 1 THEN 1\n"
    "  ELSE n * factorial(n - 1)\n"
    "  FI;\n"
    "\n"
    "INT result := factorial(5);\n"
    'print(("factorial(5) = ", result, newline))\n'
)
CTRL_G = "\x07"
DOWN = "\033OB"


def _cpu_ticks(pid):
    """utime+stime in clock ticks for pid, or -1 if gone."""
    ticks = procinfo.cpu_ticks(pid)
    if ticks is None:
        return -1
    return ticks


def _run_state(pid):
    """Single-letter run state (R/S/D/Z/T) for pid, or 'gone'."""
    return procinfo.run_state(pid)


FAKE_PIDS = "fake-a68g.pids"
ALT_X = "\033x"                 # quit the editor
QUIT_TIMEOUT_S = 10
# How long the editor may take to leave the flood, idle machine.  The watchdog
# trips after a fixed number of lines, so the time grows with the build's speed:
# about 7 s plain, 17 s of the flood under the sanitizer and 30 to 34 s with
# other rows on the same cores.  The wait ends the moment the editor is back
# in its input loop, so the room costs nothing when it is fast.
RECOVERY_WAIT_S = 60
# Under 0.2 s of CPU per wall second is "back in the input loop"; the wait
# asks once per turn, so the bound is that rate over one turn (clock ticks).
RECOVERED_TICKS_PER_TURN = int(20 * TURN_S)
LOOK_TURN_S = 0.2          # how often the fake's and the editor's end are looked for


# Which start of the fake keeps running.  The first one is the check of the
# source; the second, the debugger, comes only when the check passed.
IN_THE_CHECK = 1
IN_THE_DEBUGGER = 2
NEVER_WRITTEN = "fake-a68g.fifo"
while_it_runs = pytest.mark.parametrize("stays", [IN_THE_CHECK, IN_THE_DEBUGGER], ids=["check", "debugger"])


def _runaway_a68g(tmp_path, stays):
    """Put a fake a68g first on PATH that records its PID and prints a short
    banner.  With @stays IN_THE_CHECK its check then waits for ever, silent,
    so the editor's cap on a build's output does not end it before the row
    does; with IN_THE_DEBUGGER the check passes and the debugger floods its
    output forever with no prompt: the shape of a runaway abend.
    Auto-selected because the file is .a68.  Return the environment that puts
    it on PATH."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    pids, fifo = tmp_path / FAKE_PIDS, tmp_path / NEVER_WRITTEN
    os.mkfifo(fifo)
    check = "read never < %s" % fifo if stays == IN_THE_CHECK else "exit 0"
    fake = bindir / "a68g"
    fake.write_text(
        "#!/bin/sh\n"
        "echo $$ >> %s\n"
        'echo "Algol 68 Genie (fake flood)"\n'
        "read first < %s\n"
        'if [ "$first" = $$ ]; then %s; fi\n'
        'while : ; do echo "abend: runaway error $RANDOM"; done\n'
        % (pids, pids, check)
    )
    fake.chmod(0o755)
    return {"PATH": str(bindir) + ":" + os.environ.get("PATH", "")}


def _live_fakes(tmp_path, since=IN_THE_CHECK):
    """PIDs of the fake a68g runs of this test that are still running (and
    still that fake: the command line names this test's directory), from the
    start @since on."""
    try:
        pids = [int(p) for p in (tmp_path / FAKE_PIDS).read_text().split()]
    except OSError:
        return []
    live = []
    for pid in pids[since - 1:]:
        cmdline = procinfo.command_line(pid)
        if cmdline is None:
            continue
        if str(tmp_path) in cmdline and _run_state(pid) != procinfo.ZOMBIE:
            live.append(pid)
    return live


def _end_fakes(tmp_path):
    """End every fake a68g this test started that is still running, by its
    exact PID: the editor is killed with its process group at the end of a
    session, but a build runs in a group of its own."""
    for pid in _live_fakes(tmp_path):
        try:
            os.kill(pid, 9)
        except OSError:
            pass


def _wait_for_the_fake(w, tmp_path, stays):
    """True once the start @stays of the fake a68g runs; False after
    QUIT_TIMEOUT_S.  The editor is read while the row waits, so the flood
    does not fill its terminal."""
    return wait_until(w, lambda: bool(_live_fakes(tmp_path, stays)),
                      QUIT_TIMEOUT_S, what="the fake a68g to run",
                      turn_s=LOOK_TURN_S)


def _wait_for_the_editor_to_end(w):
    """True once the editor process has ended; False after QUIT_TIMEOUT_S."""
    return wait_until(w, lambda: w.proc.poll() is not None,
                      QUIT_TIMEOUT_S, what="the editor to end",
                      turn_s=LOOK_TURN_S)


# @scenario SC-debug-15
def test_wpe_survives_a_flooding_debugger(tmp_path):
    """A debugger that floods output forever must not make xwpe busy-loop."""
    env_extra = _runaway_a68g(tmp_path, IN_THE_DEBUGGER)
    try:
        _drive_the_flood(tmp_path, env_extra)
    finally:
        _end_fakes(tmp_path)


# @scenario SC-debug-15
@while_it_runs
def test_quitting_the_editor_ends_a_running_build(tmp_path, stays):
    """Alt-X while the fake a68g's check, or its debugger, still runs: the
    editor quits and the program, which runs in a process group of its own,
    is gone too instead of being left with no editor to show it."""
    env_extra = _runaway_a68g(tmp_path, stays)
    try:
        with WpeSession(str(tmp_path), A68, filename="factorial.a68",
                        wait=2.0, env_extra=env_extra) as w:
            w.key(CTRL_G, "r", delay=1.0)
            assert _wait_for_the_fake(w, tmp_path, stays) and _live_fakes(tmp_path, stays), \
                "the fake a68g should be running"
            w.key(ALT_X, delay=0.5)
            assert _wait_for_the_editor_to_end(w) and w.proc.poll() is not None, \
                "Alt-X should quit the editor"
            assert not _live_fakes(tmp_path), \
                "the build the editor started outlived it"
    finally:
        _end_fakes(tmp_path)


# @scenario SC-debug-15
@while_it_runs
def test_sigterm_to_the_editor_ends_a_running_build(tmp_path, stays):
    """SIGTERM to the editor, by its PID, while the fake a68g's check, or its
    debugger, still runs: the editor ends and the program, in a process group
    of its own, ends with it."""
    env_extra = _runaway_a68g(tmp_path, stays)
    try:
        with WpeSession(str(tmp_path), A68, filename="factorial.a68",
                        wait=2.0, env_extra=env_extra) as w:
            w.key(CTRL_G, "r", delay=1.0)
            assert _wait_for_the_fake(w, tmp_path, stays) and _live_fakes(tmp_path, stays), \
                "the fake a68g should be running"
            os.kill(w.proc.pid, signal.SIGTERM)
            assert _wait_for_the_editor_to_end(w) and w.proc.poll() is not None, \
                "SIGTERM should end the editor"
            assert gui_owner.holds_within(lambda: not _live_fakes(tmp_path),
                                          "the build the editor started to be gone",
                                          QUIT_TIMEOUT_S, poll=0.2), \
                "the build the editor started outlived its SIGTERM"
    finally:
        _end_fakes(tmp_path)


def _drive_the_flood(tmp_path, env_extra):
    with WpeSession(str(tmp_path), A68, filename="factorial.a68",
                    wait=2.0, env_extra=env_extra) as w:
        pid = w.proc.pid
        w.key(DOWN, delay=0.3)
        w.key(DOWN, delay=0.3)
        w.key(CTRL_G, "b", delay=0.4)     # breakpoint
        w.key(CTRL_G, "r", delay=1.0)     # run -> launches the flooding fake a68g
        # Give the watchdog time to trip, then confirm xwpe is NOT spinning:
        # sample CPU over a 1s window once it should have recovered.
        # The watchdog trips after a fixed number of lines, so the time it
        # takes grows with the build's speed (about 1 s plain, about 17 s
        # under the sanitizer): the owner stretches the window like every
        # other wait.
        assert wait_until(w, _recovery_probe(w, pid), RECOVERY_WAIT_S,
                          what="the editor back in its input loop"), \
            "xwpe busy-looped on a flooding debugger instead of recovering"


def _recovery_probe(w, pid):
    """The question "is the editor back in its input loop?", asked once per
    turn of the wait that reads its terminal: an editor blocked in its own
    write to a terminal nobody reads looks idle, which is the stall and not
    the recovery, so the wait reads it between the questions.  True when the
    editor exited cleanly (not hung), or when it sleeps and used less than
    RECOVERED_TICKS_PER_TURN of CPU since the question before."""
    last = {"ticks": _cpu_ticks(pid)}

    def recovered():
        if w.proc.poll() is not None:
            return True
        ticks = _cpu_ticks(pid)
        used, last["ticks"] = ticks - last["ticks"], ticks
        # macOS ps reports state 'S'/'Ss'/'I'/... -- treat any non-R as sleeping.
        return _run_state(pid) != procinfo.RUNNING and used < RECOVERED_TICKS_PER_TURN
    return recovered
