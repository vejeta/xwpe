"""Two editors on one folder share the conversation's record by its rules.

Every turn has a name of its own, so two records join by name in the order of the turns' birth; a clear is an event
with a name of its own, so an editor that had not heard of it drops the turns it had from before and keeps the ones
it made since; what was read only grows.  Here the built-in chat of two editors with the scripted backend; the
hosted talk's rows are in test_ai_host_talk.py, and every order of the events is played by test_ai_record.c.
"""
import fcntl
import glob
import json
import os

from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen, wait_until

pytestmark = requires("enable-ai")

TEXT = "int main(void){return 0;}\n"
ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "mock answer"}
WAIT_S = 20


def _file(ws):
    """The built-in conversation's file of the folder as parsed JSON (a cleared one holds only the clear), None when
    there is no file."""
    for path in glob.glob(str(ws / ".local" / "state" / "xwpe" / "ai" / "*.session")):
        with open(path) as fh:
            data = json.load(fh)
        if not data.get("engine"):
            return data
    return None


def _record(ws):
    """The built-in conversation of the folder as parsed JSON, None when it holds no turn."""
    data = _file(ws)
    return data if data and data.get("messages") else None


def _turns(ws):
    record = _record(ws)
    return [m["content"] for m in record["messages"]] if record else []


def _ask(s, text, first, answers):
    """One question to the chat; waits until @answers answers are in the record's pane."""
    if first:
        s.key(ALT.AI)
        s.key("a", delay=0.6)
    s.key(text, delay=0.3)
    s.key("\r", delay=1.0)
    assert wait_until(s, lambda: "\n".join(s.display()).count("mock answer") >= answers, WAIT_S, what="the answer")


# @scenario SC-ai-agent-186
def test_a_clear_is_not_undone_by_the_other_editors_next_save(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as b:
        _ask(b, "question one", True, 1)
        assert wait_until(b, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("a", delay=0.6)                       # the chat of A holds the record B wrote
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("n", delay=0.8)                       # A clears
            assert wait_until(a, lambda: _record(ws) is None, WAIT_S, what="the clear to take the record away")
        _ask(b, "question two", False, 2)
        assert wait_until(b, lambda: "question two" in " ".join(_turns(ws)), WAIT_S, what="B's next turn to be kept")
    turns = " ".join(_turns(ws))
    assert "question one" not in turns, "the cleared turns came back with B's save: %s" % turns
    assert _file(ws)["record"].get("cleared"), _file(ws)


# @scenario SC-ai-agent-186
def test_two_clears_in_a_row_do_not_take_what_the_other_editor_says_next(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as b:
        _ask(b, "question one", True, 1)
        assert wait_until(b, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("a", delay=0.6)
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("n", delay=0.8)                       # A clears ...
            assert wait_until(a, lambda: _record(ws) is None, WAIT_S, what="the first clear")
            a.key(ALT.AI)
            a.key("n", delay=0.8)                       # ... and again
            _ask(b, "question two", False, 2)           # B has not heard of either: what it says next stays
            assert wait_until(b, lambda: "question two" in " ".join(_turns(ws)), WAIT_S, what="B's next turn to be kept")
            _ask(a, "question three", False, 1)         # A's next save, whose clears are ahead of the file's
            assert wait_until(a, lambda: "question three" in " ".join(_turns(ws)), WAIT_S, what="A's turn to be kept")
    turns = " ".join(_turns(ws))
    assert "question one" not in turns, "a cleared turn came back: %s" % turns
    assert "question two" in turns and "question three" in turns, "what was said after the clears was lost: %s" % turns


# @scenario SC-ai-agent-186
def test_a_clear_is_done_or_not_done_and_a_held_record_says_press_again(tmp_path):
    """Another editor holds the record: the clear is not made, here or on the disk, and nothing waits (the editor takes
    keys at once); the line says "NOT cleared ... Press again", the talk is still there, and when the record is let go
    the same key clears it."""
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
        _ask(a, "question one", True, 1)
        assert wait_until(a, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        folder = ws / ".local" / "state" / "xwpe" / "ai"
        fd = os.open(str(folder), os.O_RDONLY | os.O_DIRECTORY)
        fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            a.key(ALT.AI)
            a.key("n", delay=0.8)
            assert wait_until(a, lambda: "press again" in "\n".join(a.display()), WAIT_S,
                              what="the line that says the clear was not made"), "\n".join(a.display())
            assert "question one" in " ".join(_turns(ws)), "the record was changed while it was locked"
        finally:
            fcntl.flock(fd, fcntl.LOCK_UN)
            os.close(fd)
        a.key(ALT.AI)
        a.key("n", delay=0.8)                           # the record is free: the same key clears it
        assert wait_until(a, lambda: _record(ws) is None, WAIT_S, what="the clear to reach the disk")


# @scenario SC-ai-agent-186
def test_a_clear_whose_file_cannot_be_written_leaves_the_talk_whole_and_says_which_file(tmp_path):
    """The file first, then the memory: the state folder cannot be written, so nothing is cleared, here or on the disk:
    the line says "NOT cleared: cannot write" and names the file, and the next question still sees the talk."""
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
        _ask(a, "question one", True, 1)
        assert wait_until(a, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        folder = ws / ".local" / "state" / "xwpe" / "ai"
        os.chmod(folder, 0o500)
        try:
            a.key(ALT.AI)
            a.key("n", delay=0.8)
            assert wait_until(a, lambda: "NOT cleared: cannot write" in " ".join(" ".join(a.display()).split()), WAIT_S,
                              what="the line that says the clear was not made"), "\n".join(a.display())
            assert "question one" in " ".join(_turns(ws)), "the talk on the disk was changed"
        finally:
            os.chmod(folder, 0o700)
        _ask(a, "question two", False, 2)
        assert wait_until(a, lambda: "question one" in " ".join(_turns(ws)) and "question two" in " ".join(_turns(ws)),
                          WAIT_S, what="the talk to go on whole"), " ".join(_turns(ws))


# @scenario SC-ai-agent-186
def test_with_no_state_folder_a_clear_is_made_in_memory_and_that_is_the_truth(tmp_path):
    ws = tmp_path
    blocker = ws / "blocker"
    blocker.write_text("a file, not a folder\n")
    env = dict(ENV, XDG_STATE_HOME=str(blocker / "state"))
    with WpeSession(str(ws), TEXT, env_extra=env) as a:
        _ask(a, "question one", True, 1)
        a.key(ALT.AI)
        a.key("n", delay=0.8)
        assert wait_until(a, lambda: "cleared" in " ".join(a.display()), WAIT_S, what="the clear's line"), "\n".join(a.display())
        assert "NOT cleared" not in " ".join(a.display()), "a clear with nothing on the disk was refused"


# @scenario SC-ai-agent-186
def test_the_refusal_keeps_its_words_at_40_columns_and_what_was_read_still_counts(tmp_path):
    """"NOT cleared" and "press again" are both on the row at 40 columns, and the refused clear leaves the talk's read set
    as it was: what the talk read is still in the file after its next turn."""
    ws = tmp_path
    (ws / "notes.txt").write_text("ordinary notes\n")
    env = dict(ENV, XWPE_AI_POLICY="auto", XWPE_AI_MOCK_REPLY="TOOL read_file notes.txt@@TURN@@mock answer")
    with WpeSession(str(ws), TEXT, env_extra=env, cols=40) as a:
        _ask(a, "read the notes", True, 1)
        assert wait_until(a, lambda: "notes.txt" in str((_file(ws) or {}).get("read", "")), WAIT_S, what="the read to be kept")
        folder = ws / ".local" / "state" / "xwpe" / "ai"
        fd = os.open(str(folder), os.O_RDONLY | os.O_DIRECTORY)
        fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            a.key(ALT.AI)
            a.key("n", delay=0.8)
            assert wait_until(a, lambda: "press again" in " ".join(a.display()), WAIT_S, what="the refusal"), "\n".join(a.display())
            assert "NOT cleared" in " ".join(a.display()), "\n".join(a.display())
        finally:
            fcntl.flock(fd, fcntl.LOCK_UN)
            os.close(fd)
        assert "notes.txt" in str((_file(ws) or {}).get("read", "")), "what was read was lost by the refused clear"


# @scenario SC-ai-agent-186
def test_a_save_that_found_the_record_held_is_made_when_it_lets_go_with_no_key_pressed(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
        _ask(a, "question one", True, 1)
        assert wait_until(a, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        folder = ws / ".local" / "state" / "xwpe" / "ai"
        fd = os.open(str(folder), os.O_RDONLY | os.O_DIRECTORY)
        fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            _ask(a, "question two", False, 2)           # he types on at once: the editor does not stop for the lock
            assert "question two" not in " ".join(_turns(ws)), "the turn was written while the record was held"
        finally:
            fcntl.flock(fd, fcntl.LOCK_UN)
            os.close(fd)
        assert wait_until(a, lambda: "question two" in " ".join(_turns(ws)), WAIT_S,
                          what="the turn to be saved when the record was let go")
    turns = " ".join(_turns(ws))
    assert "question one" in turns and "question two" in turns, turns


# @scenario SC-ai-agent-186
def test_an_editor_that_ends_while_the_record_is_held_says_the_conversation_could_not_be_kept(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
        _ask(a, "question one", True, 1)
        assert wait_until(a, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        folder = ws / ".local" / "state" / "xwpe" / "ai"
        fd = os.open(str(folder), os.O_RDONLY | os.O_DIRECTORY)
        fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            _ask(a, "question two", False, 2)
            a.key("\033")                               # leave the pane, then end the editor while the record is held
            a.key("\033x", delay=0.8)
            a.ended_within(30)
            assert "could not be kept" in " ".join(" ".join(a.display()).split()), "\n".join(a.display())
        finally:
            fcntl.flock(fd, fcntl.LOCK_UN)
            os.close(fd)
    assert "question two" not in " ".join(_turns(ws)), "the held record was written"


# @scenario SC-ai-agent-186
def test_the_turns_made_after_a_clear_by_one_editor_and_by_the_other_are_both_kept(tmp_path):
    ws = tmp_path
    with WpeSession(str(ws), TEXT, env_extra=ENV) as b:
        _ask(b, "question one", True, 1)
        assert wait_until(b, lambda: "question one" in " ".join(_turns(ws)), WAIT_S, what="the first turn to be kept")
        with WpeSession(str(ws), TEXT, env_extra=ENV) as a:
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("a", delay=0.6)
            a._drain(0.5)
            a.key(ALT.AI)
            a.key("n", delay=0.8)
            assert wait_until(a, lambda: _record(ws) is None, WAIT_S, what="the clear")
            _ask(a, "question three", False, 1)
            _ask(a, "question four", False, 2)
            assert wait_until(a, lambda: "question four" in " ".join(_turns(ws)), WAIT_S, what="A's turns to be kept")
        _ask(b, "question two", False, 2)
        assert wait_until(b, lambda: "question two" in " ".join(_turns(ws)), WAIT_S, what="B's turn to be kept")
    turns = " ".join(_turns(ws))
    assert "question one" not in turns, "the cleared turn came back: %s" % turns
    assert "question three" in turns and "question four" in turns and "question two" in turns, \
        "a turn made after the clear was lost: %s" % turns
