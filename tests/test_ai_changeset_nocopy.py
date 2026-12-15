"""AI assistant -- a file the run changed and the checkpoint holds no copy of is a row.

A checkpoint that holds no copy of a file (the file was too large to copy, or it
is one a command or a hosted engine wrote with nothing to look at first) used to
leave the review silent when the run rewrote it in place: "no files changed".
The judge now compares the look the checkpoint took of the file with the one the
review takes, and a file that is the same object but was written since is the row
"[AI] changed, no copy".  `r` leaves it, says so, and counts it as kept.

Each row below makes the run write a file the checkpoint cannot copy and reads
what the review lists, what `r` does on disk and what the last line says.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_changeset_nocopy.py (as wpe).
"""
import re
import textwrap

from host_tools import needs
from wpe_driver import WpeSession, ALT,wait_review_answerable, wait_trace
from gui_owner import REVERT_ALL_DONE
from build_config import requires
from test_ai_changeset import _auto_run, _revert_all, _trace_text
from test_ai_changeset_record import _messages, _pane, _run_cmd, _user_file, ALL_REVERTED, USER_DATA

pytestmark = [
    requires("enable-ai"),
]


WAIT_S = 30
# The stand-in for the hosted engine: it rewrites a file below the workspace in
# place, asks about nothing and reports no tool, so the editor is told of nothing.
QUIET_ENGINE = textwrap.dedent('''\
    import sys, json
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    with open("sub/x", "w") as fh:
        fh.write("REWRITTEN BY THE ENGINE, LONGER THAN BEFORE\\n")
    emit({"type": "system", "subtype": "init", "session_id": "quiet"})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "done quietly"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "ok"})
    while sys.stdin.readline():
        pass
''')

NEEDS_GIT = needs("git")
CHANGED_ROW = r"%s:\d+: \[AI\] changed, no copy"
CHANGED_SENTENCE = "changed during the run: "
CANNOT_PUT_BACK = "r cannot put it back"
TOO_LARGE_BYTES = 4000000        # the most one before image holds
NEW_TEXT = "NEW TEXT OF THE FILE, LONGER THAN WHAT WAS THERE\n"


def _row_of(name, rows):
    return re.search(CHANGED_ROW % re.escape(name), rows)


# @scenario SC-ai-checkpoint-nocopy-01
def test_a_file_too_large_to_copy_is_a_changed_no_copy_row_and_r_keeps_it(tmp_path):
    """x is over the copy's limit, so the checkpoint lists it and holds no copy.  The
    run's write_file rewrites it.  The review lists x as changed with no copy, the pane
    says r cannot put it back, and the last line of `r` counts it as kept."""
    (tmp_path / "x").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    reply = "TOOL write_file x\n%s@@END@@TURN@@DONE changed x" % NEW_TEXT
    with _auto_run(tmp_path, "snapshot", reply) as (s, t, trace):
        rows = _messages(s)
        pane = _pane(s, [CHANGED_SENTENCE])
        _revert_all(s, trace)
        after = _messages(s)
    assert _row_of("x", rows), "x is not listed as changed, no copy:\n" + rows
    assert CHANGED_SENTENCE in pane and CANNOT_PUT_BACK in pane, pane
    assert (tmp_path / "x").read_text() == NEW_TEXT, "r touched a file it holds no copy of"
    assert ALL_REVERTED not in after, "r said everything was reverted:\n" + after


# @scenario SC-ai-checkpoint-nocopy-05
def test_a_file_too_large_to_copy_keeps_its_bak_and_the_pane_says_where(tmp_path):
    """x.bak is the only copy of the old text of a file the checkpoint cannot hold: it is
    kept, the pane says once where the old text is and that r cannot restore the file, the
    review does not list the .bak, and `r` leaves it where it is."""
    (tmp_path / "x").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    reply = "TOOL write_file x\n%s@@END@@TURN@@DONE changed x" % NEW_TEXT
    with _auto_run(tmp_path, "snapshot", reply) as (s, t, trace):
        rows = _messages(s)
        pane = _pane(s, ["the old text is in"])
        _revert_all(s, trace)
    bak = tmp_path / "x.bak"
    assert bak.exists() and bak.stat().st_size == TOO_LARGE_BYTES + 1, "the old text was not kept in x.bak"
    assert "the old text is in %s; r cannot restore this file" % bak in pane.replace("\n", ""), pane
    assert "x.bak" not in rows, "the review lists the .bak:\n" + rows
    assert bak.exists(), "r removed the .bak"


# @scenario SC-ai-checkpoint-nocopy-02
def test_a_command_rewriting_a_file_in_place_is_a_changed_no_copy_row(tmp_path):
    """sub/u.txt is the user's, in a folder below the workspace and not open, so the
    snapshot holds no copy.  A command of the run rewrites it in place.  The review
    lists it, and `r` keeps the new text."""
    _user_file(tmp_path / "sub" / "u.txt")
    cmd = "echo REWRITTEN BY THE COMMAND, LONGER THAN THE USER DATA > sub/u.txt"
    with _auto_run(tmp_path, "snapshot", _run_cmd(cmd, tmp=tmp_path)) as (s, t, trace):
        rows = _messages(s)
        _revert_all(s, trace)
        after = _messages(s)
    assert _row_of("sub/u.txt", rows), "sub/u.txt is not listed as changed, no copy:\n" + rows
    assert (tmp_path / "sub" / "u.txt").read_text() != USER_DATA, "the command did not run"
    assert ALL_REVERTED not in after, after


# @scenario SC-ai-checkpoint-nocopy-03
@NEEDS_GIT
def test_a_command_rewriting_an_untracked_file_in_a_git_workspace_is_a_row(tmp_path):
    """notes.txt is untracked, so git's checkpoint holds no copy of it.  A command
    rewrites it in place; the review lists it, where it used to say nothing."""
    _user_file(tmp_path / "notes.txt")
    cmd = "echo REWRITTEN BY THE COMMAND, LONGER THAN THE USER DATA > notes.txt"
    with _auto_run(tmp_path, "git", _run_cmd(cmd, tmp=tmp_path)) as (s, t, trace):
        rows = _messages(s)
    assert _row_of("notes.txt", rows), "notes.txt is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-nocopy-04
def test_a_command_that_only_reads_a_file_lists_nothing_for_it(tmp_path):
    """A read is not a change: the file's status-change time is not touched by cat."""
    _user_file(tmp_path / "sub" / "u.txt")
    with _auto_run(tmp_path, "snapshot", _run_cmd("cat sub/u.txt", tmp=tmp_path)) as (s, t, trace):
        rows = _messages(s)
    assert "sub/u.txt" not in rows, "a read was listed as a change:\n" + rows


# @scenario SC-ai-checkpoint-nocopy-05
def test_a_dot_file_of_the_users_rewritten_by_a_command_is_an_ordinary_row(tmp_path):
    """The user's .env is not one of the editor's own names: a command that rewrites it
    gives a row like any other file."""
    _user_file(tmp_path / ".env", "SECRET=1\n")
    cmd = "echo SECRET=2-AND-LONGER-THAN-BEFORE > .env"
    with _auto_run(tmp_path, "snapshot", _run_cmd(cmd, tmp=tmp_path)) as (s, t, trace):
        rows = _messages(s)
    assert _row_of(".env", rows), ".env is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-nocopy-06
@requires("enable-ai-agent-host")
def test_a_hosted_engine_writing_without_asking_or_telling_is_a_row(tmp_path):
    """The engine rewrites sub/x in place and reports no tool, so the editor knew of
    nothing and could copy nothing.  The review, opened when the session ends, lists
    sub/x as changed with no copy, and `r` keeps the engine's text."""
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "x").write_text("old\n")
    engine = tmp_path / "engine.py"
    engine.write_text(QUIET_ENGINE)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_HOST_CMD": "python3 %s" % engine, "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state"))}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env,
                    filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("go"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "host result", WAIT_S), _trace_text(trace)
        s.key(ALT.AI); s.key("g"); s._drain(0.8)
        s.key("\033", delay=0.8)                         # Esc at the prompt ends the session
        wait_review_answerable(s, trace, WAIT_S)
        rows = _messages(s)
        s.key("r", delay=0.8)
        assert wait_trace(s, trace, REVERT_ALL_DONE, WAIT_S), _trace_text(trace)
        s._drain(1.0)
        after = _messages(s)
    assert _row_of("sub/x", rows), "sub/x is not listed as changed, no copy:\n" + rows
    assert (tmp_path / "sub" / "x").read_text().startswith("REWRITTEN"), "r put back a file it holds no copy of"
    assert ALL_REVERTED not in after, after
