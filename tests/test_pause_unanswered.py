"""A debug adapter that does not stop the program at a Pause: one that lost the
Pause is asked again by the editor, and one that stays silent is said, with the
key that ends the session, and that key ends it."""

import os

import pytest

from host_tools import needs
from wpe_driver import WpeSession, wait_until

CTRL_G = "\x07"
CTRL_F2 = "\x1b[1;5Q"
STUBS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stubs",
                     "gdb-dap-no-pause")
SPIN = ("fn main() {\n"
        "    std::fs::write(\"%s\", \"\").unwrap();\n"
        "    loop {\n"
        "        std::thread::park();\n"
        "    }\n"
        "}\n")
LOOP_LINES = (3, 4, 5)
# It waits until the file `open` is there, meets a breakpoint, and runs for good.
MEETS = ("use std::fs::write;\n"
         "use std::path::Path;\n"
         "fn main() {\n"
         "    write(\"%s\", \"\").unwrap();\n"
         "    while !Path::new(\"open\").exists() {\n"
         "        std::thread::sleep(std::time::Duration::from_millis(5));\n"
         "    }\n"
         "    write(\"met\", \"\").unwrap();\n"
         "    write(\"went-on\", \"\").unwrap();\n"
         "    loop {\n"
         "        std::thread::park();\n"
         "    }\n"
         "}\n")
MEETS_BREAK = 8
F8 = "\x1b[19~"
CTRL_HOME = "\x1b[1;5H"
DOWN = "\x1b[B"
SIGNAL_WORDS = "received signal"
LATE_WORDS = "has not answered the Pause yet"
LOST_WORDS = "has not stopped at the Pause yet"
MORE_THAN_HE_WAITS = "1000"
START_S = 60
SAID_S = 10
END_S = 30


def _shown(w, words):
    return words in "\n".join(w.display(drain=0.1))


def _wait_shown(w, words, timeout):
    there = lambda: _shown(w, words)
    return wait_until(w, there, timeout) or there()


def _session(tmp_path, source=SPIN, **stub_env):
    """The program under the stand-in gdb."""
    env = {"XWPE_DAP_ADAPTER": "gdb",
           "PATH": STUBS + os.pathsep + os.environ.get("PATH", ""), **stub_env}
    return WpeSession(str(tmp_path), source.replace("%s", str(tmp_path / "program-is-up")),
                      filename="main.rs", env_extra=env, wait=1.5)


def _run_and_pause(w, tmp_path, break_at=None):
    """The program runs in its loop, and one Pause has reached the adapter.  A
    breakpoint on the line @break_at is set at the stop at main."""
    log = tmp_path / "gdb-dap-no-pause.log"
    up = tmp_path / "program-is-up"
    w.key(CTRL_G, "r", delay=1.0)     # the start stops at main
    at_main = lambda: w.mark_line() is not None
    assert wait_until(w, at_main, START_S) or at_main(), \
        "\n".join(w.display())
    if break_at:
        for key in [CTRL_HOME] + [DOWN] * (break_at - 1):
            w.key(key, delay=0.05)
        w.key(CTRL_G, "b", delay=0.5)
    w.key(CTRL_G, "r", delay=1.0)
    assert wait_until(w, up.exists, SAID_S) or up.exists(), \
        "\n".join(w.display())
    w.key(CTRL_G, "i", delay=0.3)
    assert wait_until(w, log.exists, SAID_S) or log.exists(), \
        "no pause reached the adapter:\n%s" % "\n".join(w.display())
    return log


def _quit_ends_the_session(w):
    assert _shown(w, "^F2 Quit ends the session")
    w.key(CTRL_F2, delay=0.8)
    assert _wait_shown(w, "Quit Debugger ?", SAID_S), \
        "\n".join(w.display())
    w.key("y", delay=1.0)
    assert _wait_shown(w, "End of Debugging", END_S), \
        "Ctrl-F2 should end the session:\n%s" % "\n".join(w.display())
    assert w.alive()


@needs("rustc", "gdb")
def test_a_pause_nobody_answers_is_said_and_quit_ends_the_session(tmp_path):
    with _session(tmp_path) as w:
        log = _run_and_pause(w, tmp_path)
        assert _wait_shown(w, LATE_WORDS, SAID_S), \
            "the row should say the Pause is not answered:\n%s" \
            % "\n".join(w.display())
        assert log.read_text().split("\n")[:-1] == ["DEAF pause"], \
            "a silent adapter is not asked again and again"
        _quit_ends_the_session(w)


@pytest.mark.parametrize("stub", ["XWPE_STUB_LOSES", "XWPE_STUB_REFUSES"], ids=["lost", "refused"])
@needs("rustc", "gdb")
def test_a_pause_the_adapter_lost_is_asked_again_for_him(tmp_path, stub):
    """One press: the adapter answers two pauses that stop nothing, and the
    editor asks until the program stands on a line of his."""
    with _session(tmp_path, **{stub: "2"}) as w:
        log = _run_and_pause(w, tmp_path)
        assert _wait_shown(w, " Paused", SAID_S), \
            "one press should stop the program:\n%s" % "\n".join(w.display())
        assert w.mark_line() in LOOP_LINES, "\n".join(w.display())
        assert len(log.read_text().split()) == 2, log.read_text()


def _pause_meets_the_breakpoint(w, tmp_path):
    """Pause went out as the program came to its breakpoint: it stands there, and
    the interrupt is still to come."""
    log = _run_and_pause(w, tmp_path, break_at=MEETS_BREAK)
    at_break = lambda: w.mark_line() == MEETS_BREAK
    assert wait_until(w, at_break, SAID_S) or at_break(), "\n".join(w.display())
    assert log.read_text().split() == ["CROSSES"], log.read_text()
    return log


@needs("rustc", "gdb")
def test_a_run_after_a_pause_that_met_a_breakpoint_is_not_stopped(tmp_path):
    """gdb kept the interrupt of the Pause: the Run he makes from the breakpoint
    goes on, and a Pause of his own stops it."""
    with _session(tmp_path, MEETS, XWPE_STUB_CROSSES=str(tmp_path / "open")) as w:
        log = _pause_meets_the_breakpoint(w, tmp_path)
        w.key(CTRL_G, "r", delay=0.5)
        went_on = (tmp_path / "went-on").exists
        assert wait_until(w, went_on, SAID_S) or went_on(), \
            "the program he let go on was stopped:\n%s" % "\n".join(w.display())
        assert log.read_text().split() == ["CROSSES", "KEPT"], log.read_text()
        assert not _shown(w, SIGNAL_WORDS), "\n".join(w.display())
        assert w.mark_line() is None, "\n".join(w.display())
        w.key(CTRL_G, "i", delay=0.3)
        assert _wait_shown(w, " Paused", SAID_S), "\n".join(w.display())


@needs("rustc", "gdb")
def test_a_step_after_a_pause_that_met_a_breakpoint_ends_on_its_line(tmp_path):
    with _session(tmp_path, MEETS, XWPE_STUB_CROSSES=str(tmp_path / "open")) as w:
        log = _pause_meets_the_breakpoint(w, tmp_path)
        w.key(F8, delay=0.5)
        at_next = lambda: w.mark_line() == MEETS_BREAK + 1
        assert wait_until(w, at_next, SAID_S) or at_next(), "\n".join(w.display())
        assert log.read_text().split() == ["CROSSES", "KEPT"], log.read_text()
        assert not _shown(w, SIGNAL_WORDS), "\n".join(w.display())
        assert not (tmp_path / "went-on").exists(), "the step ran on"


@needs("rustc", "gdb")
def test_a_pause_that_never_stops_the_program_is_said(tmp_path):
    with _session(tmp_path, XWPE_STUB_LOSES=MORE_THAN_HE_WAITS) as w:
        _run_and_pause(w, tmp_path)
        assert _wait_shown(w, LOST_WORDS, SAID_S), \
            "the row should say the program has not stopped:\n%s" \
            % "\n".join(w.display())
        _quit_ends_the_session(w)
