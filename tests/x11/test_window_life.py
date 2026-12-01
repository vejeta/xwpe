"""A File Manager ended under a waiting assistant task, under X11/Xft.

Twin of the File Manager row of tests/test_window_life.py (L7).  An assistant
task asked from the File Manager waits for the backend's model listing and
repaints its waiting line through the window it was asked from.  Ending the
File Manager with its own close key must let the task go, as ending a file
does: the editor goes on taking keys and, under a sanitizer build, nothing
reports a read of the ended window.

The display is the only witness here, so the row asks what a user sees: the
File Manager's panels are gone and the editor still answers a key.  A sanitizer
build ends the editor at the first report, so a dead editor is the red.
Self-skips if the X11 harness or --enable-ai is missing.
"""
import socket
import subprocess
import threading

import pytest
from conftest import XWPE_BIN, changed_pixels, wait_for

BACKLOG = 4
SERVER_TAKEN = 2            # the check's connect, then the listing it sends
TASK_WAIT_S = 20
HEARTBEAT_WATCH_S = 2.0     # several heartbeats of a waiting task
PANELS_CHANGED_PIXELS = 20000   # a File Manager opening or closing repaints this much
PROJECT_LIST_PIXELS = 5000      # the project list is smaller than the File Manager
SANITIZER_OPTIONS ="detect_leaks=0:abort_on_error=1"


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


class StalledModels(threading.Thread):
    """A loopback server that takes connections and never answers, so the
    assistant's check keeps its waiting line spinning."""

    def __init__(self):
        threading.Thread.__init__(self)
        self.daemon = True
        self.taken = 0
        self._held = []
        self._sock = socket.socket()
        self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._sock.bind(("127.0.0.1", 0))
        self._sock.listen(BACKLOG)
        self.url = "http://127.0.0.1:%d" % self._sock.getsockname()[1]

    def run(self):
        while True:
            try:
                conn, _ = self._sock.accept()
            except OSError:
                return
            self._held.append(conn)
            self.taken += 1


# One server for the module: the editor's environment is fixed when the row
# is collected, before any row runs.
SERVER = StalledModels()
SERVER.start()

TASK_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "ollama",
    "XWPE_AI_ENDPOINT": SERVER.url,
    "XWPE_AI_MODEL": "",
    "ASAN_OPTIONS": SANITIZER_OPTIONS,
}

# The project's file list needs a project and a source in the row's folder.
PROJECT_TEXT = "CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n"
PROJECT_ENV = dict(TASK_ENV)
PROJECT_ENV["XWPE_TEST_ALSO"] = {"demo.prj": PROJECT_TEXT,
                                 "main.c": "int main(void){return 0;}\n"}


def open_file_manager(xwpe):
    """F3: the File Manager comes to the front."""
    xwpe.key("F3", delay=1.0)


def open_project_list(xwpe):
    """Alt-P p, Enter, Enter: the project's file list comes to the front."""
    xwpe.key("alt+p", delay=0.6)
    xwpe.key("p", delay=0.8)
    xwpe.key("Return", delay=1.0)
    xwpe.key("Return", delay=1.0)


def end_under_a_waiting_task(xwpe, open_window, close_key):
    """Open a window, start an assistant task from it, end the window with
    its own close key and watch several heartbeats.  Return the screen before
    and after the close."""
    editor = xwpe.screenshot()
    open_window(xwpe)
    opened = xwpe.screenshot()
    assert changed_pixels(editor, opened) > PROJECT_LIST_PIXELS, \
        "the window did not open"
    wanted = SERVER.taken + SERVER_TAKEN
    xwpe.key("alt+g", delay=0.6)                 # the assistant's prefix
    xwpe.key("a", delay=1.0)                     # a task, from that window
    wait_for(lambda: SERVER.taken >= wanted,
             "the task's model listing to be out on the wire", TASK_WAIT_S)
    xwpe.key(close_key, delay=1.0)
    xwpe.key("shift", delay=HEARTBEAT_WATCH_S)   # a key that changes nothing, then several heartbeats
    assert xwpe.proc.poll() is None, \
        "the editor died when the window ended under the waiting task"
    return opened, xwpe.screenshot()


# @scenario SC-window-lifetime-L7
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [TASK_ENV], indirect=True)
def test_a_file_manager_ended_under_a_waiting_assistant_task(xwpe):
    """The File Manager is ended with its own close key while an assistant
    task asked from it waits: the File Manager is gone and the editor, which
    took the task's heartbeats through that window, is still alive and still
    paints."""
    opened, closed = end_under_a_waiting_task(xwpe, open_file_manager, "Escape")
    assert changed_pixels(opened, closed) > PANELS_CHANGED_PIXELS, \
        "the File Manager is still on the screen after its close key"


# @scenario SC-window-lifetime-L7
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [PROJECT_ENV], indirect=True)
def test_a_project_list_ended_under_a_waiting_assistant_task(xwpe):
    """The project's file list is ended with Ctrl-W while an assistant task
    asked from it waits: the editor is still alive and the list is gone."""
    opened, closed = end_under_a_waiting_task(xwpe, open_project_list, "ctrl+w")
    assert changed_pixels(opened, closed) > PROJECT_LIST_PIXELS, \
        "the project list is still on the screen after its close key"
