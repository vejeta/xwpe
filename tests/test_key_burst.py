"""Keys typed faster than the editor reads them are all kept, in a terminal.

The terminal twin of tests/x11/test_key_burst.py and
tests/wayland/test_key_burst.py, and the parity control of the Wayland key
queue: the terminal keeps what is typed in the pty's own buffer, so a burst
written while the editor is busy is all there when it reads.  This row is
green on the tree before the Wayland key queue and after it.

The editor is stopped through the owner's watch on its exact pid, 200 bytes
are written to its terminal as 40 numbered lines (a carriage return ends each
line), the editor is continued, and the saved file is asserted whole.  The
release is in a `finally`, so a row that fails while the editor is held never
leaves it stopped.
"""
import contextlib
import os
import signal

from wpe_driver import WpeSession

LINES = 40


@contextlib.contextmanager
def _held(session):
    """The editor stopped for the body, and continued however the body ends."""
    session.owned.watch.signal(signal.SIGSTOP)
    try:
        yield
    finally:
        session.owned.watch.signal(signal.SIGCONT)


def _typed_text():
    """The 40 lines, and the empty line the cursor ends on, which the editor
    saves as a last line break."""
    return "".join("k%02dx\n" % i for i in range(LINES)) + "\n"


def test_a_burst_written_while_the_editor_is_stopped_is_all_kept(tmp_path):
    """Stop the editor, write 200 bytes, continue it, save: the file is the
    40 typed lines, every key once and in order."""
    burst = "".join("k%02dx\r" % i for i in range(LINES))
    with WpeSession(str(tmp_path), "", filename="t.c") as s:
        with _held(s):
            os.write(s.input_fd, burst.encode())
        s.save()
        disk = s.text()
    assert disk == _typed_text(), "the editor kept %d of %d bytes; file %r" % (
        len(disk), len(burst), disk[:120])
