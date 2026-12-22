"""Alt-X while the box of the hooks is up: the wish to leave is heard, never swallowed.

The box "your hooks are running" (we_ai_wait.c) stops the hooks on Esc.  Alt-X is a wish to leave: the box
stops the hooks as Esc does, and the quit goes on through its own question (here an unsaved file).  Cancel
there leaves the editor open with the hooks stopped and the pane saying so.  The close button and the
compositor's close are in tests/x11/test_ai_contain_d185_hooks.py (the same module runs under native
Wayland).
"""
import os

import pytest

from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, wait_until
from test_ai_changeset import ORIG
from test_ai_contain_d185 import HOOK_WRITES_ON, QUIT_KEYS, RUN_EDIT, _env, _hooks, _open_review, _room_journals
from test_child_ends import _open_file
from test_editor_end_evidence import ASK_S, ESC, _blob, _question

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

STOPPED_SAID = "you stopped your hooks"
EDITOR_END_S = 30
UNSAVED = "u.c"


def _hooks_box_up_with_an_unsaved_file(s, tmp_path, trace):
    """Open a second file, change it, run the assistant's edit and start its hooks, and wait for the hooks' room."""
    _open_file(s, UNSAVED)
    s.key("Z", delay=0.4)
    _open_review(s, trace, "run it", 1)
    s.key("c", delay=1.2)
    s.key("\r", delay=1.2)
    assert wait_until(s, lambda: bool(_room_journals(tmp_path)[0]), 60, what="the hooks' room journal")
    assert wait_until(s, lambda: "your hooks are running" in _blob(s), 30, what="the hooks' box")


# @scenario SC-ai-wait-leave-ask
def test_alt_x_in_the_hooks_box_stops_them_and_asks_the_quit(tmp_path):
    """Alt-X in the box: the hooks are stopped and the quit asks about the unsaved file.  Cancel keeps the editor
    with the hooks stopped, and the pane says so."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HOOK_WRITES_ON})
    (ws / UNSAVED).write_text("int u;\n")
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _hooks_box_up_with_an_unsaved_file(s, tmp_path, trace)
        s.key(QUIT_KEYS, delay=1.0)
        assert _question(s, ASK_S), "Alt-X in the hooks box asked nothing:\n" + _blob(s)
        assert "your hooks are running" not in _blob(s), "the box of the hooks is still up under the question:\n" + _blob(s)
        s.key(ESC, delay=1.0)
        assert s.alive(), "Cancel did not keep the editor"
        assert wait_until(s, lambda: "changeset hooks stopped" in open(str(trace)).read(), 15, what="the hooks to be stopped")
        assert wait_until(s, lambda: STOPPED_SAID in _blob(s), 15, what="the pane to say the hooks were stopped")
        assert "your hooks are running" not in _blob(s), _blob(s)


# @scenario SC-ai-wait-leave-no
def test_alt_x_in_the_hooks_box_then_quit_without_saving_ends_the_editor(tmp_path):
    """Alt-X in the box, then the quit question answered with No to saving: the editor ends and the run folder is gone."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HOOK_WRITES_ON})
    (ws / UNSAVED).write_text("int u;\n")
    env, trace = _env(tmp_path, [RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _hooks_box_up_with_an_unsaved_file(s, tmp_path, trace)
        journals, _folder = _room_journals(tmp_path)
        run_folder = None
        for line in open(journals[0]).read().splitlines():
            words = line.split(" ")
            if words and words[0] == "room":
                run_folder = os.path.dirname(os.path.dirname(words[1]))
        s.key(QUIT_KEYS, delay=1.0)
        assert _question(s, ASK_S), "Alt-X in the hooks box asked nothing:\n" + _blob(s)
        s.key("n", delay=0.4)
        assert s.ended_within(EDITOR_END_S) is not None, "the editor did not end"
    assert run_folder and not os.path.exists(run_folder), "the run folder stands: %s" % run_folder
