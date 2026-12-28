"""What was typed before the hooks' waiting box is kept and given back after it, under X11/Xft.

The terminal rows are in tests/test_ai_capture_keys.py.  Here the editor is held, by the test backend's named
hold ("hooks-wait", a fifo, honoured only with $XWPE_UI_TRACE set), at the point where the box is drawn and
the keys typed before it are taken out of the queue.  The row types while it is held and then opens the fifo,
so the keys are queued before the box by order of events and nothing waits for a time.  The same module runs
under the native Wayland backend through tests/wayland/test_ai_capture_keys.py (a Wayland compositor gives
the keys first and keeps only the last click: one click is typed here, as in the terminal rows).

The traces and the fifo sit beside the row's folder (the editor starts in it, so "../" names them): a file the
editor wrote inside the workspace while the hooks run would be seen by the hooks' copy as a change of their own.

Declared terminal-only, with the reason: a bracketed paste exists only on the terminal (a graphical paste is
plain keys, so there is nothing to keep whole), and the click's place cannot be read in a pixel-exact way
without a screenshot search, so the click row asserts that the click was acted on where it was made (the focus
went to the text although the pointer ended on the menu bar), not the cell.  Self-skips if the graphical
harness or --enable-ai is missing.
"""
import os
import pathlib
import subprocess

import pytest
from build_config import requires_gui
from conftest import wait_for
import gui_owner
import host_git
from wpe_driver import release_fifo_hold
from test_ai_contain_d185_hooks import SLOW

TRACE_NAME = "../capk-ai.trace"
UI_NAME = "../capk-ui.trace"
FIFO_NAME = "../capk-hold.fifo"
IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": TRACE_NAME,
       "XWPE_UI_TRACE": UI_NAME, "XWPE_UI_HOLD": "hooks-wait=" + FIFO_NAME,
       "XWPE_AI_MOCK_REPLY": "TOOL run_command printf 'int x;\\n' > t.c && echo ok@@TURN@@DONE ran it"}
ENV.update(IDENT)
WAIT_S = 60
SAVE_ASKS = "ask Message "      # the trace of a question of the editor's own, open
STATE_TAIL = 1500              # the bytes of each trace a timed-out wait prints
MENU_BAR_PX = (10, 6)           # a pixel on the menu bar's first row
TEXT_PX = (300, 150)            # a pixel inside the text window
FILE_TITLE_PX = (64, 6)         # on "File" in the menu bar
KEPT_CLICKS_APART_MS = 900      # longer than the editor's double-click time
MENU_OPENED = "a menu"          # the ui trace: a menu's loop is entered
DROPPED_AS_SECOND = "the second click of one that closed a popup"


def _git(folder, *args):
    """Run git in @folder as the row's author, with its own home, and return what it printed."""
    return host_git.run(["-C", str(folder), *args], home=folder.parent / "hosthome",
                        extra=IDENT, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout


class Row:
    """The row's folder and the files beside it."""

    def __init__(self, xwpe):
        self.folder = pathlib.Path(os.path.dirname(xwpe.srcfile))
        self.ai_path = (self.folder / TRACE_NAME).resolve()
        self.ui_path = (self.folder / UI_NAME).resolve()
        self.fifo = (self.folder / FIFO_NAME).resolve()

    def read(self, path):
        return path.read_text() if path.exists() else ""

    def ai(self):
        return self.read(self.ai_path)

    def ui(self):
        return self.read(self.ui_path)

    def state(self):
        """What the editor did, for a wait that ran out: the tail of its assistant trace and of its ui trace, so
        a timeout on a runner says whether the box was refused, lost or never asked for."""
        return "assistant trace tail:\n%s\nui trace tail:\n%s" % (self.ai()[-STATE_TAIL:], self.ui()[-STATE_TAIL:])


def _repo_with_hook(xwpe, hook, from_pane=False):
    """The row's repository with @hook as its pre-commit; the review is opened and settled.  With @from_pane he
    asks for the run in the assistant's pane, so that is the window he types in after the review."""
    row = Row(xwpe)
    for path in (row.ai_path, row.ui_path, row.fifo):     # the folder beside the row's is shared by the module's rows
        path.unlink(missing_ok=True)
    os.mkfifo(row.fifo)
    (row.folder.parent / "hosthome").mkdir(exist_ok=True)
    _git(row.folder, "init", "-q")
    (row.folder / ".husky").mkdir()
    (row.folder / ".husky" / "pre-commit").write_text(hook)
    (row.folder / ".husky" / "pre-commit").chmod(0o755)
    _git(row.folder, "add", "t.c", ".husky")        # not xwpe.log: the harness writes it while the row runs
    _git(row.folder, "commit", "-q", "--no-verify", "-m", "seed")
    _git(row.folder, "config", "core.hooksPath", ".husky")
    if from_pane:
        xwpe.key("alt+a")
        xwpe.key("a", delay=0.8)
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    gui_owner.go_to_the_review(xwpe, row.ai, WAIT_S, row.state)
    return row


def _start_commit_held(xwpe, row):
    """c, then Enter on the default message, and wait until the editor is held at the hooks' box."""
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=0.5)
    wait_for(lambda: gui_owner.box_held_line(gui_owner.HOOKS_BOX) in row.ui(), "the editor held at the hooks' box",
             WAIT_S, state_fn=row.state)


def _let_go(row):
    """Open the hold's fifo for writing: the held editor reads it and goes on."""
    release_fifo_hold(row.fifo, WAIT_S, state_fn=row.state)
    wait_for(lambda: gui_owner.box_open_line(gui_owner.HOOKS_BOX) in row.ai(), "the hooks' box", WAIT_S,
             state_fn=row.state)


def _commit_ends(row):
    wait_for(lambda: "changeset commit end" in row.ai(), "the end of the commit", WAIT_S, state_fn=row.state)


# @scenario SC-ai-capture-wait-k2-keys-kept-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_k2_an_esc_typed_before_the_hooks_box_stops_the_hooks_and_the_other_keys_are_kept_under_x11(xwpe):
    """abc and an Esc typed while the editor is held before the box: Esc always means stop, so the hooks are
    stopped and nothing is committed; the Esc is not kept (three keys are) and abc is given back."""
    row = _repo_with_hook(xwpe, SLOW)
    head = _git(row.folder, "rev-parse", "HEAD").strip()
    _start_commit_held(xwpe, row)
    xwpe.type("abc")
    xwpe.key("Escape", delay=0.4)
    _let_go(row)
    wait_for(lambda: "changeset hooks stopped" in row.ai(), "the hooks stopped", WAIT_S, state_fn=row.state)
    _commit_ends(row)
    ui = row.ui()
    assert _git(row.folder, "rev-parse", "HEAD").strip() == head
    assert "keys hold hooks-wait kept=3 refused=0 stop=1" in ui, ui[-600:]
    assert "keys release hooks-wait dropped=0 back=3" in ui, ui[-600:]


# @scenario SC-ai-capture-wait-k2-order-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_k2_the_kept_keys_reach_the_next_reader_in_order_and_the_x_never_does_under_x11(xwpe):
    """abc before the box, x while it is up, Enter after the commit: the composer sends "abcx", in order."""
    row = _repo_with_hook(xwpe, SLOW, from_pane=True)
    _start_commit_held(xwpe, row)
    xwpe.type("abc")
    _let_go(row)
    xwpe.key("x", delay=0.4)
    _commit_ends(row)
    xwpe.key("Return", delay=1.2)
    wait_for(lambda: "chat prompt=" in row.ai(), "the composer's prompt", WAIT_S, state_fn=row.state)
    prompts = [l for l in row.ai().splitlines() if l.startswith("chat prompt=")]
    assert prompts == ["chat prompt=abcx"], prompts


# @scenario SC-ai-capture-wait-k6-click-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_k6_two_kept_clicks_keep_their_own_times_under_x11(xwpe):
    """Two clicks on a menu title, well over a double click's time apart, both
    kept by the hooks' box: given back, each has the time it was made with, so
    the second is not taken for the double click of the first and dropped."""
    row = _repo_with_hook(xwpe, SLOW, from_pane=True)
    _start_commit_held(xwpe, row)
    xwpe.door.pointer(*FILE_TITLE_PX, window=getattr(xwpe, "win", None) or xwpe.wid)
    xwpe.door.click(1, repeat=2, delay_ms=KEPT_CLICKS_APART_MS)
    _let_go(row)
    _commit_ends(row)
    wait_for(lambda: "keys release hooks-wait" in row.ui(), "the kept clicks given back", WAIT_S,
             state_fn=row.state)
    xwpe.key("Escape", delay=0.6)
    ui = row.ui()
    assert MENU_OPENED in ui, "no kept click opened the menu:\n" + row.state()
    assert DROPPED_AS_SECOND not in ui, "the second kept click was dropped:\n" + row.state()


# @scenario SC-ai-capture-wait-k6-click-x11
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_k6_a_click_typed_before_the_hooks_box_is_acted_on_where_it_was_made_under_x11(xwpe):
    """A click on the text window made while the editor is held before the box is acted on after it, where it
    was made, so a key typed then lands in the text.  (What is clicked while the box is up is kept as well.)"""
    row = _repo_with_hook(xwpe, SLOW, from_pane=True)
    _start_commit_held(xwpe, row)
    xwpe.click(*TEXT_PX, delay=0.4)
    _let_go(row)
    _commit_ends(row)
    xwpe.key("z", delay=0.6)
    # The run wrote the file since the window read it, so the Save asks first whether to write over it: yes.
    xwpe.save(lands=False)
    wait_for(lambda: SAVE_ASKS in row.ui(), "the question before the Save writes over the file", WAIT_S,
             state_fn=row.state)
    xwpe.key("y", delay=0.4)
    wait_for(lambda: "z" in xwpe.saved_text().replace("int x;", ""), "the key typed in the text to be saved",
             WAIT_S, state_fn=xwpe.saved_text)
