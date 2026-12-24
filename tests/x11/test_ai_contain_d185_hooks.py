"""The user's hooks at `c` under the X11/Xft backend: the waiting box, its Esc, its limit.

Backend parity for the box the editor waits for the hooks in: Esc stops a hook that never ends, a key
typed meanwhile is ignored, and the box closes by itself when the hooks end.  The same module runs under
the native Wayland backend through tests/wayland/test_ai_contain_d185_hooks.py.  Self-skips if the X11
harness or --enable-ai is missing.
"""
import os
import pathlib
import subprocess
import time

import pytest
import gui_owner
import host_git
from build_config import requires_gui
from conftest import wait_for

# The trace is outside the workspace: a file the editor writes in it while the hooks run would be seen
# by the hooks' copy as a change of their own.
TRACE = os.path.join(os.environ.get("TMPDIR", "/var/tmp"), "xwpe-d185-hooks-%d.trace" % os.getpid())
IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": TRACE,
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c && echo ok@@TURN@@DONE ran it"}
ENV.update(IDENT)
UI_TRACE = TRACE + ".ui"
ENV["XWPE_UI_TRACE"] = UI_TRACE
HANG = "#!/bin/sh\nexec tail -f /dev/null\n"      # stays until it is stopped, with no clock
# SLOW must scale with XWPE_TEST_WAIT_SCALE the same way row delays do
# (base 3 s * scale, at least 3 s) so the hooks box is still up when
# the row's scaled key delay fires.
_SLOW_SLEEP_S = max(3, int(3 * gui_owner.wait_scale()))
SLOW = "#!/bin/sh\nsleep %d\n" % _SLOW_SLEEP_S


def _git(folder, *args):
    """Run git in @folder as the row's author, with its own home, and return what it printed."""
    return host_git.run(["-C", str(folder), *args], home=folder.parent / "hosthome",
                        extra=IDENT, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout


def _trace(folder):
    """The editor's trace so far, or nothing."""
    p = pathlib.Path(TRACE)
    return p.read_text() if p.exists() else ""


def _settled(folder):
    """How many reviews have asked their question."""
    return _trace(folder).count("changeset review settled")


def _repo_with_hook(xwpe, hook):
    """The row's repository with @hook as its pre-commit; the review is opened and settled."""
    folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
    for name in (TRACE, UI_TRACE):
        pathlib.Path(name).unlink(missing_ok=True)       # one trace for the module: a row reads only its own editor's lines
    (folder.parent / "hosthome").mkdir(exist_ok=True)
    _git(folder, "init", "-q")
    (folder / ".husky").mkdir()
    (folder / ".husky" / "pre-commit").write_text(hook)
    (folder / ".husky" / "pre-commit").chmod(0o755)
    _git(folder, "add", "t.c", ".husky")        # not xwpe.log: the harness writes it while the row runs
    _git(folder, "commit", "-q", "--no-verify", "-m", "seed")
    _git(folder, "config", "core.hooksPath", ".husky")
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    gui_owner.go_to_the_review(xwpe, lambda: _trace(folder), 60)
    return folder


def _start_commit(xwpe, folder):
    """c, then Enter on the default message, and wait for the hooks' box."""
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=1.5)
    wait_for(lambda: gui_owner.box_open_line(gui_owner.HOOKS_BOX) in _trace(folder), "the hooks' box", 60)


# @scenario SC-ai-contain-d185-h-esc-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_esc_stops_a_hanging_hook_under_x11(xwpe):
    folder = _repo_with_hook(xwpe, HANG)
    head = _git(folder, "rev-parse", "HEAD").strip()
    _start_commit(xwpe, folder)
    xwpe.key("x", delay=0.4)                      # no answer of the box: kept for his window
    xwpe.key("Escape", delay=1.0)
    wait_for(lambda: "changeset hooks stopped" in _trace(folder), "the hooks stopped", 30)
    assert "changeset hooks wait ignored=0" in _trace(folder), "a key typed under the box was dropped"
    assert _git(folder, "rev-parse", "HEAD").strip() == head


# @scenario SC-ai-contain-d185-h-closes-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_the_box_closes_when_the_hooks_end_under_x11(xwpe):
    folder = _repo_with_hook(xwpe, SLOW)
    _start_commit(xwpe, folder)
    wait_for(lambda: "changeset commit verify same" in _trace(folder), "the commit", 60)
    assert _git(folder, "show", "HEAD:t.c") == "int x;\n"


# @scenario SC-ai-contain-d185-h-key-ignored-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_a_key_typed_during_the_hooks_is_ignored_under_x11(xwpe):
    """An x typed in the box is kept for his window, not dropped, and the hooks end by themselves: the commit and
    the file on disk hold what the review showed."""
    folder = _repo_with_hook(xwpe, "#!/bin/sh\nsleep 6\n")
    _start_commit(xwpe, folder)
    xwpe.key("x", delay=0.4)
    wait_for(lambda: "changeset commit verify same" in _trace(folder), "the commit", 60)
    assert "changeset hooks wait ignored=0" in _trace(folder), _trace(folder)[-600:]
    assert _git(folder, "show", "HEAD:t.c") == "int x;\n"
    assert "x" not in (folder / "t.c").read_text().replace("int x;", "")


# @scenario SC-ai-contain-d185-h-resize-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_a_resize_during_the_hooks_is_taken_and_esc_still_stops_them_under_x11(xwpe):
    """The window is made smaller and larger while the box is up.  A display's size noted while the editor
    waits for something else is taken by its key reader, where nothing is being drawn (we_xterm.c), so the
    box keeps the grid it was painted for while the hooks run; the editor stays up, Esc still stops the
    hooks, and the new size is taken at once after, the panes laid out for it."""
    folder = _repo_with_hook(xwpe, HANG)
    win = getattr(xwpe, "win", None) or xwpe.wid
    door = xwpe.door             # the session's own door, which is all tests/x11/test_box_layout.py's _door answers
    if hasattr(xwpe, "win"):
        # The harness's window manager keeps an application window full-screen; a window it does not
        # manage keeps the size it is given, as for a user.
        door.tool("set_window", "--overrideredirect", "1", win)
        door.tool("windowunmap", "--sync", win)
        door.tool("windowmap", "--sync", win)
        time.sleep(1.5)
        xwpe.focus()
    _start_commit(xwpe, folder)
    reflows = _trace(folder).count("pane reflow")
    for width in (640, 1000):
        door.resize(win, width, int(width * 0.75))
        time.sleep(1.5)
        assert xwpe.proc.poll() is None, "the editor ended in the resize during the hooks"
    xwpe.key("Escape", delay=1.0)
    wait_for(lambda: "changeset hooks stopped" in _trace(folder), "the hooks stopped", 30)
    wait_for(lambda: _trace(folder).count("pane reflow") > reflows, "the new size taken after the hooks", 30)
    assert xwpe.proc.poll() is None


# @scenario SC-ai-contain-d185-h-covered-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_a_window_covered_during_the_hooks_is_drawn_again(xwpe, request, tmp_path):
    """Another window covers the editor's and goes away while the hooks run: the box and the text under it
    are drawn again before the hooks end.  X11 only: a Wayland compositor keeps the committed buffer, so an
    uncovered window never asks for its picture again.

    Limit (rule 21): the editor's display wait also answers an Expose by itself, so dropping the serve of
    ai_wait_serve leaves this row green; it guards that the window is drawn again, whichever owner
    does it."""
    if not hasattr(xwpe, "win"):
        pytest.skip("a Wayland compositor keeps the buffer the editor committed")
    import conftest
    folder = _repo_with_hook(xwpe, HANG)
    _start_commit(xwpe, folder)
    corner = (0, 0, 480, 160)
    reference = xwpe.screenshot().crop(corner)
    conftest.launch_client(request.getfixturevalue("gui_owner"), tmp_path, request, ["xlogo"])
    time.sleep(1.5)
    assert conftest.changed_pixels(reference, xwpe.screenshot().crop(corner)) > 200, "the cover did not cover"
    door = xwpe.door             # the session's own door, as in the resize row
    for win in door.window_ids("--class", "XLogo"):
        door.tool("windowunmap", win)
    time.sleep(1.5)
    assert conftest.changed_pixels(reference, xwpe.screenshot().crop(corner)) < 200, "the window was not drawn again"
    xwpe.key("Escape", delay=1.0)
    wait_for(lambda: "changeset hooks stopped" in _trace(folder), "the hooks stopped", 30)


LEAVE_END_S = 30      # the most the editor takes to stop the hooks and ask
AFTER_HIS_ANSWER_S = 5     # the review is on disk already: nothing is looked at again
# The fifo a row holds the hooks' box's quiet second on (XWPE_UI_HOLD): the keys typed meanwhile stay queued
# and the box takes them as kept when the row lets it open.
class QuietHold:
    """The environment of a row whose hooks' box holds its quiet second: the fifo is made beside the row's
    folder, so it goes with the row's folder and no fifo stays in the temporary folder."""

    def __init__(self):
        self.fifo = None

    def __call__(self, tmp_path):
        self.fifo = str(tmp_path.parent / (tmp_path.name + ".quiet"))
        os.mkfifo(self.fifo)
        return dict(ENV, XWPE_UI_HOLD="hooks-wait-quiet=%s" % self.fifo)

    def release(self):
        """Let the held quiet second end: write to the fifo the editor watches."""
        fd = os.open(self.fifo, os.O_RDWR)
        try:
            os.write(fd, b"x")
        finally:
            os.close(fd)


QUIET = QuietHold()


def _hooks_are_stopped_and_the_editor_ended(xwpe, folder, head):
    """The box took the wish to leave and stopped the hooks; the quit's one question says that the review he has
    not answered is kept, and after it the editor ends at once.  Nothing was committed."""
    wait_for(lambda: "leave wished in the changeset hooks box" in _trace(folder), "the box to hear the wish to leave", LEAVE_END_S)
    ui = pathlib.Path(UI_TRACE)
    gui_owner.leave_with_the_review_kept(xwpe, lambda: ui.read_text(errors="replace") if ui.exists() else "", LEAVE_END_S)
    wait_for(lambda: xwpe.proc.poll() is not None, "the editor to end at once after his answer", AFTER_HIS_ANSWER_S)
    assert _git(folder, "rev-parse", "HEAD").strip() == head


# @scenario SC-ai-wait-leave-key-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_alt_x_in_the_hooks_box_stops_them_and_leaves_under_x11(xwpe):
    """Alt-X typed while the box says the hooks are running is a wish to leave: the box stops the hooks as Esc
    does and the quit goes on, instead of the key being dropped."""
    folder = _repo_with_hook(xwpe, HANG)
    head = _git(folder, "rev-parse", "HEAD").strip()
    _start_commit(xwpe, folder)
    xwpe.key("alt+x", delay=1.0)
    _hooks_are_stopped_and_the_editor_ended(xwpe, folder, head)


# @scenario SC-ai-wait-leave-close-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_h_the_close_button_in_the_hooks_box_stops_them_and_leaves_under_x11(window_closer, xwpe):
    """The window's close button pressed while the box says the hooks are running is a wish to leave, as Alt-X
    is.  The close is the window manager's message on X11 and the compositor's xdg_toplevel.close (through the
    proxy of tests/wayland/close_proxy.py) on Wayland."""
    folder = _repo_with_hook(xwpe, HANG)
    head = _git(folder, "rev-parse", "HEAD").strip()
    _start_commit(xwpe, folder)
    window_closer(xwpe)
    _hooks_are_stopped_and_the_editor_ended(xwpe, folder, head)


# @scenario SC-ai-wait-leave-close-before-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": QUIET}], indirect=True)
def test_h_a_close_that_comes_as_the_box_opens_stops_the_hooks_under_x11(window_closer, xwpe):
    """The close arrives after the Enter of the commit message and before the box is painted (the row holds the
    box's quiet second): it is heard at the box's first turn as an Esc typed there is, not kept as typed text
    until the hooks end."""
    folder = _repo_with_hook(xwpe, HANG)
    head = _git(folder, "rev-parse", "HEAD").strip()
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=1.5)
    wait_for(lambda: gui_owner.box_quiet_held_line(gui_owner.HOOKS_BOX) in _trace(folder), "the box's quiet second to be held", 60)
    window_closer(xwpe)
    QUIET.release()
    _hooks_are_stopped_and_the_editor_ended(xwpe, folder, head)


# @scenario SC-ai-wait-leave-modern-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [dict(ENV, XWPE_KEYS="modern")], indirect=True)
def test_h_ctrl_q_in_the_hooks_box_of_the_modern_style_leaves_under_x11(xwpe):
    """The modern style's Quit is Ctrl-Q: the box asks the key table which key is Quit, so it hears it."""
    folder = _repo_with_hook(xwpe, HANG)
    head = _git(folder, "rev-parse", "HEAD").strip()
    _start_commit(xwpe, folder)
    xwpe.key("ctrl+q", delay=1.0)
    _hooks_are_stopped_and_the_editor_ended(xwpe, folder, head)
