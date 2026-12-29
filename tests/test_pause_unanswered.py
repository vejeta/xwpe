"""A debug adapter that does not answer a Pause: the row says so and names
the key that ends the session, and that key ends it."""

import os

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
LATE_WORDS = "has not answered the Pause yet"
START_S = 60
SAID_S = 10
END_S = 30


def _shown(w, words):
    return words in "\n".join(w.display(drain=0.1))


def _wait_shown(w, words, timeout):
    there = lambda: _shown(w, words)
    return wait_until(w, there, timeout) or there()


@needs("rustc", "gdb")
def test_a_pause_nobody_answers_is_said_and_quit_ends_the_session(tmp_path):
    env = {"XWPE_DAP_ADAPTER": "gdb",
           "PATH": STUBS + os.pathsep + os.environ.get("PATH", "")}
    log = tmp_path / "gdb-dap-no-pause.log"
    up = tmp_path / "program-is-up"
    with WpeSession(str(tmp_path), SPIN % up, filename="main.rs",
                    env_extra=env, wait=1.5) as w:
        w.key(CTRL_G, "r", delay=1.0)     # the start stops at main
        at_main = lambda: w.mark_line() is not None
        assert wait_until(w, at_main, START_S) or at_main(), \
            "\n".join(w.display())
        w.key(CTRL_G, "r", delay=1.0)
        assert wait_until(w, up.exists, SAID_S) or up.exists(), \
            "\n".join(w.display())
        w.key(CTRL_G, "i", delay=0.3)
        assert wait_until(w, lambda: log.exists(), SAID_S) or log.exists(), \
            "no pause reached the adapter:\n%s" % "\n".join(w.display())
        assert _wait_shown(w, LATE_WORDS, SAID_S), \
            "the row should say the Pause is not answered:\n%s" \
            % "\n".join(w.display())
        assert _shown(w, "^F2 Quit ends the session")
        w.key(CTRL_F2, delay=0.8)
        assert _wait_shown(w, "Quit Debugger ?", SAID_S), \
            "\n".join(w.display())
        w.key("y", delay=1.0)
        assert _wait_shown(w, "End of Debugging", END_S), \
            "Ctrl-F2 should end the session:\n%s" % "\n".join(w.display())
        assert w.alive()
