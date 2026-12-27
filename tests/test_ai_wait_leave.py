"""The wish to leave while a box of the assistant's wait is up: heard, never swallowed.

The box "your hooks are running" (we_ai_wait.c) stops the hooks on Esc.  The key the style binds to Quit (Alt-X,
and Ctrl-Q in the modern style) is a wish to leave: the box stops the hooks as Esc does, and the quit goes on
through its own question (here an unsaved file).  Cancel there leaves the editor open with the hooks stopped and
the pane saying so.  A wish typed just before the box is heard as an Esc typed there is.  After a command, where
the wait is reached from the command's end callback, the question comes at the key loop's turn, never under the
callback.  The close button and the compositor's close are in tests/x11/test_ai_contain_d185_hooks.py (the same
module runs under native Wayland).
"""
import os

import pytest

from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, wait_until
from test_ai_changeset import ORIG, _trace_text
from test_ai_contain_d185 import HOOK_WRITES_ON, QUIT_KEYS, RUN_EDIT, _env, _hooks, _open_review, _room_journals
from test_ai_capture_wait import (APPROVED, LOOK_AFTER_WORDS, _command_at_its_read, _index_questions, _launch,
                                  _look_after_held, _release_command, _wait_words)
from test_child_ends import _open_file
from test_window_kind import open_file_manager_modern

ESC = "\033"
ASK_S = 15                      # the most the quit's question takes to come, before the scale
# The words of the question the quit asks about an unsaved file: the box a single file has always had, and the
# list the end-work owner shows.
QUESTION_WORDS = ("NOT saved", "Do you want to save", "Save all and quit", "Quit without saving")


def _blob(s):
    """The screen as one text."""
    return "\n".join(s.display(drain=0))


def _question(s, tmo=ASK_S):
    """True once a question the editor asks before it ends is on the screen."""
    return wait_until(s, lambda: any(word in _blob(s) for word in QUESTION_WORDS), tmo, what="a question before the end")

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

STOPPED_SAID = "you stopped your hooks"
EDITOR_END_S = 30
UNSAVED = "u.c"
CTRL_Q = "\x11"
UNDER_A_CALLBACK = "modal under a callback a dialog"   # the quit's question; the check's own waiting box is under the callback by design
LEAVE_AT_THE_TURN = "paint turn leave wish"
HOOKS_STOPPED = "changeset hooks stopped"
HOOKS_BOX_WORDS = "your hooks are running"


def _commit_with_a_hanging_hook(tmp_path, env_more=None, unsaved=True):
    """Return (the workspace, env, trace) of a session whose commit hook never ends, with an unsaved file to open."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HOOK_WRITES_ON})
    (ws / UNSAVED).write_text("int u;\n")
    env, trace = _env(tmp_path, [RUN_EDIT], more=env_more)
    return ws, env, trace


def _open_file_modern(s, name):
    """Open @name through the File Manager of the modern style, where F3 is Search again."""
    open_file_manager_modern(s)
    s.key(name, delay=0.6)
    s.key("\r", delay=1.2)


def _review_open(s, tmp_path, trace, unsaved=True, open_file=_open_file):
    """Open a second file and change it (when @unsaved), then run the assistant's edit up to its review."""
    if unsaved:
        open_file(s, UNSAVED)
        s.key("Z", delay=0.4)
    _open_review(s, trace, "run it", 1)


def _hooks_box_up(s, tmp_path, trace, unsaved=True, open_file=_open_file):
    """The review is open; start the hooks and wait for their box."""
    _review_open(s, tmp_path, trace, unsaved, open_file)
    s.key("c", delay=1.2)
    s.key("\r", delay=1.2)
    assert wait_until(s, lambda: bool(_room_journals(tmp_path)[0]), 60, what="the hooks' room journal")
    assert wait_until(s, lambda: HOOKS_BOX_WORDS in _blob(s), 30, what="the hooks' box")


# @scenario SC-ai-wait-leave-ask
def test_alt_x_in_the_hooks_box_stops_them_and_asks_the_quit(tmp_path):
    """Alt-X in the box: the hooks are stopped and the quit asks about the unsaved file.  Cancel keeps the editor
    with the hooks stopped, and the pane says so."""
    ws, env, trace = _commit_with_a_hanging_hook(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _hooks_box_up(s, tmp_path, trace)
        s.key(QUIT_KEYS, delay=1.0)
        assert _question(s, ASK_S), "Alt-X in the hooks box asked nothing:\n" + _blob(s)
        assert HOOKS_BOX_WORDS not in _blob(s), "the box of the hooks is still up under the question:\n" + _blob(s)
        s.key(ESC, delay=1.0)
        assert s.alive(), "Cancel did not keep the editor"
        assert wait_until(s, lambda: HOOKS_STOPPED in _trace_text(trace), 15, what="the hooks to be stopped")
        assert wait_until(s, lambda: STOPPED_SAID in _blob(s), 15, what="the pane to say the hooks were stopped")


# @scenario SC-ai-wait-leave-no
def test_alt_x_in_the_hooks_box_then_quit_without_saving_ends_the_editor(tmp_path):
    """Alt-X in the box, then the quit question answered with No to saving: the editor ends and the run folder is
    gone.  The review he has not answered is kept, so the question does not speak of it."""
    ws, env, trace = _commit_with_a_hanging_hook(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _hooks_box_up(s, tmp_path, trace)
        journals, _folder = _room_journals(tmp_path)
        run_folder = None
        for line in open(journals[0]).read().splitlines():
            words = line.split(" ")
            if words and words[0] == "room":
                run_folder = os.path.dirname(os.path.dirname(words[1]))
        s.key(QUIT_KEYS, delay=1.0)
        assert _question(s, ASK_S), "Alt-X in the hooks box asked nothing:\n" + _blob(s)
        assert "for the next start" not in _blob(s), _blob(s)
        s.key("n", delay=0.4)
        assert s.ended_within(EDITOR_END_S) is not None, "the editor did not end"
    assert run_folder and not os.path.exists(run_folder), "the run folder stands: %s" % run_folder


# @scenario SC-ai-wait-leave-before-box
def test_alt_x_typed_with_the_enter_of_the_commit_message_stops_the_hooks(tmp_path):
    """Alt-X sent with the Enter of the commit message, before the box is painted, is heard at the box's first
    turn as an Esc is: the hooks are stopped and the quit asks, instead of the key being kept as typed text until
    the hooks end."""
    ws, env, trace = _commit_with_a_hanging_hook(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _review_open(s, tmp_path, trace)
        s.key("c", delay=1.2)
        s.burst("\r", QUIT_KEYS, delay=0.2)
        assert _question(s, ASK_S), "a wish typed before the box asked nothing:\n" + _blob(s)
        s.key(ESC, delay=1.0)
        assert wait_until(s, lambda: HOOKS_STOPPED in _trace_text(trace), 15, what="the hooks to be stopped")


# @scenario SC-ai-wait-leave-modern
def test_ctrl_q_in_the_hooks_box_of_the_modern_style_asks_the_quit(tmp_path):
    """The modern style's Quit is Ctrl-Q: the box asks the key table which key is Quit, so it hears it."""
    ws, env, trace = _commit_with_a_hanging_hook(tmp_path, {"XWPE_KEYS": "modern"})
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _hooks_box_up(s, tmp_path, trace, open_file=_open_file_modern)
        s.key(CTRL_Q, delay=1.0)
        assert _question(s, ASK_S), "Ctrl-Q in the hooks box of the modern style asked nothing:\n" + _blob(s)


# @scenario SC-ai-wait-leave-borland-ctrl-q
def test_ctrl_q_in_the_hooks_box_of_the_borland_style_stays_ignored(tmp_path):
    """Ctrl-Q is no Quit in the Borland style: the box keeps it for his window like any other key, asks no quit,
    and Esc still stops the hooks."""
    ws, env, trace = _commit_with_a_hanging_hook(tmp_path, {"XWPE_KEYS": "borland"}, )
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _hooks_box_up(s, tmp_path, trace, unsaved=False)
        s.key(CTRL_Q, delay=0.8)
        s.key(ESC, delay=1.0)
        assert wait_until(s, lambda: HOOKS_STOPPED in _trace_text(trace), 15, what="the hooks to be stopped")
        assert "changeset hooks wait ignored=0" in _trace_text(trace), _trace_text(trace)[-600:]
        assert "leave wished" not in _trace_text(trace), "Ctrl-Q was taken for the Quit:\n" + _trace_text(trace)[-600:]
        assert s.alive()


# @scenario SC-ai-wait-leave-callback
def test_alt_x_in_the_check_after_a_command_asks_the_quit_at_the_key_loops_turn(tmp_path):
    """The check of what a command left runs from the command's end callback.  Alt-X in its box stops the check,
    and the quit's question comes at the key loop's turn, never as a dialog under the callback (the editor's
    trace would say `modal under a callback`)."""
    ws, env, trace, standin, fifo = _look_after_held(tmp_path)
    ui_trace = tmp_path / "ui.trace"
    env["XWPE_UI_TRACE"] = str(ui_trace)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key("Z", delay=0.4)                      # t.c is unsaved: the quit has a question; the command leaves t.c alone
        _launch(s)
        assert wait_until(s, lambda: APPROVED in _trace_text(trace), 60, what="the command to be approved")
        reader = _command_at_its_read(s, fifo)
        asked = _index_questions(trace)
        _release_command(reader)
        assert wait_until(s, lambda: _index_questions(trace) > asked, 30, what="the check's git")
        _wait_words(s, LOOK_AFTER_WORDS, what="the box of the check after the command")
        s.key(QUIT_KEYS, delay=1.0)
        standin.release()
        assert _question(s, ASK_S), "Alt-X in the check after a command asked nothing:\n" + _blob(s)
        shown = ui_trace.read_text() if ui_trace.exists() else ""
        s.key(ESC, delay=1.0)
        assert s.alive(), "Cancel did not keep the editor"
    assert UNDER_A_CALLBACK not in shown, "the quit's question opened under a callback:\n" + shown[-600:]
    assert LEAVE_AT_THE_TURN in shown, "the wish did not wait for the key loop's turn:\n" + shown[-600:]
