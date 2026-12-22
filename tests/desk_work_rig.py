"""The fifo and the trace the desk-work rows share (terminal, X11, Wayland).

The editor holds a fifo (XWPE_UI_HOLD=desk-work-quiet=<fifo>) and asks the work
its fault names (XWPE_TEST_FAULT=desk-work:N, see we_testseam.h) when a row
writes to it, so no clock decides the moment.
"""
import os

import gui_owner


class Desk:
    """The fifo that asks the work and the trace, beside the row's folder."""

    def __init__(self, tmp_path):
        self.fifo = str(tmp_path.parent / (tmp_path.name + ".desk"))
        self.trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
        os.mkfifo(self.fifo)

    def env(self, work):
        """The editor's variables for the work N."""
        return {"XWPE_UI_TRACE": self.trace,
                "XWPE_UI_HOLD": "desk-work-quiet=%s" % self.fifo,
                "XWPE_TEST_FAULT": "desk-work:%d" % work}

    def ask(self):
        """Write to the fifo: the editor asks the work from its loop."""
        fd = os.open(self.fifo, os.O_RDWR)
        try:
            os.write(fd, b"x")
        finally:
            os.close(fd)

    def text(self):
        return gui_owner.trace_text(self.trace)
