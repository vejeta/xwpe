"""The post-edit hook (AIEditHook) runs on the editor's loop.

A formatter on a big file, or a hook that hangs, used to hold the whole editor:
no key, no repaint and no Esc until it ended or its time (AIToolTimeout) ran
out.  Now the editor takes keys while the hook runs, the window the hook works
on refuses the user's keys until the hook's result is in, and Esc, the task's
end or the editor's end stop the hook.

Every row holds the hook at a gate (tests/program_gate.py): the hook is
running for as long as the row says, and the row reads the editor meanwhile.
A hook that holds with the old code freezes the editor, so each row fails
there for its own reason: the screen never answers while the hook is held.
"""
import os
import signal
import stat

import pytest

import gui_owner
import program_gate
from build_config import requires
from wpe_driver import (WpeSession, ALT, wait_box_keys, wait_until, wait_screen,
                        open_the_waiting_question)

pytestmark = requires("enable-ai")

ESC = "\033"
CTRL_U = "\x15"
MARK = "HOOKRAN99"
HALF_MARK = "HALFDONE77"
TYPED = "QQ9"
SEED = "int main(void){return 0;}\n"
AGENT_TEXT = "int main(void){return 1;}\n"
EDIT_ORIG = "int a = 1;\nint b = 2;\nint c = 3;\n"
EDIT_NEW = "int a = 1;\nint b = 22;\nint c = 3;\n"
REVIEW_BOX = "Proposed change"
ASSISTANT_LINE = "The assistant is working on this window (Esc cancels)"
FILE_MENU_ITEM = "Print File"
STOPPED_TRACE = "edit hook stopped"
START_S = 15
GONE_S = 10


def _text(path):
    return path.read_text() if path.exists() else ""


def _pids(path):
    return [int(w) for w in _text(path).split()]


def _hook_script(tmp_path, gate, pidf, holds_for_good, half_first=False):
    """A hook that writes its pid, holds at the gate, then appends the mark.
    With @half_first it appends HALF_MARK before it holds: a rewrite half made."""
    hold = gate.stay_line("sh") if holds_for_good else gate.line("sh", fixed_pass=1)
    half = "printf %s >> \"$1\"\n" % HALF_MARK if half_first else ""
    script = tmp_path / "hook.sh"
    script.write_text("#!/bin/sh\necho $$ >> %s\n%s%s\nprintf %s >> \"$1\"\n"
                      % (pidf, half, hold, MARK))
    script.chmod(script.stat().st_mode | stat.S_IXUSR)
    return str(script)


def _env(tmp_path, reply):
    home = tmp_path / "home"
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Programming]\nAIEditHook : %s\n" % (tmp_path / "hook.sh"))
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
            "XWPE_AI_CONTAIN": "off",       # the hook's pid is then the system's, for the row to look at
            "HOME": str(home)}


def _agent_reply(filename):
    return "TOOL write_file %s\n%s@@END@@TURN@@DONE wrote it" % (filename, AGENT_TEXT)


def _start_agent(s):
    s.key(ALT.AI)
    s.key("g")
    s._drain(0.5)
    s.key("rewrite the file")
    s.key("\r", delay=0.8)


def _accept_edit(s, tmp_path):
    s.key(ALT.AI)
    s.key("e")
    s._drain(0.4)
    s.key("change b")
    s.key("\r", delay=0.8)
    assert wait_screen(s, REVIEW_BOX), "no review box"
    s.key("y", delay=0.7)
    assert wait_until(s, lambda: "edit applied" in _text(tmp_path / "ai.trace"), 10,
                      what="the accepted edit"), _text(tmp_path / "ai.trace")


def _screen(s):
    return "\n".join(s.display(drain=0))


def _end_hooks(pidf):
    """Clean up after a red run: SIGKILL to each hook by its exact PID."""
    for pid in _pids(pidf):
        if gui_owner.process_running(pid):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass


def _hook_ran_for(s, gate, pidf):
    """Read the editor until the hook is held at its gate (a stay is pass 0)."""
    assert wait_until(s, lambda: gate.has_arrived(1) or gate.has_arrived(program_gate.STAY_PASS),
                      START_S, what="the hook to reach its gate"), \
        "the hook never ran:\n" + _text(pidf)
    assert len(_pids(pidf)) == 1


# @scenario SC-ai-edit-60
def test_the_editor_takes_keys_while_the_hook_of_an_agent_write_runs(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=False)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, _agent_reply("t.c")),
                        filename="t.c") as s:
            _start_agent(s)
            _hook_ran_for(s, gate, pidf)
            s.key(ALT.FILE)
            assert wait_screen(s, FILE_MENU_ITEM, 6), \
                "the File menu did not open while the hook runs:\n" + _screen(s)
            assert not gate.has_passed(1), "the hook ended before the menu was answered"
            s.key(ESC)
            gate.open(1)
            open_the_waiting_question(s, START_S)    # he used the File menu: the review waits for its key
            wait_box_keys(s, tmp_path / "ai.trace", gui_owner.REVIEW_SETTLED, START_S)   # the run went on after the hook
            s.key("a", delay=0.6)                      # keep all -> leave the review
            s.key(ESC, delay=0.6)                      # leave the pane: focus back on the file
            shown = "\n".join(s.display())
            assert MARK in shown, "the hook's rewrite did not reach the buffer:\n" + shown
            s.key(CTRL_U, delay=0.6)
            undone = "\n".join(s.display())
            assert "return 0;" in undone and MARK not in undone, \
                "one Ctrl-U did not revert the write and the reformat:\n" + undone
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-60
def test_the_window_of_an_accepted_edit_refuses_keys_until_its_hook_ends(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=False)
    try:
        with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=_env(tmp_path, EDIT_NEW),
                        filename="t.c") as s:
            _accept_edit(s, tmp_path)
            _hook_ran_for(s, gate, pidf)
            s.key(TYPED)
            assert wait_screen(s, ASSISTANT_LINE, 6), \
                "the locked window did not say why it refused the key:\n" + _screen(s)
            assert not gate.has_passed(1), "the hook ended before the key was answered"
            assert TYPED not in _screen(s), "the key reached the locked window:\n" + _screen(s)
            gate.open(1)
            assert wait_until(s, lambda: MARK in _screen(s), START_S,
                              what="the hook's rewrite in the window"), _screen(s)
            shown = _screen(s)
            assert "int b = 22;" in shown and TYPED not in shown, shown
            s.key(CTRL_U, delay=0.6)
            undone = "\n".join(s.display())
            assert "int b = 2;" in undone, \
                "one Ctrl-U did not restore the text before the edit:\n" + undone
            assert "int b = 22;" not in undone and MARK not in undone and TYPED not in undone, \
                "one Ctrl-U left part of the edit, the hook or the key:\n" + undone
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-61
def test_esc_ends_the_hook_of_an_agent_write_and_the_buffer_keeps_the_agents_text(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=True)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, _agent_reply("t.c")),
                        filename="t.c") as s:
            _start_agent(s)
            _hook_ran_for(s, gate, pidf)
            s.key(ESC)
            pid = _pids(pidf)[0]
            assert wait_until(s, lambda: gui_owner.process_gone(pid), GONE_S,
                              what="the hook to end with Esc"), \
                "the hook (pid %d) outlived Esc:\n%s" % (pid, _screen(s))
            assert wait_until(s, lambda: STOPPED_TRACE in _text(tmp_path / "ai.trace"), GONE_S,
                              what="the stop to be traced"), _text(tmp_path / "ai.trace")
            shown = "\n".join(s.display())
            assert "return 1;" in shown and MARK not in shown, \
                "the buffer does not hold the agent's text:\n" + shown
            assert s.alive()
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-61
def test_esc_ends_the_hook_of_an_accepted_edit_and_frees_the_window(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=True)
    try:
        with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=_env(tmp_path, EDIT_NEW),
                        filename="t.c") as s:
            _accept_edit(s, tmp_path)
            _hook_ran_for(s, gate, pidf)
            s.key(ESC)
            pid = _pids(pidf)[0]
            assert wait_until(s, lambda: gui_owner.process_gone(pid), GONE_S,
                              what="the hook to end with Esc"), \
                "the hook (pid %d) outlived Esc:\n%s" % (pid, _screen(s))
            shown = "\n".join(s.display())
            assert "int b = 22;" in shown and MARK not in shown, \
                "the window does not hold the accepted text:\n" + shown
            s.key(TYPED)
            typed = "\n".join(s.display())
            assert TYPED in typed, "the window is still closed to keys:\n" + typed
            for _ in range(len(TYPED) + 1):         # one step per typed key, then the accept's
                s.key(CTRL_U, delay=0.6)
            undone = "\n".join(s.display())
            assert "int b = 2;" in undone and "int b = 22;" not in undone \
                and TYPED not in undone, \
                "the accepted text is not one undo step:\n" + undone
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-62
@pytest.mark.parametrize("sig", [signal.SIGTERM, signal.SIGHUP],
                         ids=["sigterm", "closed-terminal"])
def test_the_editors_end_during_the_hook_leaves_no_hook_process(tmp_path, sig):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=True)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, _agent_reply("t.c")),
                        filename="t.c") as s:
            _start_agent(s)
            _hook_ran_for(s, gate, pidf)
            pid = _pids(pidf)[0]
            os.kill(s.proc.pid, sig)                  # the editor, by its own PID
            assert wait_until(s, lambda: gui_owner.process_gone(pid), GONE_S,
                              what="the hook to end with the editor"), \
                "the hook (pid %d) outlived the editor ended by %s" % (pid, sig.name)
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-62
def test_closing_the_window_of_an_accepted_edit_stops_its_hook(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=True)
    try:
        with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=_env(tmp_path, EDIT_NEW),
                        filename="t.c") as s:
            _accept_edit(s, tmp_path)
            _hook_ran_for(s, gate, pidf)
            pid = _pids(pidf)[0]
            s.key("\x17")                              # Ctrl-W: close the window
            s.key("n", delay=0.6)                      # not saved
            assert wait_until(s, lambda: gui_owner.process_gone(pid), GONE_S,
                              what="the hook to end with its window"), \
                "the hook (pid %d) outlived its window:\n%s" % (pid, _screen(s))
            assert s.alive(), "the editor ended with the window of the hook"
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-63
def test_an_accept_that_changes_nothing_does_not_join_the_users_last_step(tmp_path):
    """Three typed letters, then a plan whose proposal equals the buffer: the
    accept leaves no undo step of its own, so the hook's rewrite is a step of
    its own and one Ctrl-U takes back only the rewrite, never a typed letter."""
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=False)
    typed = "ZZZ"
    same = "%sint a = 1;\n" % typed
    plan = "PROPOSE t.c\n%s@@END\n@@PLAN-DONE same" % same
    try:
        with WpeSession(str(tmp_path), "int a = 1;\n", env_extra=_env(tmp_path, plan),
                        filename="t.c") as s:
            s.key("\x01")                              # Ctrl-A: line start
            for letter in typed:
                s.key(letter)
            s.key(ALT.AI)
            s.key("f")
            s._drain(0.5)
            s.key("apply the same")
            s.key("\r", delay=1.6)
            s.key("a", delay=1.0)                      # apply all
            _hook_ran_for(s, gate, pidf)
            gate.open(1)
            assert wait_until(s, lambda: MARK in _screen(s), START_S,
                              what="the hook's rewrite in the window"), _screen(s)
            s.key(CTRL_U, delay=0.6)
            undone = _screen(s)
            assert MARK not in undone and (typed + "int a = 1;") in undone, \
                "one Ctrl-U took back more than the hook's rewrite:\n" + undone
    finally:
        _end_hooks(pidf)


# @scenario SC-ai-edit-64
def test_a_hook_result_that_cannot_be_read_is_said_and_the_accepted_text_stays(tmp_path):
    """The hook removes its copy and exits 0: nothing can be taken from it, so
    the pane says the result was not applied and the window keeps the text the
    accept put there."""
    script = tmp_path / "hook.sh"
    # The system's own rm, by its path: the hook inherits the editor's PATH, and a wrapper
    # of rm on it (a shell of the user's with a guard) would remove nothing.
    script.write_text("#!/bin/sh\n/bin/rm -f \"$1\"\nexit 0\n")
    script.chmod(script.stat().st_mode | stat.S_IXUSR)
    with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=_env(tmp_path, EDIT_NEW),
                    filename="t.c") as s:
        _accept_edit(s, tmp_path)
        assert wait_until(s, lambda: "edit hook ran on" in _text(tmp_path / "ai.trace"), START_S,
                          what="the hook to end"), _text(tmp_path / "ai.trace")
        assert wait_screen(s, "[hook] result not applied", 6), \
            "the pane did not say the hook's result was dropped:\n" + _screen(s)
        assert "int b = 22;" in _screen(s), "the accepted text is gone:\n" + _screen(s)


# @scenario SC-ai-edit-61
def test_a_hook_stopped_after_half_its_rewrite_leaves_the_agents_text_in_the_buffer(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    pidf = tmp_path / "hook.pid"
    _hook_script(tmp_path, gate, pidf, holds_for_good=True, half_first=True)
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, _agent_reply("t.c")),
                        filename="t.c") as s:
            _start_agent(s)
            _hook_ran_for(s, gate, pidf)
            assert HALF_MARK in (tmp_path / "t.c").read_text(), "the hook did not write its half"
            s.key(ESC)
            pid = _pids(pidf)[0]
            assert wait_until(s, lambda: gui_owner.process_gone(pid), GONE_S,
                              what="the hook to end with Esc"), _screen(s)
            shown = "\n".join(s.display())
            assert "return 1;" in shown and HALF_MARK not in shown, \
                "the buffer shows what the half-run hook left on the disk:\n" + shown
    finally:
        _end_hooks(pidf)
