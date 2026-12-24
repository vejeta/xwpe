"""Contracts of the post-edit hook (AIEditHook) and of Ctrl-U after an assistant change.

Three behaviours a user relies on once a hook such as "clang-format -i" is set:

- an agent write followed by the hook's rewrite is ONE Ctrl-U step, and the
  pane says the undo is "buffer only" (the disk keeps the agent's text until
  Save or a changeset revert);
- the hook also runs on a file changed by an accepted Edit, with the same single
  undo step, and without writing the file to disk before Save;
- the path reaches the hook intact (quoted), a non-zero exit is reported with
  its status, and the buffer is not reloaded from a failed hook.

The hook here is a small shell script that appends a marker to the path it is
given, so every test can see whether it ran and on which file.  The mock
backend drives the agent and the Edit; no model or network is involved.
"""
import os
import stat
from pathlib import Path
import subprocess
import pytest
from build_config import requires
import gui_owner
from deep_folder import folder_of_length, held
from wpe_driver import WpeSession, ALT, WPE_BIN, pane_text_with_history, \
    wait_box_keys, wait_screen, wait_trace, home_beside, F2_KEY

CTRL_U = "\x15"
ESC = "\033"
MARK = "HOOKRAN99"
# What the pane says after the write and after a failed hook.  The review's
# Messages window halves the pane, so these lines wrap over two rows and
# their first row scrolls above the view: they are read as the pane's
# logical lines, paged back with PgUp.
UNDO_NOTE = "Ctrl-U to undo (buffer only)"
HOOK_STATUS = "status 3"
# The box over a hook's result that the window cannot take whole.
NOT_SHOWN_BOX = "could not be shown again"
BOX_CLOSES = "Esc closes this"
SEED = "int main(void){return 0;}\n"
AGENT_TEXT = "int main(void){return 1;}\n"
EDIT_ORIG = "int a = 1;\nint b = 2;\nint c = 3;\n"
EDIT_NEW = "int a = 1;\nint b = 22;\nint c = 3;\n"
REVIEW_BOX = "Proposed change"


pytestmark = requires("enable-ai")


def _hook_script(tmp_path, body):
    """Write an executable hook that receives the file path as $1."""
    script = tmp_path / "hook.sh"
    script.write_text("#!/bin/sh\n" + body + "\n")
    script.chmod(script.stat().st_mode | stat.S_IXUSR)
    return str(script)


def _home_with_hook(tmp_path, hook_cmd):
    """A HOME beside the workspace @tmp_path whose xwperc sets AIEditHook to
    `hook_cmd`."""
    home = home_beside(tmp_path)
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write("[Programming]\nAIEditHook : %s\n" % hook_cmd)
    return home


def _trace(tmp_path, name):
    p = tmp_path / name
    return p.read_text() if p.exists() else ""


def _wait_trace(s, tmp_path, name, needle, tmo=15):
    return wait_trace(s, tmp_path / name, needle, tmo)


def _agent_env(home, filename, content, trace):
    turns = ("TOOL write_file %s\n%s@@END@@TURN@@DONE wrote it" % (filename, content))
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
            "XWPE_AI_MOCK_REPLY": turns, "XWPE_AI_TRACE": str(trace), "HOME": home}


def _run_agent_write(s, tmp_path, trace_name, box=None):
    """Ask the agent to rewrite the file, wait for the end-of-run changeset,
    keep everything, and leave the pane so the file window has the focus.
    @box: words of the message box the hook's result brings up; it is closed,
    as a user closes it before he can go to the review.  Messages holds the
    same words, so the box is known by its own last line: an Esc with no box
    up would stop the run."""
    s.key(ALT.AI); s.key("g"); s._drain(0.5)
    s.key("rewrite the file"); s.key("\r", delay=0.8)
    if box:
        assert wait_screen(s, BOX_CLOSES), "no box came up:\n" + "\n".join(s.display())
        assert box in "\n".join(s.display()), "\n".join(s.display())
        assert _wait_trace(s, tmp_path, trace_name, gui_owner.QUESTION_WAITS), _trace(tmp_path, trace_name)
        s.key(ESC, delay=0.6)
        s.open_question_by_key()
    wait_box_keys(s, tmp_path / trace_name, gui_owner.REVIEW_SETTLED, 15)
    s.key("a", delay=0.6)                      # keep all -> leave the review
    s.key(ESC, delay=0.6)                      # leave the pane: focus back on the file
    s._drain(0.5)


def _edit_env(home, reply, trace):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(trace), "HOME": home}


def _accept_edit(s, tmp_path, trace_name):
    s.key(ALT.AI); s.key("e"); s._drain(0.4)
    s.key("change b"); s.key("\r", delay=0.8)
    assert wait_screen(s, REVIEW_BOX), "no review box"
    s.key("y", delay=0.7)
    assert _wait_trace(s, tmp_path, trace_name, "edit applied", tmo=10), \
        "the accepted edit was not applied:\n" + _trace(tmp_path, trace_name)
    s._drain(0.5)


# @scenario SC-ai-edit-48
def test_agent_write_with_hook_is_one_undo_step_and_disk_keeps_the_write(tmp_path):
    hook = _hook_script(tmp_path, 'printf %s >> "$1"' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
        shown = "\n".join(s.display())
        assert "return 1;" in shown, "the agent write did not reach the buffer:\n" + shown
        assert MARK in shown, "the hook's rewrite did not reach the buffer:\n" + shown
        s.key(CTRL_U, delay=0.6); s._drain(0.6)
        undone = "\n".join(s.display())
        assert "return 0;" in undone, \
            "one Ctrl-U did not restore the text before the agent write:\n" + undone
        assert "return 1;" not in undone and MARK not in undone, \
            "one Ctrl-U left part of the write or of the hook's rewrite:\n" + undone
    with open(os.path.join(str(tmp_path), "t.c")) as fh:
        disk = fh.read()
    assert "return 1;" in disk and MARK in disk, \
        "Ctrl-U must leave the disk with the agent's text and the hook's rewrite:\n" + disk


# @scenario SC-ai-edit-65
def test_a_hook_that_writes_by_rename_does_not_make_the_next_save_ask_if_the_file_was_replaced(tmp_path):
    """A formatter that writes a new file beside the old one and renames it over the name puts a new inode
    under the window's name.  The editor did that with its own hook, so a Save of the window afterwards
    is not a file somebody else replaced: it saves, and asks nothing."""
    hook = _hook_script(tmp_path, 'cp "$1" "$1.new" && printf %%s %s >> "$1.new" && mv "$1.new" "$1"' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
        assert MARK in "\n".join(s.display()), "the hook's rewrite did not reach the buffer"
        s.key("Z", delay=0.3)                  # a change of the user's own
        s.key(F2_KEY, delay=0.8)
        s._drain(0.6)
        shown = "\n".join(s.display())
    assert "since this window read it" not in shown, \
        "the editor's own hook was taken for somebody else:\n" + shown
    with open(os.path.join(str(tmp_path), "t.c")) as fh:
        assert "Z" in fh.read(), "the save did not land"


# @scenario SC-ai-edit-48
def test_a_file_written_after_the_hooks_reload_is_still_asked_about(tmp_path):
    """The window knows the bytes the reload read and no later ones: another program that writes the file
    after it is asked about, and the file keeps its text."""
    hook = _hook_script(tmp_path, 'cp "$1" "$1.new" && printf %%s %s >> "$1.new" && mv "$1.new" "$1"' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    path = os.path.join(str(tmp_path), "t.c")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
        with open(path, "a") as fh:
            fh.write("\n/* SOMEBODY ELSE */\n")
        s.key("Z", delay=0.3)
        s.key(F2_KEY, delay=0.8)
        assert wait_screen(s, "since this window read it"), \
            "a text the window never showed was written over without a question:\n" + "\n".join(s.display())
        s.key(ESC, delay=0.6)
        with open(path) as fh:
            assert "SOMEBODY ELSE" in fh.read(), "the other program's text is gone"


# @scenario SC-ai-edit-48
def test_a_file_with_a_zero_byte_after_the_hook_is_not_cut_by_the_next_save(tmp_path):
    """A window ends a text at a zero byte.  When a hook leaves one in the file, the window does not take the
    part before it for the file: the next Save asks, and the lines behind the byte stay on the disk."""
    hook = _hook_script(tmp_path, 'printf "int zero;\\n\\000TAIL one\\nTAIL two\\n" > "$1"')
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    path = os.path.join(str(tmp_path), "t.c")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace", box=NOT_SHOWN_BOX)
        s.key("Z", delay=0.3)
        s.key(F2_KEY, delay=0.8)
        assert wait_screen(s, "since this window read it"), \
            "a Save would cut the file at its zero byte without a question:\n" + "\n".join(s.display())
        s.key(ESC, delay=0.6)
        with open(path, "rb") as fh:
            assert b"TAIL two" in fh.read(), "the lines behind the zero byte are gone"


# A file of less than the 4,000,000 bytes a reload reads, which the agent's patch takes over them.
NEAR_HEAD = "int first;\nint second;\n"
NEAR_FILLER = "/* %s */\n" % ("filler " * 200)
NEAR_BYTES = 3999900
NEAR_LAST = "int LAST;\n"
NEAR_PATCH = "<<<<<<< SEARCH\nint second;\n=======\nint patched;\n/* %s */\n>>>>>>> REPLACE\n" % ("p" * 300)


def _near_the_bound():
    """A source file just under the bound, its last line known."""
    text = NEAR_HEAD + NEAR_FILLER * ((NEAR_BYTES - 2000) // len(NEAR_FILLER))
    return text + "/* %s */\n" % ("e" * (NEAR_BYTES - len(text) - len(NEAR_LAST) - 7)) + NEAR_LAST


# @scenario SC-ai-edit-48
@pytest.mark.wpe_row_budget(120)
def test_half_a_failed_hooks_work_is_never_shown_as_the_agents_text(tmp_path):
    """The agent's write takes the file over what a window reads again, and the hook leaves a few bytes in it
    and fails.  Those bytes are nobody's text: the window keeps its own, and the next Save asks."""
    home = _home_with_hook(tmp_path, _hook_script(tmp_path, "printf 'int MANGLED;\\n' > \"$1\"; exit 3"))
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    env["XWPE_AI_MOCK_REPLY"] = "TOOL apply_patch t.c\n%s@@END@@TURN@@DONE patched it" % NEAR_PATCH
    with WpeSession(str(tmp_path), _near_the_bound(), env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace", box=NOT_SHOWN_BOX)
        assert _wait_trace(s, tmp_path, "a.trace", "edit hook ran on"), _trace(tmp_path, "a.trace")
        s._drain(0.6)
        shown = "\n".join(s.display())
        assert "int first;" in shown and "MANGLED" not in shown, \
            "half a formatter's work is shown as the file:\n" + shown
        s.key("Z", delay=0.3)
        s.key(F2_KEY, delay=0.8)
        assert wait_screen(s, "since this window read it"), \
            "Save must ask before it writes over a file the window does not show:\n" + "\n".join(s.display())
        s.key(ESC, delay=0.6)


# What a hook makes of the accepted text that a window cannot hold whole: a zero byte, where its text would
# end, and more than the 4,000,000 bytes a reload reads.
HOOK_RESULTS_NOT_HELD = {
    "zero-byte": 'printf "int a = 1;\\n\\000int LAST;\\n" > "$1"',
    "too-long": "awk 'BEGIN { for (i = 0; i < 170000; i++) print \"int padding_of_one_line;\"; "
                "print \"int LAST;\" }' > \"$1\"",
}


# @scenario SC-ai-edit-48
@pytest.mark.parametrize("what", sorted(HOOK_RESULTS_NOT_HELD))
def test_a_hook_result_the_window_cannot_hold_whole_is_not_applied(tmp_path, what):
    """The window would hold a part of the hook's text as the whole file, and the next Save would write that
    part.  The accepted text stays, the pane says the result was not applied, and Save writes the accepted
    text."""
    home = _home_with_hook(tmp_path, _hook_script(tmp_path, HOOK_RESULTS_NOT_HELD[what]))
    env = _edit_env(home, EDIT_NEW, tmp_path / "e.trace")
    with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=env, filename="t.c") as s:
        _accept_edit(s, tmp_path, "e.trace")
        assert _wait_trace(s, tmp_path, "e.trace", "edit hook ran on"), _trace(tmp_path, "e.trace")
        assert _wait_trace(s, tmp_path, "e.trace", "edit hook result not applied on"), \
            "a part of the hook's text was taken for the whole:\n" + "\n".join(s.display())
        assert s.saved_text() == EDIT_NEW


# @scenario SC-ai-edit-48
def test_agent_write_pane_says_the_undo_is_buffer_only(tmp_path):
    hook = _hook_script(tmp_path, 'printf %s >> "$1"' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
        pane = "\n".join(pane_text_with_history(s, [UNDO_NOTE]))
        assert UNDO_NOTE in pane, \
            "the pane did not say the undo is buffer only:\n" + pane


# @scenario SC-ai-edit-50
def test_accepted_edit_runs_the_hook_and_one_undo_reverts_both(tmp_path):
    hook = _hook_script(tmp_path, 'printf %s >> "$1"' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _edit_env(home, EDIT_NEW, tmp_path / "e.trace")
    with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=env, filename="t.c") as s:
        _accept_edit(s, tmp_path, "e.trace")
        shown = "\n".join(s.display())
        assert "int b = 22;" in shown, "the accepted hunk did not reach the buffer:\n" + shown
        assert MARK in shown, "the hook did not run on the accepted edit:\n" + shown
        with open(s.path, "rb") as fh:
            assert fh.read() == EDIT_ORIG.encode("utf-8"), "disk changed before Save"
        leftovers = [n for n in os.listdir(str(tmp_path)) if "hook" in n and n != "hook.sh"]
        assert leftovers == [], "the hook left a temporary copy behind: %r" % (leftovers,)
        s.key(CTRL_U, delay=0.6); s._drain(0.6)
        undone = "\n".join(s.display())
        assert "int b = 2;" in undone, \
            "one Ctrl-U did not restore the text before the edit:\n" + undone
        assert "int b = 22;" not in undone and MARK not in undone, \
            "one Ctrl-U left part of the edit or of the hook's rewrite:\n" + undone


# @scenario SC-ai-edit-51
def test_hook_receives_a_path_with_spaces_intact(tmp_path):
    hook = _hook_script(tmp_path, 'printf %s >> "$1"' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "a b.c", AGENT_TEXT, tmp_path / "a.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="a b.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
    with open(os.path.join(str(tmp_path), "a b.c")) as fh:
        disk = fh.read()
    assert MARK in disk, "the hook did not touch the file named 'a b.c':\n" + disk
    assert not os.path.exists(os.path.join(str(tmp_path), "a")), \
        "the hook was handed the path split at the space (a file named 'a' appeared)"


# @scenario SC-ai-edit-51
def test_failed_hook_is_reported_with_its_status_and_the_buffer_is_not_reloaded(tmp_path):
    hook = _hook_script(tmp_path, 'printf %s >> "$1"; exit 3' % MARK)
    home = _home_with_hook(tmp_path, hook)
    env = _agent_env(home, "t.c", AGENT_TEXT, tmp_path / "a.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _run_agent_write(s, tmp_path, "a.trace")
        shown = "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, [HOOK_STATUS]))
        assert HOOK_STATUS in pane, "the pane did not report the hook's exit status:\n" + pane
        assert "return 1;" in shown, "the agent write did not reach the buffer:\n" + shown
        assert MARK not in shown, \
            "the buffer was reloaded from the output of a failed hook:\n" + shown


# A hook command longer than the editor runs; the xwperc line that sets it has no limit.
LONG_HOOK_BYTES = 3000
COMMAND_SENTENCE = "the AIEditHook command is longer than"


# @scenario SC-ai-edit-56
def test_a_hook_command_too_long_is_refused_with_its_own_sentence(tmp_path):
    marker = tmp_path / "hook-ran.txt"
    command = "touch %s; : " % marker
    command += "x" * (LONG_HOOK_BYTES - len(command))
    home = _home_with_hook(tmp_path, command)
    env = _edit_env(home, EDIT_NEW, tmp_path / "e.trace")
    with WpeSession(str(tmp_path), EDIT_ORIG, env_extra=env, filename="t.c") as s:
        _accept_edit(s, tmp_path, "e.trace")
        shown = "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, [COMMAND_SENTENCE]))
    assert not marker.exists(), "the hook command ran although it is longer than the editor runs"
    assert COMMAND_SENTENCE in pane, "the pane did not say the command is too long:\n" + pane
    assert "hook file" not in pane, "the sentence blames the file's path:\n" + pane
    assert "int b = 22;" in shown, "the accepted edit is not in the buffer:\n" + shown


# The folder an accepted Edit's temporary copy is made in: with the copy's
# name its path is over the 1200 bytes the hook's quoted path was once kept in.
LONG_HOOK_FOLDER = 1300


# @scenario SC-ai-edit-55
def test_hook_gets_the_whole_path_of_a_long_folder_never_a_prefix(tmp_path):
    held(str(tmp_path), LONG_HOOK_FOLDER + 80)
    folder = folder_of_length(tmp_path, LONG_HOOK_FOLDER)
    # The hook runs in a sandbox that sees the workspace, not its parent: the
    # script and the record it writes are inside the long folder itself.
    record = os.path.join(folder, "argument.txt")
    hook = _hook_script(Path(folder), 'printf %%s "$1" > %s; printf %s >> "$1"' % (record, MARK))
    home = _home_with_hook(tmp_path, hook)
    env = _edit_env(home, EDIT_NEW, tmp_path / "e.trace")
    with WpeSession(folder, EDIT_ORIG, env_extra=env, filename="t.c") as s:
        _accept_edit(s, tmp_path, "e.trace")
        shown = "\n".join(s.display())
    assert os.path.exists(record), "the hook did not run on the long path"
    with open(record) as fh:
        given = fh.read()
    assert given.startswith(folder + "/") and len(given) > len(folder) + 1, \
        "the hook was given a prefix of the path (%d bytes): %s" % (len(given), given[-60:])
    assert MARK in shown, "the hook's rewrite did not reach the buffer:\n" + shown
