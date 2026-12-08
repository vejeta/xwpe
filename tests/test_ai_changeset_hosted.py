"""AI assistant -- the hosted engine's writes go through the checkpoint's door.

The hosted engine (an agent CLI run as a session) runs in its `manual` permission mode at
every dial, so it asks the editor about every edit.  The editor answers by its own dial
(auto and edits say yes without asking the user, ask asks) and copies the file BEFORE the
answer goes back, in a git checkpoint too, so the review shows the diff and `r` restores
the old text.  An edit the engine makes without asking is told to the checkpoint when its
result comes back: the pane says it has no copy and the review lists it as changed, no copy.

The engine is a deterministic stand-in (XWPE_AI_HOST_CMD) that speaks the stream-json of the
real CLI: a tool_use, a can_use_tool request, the editor's answer, the write, the tool_result.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_changeset_hosted.py (as wpe, built with --enable-ai-agent-host).
"""
import json
import re
import subprocess
import textwrap
from contextlib import contextmanager

import pytest
from host_tools import needs
from wpe_driver import (WpeSession, ALT, wait_review_answerable, wait_trace, wait_until,
                        wait_screen)
from test_ai_changeset import _ai_build, _revert_all, _trace_text, _git_repo, ORIG
from test_ai_changeset_record import _messages, _pane, _user_file, ALL_REVERTED, USER_DATA
from test_ai_host_dial_and_interrupt import _host_build

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(not _host_build(), reason="built without --enable-ai-agent-host"),
]

NEEDS_GIT = needs("git")
WAIT_S = 30
TOO_LARGE_BYTES = 4000000        # the most one before image holds
NEW_TEXT = "NEW TEXT OF THE FILE, LONGER THAN WHAT WAS THERE\n"
MARKS = r"(?:\[[^\]]*\] )*"
DIFF_ROW = r"%s:\d+: " + MARKS + r"\[AI\] \+\d+ -\d+"
CHANGED_ROW = r"%s:\d+: " + MARKS + r"\[AI\] changed, no copy"
LEFT_OUT = "left out of the checkpoint"
WROTE_NO_COPY = "was written with no copy"
HOST_TURN_ENDED = "host result is_error=0"

# The engine.  PLAN is json: {"edits": [{"tool", "path", "text", "ask"}], "batch": bool}.
# One at a time (batch false): the tool_use, then the request when "ask", then the write when
# it was allowed (or when no request was made), then the tool_result.  Batch: every tool_use,
# then every write, then every result, with no request, the way an engine that does not ask
# edits.  The stub never writes outside its own folder, the workspace.
STUB = textwrap.dedent('''\
    import sys, json
    PLAN = json.loads(%(plan)r)
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def use(n, e):
        blk = {"type": "tool_use", "id": "toolu_%%d" %% n, "name": e["tool"],
               "input": {"file_path": e["path"], "content": e["text"]}}
        if e.get("noid"):
            del blk["id"]
        emit({"type": "assistant", "message": {"content": [blk]}})
    def ask(n, e):
        emit({"type": "control_request", "request_id": "r%%d" %% n, "request": {
              "subtype": "can_use_tool", "tool_name": e["tool"],
              "input": {"file_path": e["path"], "content": e["text"]}}})
        return '"behavior":"allow"' in sys.stdin.readline().replace(" ", "")
    def write(e):
        with open(e["path"], "w") as fh:
            fh.write(e["text"])
    def result(n, ok):
        emit({"type": "user", "message": {"role": "user", "content": [{"type": "tool_result",
              "tool_use_id": "toolu_%%d" %% n, "is_error": not ok,
              "content": "done" if ok else "Denied by the user"}]}})
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    edits = PLAN["edits"]
    if PLAN["batch"]:
        for n, e in enumerate(edits): use(n, e)
        for e in edits: write(e)
        for n, e in enumerate(edits): result(n, True)
    else:
        for n, e in enumerate(edits):
            if e.get("early"): use(n, e)         # announced before any is asked about
        for n, e in enumerate(edits):
            if not e.get("early"): use(n, e)
            ok = ask(n, e) if e["ask"] else True
            if ok: write(e)
            result(n, ok)
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "STUBDONE"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    for _line in sys.stdin:                  # a session stays open until the editor ends it
        pass
''')


def _edit(path, tool="Write", text=NEW_TEXT, ask=True):
    return {"tool": tool, "path": path, "text": text, "ask": ask}


def _git_in(ws, *args):
    return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false",
                           *args], cwd=ws, check=True, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, text=True).stdout


def _rows_of(name, rows):
    return len(re.findall(r"(?:^|[ /.])%s:\d+: %s\[AI\]" % (re.escape(name), MARKS), rows, re.M))


def _diff_row(name, rows):
    return re.search(DIFF_ROW % re.escape(name), rows)


def _changed_row(name, rows):
    return re.search(CHANGED_ROW % re.escape(name), rows)


@contextmanager
def _hosted_run(tmp_path, workspace, policy, edits, batch=False, prepare=None, answer=None, ws=None,
                more_env=None):
    """A hosted turn in which the stand-in engine makes @edits, then the review's prompt.

    @workspace is "git" (t.c committed, so the checkpoint is git's) or "snapshot".  @answer is
    the key for the write box an ask dial shows (None: no box is expected).  @ws is the folder
    the editor is started in (default tmp_path), so a row can start it through a link.
    Yields (session, trace)."""
    folder = ws or tmp_path
    stub = tmp_path / "engine_stub.py"
    stub.write_text(STUB % {"plan": json.dumps({"edits": edits, "batch": batch})})
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": policy,
           "XWPE_AI_HOST_CMD": "python3 %s" % stub, "XWPE_AI_WEB": "1", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(state)}
    env.update(more_env or {})
    if workspace == "git":
        _git_repo(tmp_path)
    with WpeSession(str(folder), ORIG, env_extra=env, filename="t.c", cols=200, rows=40) as s:
        if prepare:
            prepare()
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("edit the files"); s.key("\r", delay=1.0)
        if answer:
            assert wait_screen(s, "APPROVE", tmo=15), "no box for the write under %s" % policy
            s.key(answer, delay=0.8)
        assert wait_trace(s, trace, HOST_TURN_ENDED, 30), "the engine never finished:\n" + _trace_text(trace)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key(chr(27), delay=1.0)                      # Esc at the prompt ends the session: the review
        wait_review_answerable(s, trace, WAIT_S)
        yield s, trace


def _full_trace(trace):
    """The whole trace of the run (the helper of the driver keeps only its tail)."""
    return trace.read_text(errors="replace")


def _door_before_answer(trace_text, path_name):
    """True when the trace has the door's line for @path_name before the answer's line."""
    door = re.search(r"checkpoint door \S*%s cover=1" % re.escape(path_name), trace_text)
    answer = re.search(r"host permission tool=\w+ allow=1", trace_text)
    return bool(door and answer and door.start() < answer.start())


# @scenario SC-ai-checkpoint-hosted-01
def test_snapshot_auto_write_of_an_unopened_file_is_copied_before_the_yes_and_restored(tmp_path):
    """notes exists and is not open.  The engine asks to Write it under the auto dial.  The
    editor says yes at once with its auto-approved line, but copies the file first: the trace
    has the door's line before the answer, the review shows the diff, and `r` writes the old
    text back (a copy taken after the write would hold the new text)."""
    def prepare():
        _user_file(tmp_path / "notes")
    with _hosted_run(tmp_path, "snapshot", "auto", [_edit("notes")], prepare=prepare) as (s, trace):
        pane = _pane(s, ["auto-approved", "notes"])
        rows = _messages(s)
        text = _full_trace(trace)
        assert (tmp_path / "notes").read_text() == NEW_TEXT, "the engine's write did not land"
        _revert_all(s, trace)
    assert "auto-approved (auto)" in pane, "the pane has no auto-approved line:\n" + pane
    assert _door_before_answer(text, "notes"), "the copy did not come before the answer:\n" + text
    assert _diff_row("notes", rows), "notes has no diff row:\n" + rows
    assert not _changed_row("notes", rows), "notes is listed with no copy:\n" + rows
    assert (tmp_path / "notes").read_text() == USER_DATA, "r did not put the old text back"


# @scenario SC-ai-checkpoint-hosted-02
@NEEDS_GIT
def test_git_edits_edit_of_an_untracked_file_is_copied_and_restored(tmp_path):
    """notes.txt is the user's and git does not track it.  The engine Edits it under the edits
    dial.  The door copied it in git mode too: a diff row, and `r` restores the old text."""
    def prepare():
        _user_file(tmp_path / "notes.txt")
    with _hosted_run(tmp_path, "git", "edits", [_edit("notes.txt", tool="Edit")], prepare=prepare) as (s, trace):
        pane = _pane(s, ["auto-approved", "notes.txt"])
        rows = _messages(s)
        text = _full_trace(trace)
        _revert_all(s, trace)
    assert "auto-approved (edits)" in pane, pane
    assert _door_before_answer(text, "notes.txt"), text
    assert _diff_row("notes.txt", rows), "notes.txt has no diff row:\n" + rows
    assert (tmp_path / "notes.txt").read_text() == USER_DATA, "r did not restore the untracked file"


# @scenario SC-ai-checkpoint-hosted-03
def test_an_edit_made_without_asking_is_said_and_listed_changed_no_copy(tmp_path):
    """The engine edits and never asks.  Its tool_result tells the editor the file was written:
    the pane says it has no copy in the checkpoint and the review lists it as changed, no copy."""
    def prepare():
        _user_file(tmp_path / "notes")
    edits = [_edit("notes", tool="Edit", ask=False)]
    with _hosted_run(tmp_path, "snapshot", "auto", edits, batch=True, prepare=prepare) as (s, trace):
        pane = _pane(s, [WROTE_NO_COPY, "notes"])
        rows = _messages(s)
        text = _full_trace(trace)
    assert WROTE_NO_COPY in pane, "the pane does not say the write has no copy:\n" + pane
    assert "checkpoint wrote" in text, text
    assert _changed_row("notes", rows), "notes is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-hosted-04
def test_a_turn_of_many_edits_made_without_asking_tells_the_checkpoint_of_every_one(tmp_path):
    """A turn with 33 edits, more than any list of the editor holds.  Every one is told to the
    checkpoint when its result comes back: the trace has 33 lines, none is dropped."""
    names = ["f%02d.dat" % n for n in range(33)]

    def prepare():
        for name in names:
            _user_file(tmp_path / name)
    edits = [_edit(name, ask=False) for name in names]
    with _hosted_run(tmp_path, "snapshot", "auto", edits, batch=True, prepare=prepare) as (s, trace):
        text = _full_trace(trace)
    told = re.findall(r"checkpoint wrote \S*/f\d\d\.dat", text)
    assert len(set(told)) == 33, "the checkpoint was told of %d of 33 edits:\n%s" % (len(set(told)), text[-1500:])


# @scenario SC-ai-checkpoint-hosted-05
def test_a_hosted_write_of_a_file_over_the_limit_is_said_and_listed_changed_no_copy(tmp_path):
    """big.bin is too large to copy.  The engine asks to Write it: the pane says it was left
    out of the checkpoint, and the review lists it as changed, no copy."""
    def prepare():
        (tmp_path / "big.bin").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    with _hosted_run(tmp_path, "snapshot", "auto", [_edit("big.bin")], prepare=prepare) as (s, trace):
        pane = _pane(s, [LEFT_OUT, "big.bin"])
        rows = _messages(s)
    assert LEFT_OUT in pane, "the pane does not say big.bin was left out:\n" + pane
    assert _changed_row("big.bin", rows), "big.bin is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-hosted-06
def test_a_write_the_user_denies_takes_no_copy_and_lists_nothing(tmp_path):
    """Under the ask dial the user answers n at the write box.  The engine's write is denied: no
    copy is taken (the trace has no door line), the file keeps its text, and the review is empty."""
    def prepare():
        _user_file(tmp_path / "notes")
    with _hosted_run(tmp_path, "snapshot", "ask", [_edit("notes")], prepare=prepare, answer="n") as (s, trace):
        text = _full_trace(trace)
    assert "host permission tool=Write allow=0" in text, text
    assert "checkpoint door" not in text, "a copy was taken for a write that was denied:\n" + text
    assert "checkpoint wrote" not in text, "a denied write was told to the checkpoint as written:\n" + text
    assert "changeset empty" in text, "the review is not empty:\n" + text
    assert (tmp_path / "notes").read_text() == USER_DATA, "a denied write changed the file"


# @scenario SC-ai-checkpoint-hosted-07
def test_ask_dial_write_the_user_allows_is_copied_before_it_lands(tmp_path):
    """Under the ask dial the user answers y at the write box.  The copy is taken before the
    answer goes back: the review shows the diff and `r` restores the old text."""
    def prepare():
        _user_file(tmp_path / "notes")
    with _hosted_run(tmp_path, "snapshot", "ask", [_edit("notes")], prepare=prepare, answer="y") as (s, trace):
        rows = _messages(s)
        text = _full_trace(trace)
        _revert_all(s, trace)
    assert _door_before_answer(text, "notes"), text
    assert _diff_row("notes", rows), rows
    assert (tmp_path / "notes").read_text() == USER_DATA, "r did not restore the file"


# @scenario SC-ai-checkpoint-hosted-08
def test_a_hosted_write_through_a_linked_workspace_is_copied_and_restored(tmp_path):
    """The workspace is reached through a link.  The engine's path is spelled the way the
    editor's own write spells it: the file is copied before the yes, listed once, restored."""
    real = tmp_path / "real"
    real.mkdir()
    link = tmp_path / "link"
    link.symlink_to(real)
    (real / "notes").write_text(USER_DATA)
    with _hosted_run(real, "snapshot", "auto", [_edit("notes")], ws=link) as (s, trace):
        rows = _messages(s)
        text = _full_trace(trace)
        _revert_all(s, trace)
    assert _door_before_answer(text, "notes"), "no copy before the yes through the link:\n" + text
    assert _diff_row("notes", rows), "notes has no diff row through the link:\n" + rows
    assert (real / "notes").read_text() == USER_DATA, "r did not restore the file through the link"


# @scenario SC-ai-checkpoint-hosted-09
def test_more_edits_than_the_editor_holds_at_once_are_each_asked_and_each_copied(tmp_path):
    """17 Writes, each asked about, each of an existing unopened file.  Every one is copied before
    its yes (no edit is told to the checkpoint as written before its own permission), none is
    listed as changed with no copy, and `r` restores all 17."""
    names = ["g%02d.dat" % n for n in range(17)]

    def prepare():
        for name in names:
            _user_file(tmp_path / name)
    edits = [dict(_edit(name), early=True) for name in names]
    with _hosted_run(tmp_path, "snapshot", "auto", edits, prepare=prepare) as (s, trace):
        text = _full_trace(trace)
        _revert_all(s, trace)
    copied = set(re.findall(r"checkpoint door \S*/(g\d\d\.dat) cover=1", text))
    assert len(copied) == 17, "%d of 17 edits were copied:\n%s" % (len(copied), text[-1500:])
    assert "checkpoint wrote" not in text, "an edit was told as written before it was copied:\n" + text[-1500:]
    assert all((tmp_path / name).read_text() == USER_DATA for name in names), "r did not restore every file"


# @scenario SC-ai-checkpoint-hosted-10
def test_an_edit_that_gives_no_tool_id_is_still_copied_before_its_yes(tmp_path):
    """The engine's tool_use carries no id, so its result cannot be matched.  The edit is not told
    to the checkpoint at the tool_use (that would refuse the copy): the copy is taken at the
    permission, the review has a diff row, and `r` restores the file."""
    def prepare():
        _user_file(tmp_path / "notes")
    edit = _edit("notes")
    edit["noid"] = True
    with _hosted_run(tmp_path, "snapshot", "auto", [edit], prepare=prepare) as (s, trace):
        rows = _messages(s)
        text = _full_trace(trace)
        _revert_all(s, trace)
    assert _door_before_answer(text, "notes"), text
    assert _diff_row("notes", rows) and not _changed_row("notes", rows), rows
    assert (tmp_path / "notes").read_text() == USER_DATA, "r did not restore the file"


# @scenario SC-ai-checkpoint-hosted-11
@pytest.mark.parametrize("spelling", ["./notes", "sub/../notes"])
def test_a_hosted_path_with_dots_is_one_file_with_one_row(tmp_path, spelling):
    """The engine names the file as `./notes` or `sub/../notes`.  The copy is filed under the one
    name the review uses: one row, a diff, and `r` restores the file."""
    def prepare():
        _user_file(tmp_path / "notes")
        (tmp_path / "sub").mkdir()
    with _hosted_run(tmp_path, "snapshot", "auto", [_edit(spelling)], prepare=prepare) as (s, trace):
        rows = _messages(s)
        _revert_all(s, trace)
    assert _rows_of("notes", rows) == 1, "notes has not exactly one row:\n" + rows
    assert _diff_row("notes", rows), "the one row is not the diff:\n" + rows
    assert (tmp_path / "notes").read_text() == USER_DATA, "r did not restore the file"


def _no_id(edit):
    """@edit as an engine that gives its tool_use no id makes it."""
    edit["noid"] = True
    return edit


# @scenario SC-ai-checkpoint-hosted-12
def test_a_denied_edit_that_gives_no_tool_id_is_not_told_as_written(tmp_path):
    """The ask dial, the engine's Write names no id, the user answers n.  Nothing was written, so
    the end of the turn must not tell the checkpoint of it: no `checkpoint wrote` line, no
    "written with no copy" in the pane, an empty review, the file as it was."""
    def prepare():
        _user_file(tmp_path / "notes")
    with _hosted_run(tmp_path, "snapshot", "ask", [_no_id(_edit("notes"))], prepare=prepare,
                     answer="n") as (s, trace):
        pane = _pane(s, ["host", "notes"])
        text = _full_trace(trace)
    assert "host permission tool=Write allow=0" in text, text
    assert "checkpoint wrote" not in text, "a denied edit was told as written:\n" + text
    assert WROTE_NO_COPY not in pane, "the pane says a denied edit was written:\n" + pane
    assert "changeset empty" in text, "the review is not empty:\n" + text
    assert (tmp_path / "notes").read_text() == USER_DATA, "a denied write changed the file"


# @scenario SC-ai-checkpoint-hosted-13
def test_an_edit_made_without_asking_and_without_an_id_is_told_at_the_turn_end(tmp_path):
    """The engine edits, never asks and gives its tool_use no id: nothing can match a result to
    it, so the end of the turn tells the checkpoint.  The trace has `checkpoint wrote`, the pane
    says it has no copy and the review lists the file changed, no copy."""
    def prepare():
        _user_file(tmp_path / "notes")
    edits = [_no_id(_edit("notes", tool="Edit", ask=False))]
    with _hosted_run(tmp_path, "snapshot", "auto", edits, batch=True, prepare=prepare) as (s, trace):
        pane = _pane(s, [WROTE_NO_COPY, "notes"])
        rows = _messages(s)
        text = _full_trace(trace)
    assert "checkpoint wrote" in text, "the end of the turn told nothing:\n" + text
    assert WROTE_NO_COPY in pane, "the pane does not say the write has no copy:\n" + pane
    assert _changed_row("notes", rows), "notes is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-hosted-14
@pytest.mark.parametrize("from_nth, told", [(1, 0), (2, 1)])
def test_an_edit_the_editor_could_not_hold_is_said_in_the_pane(tmp_path, from_nth, told):
    """No memory for the list of held edits (the test seam refuses it from the @from_nth edit on:
    1 is the list's growth, 2 is the copy of the text).  The engine edits twice without asking:
    the editor cannot tell the checkpoint of what it did not hold (it tells @told of them), so
    the pane says the review may not list a file, instead of losing the edit in silence."""
    def prepare():
        _user_file(tmp_path / "notes")
        _user_file(tmp_path / "more")
    edits = [_edit("notes", tool="Edit", ask=False), _edit("more", tool="Edit", ask=False)]
    with _hosted_run(tmp_path, "snapshot", "auto", edits, batch=True, prepare=prepare,
                     more_env={"XWPE_TEST_FAULT": "host-announce:%d" % from_nth}) as (s, trace):
        pane = _pane(s, ["could not be tracked"])
        text = _full_trace(trace)
    assert "an edit could not be tracked" in pane, "the pane does not say the edit was lost:\n" + pane
    assert len(re.findall(r"checkpoint wrote", text)) == told, "the edits told are not %d:\n%s" % (told, text)


# @scenario SC-ai-checkpoint-hosted-15
def test_a_denied_tool_that_is_not_an_edit_does_not_drop_an_unasked_edit_of_the_same_file(tmp_path):
    """A no-id Edit of notes is made without asking.  Then the engine asks about a tool that is
    not an edit (it names notes) and the user answers n.  The denial is about that tool: the
    Edit is still told to the checkpoint at the turn's end."""
    def prepare():
        _user_file(tmp_path / "notes")
    edits = [_no_id(_edit("notes", tool="Edit", ask=False)),
             _edit("notes", tool="Frobnicate", text="x\n")]
    with _hosted_run(tmp_path, "snapshot", "ask", edits, prepare=prepare, answer="n") as (s, trace):
        text = _full_trace(trace)
    assert "host permission tool=Frobnicate allow=0" in text, text
    assert "checkpoint wrote" in text, "the unasked edit was dropped by another tool's denial:\n" + text


# @scenario SC-ai-checkpoint-hosted-16
def test_a_denial_drops_one_held_edit_not_every_edit_of_the_file(tmp_path):
    """Two no-id edits of notes in one turn: the first, unasked, writes; the second is asked and
    denied.  One edit was written, so the checkpoint is told once, not twice and not never."""
    def prepare():
        _user_file(tmp_path / "notes")
    edits = [_no_id(_edit("notes", tool="Edit", ask=False)), _no_id(_edit("notes", tool="Write"))]
    with _hosted_run(tmp_path, "snapshot", "ask", edits, prepare=prepare, answer="n") as (s, trace):
        text = _full_trace(trace)
    assert "host permission tool=Write allow=0" in text, text
    assert len(re.findall(r"checkpoint wrote", text)) == 1, "the checkpoint was not told exactly once:\n" + text
