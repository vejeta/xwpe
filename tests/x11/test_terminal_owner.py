"""A graphical editor writes nothing to the terminal it was started from.

xwpe started from a shell has that shell's terminal as its standard streams
but draws in its own window, so the terminal was never the editor's: nothing
it does, and nothing it does when it ends, may reach it.  The rows start xwpe
with its standard streams on a pty and read every byte written there:

- the Options box opened and closed (its close used to switch the terminal's
  mouse reporting on);
- the end by SIGTERM, which used to finish with a full terminal reset;
- the end by Alt-X, the same.

The Wayland twin (tests/wayland/test_terminal_owner.py) runs the same body.
"""
import os
import select
import signal

import pytest

import gui_owner as owner_api
from conftest import wait_for

PTY = {"XWPE_TEST_PTY": True}
# An editor that starts with an empty window and reports its own state, which
# is what gui_owner.seed_text waits on.
STATE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}
EXIT_DEADLINE_S = 10
EXIT_POLL_S = 0.1
QUIET_LOOKS = 6            # looks with no byte, 0.3 s: the editor has said it all
QUIET_POLL_S = 0.05
DRAIN_DEADLINE_S = 30      # an editor that never stops writing is a failure
TYPED = "hello terminal"
CANARY = b"terminal-canary\n"
CANARY_ECHO = b"terminal-canary\r\n"     # what the line discipline echoes


def _take_what_is_there(fd):
    """The bytes the terminal holds now, b"" when none, None once it is shut."""
    if not select.select([fd], [], [], 0)[0]:
        return b""
    try:
        chunk = os.read(fd, 65536)
    except OSError:
        return None
    return chunk if chunk else None


def written_to_the_terminal(xwpe):
    """Every byte the editor has written to its standard streams so far: what
    the terminal holds once QUIET_LOOKS looks in a row found nothing new."""
    got = []
    empty_looks = [0]

    def quiet():
        chunk = _take_what_is_there(xwpe.pty_master)
        if chunk is None:
            return True
        if chunk:
            got.append(chunk)
            empty_looks[0] = 0
            return False
        empty_looks[0] += 1
        return empty_looks[0] >= QUIET_LOOKS

    wait_for(quiet, "the terminal to go quiet", DRAIN_DEADLINE_S,
             poll=QUIET_POLL_S)
    return b"".join(got)


def plant_the_canary(xwpe):
    """Type CANARY on the terminal's keyboard side before the row begins.  The
    line discipline echoes it back to the reading side, so a read that really
    reads the terminal finds it, and a read that returns nothing at once does
    not: a silent terminal then proves something."""
    os.write(xwpe.pty_master, CANARY)


def what_the_editor_wrote(xwpe, said=b""):
    """The bytes the editor wrote to the terminal, with the canary's echo and
    the sentence @said (what it is expected to say there) taken out.  Fails
    when either is missing, because then the read did not read the terminal."""
    raw = written_to_the_terminal(xwpe)
    assert CANARY_ECHO in raw, \
        "the read of the terminal never saw the canary's echo: %r" % raw[:200]
    assert said in raw, \
        "the terminal never held what the editor says there (%r): %r" \
        % (said, raw[:200])
    return raw.replace(CANARY_ECHO, b"").replace(said, b"")


def wait_for_the_end(xwpe):
    """The editor has ended; the wait fails, naming the deadline, when not."""
    wait_for(lambda: xwpe.proc.poll() is not None,
             "the editor to end after it was asked to", EXIT_DEADLINE_S,
             poll=EXIT_POLL_S)


# @scenario SC-term-11
@pytest.mark.parametrize("xwpe", [PTY], indirect=True)
def test_options_open_and_close_write_nothing_to_the_terminal(xwpe):
    """Alt-O, Editor, Esc: the box closes and the editor's mouse queue is
    emptied; no mouse mode, pointer shape or screen switch goes to the
    terminal that launched the editor."""
    plant_the_canary(xwpe)
    xwpe.key("alt+o", delay=0.7)
    xwpe.key("e", delay=1.0)
    xwpe.key("Escape", delay=1.0)
    written = what_the_editor_wrote(xwpe)
    assert written == b"", \
        "the Options box wrote %d bytes to the launching terminal:\n%r" \
        % (len(written), written[:200])


# @scenario SC-term-11
@pytest.mark.parametrize("xwpe", [dict(PTY, **STATE_ROW)], indirect=True)
def test_sigterm_writes_nothing_to_the_terminal(xwpe):
    """SIGTERM after an Options box was opened and closed: the unsaved work
    goes to the .ESV file and the launching terminal gets no byte, not even
    a reset."""
    owner_api.seed_text(xwpe, TYPED)
    plant_the_canary(xwpe)
    xwpe.key("alt+o", delay=0.7)
    xwpe.key("e", delay=1.0)
    xwpe.key("Escape", delay=1.0)
    os.kill(xwpe.proc.pid, signal.SIGTERM)
    wait_for_the_end(xwpe)
    saved = xwpe.srcfile + ".ESV"
    # The one line the editor does say, to tell where the work went, is a
    # message for the user's shell, not a terminal control.  It names the
    # .ESV by its full path, which still finds the file from a shell in
    # another folder (we_unix.c e_err_save_report).
    report = ("File %s saved!\r\n" % os.path.abspath(saved)).encode()
    written = what_the_editor_wrote(xwpe, said=report)
    assert written == b"", \
        "SIGTERM wrote %d bytes to the launching terminal:\n%r" \
        % (len(written), written[:200])
    assert os.path.exists(saved), "the unsaved work was not written to an .ESV"


# @scenario SC-term-11
@pytest.mark.parametrize("xwpe", [PTY], indirect=True)
def test_alt_x_writes_nothing_to_the_terminal(xwpe):
    """Alt-X after an Options box was opened and closed: the editor ends and
    the launching terminal gets no byte, not even a reset."""
    plant_the_canary(xwpe)
    xwpe.key("alt+o", delay=0.7)
    xwpe.key("e", delay=1.0)
    xwpe.key("Escape", delay=1.0)
    xwpe.key("alt+x", delay=1.0)
    wait_for_the_end(xwpe)
    written = what_the_editor_wrote(xwpe)
    assert written == b"", \
        "Alt-X wrote %d bytes to the launching terminal:\n%r" \
        % (len(written), written[:200])
