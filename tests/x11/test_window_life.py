"""Window-lifetime rows under X11/Xft.

Twins of the L6 and File Manager L7 rows of tests/test_window_life.py.  An assistant
task asked from the editor window waits for the backend's model listing and
repaints its waiting line through that window.  A File Manager or project list
opened over it and ended with its own close key leaves the task running: the
editor goes on taking keys, the task is not dropped and, under a sanitizer
build, nothing reports a read of an ended window.

The display is the only witness here, so the row asks what a user sees: the
File Manager's panels are gone and the editor still answers a key.  A sanitizer
build ends the editor at the first report, so a dead editor is the red.
Self-skips if the X11 harness or --enable-ai is missing.
"""
import atexit
import os
import shutil
import socket
import tempfile
import threading

import pytest
from build_config import requires_gui
from conftest import changed_pixels, wait_for
from host_tools import needs

BACKLOG = 4
SERVER_TAKEN = 2            # the check's connect, then the listing it sends
TASK_WAIT_S = 20
HEARTBEAT_WATCH_S = 2.0     # several heartbeats of a waiting task
PANELS_CHANGED_PIXELS = 20000   # a File Manager opening or closing repaints this much
PROJECT_LIST_PIXELS = 5000      # the project list is smaller than the File Manager
SANITIZER_OPTIONS ="detect_leaks=0:abort_on_error=1"
SOURCE = "int main(void){return 0;}\n"
L6_ENV = {"XWPE_TEST_SOURCE": SOURCE, "ASAN_OPTIONS": SANITIZER_OPTIONS}
WATCH_ENV = dict(L6_ENV, XWPE_TEST_SOURCE=(
    "#include <unistd.h>\n"
    "int main(void)\n"
    "{\n"
    "  long n = 0;\n"
    "  for (;;) {\n"
    "    n++;\n"
    "    n++;\n"
    "  }\n"
    "}\n"))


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

TRACE_DIR = tempfile.mkdtemp(prefix="wl-trace-")
AI_TRACE = os.path.join(TRACE_DIR, "ai.trace")
atexit.register(shutil.rmtree, TRACE_DIR, True)

TASK_ENV = {
    "XWPE_AI_TRACE": AI_TRACE,
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "ollama",
    "XWPE_AI_ENDPOINT": SERVER.url,
    "XWPE_AI_MODEL": "",
    "ASAN_OPTIONS": SANITIZER_OPTIONS,
    "XWPE_TEST_STREAMING": True,     # the waiting task repaints its line on purpose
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


def task_was_dropped():
    """The editor's trace says it dropped a task because its window ended."""
    try:
        with open(AI_TRACE) as trace:
            return "target gone" in trace.read()
    except OSError:
        return False


def end_over_a_waiting_task(xwpe, open_window, close_key):
    """Start an assistant task from the editor window, open a window over it,
    end that window with its own close key and watch several heartbeats.
    Return the screen before and after the close.  The assistant is asked only
    from an editor window: Alt-A is the File Manager's and the project list's
    own key."""
    wanted = SERVER.taken + SERVER_TAKEN
    xwpe.key("alt+a", delay=0.6)                 # the assistant's prefix
    xwpe.key("a", delay=1.0)                     # a task, from the editor window
    wait_for(lambda: SERVER.taken >= wanted,
             "the task's model listing to be out on the wire", TASK_WAIT_S)
    editor = xwpe.screenshot()
    open_window(xwpe)
    opened = xwpe.screenshot()
    assert changed_pixels(editor, opened) > PROJECT_LIST_PIXELS, \
        "the window did not open"
    xwpe.key(close_key, delay=1.0)
    xwpe.key("shift", delay=HEARTBEAT_WATCH_S)   # a key that changes nothing, then several heartbeats
    assert xwpe.proc.poll() is None, \
        "the editor died when the window ended over the waiting task"
    assert not task_was_dropped(), \
        "the waiting task was dropped when a window it was not asked from ended"
    return opened, xwpe.screenshot()


# @scenario SC-window-lifetime-L7
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [TASK_ENV], indirect=True)
def test_a_file_manager_ended_over_a_waiting_assistant_task(xwpe):
    """The File Manager is opened over an editor window whose assistant task
    waits, then ended with its own close key: the File Manager is gone and the
    editor, which took the task's heartbeats, is still alive, still paints and
    still holds the task."""
    opened, closed = end_over_a_waiting_task(xwpe, open_file_manager, "Escape")
    assert changed_pixels(opened, closed) > PANELS_CHANGED_PIXELS, \
        "the File Manager is still on the screen after its close key"


# @scenario SC-window-lifetime-L7
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [PROJECT_ENV], indirect=True)
def test_a_project_list_ended_over_a_waiting_assistant_task(xwpe):
    """The project's file list is opened over an editor window whose assistant
    task waits, then ended with Ctrl-W: the editor is still alive, still holds
    the task, and the list is gone."""
    opened, closed = end_over_a_waiting_task(xwpe, open_project_list, "ctrl+w")
    assert changed_pixels(opened, closed) > PROJECT_LIST_PIXELS, \
        "the project list is still on the screen after its close key"


# @scenario SC-window-lifetime-L6
@needs("gcc")
@pytest.mark.parametrize("xwpe", [L6_ENV], indirect=True)
def test_make_replaces_the_messages_window_on_top(xwpe, tmp_path):
    """A second F9 with Messages on top leaves the editor alive and the
    source beneath it whole."""
    xwpe.key("F9", delay=0.5)
    wait_for(lambda: (tmp_path / "t.e").exists(), "the first build", 20)
    xwpe.key("F9", delay=2.0)
    assert xwpe.proc.poll() is None, "xwpe died replacing Messages"
    xwpe.key("alt+1", delay=0.8)
    xwpe.save()
    assert xwpe.saved_text() == SOURCE


# @scenario SC-window-lifetime-L6
@needs("gcc", "gdb")
@pytest.mark.parametrize("xwpe", [WATCH_ENV], indirect=True)
def test_remove_all_watches_from_the_watches_window(xwpe):
    """Remove All from Watches closes that window and the editor goes on."""
    for _ in range(4):
        xwpe.key("Down", delay=0.1)
    xwpe.key("ctrl+g", "b", delay=0.4)
    xwpe.key("ctrl+g", "r", delay=1.5)
    xwpe.key("ctrl+g", "w", delay=0.8)
    xwpe.type("n")
    xwpe.key("Return", delay=1.0)
    opened = xwpe.screenshot()
    xwpe.key("ctrl+g", "a", delay=1.0)
    closed = xwpe.screenshot()
    assert xwpe.proc.poll() is None, "xwpe died removing watches from Watches"
    assert changed_pixels(opened, closed) > PROJECT_LIST_PIXELS, \
        "Remove All left the Watches window on the screen"
    xwpe.menu("d", "q", delay=0.5)


# @scenario SC-window-lifetime-L6
@pytest.mark.parametrize("xwpe", [L6_ENV], indirect=True)
def test_clear_desktop_escape_keeps_the_unsaved_window_whole(xwpe):
    """Escape at Clear Desktop's save question keeps the edit and its window."""
    xwpe.type("Q")
    xwpe.esc_menu("numbersign", "c", delay=0.8)
    xwpe.key("Escape", delay=0.8)
    assert xwpe.proc.poll() is None, "xwpe died when Clear Desktop was refused"
    xwpe.save()
    assert xwpe.saved_text() == "Q" + SOURCE
