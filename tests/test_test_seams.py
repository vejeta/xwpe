"""The test seams: one owner reads them, only a test run honours them.

A test of the running editor asks for a fault (memory refused at a named
point) with XWPE_TEST_FAULT, or for a crash with XWPE_TEST_CRASH.  Both are
honoured only when the harness also sets XWPE_TEST_SEAMS=1.  What the user
gets: a stray variable of either name left in a shell does nothing to the
editor.  What a test author gets: with the guard, a value the editor cannot
read stops it at start with one line on stderr and status 2, so a row never
runs against an editor that has no fault.

Rows:

  * T1   a malformed value stops the start: status 2, the variable, the
         value and the reason on stderr, and nothing of the alternate
         screen written.
  * T2   a stray value without the guard (or with a guard that is not "1")
         changes nothing: Ctrl-U undoes, the first grid take is made, the
         editor waits for a key instead of crashing, a malformed value is
         not even said.  The trace names what was ignored.
  * T2k  the same Ctrl-U with the guard is refused, so the rows above are
         real red/green pairs and not an editor that never had the seam.
  * T5   a fault whose seam this build lacks is refused at start.

The graphical twins of T1 and T2 are tests/x11/test_test_seams.py; the
existing fault rows (test_buffer_owner, test_selection_mode, the grid and
palette rows, the crash rows) are the rows of a good value with the guard.
"""
import os
import re
import signal

import pytest

import build_config
import gui_owner
from wpe_driver import WPE_BIN, WpeSession, wait_until

# A run that is refused at its start ends at once; this is its bound.
REFUSAL_TIMEOUT_S = 20
EXIT_REFUSED = 2
ALT_SCREEN_ON = b"\x1b[?1049h"
SEED = "abc\n"
TYPED = "Z"
CTRL_U = "\x15"
ALT_X = "\x1bx"
TRACE_NAME = "ui.trace"
IGNORED_FAULT = "test seams off: XWPE_TEST_FAULT ignored"
IGNORED_CRASH = "test seams off: XWPE_TEST_CRASH ignored"
GUARD_NOT_ONE = "test seams off: XWPE_TEST_SEAMS is not 1"
ARMED_UNDO = "test seams on: fault undo:1"
OUT_OF_MEMORY = "Out of memory"
GRID_TAKEN = re.compile(r"grid (\d+)x(\d+) taken")
# The terminal the driver gives the editor.
DRIVER_GRID = "grid 80x30 taken"
GUARD = "XWPE_TEST_SEAMS"
FAULT = "XWPE_TEST_FAULT"
CRASH = "XWPE_TEST_CRASH"

# (value, what the reason line says) for every way a fault value is refused.
MALFORMED_FAULTS = [
    ("gird:1", "no fault is named 'gird'"),
    ("grid", "with a ':' after the name"),
    ("grid:x", "the count after ':'"),
    ("grid:0", "the count after ':'"),
    ("grid:1x", "the count after ':'"),
    ("grid:1@2", "takes no '@<entry>'"),
    ("undo:1@0", "the entry after '@'"),
    ("", "the value is empty"),
    ("grid:1000001", "the count after ':'"),
]


def _run_editor(extra_env):
    """The editor, run to completion with the owner's environment (the guard
    included) and no terminal: its stderr is what it said."""
    return gui_owner.Terminal.run(gui_owner.current(), WPE_BIN, [],
                                  REFUSAL_TIMEOUT_S, extra_env=extra_env)


def _trace_env(tmp_path, **extra):
    """The editor's trace file for a row, and the row's own variables."""
    env = {"XWPE_UI_TRACE": os.path.join(str(tmp_path), TRACE_NAME)}
    env.update(extra)
    return env


def _trace(tmp_path):
    try:
        with open(os.path.join(str(tmp_path), TRACE_NAME)) as fh:
            return fh.read()
    except OSError:
        return ""


def _without_guard(tmp_path, **extra):
    """A run that leaves the guard out: what a user's shell would give."""
    return _trace_env(tmp_path, **dict({GUARD: None}, **extra))


def _undo_a_typed_key(tmp_path, env):
    """Type one key, undo it with Ctrl-U, save; return (the file on disk, the
    screen after the Undo)."""
    with WpeSession(str(tmp_path), SEED, env_extra=env) as w:
        w.key(TYPED)
        w.key(CTRL_U)
        screen = "\n".join(w.display())
        w.save()
        return w.text(), screen


# @scenario SC-test-seams-01
@pytest.mark.parametrize("value,reason", MALFORMED_FAULTS)
def test_a_malformed_fault_stops_the_start_and_says_why(value, reason):
    done = _run_editor({FAULT: value})
    err = done.stderr.decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, err)
    assert "%s '%s'" % (FAULT, value) in err, err
    assert reason in err, err
    assert err.count("\n") == 1, "one line per refusal:\n%s" % err


# @scenario SC-test-seams-01
def test_an_unknown_fault_name_lists_the_known_ones():
    err = _run_editor({FAULT: "gird:1"}).stderr.decode("utf-8", "replace")
    assert "known: block-move undo redo" in err and "grid" in err, err


# @scenario SC-test-seams-01
def test_a_crash_value_other_than_one_stops_the_start():
    done = _run_editor({CRASH: "2"})
    err = done.stderr.decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, err)
    assert "%s '2': the values are 1, heap, stack, nested, hang, thread and thread-stack" % CRASH \
        in err, err


# @scenario SC-test-seams-01
def test_a_refused_start_takes_nothing_of_the_screen(tmp_path):
    """The editor leaves before it takes the terminal, so the line is read on
    the shell's own screen: no alternate screen is entered."""
    with WpeSession(str(tmp_path), SEED, env_extra={FAULT: "grid:x"},
                    wait=0.5) as w:
        code = w.ended_within(REFUSAL_TIMEOUT_S, "the refused editor to end")
        raw = bytes(w.raw)
    assert code == EXIT_REFUSED, code
    assert ALT_SCREEN_ON not in raw, raw[:200]
    assert b"%s 'grid:x'" % FAULT.encode() in raw, raw[:300]


# @scenario SC-test-seams-01
def test_the_driver_sees_the_end_of_a_refused_editors_terminal(tmp_path):
    """The driver keeps the terminal's slave side open so that the refused
    editor's line is not lost, and lets it go once the editor has ended: a
    wait on that session then learns that its terminal is over (and lets its
    turns go by) instead of looking at a terminal that never ends."""
    with WpeSession(str(tmp_path), SEED, env_extra={FAULT: "grid:x"},
                    wait=0.5) as w:
        w.ended_within(REFUSAL_TIMEOUT_S, "the refused editor to end")
        assert wait_until(w, lambda: w.master_closed, REFUSAL_TIMEOUT_S,
                          what="the driver to see the end of the terminal"), \
            "the terminal of an editor that ended should read as ended"
        assert w.slave_fd is None, "the driver should let go of the slave"


# @scenario SC-test-seams-02
def test_a_stray_fault_without_the_guard_does_nothing(tmp_path):
    saved, screen = _undo_a_typed_key(tmp_path, _without_guard(tmp_path, **{FAULT: "undo:1"}))
    assert saved == SEED, "the Ctrl-U was refused: the file holds %r" % saved
    assert OUT_OF_MEMORY not in screen, screen
    assert IGNORED_FAULT in _trace(tmp_path), _trace(tmp_path)
    assert "buffer fault" not in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-test-seams-02
def test_the_same_fault_with_the_guard_refuses_the_undo(tmp_path):
    saved, screen = _undo_a_typed_key(tmp_path, _trace_env(tmp_path, **{FAULT: "undo:1"}))
    assert saved == TYPED + SEED, "the Ctrl-U was not refused: %r" % saved
    assert ARMED_UNDO in _trace(tmp_path), _trace(tmp_path)
    assert "buffer fault undo armed" in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-test-seams-01
def test_several_faults_in_one_value_are_each_armed(tmp_path):
    """The steps a test makes fail are rows of the same table, so one value may arm several, separated by commas."""
    saved, _ = _undo_a_typed_key(tmp_path, _trace_env(tmp_path, **{FAULT: "undo:1,openpty:1,seen-no-birth:1"}))
    trace = _trace(tmp_path)
    assert saved == TYPED + SEED, "the Ctrl-U was not refused: %r" % saved
    for armed in (ARMED_UNDO, "test seams on: fault openpty:1", "test seams on: fault seen-no-birth:1"):
        assert armed in trace, trace


# @scenario SC-test-seams-01
@pytest.mark.parametrize("value,reason", [
    ("undo:1,undo:2", "this fault is named twice"),
    ("undo:1,", "the value is empty"),
    ("undo:1,gird:1", "no fault is named 'gird'"),
])
def test_a_list_with_a_repeated_or_bad_fault_stops_the_start(value, reason):
    done = _run_editor({FAULT: value})
    err = done.stderr.decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, err)
    assert reason in err, err
    assert err.count("\n") == 1, "one line per refusal:\n%s" % err


# @scenario SC-test-seams-02
def test_a_guard_that_is_not_one_is_no_guard(tmp_path):
    env = _trace_env(tmp_path, **{GUARD: "yes", FAULT: "undo:1"})
    saved, screen = _undo_a_typed_key(tmp_path, env)
    assert saved == SEED, "the Ctrl-U was refused: the file holds %r" % saved
    assert GUARD_NOT_ONE in _trace(tmp_path), _trace(tmp_path)
    assert IGNORED_FAULT in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-test-seams-02
def test_a_stray_grid_fault_without_the_guard_takes_the_grid(tmp_path):
    env = _without_guard(tmp_path, **{FAULT: "grid:1"})
    with WpeSession(str(tmp_path), SEED, env_extra=env) as w:
        w.display()
    assert DRIVER_GRID in _trace(tmp_path), _trace(tmp_path)
    assert "grid kept" not in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-test-seams-02
def test_a_stray_crash_without_the_guard_does_not_crash_the_editor(tmp_path):
    env = _without_guard(tmp_path, **{CRASH: "1"})
    with WpeSession(str(tmp_path), SEED, env_extra=env) as w:
        w.display()
        assert w.alive(), "the editor died at its first wait for a key"
        w.key(ALT_X)
        assert w.ended_within(REFUSAL_TIMEOUT_S, "Alt-X to end the editor") == 0
    assert IGNORED_CRASH in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-test-seams-02
def test_a_stray_malformed_value_without_the_guard_is_not_said(tmp_path):
    """Keep-green: a user's malformed stray variable is no business of the
    editor's, so it runs and writes nothing about it."""
    env = _without_guard(tmp_path, **{FAULT: "grid:x", CRASH: "2"})
    with WpeSession(str(tmp_path), SEED, env_extra=env) as w:
        screen = "\n".join(w.display())
        assert w.alive()
        raw = bytes(w.raw)
    assert FAULT.encode() not in raw and CRASH.encode() not in raw, raw[:300]
    assert FAULT not in screen and CRASH not in screen


# @scenario SC-test-seams-03
def test_a_crash_with_the_guard_still_crashes_the_terminal_editor(tmp_path):
    """The other half of the crash pair: the same variable with the guard."""
    with WpeSession(str(tmp_path), SEED, env_extra={CRASH: "1"},
                    expect_crash=signal.SIGSEGV) as w:
        code = w.ended_within(REFUSAL_TIMEOUT_S, "the editor to crash")
        assert code == -signal.SIGSEGV, "the editor did not crash: %r" % code


# @scenario SC-test-seams-05
def test_a_fault_whose_seam_this_build_lacks_is_refused_at_start():
    if build_config.built("cairo") and build_config.built("pango"):
        pytest.skip("this build has the palette-image seam")
    done = _run_editor({FAULT: "palette-image:1"})
    err = done.stderr.decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, err)
    assert "this build has no 'palette-image'" in err, err
    assert "no Cairo with Pango" in err, err


# @scenario SC-test-seams-05
def test_the_key_queue_fault_is_refused_where_there_is_no_wayland_backend():
    if build_config.built("with-wayland"):
        pytest.skip("this build has the keyq seam")
    done = _run_editor({FAULT: "keyq:1"})
    err = done.stderr.decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, err)
    assert "this build has no 'keyq'" in err, err
    assert "no native Wayland backend" in err, err


# @scenario SC-test-seams-05
def test_a_fault_whose_seam_this_build_has_is_read():
    if not (build_config.built("cairo") and build_config.built("pango")):
        pytest.skip("this build lacks Cairo and Pango")
    done = _run_editor({FAULT: "palette-image:x"})
    err = done.stderr.decode("utf-8", "replace")
    assert done.returncode == EXIT_REFUSED, (done.returncode, err)
    assert "the count after ':'" in err, err
