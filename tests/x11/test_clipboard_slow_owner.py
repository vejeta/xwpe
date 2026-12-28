"""X11 paste from a selection owner that answers late, or never.

A Paste asks the owner of CLIPBOARD for its text and waits for the answer.
The wait is the editor's loop's (the build, the debugger and the timers are
served meanwhile), bounded to about a second, and it ends at once when the
answer comes.  The owner here is a small client built by the row: it owns
CLIPBOARD and, asked for text, waits on a named pipe the row opens when it
chooses, or never answers.

These rows are guards, not red-on-the-old-code rows: the old wait (a private
poll of the connection) and the loop's wait behave the same for a user who
only types.  The change they protect, that the wait goes through the loop
and a build's output is served during it, is pinned by tests/check-one-owner.sh
(the paste wait's allow line is gone), and the build-output-during-a-paste
case is a manual line of WAYLAND-TESTING.txt.
"""
import os

import pytest
from host_tools import needs

from conftest import launch_client
from gui_owner import OwnerTimeout, RealDelay, run_tool, wait_for, x11_build_flags

pytestmark = needs("gcc")

OWNER_C = r'''
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* usage: owner TEXT RELEASE_FIFO READY_FILE
   RELEASE_FIFO "-": never answers a request for text; else the answer waits
   for a byte on that named pipe. */
int main(int argc, char **argv)
{
 Display *d = XOpenDisplay(NULL);
 Window w;
 Atom clip, utf8, targets;
 FILE *ready;

 if (!d || argc < 4)
  return 1;
 w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 10, 10, 0, 0, 0);
 clip = XInternAtom(d, "CLIPBOARD", False);
 utf8 = XInternAtom(d, "UTF8_STRING", False);
 targets = XInternAtom(d, "TARGETS", False);
 XSetSelectionOwner(d, clip, w, CurrentTime);
 XSetSelectionOwner(d, XA_PRIMARY, w, CurrentTime);   /* no older owner is asked next */
 XSync(d, False);
 ready = fopen(argv[3], "w");
 if (ready) { fputs("ok\n", ready); fclose(ready); }
 for (;;)
 {
  XEvent ev;
  XNextEvent(d, &ev);
  if (ev.type == SelectionRequest)
  {
   XSelectionRequestEvent *r = &ev.xselectionrequest;
   XSelectionEvent n;

   memset(&n, 0, sizeof n);
   n.type = SelectionNotify; n.display = r->display; n.requestor = r->requestor;
   n.selection = r->selection; n.target = r->target; n.time = r->time;
   n.property = None;
   if (r->target == targets)
   {
    Atom list[2] = { targets, utf8 };
    XChangeProperty(d, r->requestor, r->property, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)list, 2);
    n.property = r->property;
   }
   else if (r->target == utf8)
   {
    char go;
    int fd;

    if (strcmp(argv[2], "-") == 0)
     continue;                       /* never answers */
    fd = open(argv[2], O_RDONLY);
    if (fd >= 0) { if (read(fd, &go, 1) < 0) go = 0; close(fd); }
    XChangeProperty(d, r->requestor, r->property, utf8, 8, PropModeReplace,
                    (unsigned char *)argv[1], (int)strlen(argv[1]));
    n.property = r->property;
   }
   XSendEvent(d, r->requestor, False, 0, (XEvent *)&n);
   XFlush(d);
  }
 }
}
'''

BUILD_OWNER_S = 60            # one compile of the selection owner
READY_WAIT_S = 5.0
RELEASE_WAIT_S = 5.0
LATE_ANSWER_AFTER_S = 0.4     # inside the paste's bound of about a second
NEVER = "-"
OWNER_TEXT = "SLOW_OWNER_TEXT"


def _never():
    return False


def _hold(seconds, what):
    """Let `seconds` go by, through the owner's duration API."""
    try:
        wait_for(_never, what, seconds)
    except OwnerTimeout:
        pass                 # the time went by: that is the point


def _open_release(path):
    """The write end of a release pipe once a reader has it open, or None
    while none has (the open would block for ever if the editor never asks)."""
    try:
        return os.open(path, os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return None


def _reader_waits(path):
    """The write end of the named pipe, once its reader is waiting on it;
    fails the row, instead of hanging it, when nobody ever reads it."""
    return wait_for(lambda: _open_release(path),
                    "a reader of the release pipe", RELEASE_WAIT_S)


def _let_go(fd):
    """Send the byte that frees the reader of an open release pipe."""
    try:
        os.write(fd, b"go")
    finally:
        os.close(fd)


def _build_owner(tmp_path):
    src = tmp_path / "owner.c"
    exe = tmp_path / "owner"
    src.write_text(OWNER_C)
    done = run_tool(["gcc", "-o", str(exe), str(src)] + x11_build_flags(), BUILD_OWNER_S)
    if done.returncode != 0:
        pytest.skip("cannot build the selection owner: %s"
                    % (done.stdout + done.stderr).decode()[:200])
    return str(exe)


def _start_owner(gui_owner, tmp_path, request, release):
    ready = tmp_path / "owner.ready"
    launch_client(gui_owner, tmp_path, request,
                  [_build_owner(tmp_path), OWNER_TEXT, release, str(ready)])
    wait_for(ready.exists, "the owner to take the selection", READY_WAIT_S)


def test_paste_from_a_late_owner_arrives(xwpe, gui_owner, tmp_path, request):
    """An owner that answers after a moment, inside the bound, is waited
    for: the text lands in the buffer.  The bound is the editor's and lasts
    the same on every machine, so the answer is late by real seconds, counted
    from the moment the owner was asked."""
    release = str(tmp_path / "release.fifo")
    os.mkfifo(release)
    _start_owner(gui_owner, tmp_path, request, release)
    xwpe.key("ctrl+v", delay=0)
    asked = _reader_waits(release)
    late = RealDelay(LATE_ANSWER_AFTER_S)
    wait_for(late.passed, "the owner to be late", RELEASE_WAIT_S)
    _let_go(asked)
    _hold(1.0, "the paste to take the answer")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died on a paste from a late owner"
    assert OWNER_TEXT in xwpe.saved_text(), \
        "the late owner's text was not pasted: %r" % xwpe.saved_text()[:60]


def test_paste_from_a_silent_owner_gives_up_and_the_editor_goes_on(
        xwpe, gui_owner, tmp_path, request):
    """An owner that never answers ends the wait at its bound, for the
    CLIPBOARD and then for PRIMARY: nothing is pasted, the editor is alive,
    and the next key reaches the buffer."""
    _start_owner(gui_owner, tmp_path, request, NEVER)
    xwpe.key("ctrl+v", delay=3.5)
    xwpe.key("z")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died on a paste from a silent owner"
    saved = xwpe.saved_text()
    assert OWNER_TEXT not in saved
    assert saved.startswith("z"), \
        "the key after the silent paste did not arrive: %r" % saved[:20]

