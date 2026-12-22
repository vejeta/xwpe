"""AI assistant -- the checkpoint copies a file before the assistant writes it, in both modes.

The door (wpe_ai_checkpoint_before_write) is one function that every write of the
assistant's own tools goes through, and it decides by what the checkpoint knows of the
path, never by the checkpoint's mode: a file git does not track (untracked or ignored),
a file outside the workspace that was approved, and a file the run moved first all get a
copy of their old text before the first write, so the review shows the diff and `r`
restores it.  A file the copy refuses is listed as "changed, no copy".  The review's `c`
commits only what git tracked before the run and what the run made.

Each row makes the mock agent write and reads the review, the disk and the pane.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_changeset_door.py (as wpe).
"""
import re
import subprocess

import pytest
import host_git
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_review_answerable, wait_trace, wait_until, wait_box_keys
from gui_owner import REVERT_ALL_DONE, REVIEW_SETTLED
from build_config import requires
from test_ai_changeset import _auto_run, _revert_all, _trace_text, _git_repo, ORIG
from test_ai_changeset_record import _messages, _pane, _run_cmd, _user_file, ALL_REVERTED, USER_DATA

pytestmark = [
    requires("enable-ai"),
]

NEEDS_GIT = needs("git")
WAIT_S = 30
TOO_LARGE_BYTES = 4000000        # the most one before image holds
NEW_TEXT = "NEW TEXT OF THE FILE, LONGER THAN WHAT WAS THERE\n"
MARKS = r"(?:\[[^\]]*\] )*"          # a tool-of-yours mark ("[make runs] ") may stand before the row's words
DIFF_ROW = r"%s:\d+: " + MARKS + r"\[AI\] \+\d+ -\d+"
CHANGED_ROW = r"%s:\d+: " + MARKS + r"\[AI\] changed, no copy"
LATE_COPY_WORDS = "the checkpoint did not look at"
LEFT_OUT = "left out of the checkpoint"
KEPT_OUT_OF_COMMIT = "left out of the commit"
WRITE_REPLY = "TOOL write_file %s\n%s@@END@@TURN@@DONE changed it"
PATCH_REPLY = ("TOOL apply_patch %s\n<<<<<<< SEARCH\nalpha\n=======\nbeta\n"
               ">>>>>>> REPLACE\n@@END@@TURN@@DONE patched it")


def _write(name, text=NEW_TEXT):
    return WRITE_REPLY % (name, text)


def _unwrapped(rows):
    """The Messages rows as one text per line of the window: a path longer than the window (a temporary folder
    of a macOS runner is over 130 bytes) is cut over two rows, and a name cut in two is no name."""
    return rows.replace("\n", "")


def _diff_row(name, rows):
    return re.search(DIFF_ROW % re.escape(name), _unwrapped(rows))


def _changed_row(name, rows):
    return re.search(CHANGED_ROW % re.escape(name), _unwrapped(rows))


def _rows_of(name, rows):
    return len(re.findall(r"%s:\d+: %s\[AI\]" % (re.escape(name), MARKS), _unwrapped(rows)))


def _git_in(ws, *args):
    return host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false",
                         *args], cwd=ws, check=True, stdout=subprocess.PIPE,
                        stderr=subprocess.DEVNULL, text=True).stdout


# @scenario SC-ai-checkpoint-door-01
@NEEDS_GIT
def test_git_untracked_existing_file_written_by_write_file_is_diffed_and_restored(tmp_path):
    """notes.txt is the user's and git does not track it.  write_file rewrites it.  The
    door copied it first: the review has a diff row (not "changed, no copy") and `r`
    writes the old text back."""
    def prepare(t):
        _user_file(tmp_path / "notes.txt")
    with _auto_run(tmp_path, "git", _write("notes.txt"), prepare=prepare) as (s, t, trace):
        rows = _messages(s)
        assert (tmp_path / "notes.txt").read_text() == NEW_TEXT, "the run did not write the file"
        _revert_all(s, trace)
    assert _diff_row("notes.txt", rows), "notes.txt has no diff row:\n" + rows
    assert not _changed_row("notes.txt", rows), "notes.txt is listed with no copy:\n" + rows
    assert (tmp_path / "notes.txt").read_text() == USER_DATA, "r did not put the old text back"
    assert not (tmp_path / "notes.bak").exists(), "the checkpoint holds the text, yet a .bak is left"
    assert not (tmp_path / "notes.txt.ai-bak").exists(), "the checkpoint holds the text, yet a copy is left"


# @scenario SC-ai-checkpoint-door-02
@NEEDS_GIT
def test_git_ignored_existing_file_patched_is_diffed_and_restored(tmp_path):
    """local.cfg is named by .gitignore and exists.  apply_patch changes it.  The copy came
    first, so the review has a diff row and `r` restores the file."""
    def prepare(t):
        (tmp_path / ".gitignore").write_text("local.cfg\n")
        _git_in(tmp_path, "add", ".gitignore")
        _git_in(tmp_path, "commit", "-q", "-m", "ignore")
        _user_file(tmp_path / "local.cfg", "alpha\n")
    with _auto_run(tmp_path, "git", PATCH_REPLY % "local.cfg", prepare=prepare) as (s, t, trace):
        rows = _messages(s)
        assert (tmp_path / "local.cfg").read_text() == "beta\n", "the patch did not land"
        _revert_all(s, trace)
    assert _diff_row("local.cfg", rows), "local.cfg has no diff row:\n" + rows
    assert (tmp_path / "local.cfg").read_text() == "alpha\n", "r did not restore the ignored file"


# @scenario SC-ai-checkpoint-door-03
@NEEDS_GIT
def test_git_marked_ignored_file_written_has_one_diff_row_and_no_digest_row(tmp_path):
    """A Makefile that git ignores is a file a tool of yours runs, so the digest of ignored
    files also watches it.  Once the door copied it the same path must not get a second row:
    exactly one diff row, no "ignored by git, no copy" row, and `r` restores it."""
    def prepare(t):
        (tmp_path / ".gitignore").write_text("Makefile\n")
        _git_in(tmp_path, "add", ".gitignore")
        _git_in(tmp_path, "commit", "-q", "-m", "ignore")
        _user_file(tmp_path / "Makefile", "all:\n")
    with _auto_run(tmp_path, "git", _write("Makefile", "all:\n\techo longer than before\n"),
                   prepare=prepare) as (s, t, trace):
        rows = _messages(s)
        _revert_all(s, trace)
    assert _rows_of("Makefile", rows) == 1, "Makefile has not exactly one row:\n" + rows
    assert _diff_row("Makefile", rows), "the one row is not the diff:\n" + rows
    assert "ignored by git, no copy" not in rows, rows
    assert (tmp_path / "Makefile").read_text() == "all:\n", "r did not restore the Makefile"


# @scenario SC-ai-checkpoint-door-04
@NEEDS_GIT
def test_git_untracked_file_over_the_limit_is_said_and_is_a_changed_no_copy_row(tmp_path):
    """The file is too large to copy and git does not track it.  The pane says it was left
    out of the checkpoint (in a git checkpoint too) and the review lists it as changed, no copy."""
    def prepare(t):
        (tmp_path / "big.bin").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    with _auto_run(tmp_path, "git", _write("big.bin"), prepare=prepare) as (s, t, trace):
        rows = _messages(s)
        pane = _pane(s, [LEFT_OUT, "big.bin"])
    assert LEFT_OUT in pane, "the pane does not say big.bin was left out:\n" + pane
    assert _changed_row("big.bin", rows), "big.bin is not listed as changed, no copy:\n" + rows


# @scenario SC-ai-checkpoint-door-10
@NEEDS_GIT
def test_a_file_that_cannot_be_copied_is_said_once_however_often_it_is_written(tmp_path):
    """The file is too large to copy and is written twice.  The pane says it was left out of
    the checkpoint once, not once per write."""
    def prepare(t):
        (tmp_path / "big.bin").write_bytes(b"y" * (TOO_LARGE_BYTES + 1))
    reply = ("TOOL write_file big.bin\nONE\n@@END@@TURN@@TOOL write_file big.bin\nTWO\n@@END@@TURN@@DONE twice")
    with _auto_run(tmp_path, "git", reply, prepare=prepare) as (s, t, trace):
        pane = _pane(s, [LEFT_OUT, "big.bin"])
        assert (tmp_path / "big.bin").read_text() == "TWO\n", "the run did not write twice"
    assert pane.count(LEFT_OUT) == 1, "the pane says it %d times:\n%s" % (pane.count(LEFT_OUT), pane)


def _outside_name(tmp_path):
    return "outside-door-%s.txt" % tmp_path.name


def _outside_run(tmp_path, reply, answer="y"):
    """A snapshot run whose write goes outside the workspace and is answered with @answer at the
    write box.  Returns (the Messages rows, the pane, the Messages rows after `r`, the trace)."""
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state"))}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, filename="t.c", cols=240, rows=40) as s:
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("write outside"); s.key("\r", delay=1.0)
        assert wait_until(s, lambda: " Write " in "\n".join(s.display(drain=0)), WAIT_S, what="the write box")
        s.key(answer, delay=0.8)
        wait_review_answerable(s, trace, WAIT_S)
        rows = _messages(s)
        pane = _pane(s, [LATE_COPY_WORDS, "outside"])
        s.key("r", delay=0.8)
        assert wait_trace(s, trace, REVERT_ALL_DONE, WAIT_S), _trace_text(trace)
        s._drain(1.0)
        after = _messages(s)
        pane_after = _pane(s, ["reverted", "kept"])
    return rows, pane, after, pane_after


# @scenario SC-ai-checkpoint-door-05
def test_snapshot_existing_file_outside_the_workspace_approved_gets_a_copy_and_a_row(tmp_path):
    """x lies beside the workspace, which the checkpoint never looked at.  The user answers y
    at the write box.  The copy is taken at that write: the review lists x with its diff, the
    pane says the copy is from the first write, `r` restores the old text, and the last line
    is not "ALL changes reverted" because the checkpoint did not see that place."""
    real = tmp_path.parent / _outside_name(tmp_path)
    real.write_text(USER_DATA)
    try:
        rel = "../" + real.name
        rows, pane, after, pane_after = _outside_run(tmp_path, _write(rel))
        assert _diff_row(real.name, rows), "the outside file has no diff row:\n" + rows
        assert LATE_COPY_WORDS in pane, "the pane does not say the copy is late:\n" + pane
        assert real.read_text() == USER_DATA, "r did not restore the outside file"
        assert ALL_REVERTED not in after + pane_after, "r claimed everything was reverted:\n" + after
        assert not real.with_suffix(".bak").exists(), "the checkpoint holds the text, yet a .bak is left"
        assert not (real.parent / (real.name + ".ai-bak")).exists(), "the checkpoint holds the text, yet a copy is left"
    finally:
        real.unlink(missing_ok=True)
        real.with_suffix(".bak").unlink(missing_ok=True)
        (real.parent / (real.name + ".ai-bak")).unlink(missing_ok=True)


# @scenario SC-ai-checkpoint-door-06
def test_snapshot_new_file_outside_the_workspace_has_no_left_out_line_and_one_kept_row(tmp_path):
    """A new file outside the workspace, approved with y: nothing existed to copy, so the pane
    has no "left out of the checkpoint" line, the review has one row, and `r` counts it as
    kept (the editor cannot prove it made the file) and leaves it."""
    real = tmp_path.parent / _outside_name(tmp_path)
    real.unlink(missing_ok=True)
    try:
        rel = "../" + real.name
        rows, pane, after, pane_after = _outside_run(tmp_path, _write(rel))
        assert LEFT_OUT not in pane, "a new file was said to be left out:\n" + pane
        assert _rows_of(real.name, rows) == 1, "the new file has not exactly one row:\n" + rows
        assert real.exists(), "r removed a file the record cannot prove the run made"
        assert ALL_REVERTED not in after + pane_after, after
    finally:
        real.unlink(missing_ok=True)


# @scenario SC-ai-checkpoint-door-07
def test_snapshot_file_moved_and_then_written_is_said_changed_not_only_moved(tmp_path):
    """The run moves x (not open, so no copy) to y and then writes y.  The door finds the object
    the checkpoint saw under its new name.  A rename changes the file's status-change time, so
    the editor cannot prove y still holds x's old text and keeps no copy: the review says y was
    changed with no copy (it used to say only "moved here", as if the bytes were the user's),
    and `r` keeps it and does not claim that everything was put back."""
    def prepare(t):
        _user_file(tmp_path / "x", "old text of x\n")
    reply = "TOOL run_command mv x y@@TURN@@TOOL write_file y\n%s@@END@@TURN@@DONE moved it" % NEW_TEXT
    with _auto_run(tmp_path, "snapshot", reply, prepare=prepare) as (s, t, trace):
        rows = _messages(s)
        assert (tmp_path / "y").read_text() == NEW_TEXT, "the run did not write y"
        _revert_all(s, trace)
        after = _messages(s)
    assert _changed_row("y", rows), "y is not listed as changed, no copy:\n" + rows
    assert "moved here" not in rows, "y is told as only moved:\n" + rows
    assert (tmp_path / "y").read_text() == NEW_TEXT, "r touched a file it holds no copy of"
    assert ALL_REVERTED not in after, "r said everything was reverted:\n" + after


# @scenario SC-ai-checkpoint-door-08
@NEEDS_GIT
def test_git_force_added_file_below_an_ignored_folder_is_restored(tmp_path):
    """sub/ is ignored whole but sub/tracked.txt was force-added, so git tracks it.  write_file
    rewrites it.  The review has a diff row for it, and `r` puts the committed text back."""
    def prepare(t):
        (tmp_path / ".gitignore").write_text("sub/\n")
        _user_file(tmp_path / "sub" / "tracked.txt", "alpha\n")
        _git_in(tmp_path, "add", ".gitignore")
        _git_in(tmp_path, "add", "-f", "sub/tracked.txt")
        _git_in(tmp_path, "commit", "-q", "-m", "force")
    with _auto_run(tmp_path, "git", _write("sub/tracked.txt"), prepare=prepare) as (s, t, trace):
        rows = _messages(s)
        _revert_all(s, trace)
    assert _rows_of("sub/tracked.txt", rows) >= 1, "the tracked file has no row:\n" + rows
    assert (tmp_path / "sub" / "tracked.txt").read_text() == "alpha\n", "r did not restore the tracked file"


# ---- `c`: the commit holds what git tracked before the run and what the run made -----------

COMMIT_ENDS = "changeset commit end"


def _commit_run(tmp_path, reply):
    """A git run whose review is answered `c`; returns (the Messages text, the repository)."""
    from test_ai_contain_git_escapes import _repo
    from test_ai_contain_round11 import IDENT_ENV
    ws = tmp_path / "ws"
    _repo(ws)
    _user_file(ws / "notes.txt", "alpha\n")             # untracked, before the run
    trace = tmp_path / "trace.txt"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state")}
    env.update(IDENT_ENV)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI); s.key("g"); s.key("run it"); s.key("\r", delay=1.0)
        assert wait_trace(s, trace, "changeset n=", 60), _trace_text(trace)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=1.2)
        s.key("\r", delay=1.2)
        assert wait_until(s, lambda: COMMIT_ENDS in _trace_text(trace), 60, what="the end of the commit")
        s._drain(0.8)
        shown = "\n".join(r.rstrip() for r in s.display(drain=0))
        s.key("a", delay=0.8)
    return shown, ws


# @scenario SC-ai-checkpoint-door-09
@NEEDS_GIT
def test_c_leaves_out_and_names_a_file_that_was_untracked_before_the_run(tmp_path):
    """notes.txt was untracked before the run and the run edited it (the door copied it, so its
    row is a diff).  fresh.txt is a file the run made.  `c` commits t.c and fresh.txt, leaves
    notes.txt out of the commit, and the pane names it."""
    reply = ("TOOL run_command printf 'int x;\\n' > t.c && printf 'new\\n' > fresh.txt@@TURN@@"
             "TOOL write_file notes.txt\n%s@@END@@TURN@@DONE ran it" % NEW_TEXT)
    shown, ws = _commit_run(tmp_path, reply)
    committed = _git_in(ws, "ls-tree", "-r", "--name-only", "HEAD").split()
    assert "fresh.txt" in committed and "t.c" in committed, committed
    assert "notes.txt" not in committed, "an untracked file of the user's was committed: %s" % committed
    assert KEPT_OUT_OF_COMMIT in shown and "notes.txt" in shown, shown
    assert (ws / "notes.txt").read_text() == NEW_TEXT, "the commit changed the user's untracked file"
