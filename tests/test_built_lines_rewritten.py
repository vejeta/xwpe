"""The text changes in the middle of a debugging session by something else than
the user's own typing at a stop: Change All, the assistant, a file read again,
and typing while the build before the session still runs.  The marks, the stops
and the steps mean the lines of the text on the screen, as in
tests/test_built_lines.py.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_built_lines_rewritten.py
"""
import os
import shutil

import pytest

import test_built_lines as built
import test_debugger_integration as dbg
from build_config import requires
from test_ai_edit_hook_contracts import _run_agent_write
from test_built_lines import CTRL_G, CTRL_R, CTRL_U, F8, FIVE, FOUR, ONE, PROG, TO_THREE
from wpe_driver import ALT, WpeSession, wait_screen

ESC = "\033"
NEW_TEXT, NO_PROMPT, CHANGE_ALL = "\033n", "\033p", "\033a"
ALT_1 = "\0331"
TO_FOUR = TO_THREE + "four\n"

# Two lines more above the stop, "two" taken out, one line more before "four".
REWRITTEN = (PROG.replace("int main(void)\n", "/* a */\n/* b */\nint main(void)\n")
             .replace(' say("two\\n");\n', "")
             .replace(' say("four\\n");\n', ' /* c */\n say("four\\n");\n'))
ONE_NOW, FOUR_NOW = ONE + 2, FOUR + 2


def _env(tmp_path, reply="", columns=0):
    """An editor of its own HOME: the assistant's canned @reply, Max. Columns @columns."""
    home = tmp_path / "home"
    config = home / ".config" / "xwpe"
    config.mkdir(parents=True)
    if columns:
        (config / "xwperc").write_text("[General]\nMaxColumn : %d\n" % columns)
    env = {"HOME": str(home), dbg.GDB_INTERFACE_ENV: "cli"}
    if reply:
        env.update({"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
                    "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "ai.trace")})
    return env


def _open(tmp_path, **env):
    dbg._need("gcc", "gdb")
    return WpeSession(str(tmp_path), PROG, filename="p.c", wait=1.5, env_extra=_env(tmp_path, **env))


def _change_all(w, find, new):
    w.key(ALT.SEARCH, delay=0.5)
    w.key("r", delay=0.6)
    w.key(find)
    w.key(NEW_TEXT)
    w.key(new)
    w.key(NO_PROMPT)
    w.key(CHANGE_ALL, delay=0.8)
    w.key("\r", delay=0.6)


def _marked_text(w):
    """The text of the screen row under the mark of the stop, without its frame."""
    line = dbg._mark_line(w)
    return "" if line is None else w.display(drain=0)[w.row_of_source_line(line)]


def _stands_at(w, tmp_path, words, written, start_s=None):
    """The program has written @written and the mark is on the row that shows @words."""
    assert dbg._wait_for(
        w, lambda: words in _marked_text(w) and built._written(tmp_path) == written,
        start_s or dbg.STEP_TIMEOUT_S), \
        "expected a stop at %r with %r written; the mark is on %r, written %r:\n%s" \
        % (words, written, _marked_text(w), built._written(tmp_path), dbg._screen(w))


# name: (Text to Find, New Text, Max. Columns)
CHANGES = {
    "longer-lines": ("say(", "say(    ", 0),
    "rows-more": ("s, f", "s, f       ", 25),
    "the-marked-lines-in-two-rows": (");", ")            ;", 25),
}


# @scenario SC-debug-05
@pytest.mark.parametrize("name", sorted(CHANGES))
def test_change_all_in_a_session(tmp_path, name):
    """Change All, with lines that take more rows after it; Undo and Redo keep the stops too."""
    find, new, columns = CHANGES[name]
    with _open(tmp_path, columns=columns) as w:
        built._mark_at(w, ONE)
        built._mark_at(w, FOUR)
        built._go_on(w)
        _stands_at(w, tmp_path, '"one', "", dbg.START_TIMEOUT_S)
        _change_all(w, find, new)
        dbg._go_to_line(w, 1)                # Change All ends at the last hit
        assert new in "".join(dbg._screen(w).split("\n")) or columns, dbg._screen(w)
        _stands_at(w, tmp_path, '"one', "")
        w.key(F8, delay=0.5)
        _stands_at(w, tmp_path, '"two', "one\n")
        w.key(CTRL_U, delay=0.5)
        w.key(CTRL_R, delay=0.5)
        built._go_on(w)
        _stands_at(w, tmp_path, '"four', TO_THREE)
        w.key(F8, delay=0.5)
        _stands_at(w, tmp_path, '"five', TO_FOUR)


def _edited_by_the_assistant(w, tmp_path):
    w.key(ALT.AI)
    w.key("e", delay=0.5)
    w.key("rewrite it")
    w.key("\r", delay=0.8)
    for hunk in (1, 2, 3):
        assert wait_screen(w, "Proposed change %d/3" % hunk), dbg._screen(w)
        w.key("y", delay=0.6)


def _written_by_a_task(w, tmp_path):
    _run_agent_write(w, tmp_path, "ai.trace")


REWRITES = {
    "edit": (REWRITTEN, _edited_by_the_assistant),
    "task": ("TOOL write_file p.c\n%s@@END@@TURN@@DONE wrote it" % REWRITTEN, _written_by_a_task),
}


# @scenario SC-debug-05
@requires("enable-ai")
@pytest.mark.parametrize("way", sorted(REWRITES))
def test_the_assistant_rewrites_the_file(tmp_path, way):
    """Its Edit changes the window; its task writes the file, which the window
    reads again.  The marks stay on their text and so do the stops."""
    reply, rewrite = REWRITES[way]
    with _open(tmp_path, reply=reply) as w:
        built._stop_with_marks(w, tmp_path, ONE, FOUR)
        rewrite(w, tmp_path)
        w.key(ALT_1, delay=0.6)
        built._stands(w, tmp_path, ONE_NOW, "")
        built._marks_are(w, ONE_NOW, FOUR_NOW)
        built._go_on(w)
        built._stands(w, tmp_path, FOUR_NOW, TO_THREE)
        w.key(F8, delay=0.5)
        built._stands(w, tmp_path, FOUR_NOW + 1, TO_FOUR)


# @scenario SC-debug-05
@requires("enable-ai")
def test_the_assistant_takes_the_line_of_the_stop_out(tmp_path):
    """The program stands at a line that is gone: no other line is marked, and
    the next step marks the line that runs."""
    without = PROG.replace(' say("one\\n");\n', "")
    with _open(tmp_path, reply="TOOL write_file p.c\n%s@@END@@TURN@@DONE wrote it" % without) as w:
        built._stop_with_marks(w, tmp_path, ONE, FOUR)
        _written_by_a_task(w, tmp_path)
        w.key(ALT_1, delay=0.6)
        assert dbg._mark_line(w) is None, dbg._screen(w)
        w.key(F8, delay=0.5)
        built._stands(w, tmp_path, ONE, "one\n")
        built._go_on(w)
        built._stands(w, tmp_path, FOUR - 1, TO_THREE)


def _held_compiler(tmp_path):
    """A gcc whose first start waits for a word in the pipe "go"; the PATH that finds it first."""
    os.mkfifo(tmp_path / "go")
    tools = tmp_path / "tools"
    tools.mkdir()
    stub = tools / "gcc"
    stub.write_text("#!/bin/sh\n[ -e %s ] || { : > %s; read word < %s; }\nexec %s \"$@\"\n"
                    % (tmp_path / "building", tmp_path / "building", tmp_path / "go", shutil.which("gcc")))
    stub.chmod(0o755)
    return "%s:%s" % (tools, os.environ["PATH"])


# @scenario SC-debug-05
def test_an_edit_while_the_build_before_the_session_runs(tmp_path):
    """The compiler has the text as it was at the key; two lines are put in
    above before it ends, and a mark is set on one that is not in it."""
    dbg._need("gcc", "gdb")
    env = _env(tmp_path)
    env["PATH"] = _held_compiler(tmp_path)
    with WpeSession(str(tmp_path), PROG, filename="p.c", wait=1.5, env_extra=env) as w:
        built._mark_at(w, ONE)
        built._mark_at(w, FOUR)
        built._go_on(w)
        assert dbg._wait_for(w, (tmp_path / "building").exists, dbg.START_TIMEOUT_S), dbg._screen(w)
        w.key(ALT_1, delay=0.6)
        built._put_in_above(w, ONE)
        dbg._go_to_line(w, ONE)
        w.key(' say("new\\n");', delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        built._marks_are(w, None, ONE, ONE + 2, FOUR + 2)
        (tmp_path / "go").write_text("go\n")
        built._stands(w, tmp_path, ONE + 2, "", dbg.START_TIMEOUT_S)
        built._is_hollow(w, ONE)
        built._says(w, "Line %d %s" % (ONE, built.NEW_LINE))
        w.key(F8, delay=0.5)
        built._stands(w, tmp_path, ONE + 3, "one\n")
        built._go_on(w)
        built._stands(w, tmp_path, FOUR + 2, TO_THREE)
        w.key(F8, delay=0.5)
        built._stands(w, tmp_path, FIVE + 2, TO_FOUR)
