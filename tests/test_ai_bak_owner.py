"""AI assistant -- the .ai-bak an assistant write leaves, decided by where the old text is held.

An assistant write over a text the checkpoint (or the run's own last write) holds leaves no copy
and touches none.  A write over a text nothing else holds keeps it in `<file>.ai-bak` (t.c becomes
t.c.ai-bak, never the t.bak of F2, which always ends in .bak): the pane says where once, the review row of the file names the
copy, `r` and the review leave it alone, the run never writes onto it, and a write that cannot
keep it is refused.

Each row reads the disk, the pane, the review's rows and the door's trace line.  The user's text
is always in a file: that is the invariant every row guards.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_bak_owner.py (as wpe).
"""
import os
import re
import stat

import pytest

from host_tools import needs
from build_config import requires
from git_questions import unanswered
from test_ai_changeset import _auto_run, _revert_all, _trace_text, _commit_all, ORIG, HOLD_FILE, WORKSPACES
from test_ai_changeset_record import _messages, _pane
from test_ai_door_facts import (_write, _turns, _command, _doors, _asks_git, OLD_NOT_CHECKED, OLD_NO_COPY,
                                TOO_LARGE_BYTES)
from test_ai_agent_write import (OLD, NEW_REPLY, REPLACEMENT, REPLACED_BOX, _agent_env, _trace_of, _ask,
                                 _answer_and_finish, _replace_on_disk)
from test_ai_door_facts import OLD_HELD
from wpe_driver import WpeSession, wait_screen, wait_trace, wait_until

pytestmark = [
    requires("enable-ai"),
    needs("git"),
]

USER_EDIT = "int main(void){return 5; /* the user's own edit */}\n"
USER_EDIT_H = "/* the user's own edit of the header */\n"
USERS_OWN_BAK = "the user's own last Save\n"
HOLD = "TOOL run_command until [ -e %s ]; do :; done" % HOLD_FILE
FIRST_TEXT = "FIRST TEXT OF THE ASSISTANT\n"
SECOND_TEXT = "SECOND TEXT OF THE ASSISTANT\n"


def _leftovers(folder):
    """The names beside the user's files that are a copy of anything: a .bak of any style or an own safety copy."""
    return sorted(n for n in os.listdir(folder) if "bak" in n or n.startswith(".xwpe-old"))


def _edit_during(files):
    """The hook that edits files while the run's command waits, then lets the command end."""
    def during(trace, s):
        assert wait_trace(s, trace, "agent tool=run_command", 60), _trace_text(trace)
        for path, text in files:
            path.write_text(text)
        (files[0][0].parent / HOLD_FILE).write_text("")
    return during


def _seed(tmp_path, workspace, files):
    """The files the run starts with: written, and committed in a git workspace."""
    def prepare(t):
        for name, text in files.items():
            (tmp_path / name).write_text(text)
        if workspace == "git":
            _commit_all(tmp_path, "seed")
    return prepare


# @scenario SC-bak-owner-T01
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_a_user_edit_made_during_the_run_is_kept_in_u_c_bak_and_the_users_own_bak_stays(tmp_path, workspace):
    """u.c is edited on disk while the run's command waits, then the run writes it.  The text nobody else holds
    is in u.c.ai-bak (the name of the file and `.ai-bak`), not in the u.bak of F2: the user's own u.bak is as it was.
    The pane says where the text is, the review row of u.c names the copy, `r` leaves the copy alone and the
    review does not list it.

    Red on 796a4514: the copy is u.bak (it replaced the user's own), and the row names nothing."""
    u = tmp_path / "u.c"
    reply = _turns(HOLD, _write("u.c"))
    with _auto_run(tmp_path, workspace, reply, prepare=_seed(tmp_path, workspace, {"u.c": ORIG, "u.bak": USERS_OWN_BAK}),
                   during=_edit_during([(u, USER_EDIT)])) as (s, t, trace):
        assert u.read_text() == "TEXT THE ASSISTANT WROTE\n", "the run did not write u.c"
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
        own = (tmp_path / "u.bak").read_text() if (tmp_path / "u.bak").exists() else None
        pane = _pane(s, ["u.c.ai-bak"])
        rows = _messages(s)
        _revert_all(s, trace)
        after = _messages(s)
    assert kept == USER_EDIT, "the user's edit is in no file: u.c.ai-bak is %r" % kept
    assert own == USERS_OWN_BAK, "the user's own u.bak was changed: %r" % own
    assert "u.c.ai-bak" in pane.replace("\n", ""), "the pane does not say where the edit is:\n" + pane
    assert "(kept: u.c.ai-bak)" in rows, "the review row names no copy:\n" + rows
    assert (tmp_path / "u.c.ai-bak").read_text() == USER_EDIT, "r changed the kept copy"
    assert "u.c.ai-bak:" not in after, "the review lists the copy as a file of the run:\n" + after


# @scenario SC-bak-owner-T02
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_edit_then_write_then_write_keeps_the_edit(tmp_path, workspace):
    """The user's edit goes to u.c.ai-bak at the run's first write; the run's second write is over its own text, so
    it leaves that copy alone and the edit is still in a file.

    Red on 796a4514: the second write clears the copy and fills it with the run's own first text."""
    u = tmp_path / "u.c"
    reply = _turns(HOLD, _write("u.c", FIRST_TEXT), _write("u.c", SECOND_TEXT))
    with _auto_run(tmp_path, workspace, reply, prepare=_seed(tmp_path, workspace, {"u.c": ORIG}),
                   during=_edit_during([(u, USER_EDIT)])) as (s, t, trace):
        assert u.read_text() == SECOND_TEXT, "the run did not write u.c twice"
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
        left = _leftovers(tmp_path)
    assert kept == USER_EDIT, "the user's edit is in no file after the second write: u.c.ai-bak is %r" % kept
    assert left == ["u.c.ai-bak"], "the second write left another copy: %r" % left


# @scenario SC-bak-owner-T03
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_two_edited_files_with_one_stem_each_keep_their_own_copy(tmp_path, workspace):
    """u.c and u.h are both edited by the user and both written by the run.  Each edit is in a file of its own
    (u.c.ai-bak, u.h.ai-bak): the two names do not share a copy and nothing is in u.bak.

    Red on 796a4514: both copies are u.bak, the second replaced the first."""
    u, h = tmp_path / "u.c", tmp_path / "u.h"
    reply = _turns(HOLD, _write("u.c"), _write("u.h"))
    with _auto_run(tmp_path, workspace, reply, prepare=_seed(tmp_path, workspace, {"u.c": ORIG, "u.h": "/* h */\n"}),
                   during=_edit_during([(u, USER_EDIT), (h, USER_EDIT_H)])) as (s, t, trace):
        assert u.read_text() == "TEXT THE ASSISTANT WROTE\n" and h.read_text() == "TEXT THE ASSISTANT WROTE\n"
        found = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
    assert found == {"u.c.ai-bak": USER_EDIT, "u.h.ai-bak": USER_EDIT_H}, "the edits are not each in a file: %r" % found


# @scenario SC-bak-owner-T04
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_a_write_the_checkpoint_holds_leaves_the_users_own_bak_as_it_was(tmp_path, workspace):
    """The user's own t.bak is there before the run.  The run writes t.c, which nobody edited: the checkpoint holds
    its text, so no copy is made and t.bak is byte for byte what it was, and so is t.c.bak's absence.

    Red on 796a4514: the write cleared the user's t.bak and left its own copy in its place."""
    with _auto_run(tmp_path, workspace, _turns(_write("t.c")),
                   prepare=_seed(tmp_path, workspace, {"t.bak": USERS_OWN_BAK})) as (s, t, trace):
        assert t.read_text() == "TEXT THE ASSISTANT WROTE\n"
        left = _leftovers(tmp_path)
        own = (tmp_path / "t.bak").read_text() if (tmp_path / "t.bak").exists() else None
        _revert_all(s, trace)
    assert own == USERS_OWN_BAK, "the user's own t.bak was changed or removed: %r" % own
    assert left == ["t.bak"], "a copy was left beside a file the checkpoint holds: %r" % left
    assert t.read_text() == ORIG, "r did not put the text back"
    assert (tmp_path / "t.bak").read_text() == USERS_OWN_BAK, "r changed the user's t.bak"


# @scenario SC-bak-owner-T05
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_the_run_never_writes_onto_a_copy_it_kept(tmp_path, workspace):
    """The run keeps the user's edit in u.c.ai-bak, and the model then writes u.c.ai-bak itself.  The write is refused
    with a line that says which file's text the copy holds, and the copy is as it was.

    Red on 796a4514: the write goes through (a Save of u.c.ai-bak makes no copy of itself) and the edit is gone."""
    u = tmp_path / "u.c"
    reply = _turns(HOLD, _write("u.c"), _write("u.c.ai-bak", "MODEL TEXT OVER THE COPY\n"))
    with _auto_run(tmp_path, workspace, reply, prepare=_seed(tmp_path, workspace, {"u.c": ORIG}),
                   during=_edit_during([(u, USER_EDIT)])) as (s, t, trace):
        pane = _pane(s, ["holds your text of"])
        kept = (tmp_path / "u.c.ai-bak").read_text() if (tmp_path / "u.c.ai-bak").exists() else None
    assert kept == USER_EDIT, "the run wrote over the copy that holds the user's edit: %r" % kept
    assert "holds your text of" in pane.replace("\n", "") and "is not overwritten" in pane.replace("\n", ""), pane


# @scenario SC-bak-owner-T06
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_the_run_writing_twice_with_nobody_editing_leaves_no_copy_at_all(tmp_path, workspace):
    """The second write is over the run's own first text, and the first over a text the checkpoint holds: no copy
    of either, in any style of name, and `r` gives back the text from the start.

    Red on 796a4514: the second write keeps the run's own first text in t.bak."""
    with _auto_run(tmp_path, workspace, _turns(_write("t.c", FIRST_TEXT), _write("t.c", SECOND_TEXT))) as (s, t, trace):
        assert t.read_text() == SECOND_TEXT
        left = _leftovers(tmp_path)
        _revert_all(s, trace)
    assert not left, "a copy is left though the checkpoint and the run's own text hold every old text: %r" % left
    assert t.read_text() == ORIG, "r did not put the text from the start back"


# @scenario SC-bak-owner-T07
def test_a_file_the_checkpoint_cannot_copy_keeps_its_original_in_a_copy_through_two_writes(tmp_path):
    """big.txt is over what a before image holds.  The first write keeps the original in big.txt.ai-bak and the pane
    says `r` cannot restore it; the second write is over the run's own text, so the copy is still the original.

    Red on 796a4514: the second write replaces the copy with the run's own first text."""
    big = b"y" * (TOO_LARGE_BYTES + 1)

    def prepare(t):
        (tmp_path / "big.txt").write_bytes(big)
    with _auto_run(tmp_path, "snapshot", _turns(_write("big.txt", FIRST_TEXT), _write("big.txt", SECOND_TEXT)),
                   prepare=prepare) as (s, t, trace):
        pane = _pane(s, ["r cannot restore this file"])
        kept = (tmp_path / "big.txt.ai-bak").read_bytes() if (tmp_path / "big.txt.ai-bak").exists() else None
        left = _leftovers(tmp_path)
    assert (tmp_path / "big.txt").read_text() == SECOND_TEXT, "the run did not write big.txt twice"
    assert kept == big, "the original text of big.txt is not in big.txt.ai-bak after two writes"
    assert left == ["big.txt.ai-bak"], "other copies are left: %r" % left
    assert "r cannot restore this file" in pane.replace("\n", ""), pane


# @scenario SC-bak-owner-T08
def test_a_second_write_served_from_the_record_says_the_same_reason_and_asks_git_no_more(tmp_path):
    """git gives no text for p.txt.  The first write is NOT_CHECKED with git's reason; a command of the run changes
    the file, and the second write is NOT_CHECKED again from the record, with the same reason, with git not
    started a second time.

    Red on 796a4514: the second answer carries no reason."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    steps = _turns(_write("p.txt", FIRST_TEXT), _command("printf 'CHANGED\\n' > p.txt && echo ok"), _write("p.txt", SECOND_TEXT))
    with _auto_run(tmp_path, "git", steps, prepare=prepare, env_extra=unanswered("show")) as (s, t, trace):
        text = _trace_text(trace)
        doors = _doors(trace, "p.txt")
        reasons = re.findall(r"checkpoint door \S*/p\.txt reason: (.+)", text)
        asked = _asks_git(trace, "p.txt")
    assert [d[1] for d in doors] == [OLD_NOT_CHECKED, OLD_NOT_CHECKED], text[-1500:]
    assert len(reasons) == 2 and reasons[0] == reasons[1], "the reasons are %r:\n%s" % (reasons, text[-1500:])
    assert asked == 1, "git was asked %d times about one file" % asked


# @scenario SC-bak-owner-T09
def test_a_file_git_holds_over_the_limit_is_no_copy_and_git_is_asked_once(tmp_path):
    """git's checkpoint of big.bin is over what `r` can put back, and a command of the run shrinks the file.  The first
    write asks git, learns that, and says NO_COPY; the second write, after another command changed the file, is
    NO_COPY from the record and git is not started again.

    Red on 796a4514: git is asked at both writes."""
    def prepare(t):
        (tmp_path / "big.bin").write_bytes(b"y" * TOO_LARGE_BYTES + b"y")
        _commit_all(tmp_path, "big")
    steps = _turns(_command("printf 'small\\n' > big.bin && echo ok"), _write("big.bin", FIRST_TEXT),
                   _command("printf 'CHANGED\\n' > big.bin && echo ok"), _write("big.bin", SECOND_TEXT))
    with _auto_run(tmp_path, "git", steps, prepare=prepare) as (s, t, trace):
        doors = _doors(trace, "big.bin")
        asked = _asks_git(trace, "big.bin")
    assert [d[1] for d in doors] == [OLD_NO_COPY, OLD_NO_COPY], _trace_text(trace)[-1500:]
    assert asked == 1, "git was asked %d times about a file it holds over the limit" % asked


# @scenario SC-bak-owner-T10
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_a_write_that_cannot_keep_the_only_copy_of_a_text_is_refused(tmp_path, workspace):
    """The user edits u.c during the run and the folder takes no new file, so the copy of their text cannot be
    made.  The write is refused: u.c still holds the edit, and the pane says nothing was written and, for this
    cause, that the folder must be made writable (not that room must be freed).

    Red on 796a4514: the write goes on without a copy and the edit is gone."""
    u = tmp_path / "u.c"

    def during(trace, s):
        assert wait_trace(s, trace, "agent tool=run_command", 60), _trace_text(trace)
        u.write_text(USER_EDIT)
        (tmp_path / HOLD_FILE).write_text("")
        os.chmod(tmp_path, stat.S_IRUSR | stat.S_IXUSR)
    try:
        with _auto_run(tmp_path, workspace, _turns(HOLD, _write("u.c")), prepare=_seed(tmp_path, workspace, {"u.c": ORIG}),
                       during=during) as (s, t, trace):
            pane = _pane(s, ["Nothing was written"])
    finally:
        os.chmod(tmp_path, stat.S_IRWXU)
    assert u.read_text() == USER_EDIT, "the write went on without keeping the user's text:\n" + u.read_text()
    flat = pane.replace("\n", "")
    assert "Nothing was written" in flat and "could not be made" in flat and "make it writable, then ask again" in flat, pane
    assert "Free space" not in flat, "the advice does not follow the cause:\n" + pane


# @scenario SC-bak-owner-T18
def test_the_asked_overwrite_path_with_a_held_text_makes_no_copy_and_leaves_the_users_own_bak(tmp_path):
    """The window read t.c, then a program replaced the file before the run.  The checkpoint holds the text now
    there, so the write that follows the user's yes is over a held text: the door says HELD at the first pass and
    at the second, no copy is made in any style of name, and the user's own t.bak is byte for byte as it was.

    Guards the asked-overwrite path (wpe_write_save_text_ask) honouring the held flag.  Mutation: that function
    drops WPE_WRITE_OLD_TEXT_HELD from its flags: the write is a plain Save and replaces t.bak."""
    trace = _trace_of(tmp_path)
    (tmp_path / "t.bak").write_text(USERS_OWN_BAK)
    with WpeSession(str(tmp_path), OLD, env_extra=_agent_env(trace, NEW_REPLY), filename="t.c") as s:
        _replace_on_disk(tmp_path, "t.c", REPLACEMENT)
        _ask(s, "change the return value in t.c")
        assert wait_screen(s, REPLACED_BOX, tmo=15), "no question for a replaced file:\n" + _trace_text(trace)
        _answer_and_finish(s, trace, "y")
        left = _leftovers(tmp_path)
        own = (tmp_path / "t.bak").read_text() if (tmp_path / "t.bak").exists() else None
        olds = [d[1] for d in _doors(trace, "t.c")]
    assert "return 7" in (tmp_path / "t.c").read_text(), "the text was not written"
    assert olds == [OLD_HELD, OLD_HELD], "the door did not say HELD at both passes: %r" % olds
    assert own == USERS_OWN_BAK, "the user's own t.bak was changed or removed: %r" % own
    assert left == ["t.bak"], "a copy was left beside a file the checkpoint holds: %r" % left


# @scenario SC-bak-owner-T19
def test_a_folder_at_the_own_copy_name_before_the_write_is_a_row_of_the_review(tmp_path):
    """A folder already stands at the name the write would give its own safety copy (`.xwpe-old.<pid>-t.c`, made
    here by the run's command).  The copy cannot be made over a folder, the checkpoint holds the text, so the write
    goes on, and the review lists what is in the folder as a change of the run: the editor's note that hides its
    own copy is made only for a name with nothing at it.

    Mutation: ws_note_own_copy notes the name without looking: the folder is hidden from the review."""
    left_name = [None]

    def during(trace, s):
        assert wait_trace(s, trace, "agent tool=run_command", 60), _trace_text(trace)
        left_name[0] = ".xwpe-old.%d-t.c" % s.proc.pid
        (tmp_path / left_name[0]).mkdir()
        (tmp_path / left_name[0] / "inner").write_text("what a killed write left\n")
        (tmp_path / HOLD_FILE).write_text("")
    with _auto_run(tmp_path, "snapshot", _turns(HOLD, _write("t.c")), during=during) as (s, t, trace):
        rows = _messages(s)
        text = _trace_text(trace)
    assert t.read_text() == NEW_TEXT_WROTE, "the write was refused: a text the checkpoint holds needs no copy:\n" + text[-800:]
    assert "inner:1" in rows, "the leftover %s is not a row of the review:\n%s\n%s" % (left_name[0], rows, text[-800:])
    assert (tmp_path / left_name[0] / "inner").read_text() == "what a killed write left\n", "the leftover was touched"


NEW_TEXT_WROTE = "TEXT THE ASSISTANT WROTE\n"
USERS_OWN_WHOLE = "the user's own hand copy, cp u.c u.c.ai-bak\n"


# @scenario SC-bak-owner-T20
@pytest.mark.parametrize("workspace", WORKSPACES)
@pytest.mark.parametrize("suffix", [".ai-bak"])
def test_the_users_own_whole_name_copy_is_never_replaced_the_edit_goes_to_the_numbered_copy(tmp_path, workspace, suffix):
    """A file of the user's already stands at `u.c.ai-bak`.  The user edits u.c during the run and the run writes
    it: the edit is kept in the first free number (`u.c.2.ai-bak`), the user's own file is byte for byte as it was,
    the pane and the review row name the copy that was made, and `r` leaves both alone.  SIMPLE_BACKUP_SUFFIX
    does not change the ending.

    Red on 916c4ed2: the user's file is deleted and the edit takes its name (data loss, in every cell)."""
    u = tmp_path / "u.c"
    own, numbered = "u.c" + suffix, "u.c.2" + suffix
    with _auto_run(tmp_path, workspace, _turns(HOLD, _write("u.c")),
                   prepare=_seed(tmp_path, workspace, {"u.c": ORIG, own: USERS_OWN_WHOLE}),
                   env_extra={"SIMPLE_BACKUP_SUFFIX": "~"}, during=_edit_during([(u, USER_EDIT)])) as (s, t, trace):
        pane = _pane(s, [numbered])
        rows = _messages(s)
        _revert_all(s, trace)
        after = _messages(s)
        found = {n: (tmp_path / n).read_text() for n in sorted(os.listdir(tmp_path)) if n.startswith("u.c") and n != "u.c"}
    assert found == {own: USERS_OWN_WHOLE, numbered: USER_EDIT}, "the copies are %r" % found
    assert numbered in pane.replace("\n", ""), "the pane does not name the copy made:\n" + pane
    assert "(kept: %s)" % numbered in rows, "the review row names another copy:\n" + rows
    assert numbered + ":" not in after and own + ":" not in after, "the review lists a copy as a file of the run:\n" + after


# @scenario SC-bak-owner-T21
def test_a_held_write_in_a_folder_that_takes_no_new_file_goes_on(tmp_path):
    """Nobody edits t.c, so the checkpoint holds its text and no copy is needed.  The folder takes no new file:
    the write goes on as a Save does there, and r gives the text back.

    Red on 916c4ed2: the safety copy cannot be made, so the write is refused."""
    def during(trace, s):
        assert wait_trace(s, trace, "agent tool=run_command", 60), _trace_text(trace)
        (tmp_path / HOLD_FILE).write_text("")
        os.chmod(tmp_path, stat.S_IRUSR | stat.S_IXUSR)
    try:
        with _auto_run(tmp_path, "snapshot", _turns(HOLD, _write("t.c")), during=during) as (s, t, trace):
            written = t.read_text()
    finally:
        os.chmod(tmp_path, stat.S_IRWXU)
    assert written == NEW_TEXT_WROTE, "a write over a held text was refused in a folder that takes no new file"


# @scenario SC-bak-owner-T22
def test_a_file_at_the_own_copy_name_is_never_removed_and_the_write_goes_on(tmp_path):
    """A regular file of the user's stands at `.xwpe-old.<pid>-t.c` (made by the run's command).  The held write
    does not remove it: the copy cannot be made there, the text is held by the checkpoint, the write goes on.

    Red on 916c4ed2: the write deletes the file at that name."""
    name = [None]

    def during(trace, s):
        assert wait_trace(s, trace, "agent tool=run_command", 60), _trace_text(trace)
        name[0] = ".xwpe-old.%d-t.c" % s.proc.pid
        (tmp_path / name[0]).write_text("A FILE OF THE USER'S\n")
        (tmp_path / HOLD_FILE).write_text("")
    with _auto_run(tmp_path, "snapshot", _turns(HOLD, _write("t.c")), during=during) as (s, t, trace):
        written = t.read_text()
    there = (tmp_path / name[0]).read_text() if (tmp_path / name[0]).exists() else None
    assert written == NEW_TEXT_WROTE, "the write was refused over a held text"
    assert there == "A FILE OF THE USER'S\n", "the file at the own-copy name was removed or replaced"


# @scenario SC-bak-owner-T23
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_write_then_edit_then_write_keeps_the_edit(tmp_path, workspace):
    """The run writes u.c, the user edits it, the run writes it again: the second write is over a text nobody else
    holds, so the edit is kept in u.c.ai-bak.

    Red on 1a04d3bb (the second write replaced the copy with the run's own text)."""
    u = tmp_path / "u.c"
    with _auto_run(tmp_path, workspace, _turns(_write("u.c", FIRST_TEXT), HOLD, _write("u.c", SECOND_TEXT)),
                   prepare=_seed(tmp_path, workspace, {"u.c": ORIG}),
                   during=_edit_during([(u, USER_EDIT)])) as (s, t, trace):
        left = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
        written = u.read_text()
    assert written == SECOND_TEXT
    assert left == {"u.c.ai-bak": USER_EDIT}, left


# @scenario SC-bak-owner-T24
def test_a_git_that_gives_no_text_keeps_a_copy_of_the_text_the_write_replaces(tmp_path):
    """git gives no text for p.txt (NOT_CHECKED): nothing is known to hold the old text, so the write keeps it in
    p.txt.ai-bak and the pane says the file could not be compared with the checkpoint.

    Red under the mutation "NOT_CHECKED keeps no copy" (ws_write_keeps_copy)."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    with _auto_run(tmp_path, "git", _turns(_write("p.txt")), prepare=prepare, env_extra=unanswered("show")) as (s, t, trace):
        pane = _pane(s, ["could not be compared"])
        kept = (tmp_path / "p.txt.ai-bak").read_text() if (tmp_path / "p.txt.ai-bak").exists() else None
        written = (tmp_path / "p.txt").read_text()
    assert written == NEW_TEXT_WROTE
    assert kept == "one\ntwo\n", "the old text of p.txt is in no file: p.txt.ai-bak is %r" % kept
    assert "could not be compared with the checkpoint" in pane.replace("\n", ""), pane


HOLD2_FILE = "hold-two"
HOLD2 = "TOOL run_command until [ -e %s ]; do :; done" % HOLD2_FILE
USER_EDIT_2 = "int main(void){return 7; /* the user's second edit */}\n"


# @scenario SC-bak-owner-T25
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_two_edits_of_the_user_in_one_run_are_in_two_copies_and_the_review_row_names_both(tmp_path, workspace):
    """The user edits u.c, the run writes it, the user edits it again, the run writes it again: two texts that
    nothing else holds, so two copies (u.c.ai-bak, u.c.2.ai-bak).  The review row names both, `r` leaves both, and the
    review lists neither.

    Red before this round: the row named only the first copy."""
    u = tmp_path / "u.c"

    def during(trace, s):
        assert wait_trace(s, trace, "agent tool=run_command", 60), _trace_text(trace)
        u.write_text(USER_EDIT)
        (tmp_path / HOLD_FILE).write_text("")
        assert wait_until(s, lambda: _trace_text(trace).count("agent tool=run_command") >= 2, 60,
                          what="the second command"), _trace_text(trace)[-800:]
        u.write_text(USER_EDIT_2)
        (tmp_path / HOLD2_FILE).write_text("")
    with _auto_run(tmp_path, workspace, _turns(HOLD, _write("u.c", FIRST_TEXT), HOLD2, _write("u.c", SECOND_TEXT)),
                   prepare=_seed(tmp_path, workspace, {"u.c": ORIG}), during=during) as (s, t, trace):
        rows = _messages(s)
        _revert_all(s, trace)
        after = _messages(s)
        found = {n: (tmp_path / n).read_text() for n in _leftovers(tmp_path)}
    assert found == {"u.c.ai-bak": USER_EDIT, "u.c.2.ai-bak": USER_EDIT_2}, found
    # the Messages window is 80 columns wide: the row shows "(kept: u.c.ai-bak, u" and the cut hides the rest
    assert "(kept: u.c.ai-bak, u" in rows, "the review row does not name both copies:\n" + rows
    assert "u.c.ai-bak:" not in after and "u.c.2.ai-bak:" not in after, after
