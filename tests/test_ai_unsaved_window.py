"""The assistant writes a file whose window holds words the user has not saved.

The write replaces the window's text, so the user is told: in the box before his yes, and in the pane once it
is done, with how his words come back.  What an earlier write of the run left in the window is not his text
and is never called so.  The words typed here stand in the window only; the file on disk never had them.
"""
import os

import pytest
from build_config import requires
from test_ai_host_dial_and_interrupt import _host_env
from wpe_driver import (ALT, WpeSession, box_text_if_drawn, pane_logical_lines, pane_says, pane_text_with_history,
                        read_box, release_fifo_hold, wait_pane_words, wait_review_answerable, wait_screen, wait_until)

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
HIS = "mine "
FIRST = "int main(void){return 1;} /* FIRST */"
SECOND = "int main(void){return 2;} /* SECOND */"
TURNS = "@@TURN@@".join(["TOOL write_file t.c\n%s\n@@END" % FIRST, "TOOL write_file t.c\n%s\n@@END" % SECOND,
                         "DONE both written"])
BOX = "Write t.c ?"
WARNED = "text you have not saved"
TOLD = "the text you had not saved in t.c gave way"
UNDO = "\x15"
SAVE = "\033OQ"
WAIT_S = 20
# A hosted engine that runs its commands in one turn, each after the editor's yes.
KEEP_FINAL_NEWLINE = 0x1000 + 24       # Options2: the option, and the two bits every options file has
ENGINE = '''\
import json, subprocess, sys
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
emit({"type": "system", "subtype": "init", "session_id": "k"})
while sys.stdin.readline():
    for n, command in enumerate(%(commands)r):
        call, put = "b%%d" %% n, {"command": command}
        emit({"type": "assistant", "message": {"content": [
            {"type": "tool_use", "id": call, "name": "Bash", "input": put}]}})
        emit({"type": "control_request", "request_id": call, "request": {
            "subtype": "can_use_tool", "tool_name": "Bash", "input": put, "tool_use_id": call}})
        sys.stdin.readline()
        subprocess.run(command, shell=True)
        emit({"type": "user", "message": {"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": call, "is_error": False, "content": "done"}]}})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "both written"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
'''


def _started(s):
    s.key(ALT.AI)
    s.key("g")
    s.key("write it twice")
    s.key("\r", delay=0.1)


def _box_with(s, words):
    """The write box that shows @words, whole."""
    assert wait_until(s, lambda: words in box_text_if_drawn(s.display(drain=0), BOX), WAIT_S,
                      what="the box of the write"), "\n".join(s.display())
    return read_box(s, BOX)


def _over(s, path):
    assert wait_until(s, lambda: SECOND in path.read_text() and "both written" in "\n".join(s.display(drain=0)),
                      WAIT_S, what="the end of the run"), "\n".join(s.display())
    return pane_text_with_history(s, ["both written"])


def _undone(s, times):
    """His window after @times of Undo."""
    s.key("\0331", delay=0.5)
    for _ in range(times):
        s.key(UNDO, delay=0.5)
    return "\n".join(s.display())


def _env(tmp_path, dial):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": TURNS,
            "XWPE_AI_POLICY": dial, "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


# @scenario SC-ai-unsaved-window-box
@pytest.mark.parametrize("typed", [HIS, ""], ids=["his_words", "nothing_typed"])
def test_the_box_says_that_his_unsaved_words_go(tmp_path, typed):
    """Only the first box says it: what the second write replaces is the first one's text."""
    path = tmp_path / "t.c"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "ask"), rows=40, cols=100) as s:
        if typed:
            s.key(typed, delay=0.5)
        _started(s)
        first = _box_with(s, "FIRST")
        s.key("y", delay=0.5)
        second = _box_with(s, "SECOND")
        s.key("y", delay=0.5)
        pane = _over(s, path)
        back = _undone(s, 2)
    assert (WARNED in first) == bool(typed), first
    assert WARNED not in second, second
    assert pane_says("\n".join(pane), TOLD) == bool(typed), "\n".join(pane)
    assert typed + SEED.strip() in back, back


# @scenario SC-ai-unsaved-window-dial
def test_at_the_edits_dial_the_pane_says_it_and_undo_brings_the_words_back(tmp_path):
    path = tmp_path / "t.c"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "edits"), rows=40, cols=100) as s:
        s.key(HIS, delay=0.5)
        _started(s)
        pane = "\n".join(_over(s, path))
        wait_review_answerable(s, str(tmp_path / "ai.trace"))
        s.key("a", delay=0.8)                          # the review: keep all
        back = _undone(s, 2)
    assert pane_says(pane, TOLD), pane
    assert sum(TOLD in line for line in pane_logical_lines(pane.splitlines())) <= 1, pane
    assert HIS + SEED.strip() in back, back


def _file_window(s):
    """The first rows of his file's window, which lies on top of the others: the menu, the frame, the text."""
    return "\n".join(s.display()[:3])


def _with_command(tmp_path, engine, *commands):
    """The environment in which the assistant's task runs @commands and then says "both written"."""
    if engine == "built-in":
        turns = "@@TURN@@".join(["TOOL run_command " + c for c in commands] + ["DONE both written"])
        return dict(_env(tmp_path, "auto"), XWPE_AI_MOCK_REPLY=turns)
    (tmp_path / "engine.py").write_text(ENGINE % {"commands": list(commands)})
    return dict(_host_env("engine.py", ""), XWPE_AI_ENABLE="1", XWPE_AI_POLICY="auto",
                XWPE_AI_TRACE=str(tmp_path / "ai.trace"))


def _commands_ran(s, tmp_path, engine="built-in"):
    """His task, to its review; a hosted session has its own when it ends."""
    _started(s)
    assert wait_pane_words(s, "both written", WAIT_S), "\n".join(s.display())
    if engine == "built-in":
        wait_review_answerable(s, str(tmp_path / "ai.trace"))


# @scenario SC-ai-unsaved-window-command
@pytest.mark.parametrize("typed", [HIS, ""], ids=["his_words", "nothing_typed"])
@pytest.mark.parametrize("engine", ["built-in", pytest.param("hosted", marks=requires("enable-ai-agent-host"))])
def test_a_window_shows_what_a_command_left_in_its_file(tmp_path, engine, typed):
    """A command changes the file of an open window.  The window shows it at once and one Undo goes back; words he
    has not saved stay there, and his Save asks before it writes over the command's text."""
    env = _with_command(tmp_path, engine, "echo '%s' > t.c" % FIRST)
    with WpeSession(str(tmp_path), SEED, env_extra=env, rows=40, cols=100) as s:
        if typed:
            s.key(typed, delay=0.5)
        _commands_ran(s, tmp_path, engine)
        seen = _file_window(s)
        if engine == "built-in":
            s.key("a", delay=0.8)                      # the review: keep all
        s.key("\0331", delay=0.5)
        if typed:
            s.key(SAVE, delay=0.5)
            asked = wait_screen(s, "since this window read it", WAIT_S)
            s.key("\033", delay=0.5)
        else:
            s.key(UNDO, delay=0.5)
        after = _file_window(s)
    if typed:
        assert HIS + SEED.strip() in seen and FIRST not in seen, seen
        assert asked and HIS + SEED.strip() in after, after
    else:
        assert FIRST in seen, seen
        assert SEED.strip() in after and FIRST not in after, after
    assert (tmp_path / "t.c").read_text() == FIRST + "\n"


# @scenario SC-ai-unsaved-window-removed
@pytest.mark.parametrize("then", ["true", "echo '%s' > t.c" % SECOND], ids=["it_stays_away", "it_comes_back"])
def test_a_file_a_command_removes_is_said_once_and_the_window_follows_when_it_is_back(tmp_path, then):
    with WpeSession(str(tmp_path), SEED, env_extra=_with_command(tmp_path, "built-in", "rm t.c", then, "true"),
                    rows=40, cols=100) as s:
        _commands_ran(s, tmp_path)
        seen = _file_window(s)
        pane = "\n".join(pane_text_with_history(s, ["t.c was removed from disk"]))
    assert pane.count("t.c was removed from disk") == 1, pane
    assert (SECOND if "echo" in then else SEED.strip()) in seen, seen


# @scenario SC-ai-unsaved-window-revert
@pytest.mark.parametrize("typed", [HIS, ""], ids=["his_words", "nothing_typed"])
def test_a_revert_over_words_typed_since_says_it_and_one_undo_brings_them_back(tmp_path, typed):
    """He leaves the review for later, goes on typing in the file, and then reverts."""
    path, trace = tmp_path / "t.c", str(tmp_path / "ai.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "edits"), rows=40, cols=100) as s:
        _started(s)
        _over(s, path)
        wait_review_answerable(s, trace)
        s.goes_to_questions = False                    # he goes to his file, and stays there
        s.key("\033", delay=0.8)
        s.key("\0331", delay=0.5)
        if typed:
            s.key(typed, delay=0.5)
        s.goes_to_questions = True
        s.key(ALT.AI)
        s.key("O", delay=0.5)
        wait_review_answerable(s, trace)
        s.key("r", delay=0.5)
        assert wait_until(s, lambda: path.read_text() == SEED, WAIT_S, what="the old file"), "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, ["both written"]))
        back = _undone(s, 1)
    assert pane_says(pane, TOLD) == bool(typed), pane
    assert typed + SECOND in back, back


# @scenario SC-ai-unsaved-window-line-ends
@pytest.mark.parametrize("was,command", [
    (b"one\r\ntwo\r\n", "printf 'uno\\r\\ntwo\\r\\n' > t.c"), (b"one\r\ntwo\r\n", "printf 'uno\\ntwo\\n' > t.c"),
    (b"one\ntwo\n", "printf 'one\\r\\ntwo\\r\\n' > t.c")], ids=["crlf_stays", "crlf_to_lf", "lf_to_crlf"])
def test_a_window_a_command_changed_is_saved_with_its_files_line_ends(tmp_path, was, command):
    path = tmp_path / "t.c"
    with WpeSession(str(tmp_path), was, env_extra=_with_command(tmp_path, "built-in", command), rows=40, cols=100) as s:
        _commands_ran(s, tmp_path)
        left = path.read_bytes()
        s.key("a", delay=0.8)                          # the review: keep all
        s.key("\0331", delay=0.5)
        s.key("X", delay=0.5)
        s.key(SAVE)
        assert wait_until(s, lambda: path.read_bytes().startswith(b"X"), WAIT_S, what="the save"), _file_window(s)
    assert left != was
    assert path.read_bytes() == b"X" + left


# @scenario SC-ai-unsaved-window-line-ends
@pytest.mark.parametrize("was,command", [
    (b"one\r\ntwo\r\n", "printf 'uno\\ntwo\\n' > t.c"), (b"one\ntwo\n", "printf 'one\\r\\ntwo\\r\\n' > t.c"),
    (b"\xef\xbb\xbfone\r\ntwo\r\n", "printf 'one\\ntwo\\n' > t.c"),
    (b"\xef\xbb\xbfone\ntwo\n", "printf 'uno\\ntwo\\n' > t.c"),
    (b"one\ntwo\n", "printf '\\357\\273\\277one\\ntwo\\n' > t.c"), (b"one\ntwo", "printf 'uno\\ntwo\\n' > t.c")],
    ids=["crlf_to_lf", "lf_to_crlf", "mark_and_line_ends", "mark_taken_away", "mark_added", "last_break"])
def test_one_undo_brings_back_the_line_ends_a_command_changed(tmp_path, was, command):
    """Also the file's UTF-8 BOM, which no row shows, and with Keep Final newline its last line break."""
    path = tmp_path / "t.c"
    if not was.endswith(b"\n"):
        (tmp_path / ".config" / "xwpe").mkdir(parents=True)
        (tmp_path / ".config" / "xwpe" / "xwperc").write_text("[General]\nOptions2 : %d\n" % KEEP_FINAL_NEWLINE)
    with WpeSession(str(tmp_path), was, env_extra=_with_command(tmp_path, "built-in", command), rows=40, cols=100) as s:
        _commands_ran(s, tmp_path)
        left = path.read_bytes()
        s.key("a", delay=0.8)                          # the review: keep all
        _undone(s, 1)
        s.key(SAVE)
        assert wait_until(s, lambda: path.read_bytes() != left, WAIT_S, what="the save"), _file_window(s)
    assert path.read_bytes() == was


# @scenario SC-ai-unsaved-window-cut-off
@pytest.mark.parametrize("engine", ["he_stops_it", pytest.param("engine_dies", marks=requires("enable-ai-agent-host"))])
def test_a_window_shows_what_a_command_that_was_cut_off_wrote(tmp_path, engine):
    """He ends the task in the middle of a command, or the engine dies with no word of its command's end."""
    path, dies = tmp_path / "t.c", engine == "engine_dies"
    os.mkfifo(str(tmp_path / "hold"))                  # nobody writes into it: the command does not end by itself
    command = "echo '%s' > t.c; %s" % (FIRST, "kill $PPID" if dies else "cat hold")
    env = _with_command(tmp_path, "hosted" if dies else "built-in", command)
    with WpeSession(str(tmp_path), SEED, env_extra=env, rows=40, cols=100) as s:
        _started(s)
        assert wait_until(s, lambda: FIRST in path.read_text(), WAIT_S, what="the command's text"), _file_window(s)
        if not dies:
            s.key("\033")
        assert wait_screen(s, FIRST + " ", WAIT_S), "\n".join(s.display())
        assert wait_until(s, lambda: FIRST in _file_window(s), WAIT_S, what="the window"), "\n".join(s.display())


# @scenario SC-ai-unsaved-window-replace
def test_a_yes_to_replace_never_changes_other_text_than_the_words_asked_for(tmp_path):
    """Replace asks about an occurrence, and meanwhile a command puts other text in its place."""
    path = tmp_path / "t.c"
    os.mkfifo(str(tmp_path / "hold"))
    env = _with_command(tmp_path, "built-in", "cat hold; printf 'int main(void);\\nline two word\\n' > t.c")
    with WpeSession(str(tmp_path), "line one word\nline two word\n", env_extra=env, rows=40, cols=100) as s:
        _started(s)
        assert wait_pane_words(s, "running run_command", WAIT_S), "\n".join(s.display())
        s.key("\0331", delay=0.4)
        s.key(ALT.SEARCH, delay=0.4)
        s.key("r", delay=0.4)
        s.key("word", "\t", "WWWW", "\r", delay=0.3)
        assert wait_screen(s, "Replace this occurrence", WAIT_S), "\n".join(s.display())
        release_fifo_hold(str(tmp_path / "hold"))
        assert wait_until(s, lambda: "main" in path.read_text(), WAIT_S, what="the command's text")
        s.display(drain=1.5)
        for _ in range(2):
            s.key("y", delay=0.8)
        s.key("\033", delay=0.5)
        window = "\n".join(s.display()[:5])
    assert "int main(void);" in window and "line two WWWW" in window, window
