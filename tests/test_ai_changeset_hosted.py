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
import os
import re
import subprocess
import textwrap
from contextlib import contextmanager

import pytest
import host_git
from host_tools import needs
from gui_owner import box_settled
from wpe_driver import (WpeSession, ALT, wait_review_answerable, wait_trace, wait_until,
                        wait_screen, wait_box_keys)
from build_config import requires
from test_ai_changeset import _revert_all, _trace_text, _git_repo, _commit_all, ORIG
from test_ai_changeset_record import _messages, _pane, _user_file, ALL_REVERTED, USER_DATA
from test_ai_bak_owner import _leftovers, USER_EDIT, USERS_OWN_BAK, FIRST_TEXT, SECOND_TEXT

pytestmark = [
    requires("enable-ai"),
    requires("enable-ai-agent-host"),
]

NEEDS_GIT = needs("git")
WAIT_S = 30
def _before_image_max():
    """The most one before image holds, read from the product's own constant."""
    header = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "we_ai_path.h")
    with open(header) as fh:
        return int(re.search(r"#define\s+WPE_AI_BEFORE_IMAGE_MAX\s+(\d+)", fh.read()).group(1))


TOO_LARGE_BYTES = _before_image_max()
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
# Three more keys of one edit stand for an engine the editor cannot follow: "elsewhere" (it
# wrote a place the stub cannot reach, so it writes nothing here and only reports the path it
# named), "says_written" (its result reports the edit as done whatever the editor answered)
# and "ask_path" (its request spells the file another way than its tool_use did).  "old" is the
# text an Edit says it replaces (default the file as it is) and "nowrite" makes an engine report
# an edit done without writing it.  "ask_noid" leaves the id out of the request only, "ask_id"
# gives the request an id no tool has, "ask_first" sends the request before the tool_use and
# "use_id" gives two edits one tool id.  "late" holds an edit's result back until the next edit
# that is not late begins (or the end), as parallel tools do, and "retry_old" has the request made
# first with that old text, which the editor refuses, then again with the real one.  "noid"
# leaves the id out of the tool_use and out of the request, as an engine that gives none.
STUB = textwrap.dedent('''\
    import os, sys, json
    PLAN = json.loads(%(plan)r)
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def keys(e):                                 # each tool's own keys, as the engine sends them
        if e["tool"] == "Edit":
            try:
                with open(e["path"]) as fh:
                    old = fh.read()
            except OSError:
                old = ""
            return {"file_path": e["path"], "old_string": e.get("old", old), "new_string": e["text"]}
        return {"file_path": e["path"], "content": e["text"]}
    def uid(n, e):                               # the id of the tool: its own, or one two edits share
        return e.get("use_id") or "toolu_%%d" %% n
    def use(n, e):
        blk = {"type": "tool_use", "id": uid(n, e), "name": e["tool"],
               "input": keys(e)}
        if e.get("noid"):
            del blk["id"]
        emit({"type": "assistant", "message": {"content": [blk]}})
    def ask(n, e):
        inp = keys(e)
        if e.get("ask_path") is not None:      # the request spells the file another way
            inp["file_path"] = e["ask_path"]
        req = {"subtype": "can_use_tool", "tool_name": e["tool"], "input": inp}
        if e.get("ask_id"):                      # an id no tool of the turn has
            req["tool_use_id"] = e["ask_id"]
        elif not e.get("noid") and not e.get("ask_noid"):
            req["tool_use_id"] = uid(n, e)       # the id of the tool the request asks about
        emit({"type": "control_request", "request_id": "r%%d" %% n, "request": req})
        line = sys.stdin.readline()
        if PLAN.get("said"):                     # what the editor told the engine, for a row to read
            try:
                said = json.loads(line)["response"]["response"].get("message", "")
            except Exception:
                said = ""
            with open(PLAN["said"], "a") as fh:
                fh.write(said + "\\n")
        return '"behavior":"allow"' in line.replace(" ", "")
    def pre(e):                                  # what someone else does to the files while the run goes on
        if e.get("wait_for"):
            open(e["wait_for"]).close()          # a fifo: the open waits until the row has set its trap
        if e.get("chmod"):
            os.chmod(e["chmod"][0], e["chmod"][1])
        if e.get("before") is not None:
            with open(e["path"], "w") as fh:
                fh.write(e["before"])
    def write(e):
        if e.get("elsewhere"):                 # it wrote a place the stub cannot reach
            return
        with open(e["path"], "w") as fh:
            fh.write(e.get("lands", e["text"]))   # "lands": the engine changes the bytes it sends
    def result(n, e, ok):
        emit({"type": "user", "message": {"role": "user", "content": [{"type": "tool_result",
              "tool_use_id": uid(n, e), "is_error": not ok,
              "content": "done" if ok else "Denied by the user"}]}})
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    edits = PLAN["edits"]
    if PLAN["batch"]:
        for n, e in enumerate(edits): use(n, e)
        for e in edits: write(e)
        for n, e in enumerate(edits): result(n, e, True)
    else:
        late = []
        def flush():                             # the results held back, sent in order
            for n, e, said_done in late: result(n, e, said_done)
            del late[:]
        for n, e in enumerate(edits):
            if e.get("early"): use(n, e)         # announced before any is asked about
        for n, e in enumerate(edits):
            if not e.get("late"): flush()
            pre(e)
            if e.get("ask_first") and e["ask"]:  # its request comes before its tool_use
                if e.get("retry_old") is None:
                    ok = ask(n, e)
                    use(n, e)
                else:                            # refused first, asked again after its tool_use
                    ask(n, dict(e, old=e["retry_old"]))
                    use(n, e)
                    ok = ask(n, e)
            else:
                if not e.get("early"): use(n, e)
                if e.get("retry_old") is not None and e["ask"]:
                    ask(n, dict(e, old=e["retry_old"]))   # refused, then asked again
                ok = ask(n, e) if e["ask"] else True
            said_done = ok or bool(e.get("says_written"))   # an engine that writes and reports done anyway
            if said_done and not e.get("nowrite"): write(e)
            if e.get("late"): late.append((n, e, said_done))
            else: result(n, e, said_done)
        flush()
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "STUBDONE"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    for _line in sys.stdin:                  # a session stays open until the editor ends it
        pass
''')


def _edit(path, tool="Write", text=NEW_TEXT, ask=True):
    return {"tool": tool, "path": path, "text": text, "ask": ask}


def _said_path(tmp_path):
    """The file the stand-in engine writes the editor's answers to: in the workspace, the one place
    the engine may write, and no name a row looks for."""
    return tmp_path / "engine.said"


def _git_in(ws, *args):
    return host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false",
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
                more_env=None, said=False):
    """A hosted turn in which the stand-in engine makes @edits, then the review's prompt.

    @workspace is "git" (t.c committed, so the checkpoint is git's) or "snapshot".  @answer is
    the key for the write box an ask dial shows (None: no box is expected).  @ws is the folder
    the editor is started in (default tmp_path), so a row can start it through a link.
    Yields (session, trace)."""
    folder = ws or tmp_path
    stub = tmp_path / "engine_stub.py"
    plan = {"edits": edits, "batch": batch, "said": str(_said_path(tmp_path)) if said else ""}
    stub.write_text(STUB % {"plan": json.dumps(plan)})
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
            wait_box_keys(s, trace, box_settled("diff-box"), 15)    # the write's own diff box, as for the editor's write
            s.key(answer, delay=0.8)
        assert wait_trace(s, trace, HOST_TURN_ENDED, 30), "the engine never finished:\n" + _trace_text(trace)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key(chr(27), delay=1.0)                      # Esc at the prompt ends the session: the review
        wait_review_answerable(s, trace, WAIT_S, he_opens_it=True)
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


# @scenario SC-ai-checkpoint-hosted-01
def test_a_changed_file_whose_diff_has_no_memory_is_still_listed_and_restored(tmp_path):
    """As the row above, with the diff short of memory (the seam diff:1 refuses its first allocation and
    every one after): notes is still listed in the review, with a row that says its change could not be
    compared, and `r` writes the old text back.  Mutation: ws_rows_of_edit lists nothing when the diff
    ran out of memory (red on e169ad65 the same way)."""
    def prepare():
        _user_file(tmp_path / "notes")
    with _hosted_run(tmp_path, "snapshot", "auto", [_edit("notes")], prepare=prepare,
                     more_env={"XWPE_TEST_FAULT": "diff:1"}) as (s, trace):
        rows = _messages(s)
        assert (tmp_path / "notes").read_text() == NEW_TEXT, "the engine's write did not land"
        _revert_all(s, trace)
    assert re.search(r"notes:1: %s\[AI\] changed, not compared \(out of memory\)" % MARKS, rows), \
        "notes is not listed:\n" + rows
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


# @scenario SC-ai-checkpoint-hosted-17
def test_an_edit_at_a_place_the_editor_cannot_judge_is_said_not_left_silent(tmp_path):
    """The engine names a `~` path: it expanded the path itself and wrote where the editor cannot
    follow, so the review can hold no row for the file.  The pane says the place cannot be judged
    and that the review may not list it, where it used to say nothing at all."""
    edit = _edit("~/notes", ask=False)
    edit["elsewhere"] = True
    with _hosted_run(tmp_path, "snapshot", "auto", [edit]) as (s, trace):
        pane = _pane(s, ["a place the editor cannot judge", "the review may not list it"])
        rows = _messages(s)
        text = _full_trace(trace)
    flat = pane.replace("\n", "")
    assert "a place the editor cannot judge" in flat, "the pane does not say the write it cannot place:\n" + pane
    assert "the review may not list it" in flat, "the pane does not say the review may miss it:\n" + pane
    assert "~/notes" in flat, "the pane does not name the path the engine gave:\n" + pane
    assert "no place the editor can judge: ~/notes" in text, "the trace does not name it:\n" + text
    assert "checkpoint wrote" not in text, "a place the editor cannot judge was told to the checkpoint:\n" + text
    assert not _changed_row("notes", rows), "the review lists a file the editor cannot place:\n" + rows


# @scenario SC-ai-checkpoint-hosted-18
def test_a_denied_edit_the_engine_reports_done_is_told_as_refused(tmp_path):
    """Under the ask dial the user answers n to a Write whose request spells the file by its whole
    path while its tool_use spelled it by its name, and the engine then reports the edit as done.
    The denial ends the held edit by the id its request carried, so the edit is never told as an
    ordinary write, but the pane says plainly that an edit the user refused was reported as done,
    naming the file, and the review lists the file as changed with no copy."""
    def prepare():
        _user_file(tmp_path / "notes")
    edit = _edit("notes")
    edit["ask_path"] = str(tmp_path / "notes")
    edit["says_written"] = True
    with _hosted_run(tmp_path, "snapshot", "ask", [edit], prepare=prepare, answer="n") as (s, trace):
        pane = _pane(s, ["an edit you refused was reported as done"])
        rows = _messages(s)
        text = _full_trace(trace)
    flat = pane.replace("\n", "")
    assert "host permission tool=Write allow=0" in text, text
    assert "an edit you refused was reported as done" in flat, "the pane does not say it:\n" + pane
    assert "notes" in flat.split("an edit you refused was reported as done", 1)[1], "the file is not named:\n" + pane
    assert len(re.findall(r"checkpoint wrote", text)) == 1, "the checkpoint was not told exactly once:\n" + text
    assert _changed_row("notes", rows), "the review does not list notes as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-hosted-20
def test_a_denied_edit_reported_done_on_a_file_with_no_copy_is_listed_changed_no_copy(tmp_path):
    """big.bin is one byte over what a before image holds, so the checkpoint holds no copy.  The
    editor refuses a write of a file that size itself, so no box is shown and nobody was asked:
    the engine writes it and reports it done anyway, and the pane says an edit the editor refused
    was reported as done (not one you refused), and the review lists big.bin as changed, no copy."""
    def prepare():
        (tmp_path / "big.bin").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    edit = _edit("big.bin")
    edit["ask_path"] = str(tmp_path / "big.bin")
    edit["says_written"] = True
    with _hosted_run(tmp_path, "snapshot", "ask", [edit], prepare=prepare) as (s, trace):
        pane = _pane(s, ["an edit the editor refused was reported as done"])
        rows = _messages(s)
    flat = pane.replace("\n", "")
    assert "an edit the editor refused was reported as done" in flat, pane
    assert "you refused" not in flat, "the pane says the user refused what nobody asked:\n" + pane
    assert _changed_row("big.bin", rows), "big.bin is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-hosted-19
def test_a_denied_edit_whose_result_is_an_error_says_nothing_new(tmp_path):
    """The normal denial: the request spells the file another way than the tool_use, the user
    answers n and the engine's result is an error.  The id ends the edit: no `checkpoint wrote`,
    no refusal line, no written line in the pane, an empty review."""
    def prepare():
        _user_file(tmp_path / "notes")
    edit = _edit("notes")
    edit["ask_path"] = str(tmp_path / "notes")
    with _hosted_run(tmp_path, "snapshot", "ask", [edit], prepare=prepare, answer="n") as (s, trace):
        pane = _pane(s, ["host", "notes"])
        text = _full_trace(trace)
    flat = pane.replace("\n", "")
    assert "host permission tool=Write allow=0" in text, text
    assert "checkpoint wrote" not in text, "a denied edit was told as written:\n" + text
    assert "an edit you refused was reported as done" not in flat, pane
    assert WROTE_NO_COPY not in flat, "the pane says a denied edit was written:\n" + pane
    assert "changeset empty" in text, "the review is not empty:\n" + text


# --- the .bak of a hosted write: the same door answer and the same write owner as the tool's ------

WORKSPACES_HOSTED = [pytest.param("snapshot"), pytest.param("git", marks=NEEDS_GIT)]
OLD_HELD, OLD_OWN = 1, 2          # WpeCkOld, as the door's trace line numbers it


def _hosted_seed(tmp_path, workspace, files):
    """The files the run starts with: written, and committed in a git workspace."""
    def prepare():
        for name, text in files.items():
            (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
            (tmp_path / name).write_text(text)
        if workspace == "git":
            _commit_all(tmp_path, "seed")
    return prepare


def _door_olds(trace, name):
    """The door's answers (WpeCkOld numbers) for the file called @name, in order."""
    return [int(n) for n in re.findall(r"checkpoint door \S*/%s cover=\d+ old=(\d+)" % re.escape(name),
                                       _full_trace(trace))]


def _engine_was_told(tmp_path):
    """What the editor answered the stand-in engine at each request, one line each."""
    path = _said_path(tmp_path)
    return path.read_text().splitlines() if path.exists() else []


# @scenario SC-bak-owner-H1
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_a_user_edit_made_during_the_run_is_kept_in_u_c_bak_and_the_users_own_bak_stays(tmp_path, workspace):
    """u.c is edited on disk after the run began, then the engine asks to write it.  The text nobody else holds
    is in u.c.ai-bak before the yes goes back, and the user's own u.bak is as it was.  The pane says where the text
    is, the review row of u.c names the copy, `r` leaves the copy alone and the review does not list it.

    Red on 52765fbb: the door's answer is thrown away, so the edit is in no file."""
    u = tmp_path / "u.c"
    edits = [dict(_edit("u.c"), before=USER_EDIT)]
    seed = _hosted_seed(tmp_path, workspace, {"u.c": ORIG, "u.bak": USERS_OWN_BAK})
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=seed) as (s, trace):
        written = u.read_text()
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
        own = (tmp_path / "u.bak").read_text() if (tmp_path / "u.bak").exists() else None
        pane = _pane(s, ["u.c.ai-bak"])
        rows = _messages(s)
        _revert_all(s, trace)
        after = _messages(s)
    assert written == NEW_TEXT, "the engine's write did not land"
    assert kept == USER_EDIT, "the user's edit is in no file: u.c.ai-bak is %r" % kept
    assert own == USERS_OWN_BAK, "the user's own u.bak was changed: %r" % own
    assert "u.c.ai-bak" in pane.replace("\n", ""), "the pane does not say where the edit is:\n" + pane
    assert "(kept: u.c.ai-bak)" in rows, "the review row names no copy:\n" + rows
    assert (tmp_path / "u.c.ai-bak").read_text() == USER_EDIT, "r changed the kept copy"
    assert "u.c.ai-bak:" not in after, "the review lists the copy as a file of the run:\n" + after


# @scenario SC-bak-owner-H2
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_edit_then_write_then_write_keeps_the_edit(tmp_path, workspace):
    """The user's edit goes to u.c.ai-bak at the engine's first write.  The engine's second write is over the text its
    own first write left (the file as its result came back), so it keeps nothing more and the edit stays in a file.

    Red on 52765fbb: no copy is made at the first write."""
    u = tmp_path / "u.c"
    edits = [dict(_edit("u.c", text=FIRST_TEXT), before=USER_EDIT), _edit("u.c", text=SECOND_TEXT)]
    seed = _hosted_seed(tmp_path, workspace, {"u.c": ORIG})
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=seed) as (s, trace):
        written = u.read_text()
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
        left = _leftovers(tmp_path)
        olds = _door_olds(trace, "u.c")
    assert written == SECOND_TEXT, "the engine did not write u.c twice"
    assert kept == USER_EDIT, "the user's edit is in no file after the second write: u.c.ai-bak is %r" % kept
    assert left == ["u.c.ai-bak"], "the second write left another copy: %r" % left
    assert olds[-1] == OLD_OWN, "the second write was not known as over the engine's own text: %r" % olds


# @scenario SC-bak-owner-H3
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_a_write_the_checkpoint_holds_leaves_the_users_own_bak_as_it_was(tmp_path, workspace):
    """The user's own t.bak is there before the run.  The engine writes t.c, which nobody edited: the door says the
    checkpoint holds the text, no copy is made, t.bak is byte for byte what it was and `r` gives t.c back.

    Red on 52765fbb: the hosted door's line carries no answer (no `old=`)."""
    seed = _hosted_seed(tmp_path, workspace, {"t.bak": USERS_OWN_BAK})
    with _hosted_run(tmp_path, workspace, "auto", [_edit("t.c")], prepare=seed) as (s, trace):
        left = _leftovers(tmp_path)
        own = (tmp_path / "t.bak").read_text() if (tmp_path / "t.bak").exists() else None
        olds = _door_olds(trace, "t.c")
        _revert_all(s, trace)
    assert olds == [OLD_HELD], "the door did not say the checkpoint holds the text: %r" % olds
    assert own == USERS_OWN_BAK, "the user's own t.bak was changed or removed: %r" % own
    assert left == ["t.bak"], "a copy was left beside a file the checkpoint holds: %r" % left
    assert (tmp_path / "t.c").read_text() == ORIG, "r did not put the text back"


# @scenario SC-bak-owner-H4
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_writing_twice_with_nobody_editing_leaves_no_copy_at_all(tmp_path, workspace):
    """The second write is over the engine's own first text and the first over a text the checkpoint holds: the door
    says so each time, no copy of either exists in any style of name, and `r` gives back the text from the start.

    Red on 52765fbb: the hosted door's line carries no answer."""
    edits = [_edit("t.c", text=FIRST_TEXT), _edit("t.c", text=SECOND_TEXT)]
    with _hosted_run(tmp_path, workspace, "auto", edits) as (s, trace):
        left = _leftovers(tmp_path)
        olds = _door_olds(trace, "t.c")
        _revert_all(s, trace)
    assert olds == [OLD_HELD, OLD_OWN], "the door's answers are %r" % olds
    assert not left, "a copy is left though the checkpoint and the engine's own text hold every old text: %r" % left
    assert (tmp_path / "t.c").read_text() == ORIG, "r did not put the text from the start back"


# @scenario SC-bak-owner-H5
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_a_write_that_cannot_keep_the_only_copy_of_a_text_is_refused_and_the_engine_is_told_why(tmp_path, workspace):
    """The user edits sub/u.c after the run began and sub takes no new file, so the copy of their text cannot be
    made.  The answer to the engine is no: u.c still holds the edit, the pane says nothing was written and, for this
    cause, that the folder must be made writable, and the engine reads that sentence, not "Denied by the user".

    Red on 52765fbb: the yes goes back, the engine writes and the edit is gone."""
    u = tmp_path / "sub" / "u.c"
    edits = [dict(_edit("sub/u.c"), before=USER_EDIT, chmod=["sub", 0o500])]
    seed = _hosted_seed(tmp_path, workspace, {"sub/u.c": ORIG})
    try:
        with _hosted_run(tmp_path, workspace, "auto", edits, prepare=seed, said=True) as (s, trace):
            pane = _pane(s, ["Nothing was written"])
            held = u.read_text()
            text = _full_trace(trace)
    finally:
        os.chmod(tmp_path / "sub", 0o700)
    told = " ".join(_engine_was_told(tmp_path))
    flat = pane.replace("\n", "")
    assert held == USER_EDIT, "the engine wrote over the user's text with no copy of it:\n" + held
    assert "Nothing was written" in flat and "could not be made" in flat and "make it writable, then ask again" in flat, pane
    assert "Free space" not in flat and "Free space" not in told, "the advice does not follow the cause: %r" % told
    assert "Nothing was written" in told and "Denied by the user" not in told, "the engine was told: %r" % told
    assert "host permission tool=Write allow=0" in text, text
    assert "checkpoint wrote" not in text, "a refused write was told to the checkpoint as written:\n" + text


USERS_OWN_WHOLE = "the user's own hand copy, cp u.c u.c.ai-bak\n"


# @scenario SC-bak-owner-H6
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_the_users_own_whole_name_copy_is_never_replaced_the_edit_goes_to_the_numbered_copy(tmp_path, workspace):
    """A file of the user's stands at `u.c.ai-bak`; they edit u.c after the run began; the engine writes it.  The edit
    is kept in `u.c.2.ai-bak`, the user's own file is as it was, and the pane names the copy made.

    Red on 916c4ed2: the user's file is deleted and the edit takes its name."""
    u = tmp_path / "u.c"
    edits = [dict(_edit("u.c"), before=USER_EDIT)]
    seed = _hosted_seed(tmp_path, workspace, {"u.c": ORIG, "u.c.ai-bak": USERS_OWN_WHOLE})
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=seed) as (s, trace):
        pane = _pane(s, ["u.c.2.ai-bak"])
        found = {n: (tmp_path / n).read_text() for n in sorted(os.listdir(tmp_path)) if n.startswith("u.c") and n != "u.c"}
        written = u.read_text()
    assert written == NEW_TEXT, "the engine's write did not land"
    assert found == {"u.c.ai-bak": USERS_OWN_WHOLE, "u.c.2.ai-bak": USER_EDIT}, "the copies are %r" % found
    assert "u.c.2.ai-bak" in pane.replace("\n", ""), "the pane does not name the copy made:\n" + pane


# @scenario SC-bak-owner-H7
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_write_then_a_users_edit_before_the_result_is_read_then_write_keeps_the_edit(tmp_path, workspace):
    """The engine writes u.c and sends its result; at once the user's edit lands, before the editor has read that
    result; then the engine writes again.  The editor takes what the first write left from the Write request's own
    text, not from the disk, so the second write sees the user's edit as nobody's and keeps it in u.c.ai-bak.

    Red on 916c4ed2: in git mode the edit is taken for the engine's text and no copy is kept.  Only a Write
    request carries the file's whole text: an Edit's result read late is still taken from the disk."""
    u = tmp_path / "u.c"
    edits = [_edit("u.c", text=FIRST_TEXT), dict(_edit("u.c", text=SECOND_TEXT), before=USER_EDIT)]
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=_hosted_seed(tmp_path, workspace, {"u.c": ORIG})) as (s, trace):
        left = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
        written = u.read_text()
    assert written == SECOND_TEXT
    assert left == {"u.c.ai-bak": USER_EDIT}, left


# @scenario SC-bak-owner-H7
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_edit_then_a_users_edit_before_the_result_is_read_then_edit_keeps_the_edit(tmp_path, workspace):
    """As the row above, with Edit requests: the engine edits u.c and sends its result; at once the user's
    edit lands, before the editor has read that result; then the engine edits again.  The editor knows
    what the first edit left from the text it computed and allowed, not from the disk, so the second edit
    sees the user's edit as nobody's and keeps it in u.c.ai-bak.

    Red on e169ad65: an Edit's result read late was taken from the disk, the user's edit was taken for the
    engine's text and no copy was kept."""
    u = tmp_path / "u.c"
    edits = [_edit("u.c", tool="Edit", text=FIRST_TEXT), dict(_edit("u.c", tool="Edit", text=SECOND_TEXT), before=USER_EDIT)]
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=_hosted_seed(tmp_path, workspace, {"u.c": ORIG})) as (s, trace):
        left = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
        written = u.read_text()
    assert written == SECOND_TEXT
    assert left == {"u.c.ai-bak": USER_EDIT}, left


# @scenario SC-bak-owner-H8
def test_hosted_esc_at_the_door_s_question_to_git_refuses_the_write_and_the_engine_reads_why(tmp_path):
    """git is held while the hosted door asks it about p.txt.  After a second the box names the file, Esc stops the
    check: the file is untouched and the engine is told the run was stopped, not "Denied by the user".

    Red under the mutation "door.stopped ignored in wpe_ai_hosted_write_allowed"."""
    from git_standin import GitStandin
    from test_ai_capture_wait import ESC, GONE_S
    import gui_owner
    ws = tmp_path / "ws"
    ws.mkdir()
    _git_repo(ws)
    (ws / "p.txt").write_text("one\ntwo\n")
    _git_in(ws, "add", "p.txt")
    _git_in(ws, "commit", "-q", "-m", "plain")
    standin = GitStandin(tmp_path)
    go = ws / "go"
    os.mkfifo(go)
    stub = ws / "engine_stub.py"
    said = ws / "engine.said"
    plan = {"edits": [dict(_edit("p.txt"), wait_for=str(go))], "batch": False, "said": str(said)}
    stub.write_text(STUB % {"plan": json.dumps(plan)})
    trace = standin.trace_path
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_HOST_CMD": "python3 %s" % stub, "XWPE_AI_WEB": "1", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state")}
    env.update(standin.env())
    with WpeSession(str(ws), ORIG, env_extra=env, filename="t.c", cols=200, rows=40) as s:
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("edit the files"); s.key("\r", delay=1.0)
        standin.hold_family(gui_owner.DOOR_CHECK_BOX, "ls-tree")
        letgo = os.open(go, os.O_RDWR)          # the engine's open of the fifo returns: it asks now
        assert wait_screen(s, "checking p.txt against the checkpoint", tmo=20), "\n".join(s.display())
        s.key(ESC, delay=1.0)
        assert wait_until(s, lambda: _engine_said(said), 30, what="the answer to the engine"), _trace_text(trace)[-800:]
        standin.release()
        os.close(letgo)
        told = " ".join(_engine_said(said))
        text = _full_trace(trace)
    assert (ws / "p.txt").read_text() == "one\ntwo\n", "the file was written after the user stopped the check"
    assert "was stopped while the file was checked" in told and "Denied by the user" not in told, "the engine was told: %r" % told
    assert re.search(r"checkpoint door \S*/p\.txt cover=\d+ old=\d+ from=\d+ stopped=1", text), text[-800:]


# @scenario SC-bak-owner-H9
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_the_engine_never_writes_onto_a_copy_the_run_kept(tmp_path, workspace):
    """The user's edit of u.c is kept in u.c.ai-bak at the engine's first write; the engine then writes u.c.ai-bak
    itself.  That write is refused: the copy is as it was, and the engine reads which file's text it holds, not
    "Denied by the user"."""
    edits = [dict(_edit("u.c"), before=USER_EDIT), _edit("u.c.ai-bak", text="ENGINE TEXT OVER THE COPY\n")]
    seed = _hosted_seed(tmp_path, workspace, {"u.c": ORIG})
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=seed, said=True) as (s, trace):
        pane = _pane(s, ["holds an earlier text of"])
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
    told = " ".join(_engine_was_told(tmp_path))
    assert kept == USER_EDIT, "the engine wrote over the copy that holds the user's edit: %r" % kept
    assert "holds an earlier text of" in told and "Denied by the user" not in told, "the engine was told: %r" % told
    assert "is not overwritten" in pane.replace("\n", ""), pane


def _unwrapped(pane):
    """The pane's words with the wrap taken out, so a sentence is found whatever the folder's length."""
    return re.sub(r"\s+", "", pane)


@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_a_spare_copy_of_the_engines_own_changed_bytes_is_not_called_the_users(tmp_path, workspace):
    """The engine's Write leaves other bytes than it sent (a line ending, say).  Its second Write keeps a copy,
    because whose those bytes are cannot be told, and the pane says exactly that: not that somebody else
    changed the file.

    Red on 06397bf86: "was changed during the run, not by the assistant's own write"."""
    landed = FIRST_TEXT + "// the engine's own extra line\n"
    edits = [dict(_edit("u.c", text=FIRST_TEXT), lands=landed), _edit("u.c", text=SECOND_TEXT)]
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=_hosted_seed(tmp_path, workspace, {"u.c": ORIG})) as (s, trace):
        left = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
        pane = _pane(s, ["u.c.ai-bak"])
    assert left == {"u.c.ai-bak": landed}, left
    assert _unwrapped("it cannot be told") in _unwrapped(pane), pane
    assert _unwrapped("not by the assistant") not in _unwrapped(pane), pane


@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_hosted_two_writes_without_an_id_do_not_call_the_first_ones_text_the_users(tmp_path, workspace):
    """Two Writes of one file in a turn from an engine that gives no tool id: the editor cannot match their
    results, so the second write keeps a copy of the first one's text and does not say somebody else wrote it."""
    edits = [dict(_edit("u.c", text=FIRST_TEXT), noid=True), dict(_edit("u.c", text=SECOND_TEXT), noid=True)]
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=_hosted_seed(tmp_path, workspace, {"u.c": ORIG})) as (s, trace):
        left = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
        pane = _pane(s, ["u.c.ai-bak"])
    assert left == {"u.c.ai-bak": FIRST_TEXT}, left
    assert _unwrapped("it cannot be told") in _unwrapped(pane), pane
    assert _unwrapped("not by the assistant") not in _unwrapped(pane), pane


def _engine_said(path):
    """The answers the stand-in engine has been given so far, one line each."""
    return path.read_text().splitlines() if path.exists() else []


# @scenario SC-ai-checkpoint-hosted-21
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_a_refused_edit_reported_done_does_not_take_the_users_bytes_for_the_engines(tmp_path, workspace):
    """The user edits u.c during the run.  The engine's Edit names an old text that is not in the
    file, so the editor refuses it, and the engine reports it as done.  Its next Write is allowed.
    The bytes on disk are the user's, not the engine's: u.c.ai-bak holds them after that Write.

    Red before the fix: the refused edit's report noted the file as the engine's own text, so
    the Write kept no copy and the user's text was in no file."""
    refused = dict(_edit("u.c", tool="Edit", text=FIRST_TEXT), before=USER_EDIT,
                   old="a text that is not in the file\n", says_written=True, nowrite=True)
    edits = [refused, _edit("u.c", text=SECOND_TEXT)]
    seed = _hosted_seed(tmp_path, workspace, {"u.c": ORIG})
    with _hosted_run(tmp_path, workspace, "auto", edits, prepare=seed) as (s, trace):
        written = (tmp_path / "u.c").read_text()
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
    assert written == SECOND_TEXT, "the engine's Write did not land"
    assert kept == USER_EDIT, "the user's text is in no file: u.c.ai-bak is %r" % kept


REFUSED_DONE = "an edit you refused was reported as done"


def _refused_and_reported_done(tmp_path, edits, prepare=None, policy="ask", answer="n"):
    """The pane (flat), the trace and the review of a run whose engine reports refused edits done."""
    def seed():
        _user_file(tmp_path / "notes")
        _user_file(tmp_path / "other")
        if prepare:
            prepare()
    with _hosted_run(tmp_path, "snapshot", policy, edits, prepare=seed, answer=answer) as (s, trace):
        pane = _pane(s, ["host", "notes"])
        rows = _messages(s)
        text = _full_trace(trace)
    return pane.replace("\n", ""), text, rows


# @scenario SC-ai-checkpoint-hosted-22
def test_a_refused_edit_reported_done_with_nothing_written_leaves_the_file_as_it_was(tmp_path):
    """The user answers n and the engine reports the edit done without writing it.  The pane says
    the report and that the file is as it was; nothing is told to the checkpoint as written and
    the review stays empty."""
    edit = dict(_edit("notes"), says_written=True, nowrite=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit])
    assert REFUSED_DONE in flat, flat
    assert "notes is as it was" in flat, "the pane does not say the file is as it was:\n" + flat
    assert WROTE_NO_COPY not in flat, "the pane says a file was written that was not:\n" + flat
    assert "checkpoint wrote" not in text, "an unchanged file was told as written:\n" + text
    assert "no files changed" in rows, "the review is not empty:\n" + rows


# @scenario SC-ai-checkpoint-hosted-23
def test_the_words_for_a_refused_edit_say_who_refused_it(tmp_path):
    """An Edit whose old text is not in the file is refused by the editor with no box, the engine
    reports it done: the pane says the editor refused it, never that the user did."""
    edit = dict(_edit("notes", tool="Edit"), old="a text that is not in the file\n",
                says_written=True, nowrite=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit], policy="auto", answer=None)
    assert "an edit the editor refused was reported as done" in flat, flat
    assert "you refused" not in flat, "the pane says the user refused what nobody asked:\n" + flat


# @scenario SC-ai-checkpoint-hosted-24
def test_a_path_too_long_to_hold_keeps_the_sentence_and_loses_the_path_end(tmp_path):
    """The engine names a path of 6000 bytes.  The pane keeps the words of the sentence and the cut
    path ends in `...`, where the path used to take the whole line and the words were lost."""
    edit = dict(_edit("~/" + "d" * 6000, ask=False), elsewhere=True)
    with _hosted_run(tmp_path, "snapshot", "auto", [edit]) as (s, trace):
        pane = _pane(s, ["a place the editor cannot judge"])
    flat = pane.replace("\n", "")
    assert "a place the editor cannot judge: the review may not list it" in flat, "the sentence is lost:\n" + pane
    assert "..." in flat, "the cut path is not marked:\n" + pane


# @scenario SC-ai-checkpoint-hosted-25
def test_a_denial_whose_request_has_no_id_ends_the_edit_that_has_one(tmp_path):
    """The engine's tool_use carries an id and its request none.  The denial finds the edit by its
    file, so it is not told as an ordinary write when the engine reports it done."""
    edit = dict(_edit("notes"), says_written=True, ask_noid=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit])
    assert REFUSED_DONE in flat, "the refused edit was not told as refused:\n" + flat


# @scenario SC-ai-checkpoint-hosted-26
def test_a_denial_that_comes_before_the_tool_use_ends_the_edit_when_it_arrives(tmp_path):
    """The engine sends its request before its tool_use.  The denial is met by the announcement."""
    edit = dict(_edit("notes"), says_written=True, ask_first=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit])
    assert REFUSED_DONE in flat, "the refused edit was not told as refused:\n" + flat


# @scenario SC-ai-checkpoint-hosted-33
def test_a_denial_before_the_tool_use_meets_it_by_id_when_the_path_is_spelled_another_way(tmp_path):
    """The request comes first and spells the file as an absolute path; the tool_use that follows
    spells it relative.  The id is the same, so the denial ends that edit: the pane says it was
    refused and reported as done.

    A guard, not a red row: the result is also found by id, so the old match by path only left a
    stale second entry and the pane said the same.  The proof of the change is the unit row of
    wpe_ai_path_lexical (tests/test_ai_path.c) and the id match read in host_meet_denial."""
    edit = dict(_edit("notes"), says_written=True, ask_first=True,
                ask_path=str(tmp_path) + "//sub/../notes")
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit])
    assert REFUSED_DONE in flat, "the refused edit was lost for its other spelling:\n" + flat


# @scenario SC-ai-checkpoint-hosted-27
def test_a_denial_naming_an_id_nothing_holds_leaves_an_unasked_edit_of_the_file_told(tmp_path):
    """An edit with no id was written without asking.  A denial then names an id no tool has, for
    the same file.  The denial ends nothing it cannot name: the unasked write is still told."""
    unasked = dict(_edit("notes", ask=False), noid=True)
    asked = dict(_edit("notes"), ask_id="toolu_nothing_holds_this")
    flat, text, rows = _refused_and_reported_done(tmp_path, [unasked, asked])
    assert WROTE_NO_COPY in flat, "the unasked write was dropped by a denial that named another id:\n" + flat
    assert len(re.findall(r"checkpoint wrote", text)) == 1, text


# @scenario SC-ai-checkpoint-hosted-28
def test_a_denial_of_one_of_two_edits_that_share_an_id_names_the_refused_file(tmp_path):
    """Two edits carry one tool id and both are announced before either ends.  The first is made
    without asking, so only the file tells the two apart.  The second is
    refused by the editor (its old text is not in the file) and reported done.  The pane names
    that file, not the first."""
    first = dict(_edit("notes", ask=False), use_id="toolu_shared", early=True, late=True)
    second = dict(_edit("other", tool="Edit"), use_id="toolu_shared", old="a text that is not there\n",
                  says_written=True, nowrite=True, early=True, late=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [first, second], policy="auto", answer=None)
    said = "an edit the editor refused was reported as done: "
    assert said in flat, flat
    assert flat.split(said, 1)[1].startswith("other"), "the pane names the wrong file:\n" + flat


BAD_OLD = "a text that is not in the file\n"
ANY_REFUSED = "reported as done"


# @scenario SC-ai-checkpoint-hosted-29
def test_a_refused_edit_of_a_file_with_an_allowed_edit_before_it_does_not_mark_the_allowed_one(tmp_path):
    """Two edits of notes, both announced, their results sent after both requests, and no request
    carries an id.  The first is allowed, the second refused by the editor and answered honestly
    as an error.  The pane says nothing of a refused edit reported as done, and the first edit,
    which was allowed and done, is in the review."""
    first = dict(_edit("notes"), early=True, late=True, ask_noid=True)
    second = dict(_edit("notes", tool="Edit"), old=BAD_OLD, early=True, late=True, ask_noid=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [first, second], policy="auto", answer=None)
    assert ANY_REFUSED not in flat, "the allowed edit was told as refused:\n" + flat
    assert _diff_row("notes", rows), "the allowed edit is not in the review:\n" + rows


# @scenario SC-ai-checkpoint-hosted-30
@pytest.mark.parametrize("workspace", WORKSPACES_HOSTED)
def test_a_refused_edit_reported_done_after_an_allowed_one_still_keeps_the_users_bytes(tmp_path, workspace):
    """As the row before, with requests that carry no id, but the second edit is reported done
    after the user changed u.c during the run, and a third edit, a Write, is allowed once both
    results are read.  The user's bytes are in u.c.ai-bak after that Write.

    Red before the fix: the refusal marked the first edit, the second was told as the engine's,
    the bytes on disk were noted as the engine's text and the Write kept no copy."""
    first = dict(_edit("u.c", text=FIRST_TEXT), early=True, late=True, ask_noid=True)
    refused = dict(_edit("u.c", tool="Edit", text=FIRST_TEXT), before=USER_EDIT, old=BAD_OLD, says_written=True,
                   nowrite=True, early=True, late=True, ask_noid=True)
    third = dict(_edit("u.c", text=SECOND_TEXT), early=True)
    seed = _hosted_seed(tmp_path, workspace, {"u.c": ORIG})
    with _hosted_run(tmp_path, workspace, "auto", [first, refused, third], prepare=seed) as (s, trace):
        written = (tmp_path / "u.c").read_text()
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
    assert written == SECOND_TEXT, "the engine's last Write did not land"
    assert kept == USER_EDIT, "the user's text is in no file: u.c.ai-bak is %r" % kept


# @scenario SC-ai-checkpoint-hosted-31
def test_an_edit_refused_then_allowed_is_told_as_written(tmp_path):
    """The editor refuses an Edit whose old text is not in the file, the engine asks again with
    the right text and it is allowed.  The result is done: the pane does not say a refused edit
    was reported as done, and the review lists the file."""
    edit = dict(_edit("notes", tool="Edit"), retry_old=BAD_OLD)
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit], policy="auto", answer=None)
    assert ANY_REFUSED not in flat, "an edit that was allowed was told as refused:\n" + flat
    assert _diff_row("notes", rows), "the allowed edit is not in the review:\n" + rows


# @scenario SC-ai-checkpoint-hosted-32
def test_an_edit_refused_before_its_tool_use_then_allowed_is_told_as_written(tmp_path):
    """As the row before, but the first request comes before the engine's tool_use, so the refusal
    is held until the announcement meets it, and the second request, after it, is the yes."""
    edit = dict(_edit("notes", tool="Edit"), retry_old=BAD_OLD, ask_first=True)
    flat, text, rows = _refused_and_reported_done(tmp_path, [edit], policy="auto", answer=None)
    assert ANY_REFUSED not in flat, "an edit that was allowed was told as refused:\n" + flat
    assert _diff_row("notes", rows), "the allowed edit is not in the review:\n" + rows
