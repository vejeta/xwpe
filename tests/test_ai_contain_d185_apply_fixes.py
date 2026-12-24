"""The apply owner under the disk changing and the editor dying at exact points.

Companion of test_ai_contain_d185_apply.py.  Five rows run the editor under gdb, so a kill or a change on
the disk lands at an exact point of the apply at any speed of the machine:

  - the name rule is git's own (a stream of git's folder is refused before any write);
  - a folder the plan makes is compared with the names of its parent;
  - a file is written beneath the folder the plan opened, held to the look the plan took;
  - the journal names the folders before they are made;
  - a put-back that fails keeps the record, and one that finds the commit published keeps the files;
  - after an apply or a put-back the window of the file counts as saved.

A row asserts on the HOST (the disk, git), and never on the screen alone.
"""
import os
import platform
import shutil

import pytest
import gui_owner
import wpe_driver
from wpe_driver import WpeSession, expect_until, wait_until
from host_tools import needs
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_round11 import KEY_APPLY
from test_ai_contain_d185_commit import _env, _open_review, _press_c, _screen, _end_of_commit, _review_again, RUN_EDIT, FORMAT_T
from test_ai_contain_d185_apply import (_hooked, _apply, _exists, _kill_at, _next_start, _apply_journals,
                                        _answer_the_question, FAILS_AT_INDEX, PLANTED, RUN_X, FORMATTED_T,
                                        PUT_BACK_WORDS, HOLD)
from test_ai_contain_round13 import _hooks, _head

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces"),
]

APPLIED = "changeset commit applied hook changes"
APPLIED_ONLY_T = APPLIED + " n=1"       # the formatter's change of t.c alone: the other path of the run was refused


def _format_only(ws):
    """A repository whose only hook is the formatter of t.c."""
    _hooks(ws, {"pre-commit": FORMAT_T})


def _replay_looked(tmp_path):
    """A condition that holds once the next editor has looked at the journals and shown the assistant's menu: the
    replay is synchronous with the key that opens the assistant, so a row whose expected outcome is 'nothing
    happened' waits for this line of the next editor's trace, and not for a time."""
    return lambda: "menu open" in _trace_text(tmp_path / "trace2.txt")


def _under_gdb(tmp_path, monkeypatch, cmds_text):
    """Start the row's editor under gdb with @cmds_text (the binary keeps its name wpe)."""
    if not shutil.which("gdb"):
        pytest.skip("no gdb")
    gui_owner.current().editors_ended_by_a_tool()   # gdb kills or ends the editor: no end of its own runs
    real = os.path.abspath(wpe_driver.WPE_BIN)
    wrap = tmp_path / "wrap"
    wrap.mkdir()
    cmds = tmp_path / "gdb.cmds"
    cmds.write_text(cmds_text)
    (wrap / "wpe").write_text("#!/bin/sh\nexec gdb -q -nx -batch -x %s --args %s \"$@\" 2>/dev/null\n" % (cmds, real))
    (wrap / "wpe").chmod(0o755)
    synt = os.path.join(os.path.dirname(real), "syntax_def")
    if os.path.exists(synt):
        os.symlink(synt, str(wrap / "syntax_def"))
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(wrap / "wpe"))


GDB_HEAD = """set pagination off
set confirm off
set startup-with-shell off
set breakpoint pending on
handle all nostop noprint pass
set print inferior-events off
set print thread-events off
"""

GDB_KILL_AT = GDB_HEAD + """break %s
commands 1
silent
python import os, signal; os.kill(gdb.selected_inferior().pid, signal.SIGKILL)
continue
end
run
"""

GDB_PY_AT = GDB_HEAD + """break %s
commands 1
silent
python %s
disable 1
continue
end
run
"""


def _apply_until_gone(tmp_path, ws, more=None):
    """Open the review, press c, answer `a`, and wait until the editor (killed by gdb) is gone."""
    env, trace = _env(tmp_path, RUN_EDIT, more)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        s.ended_within(90, "the editor to be killed")
    return _trace_text(trace)


# ---- the name rule is git's own: a stream of git's folder -------------------------------------------------
NTFS_STREAMS = [b"x/.git :x/planted", b"x/.git.:x/planted", b"x/git~1:x/planted", b"x/GIT~1 :s/planted"]


# @scenario SC-ai-contain-d185-apply-fix-ntfs-stream
@pytest.mark.parametrize("spelling", NTFS_STREAMS, ids=[s.decode() for s in NTFS_STREAMS])
def test_v1_an_ntfs_stream_of_dot_git_is_refused_before_any_write(tmp_path, spelling):
    """git cuts a component at ':' and then reads '.git' or 'git~1' followed by dots and spaces as its own
    folder, so the plan refuses these spellings before it writes anything (git refuses them only at the commit,
    after the write, which a put-back then has to undo)."""
    ws = tmp_path / "ws"
    _hooked(ws, [spelling])
    (ws / "x").mkdir()
    (ws / "x" / "mine").write_text("mine\n")
    shown, trace = _apply(tmp_path, ws)
    assert APPLIED_ONLY_T in trace, "a path git reads as its own folder was written before git refused it:\n" + shown[-600:]
    assert "cannot be applied" in shown, shown[-600:]


# ---- a folder the plan makes, against a folder the user has -------------------------------------------------
# @scenario SC-ai-contain-d185-apply-fix-new-folder-fold
def test_v3_a_new_folder_that_folds_to_one_the_workspace_holds_is_refused(tmp_path):
    """The folder 'Gen' the plan makes beside the user's 'gen' is compared with its parent's names, so 'Gen/x.c'
    is not written beside 'gen/x.c', which a case-folding checkout reads as one file."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"Gen/x.c"])
    (ws / "gen").mkdir()
    (ws / "gen" / "x.c").write_text("mine\n")
    shown, trace = _apply(tmp_path, ws)
    assert not _exists(ws, "Gen"), "a folder was made beside one a case-folding file system reads as the same:\n" + shown[-600:]


# @scenario SC-ai-contain-d185-apply-fix-pairs-across-folders
def test_v11_two_paths_that_fold_equal_across_folders_are_both_refused(tmp_path):
    """'A/x.c' and 'a/x.c' fold to one key: both are refused, and nothing is written."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"A/x.c", b"a/x.c"])
    shown, trace = _apply(tmp_path, ws)
    assert not _exists(ws, "A") and not _exists(ws, "a"), shown[-600:]
    assert APPLIED_ONLY_T in trace, "more than the formatter's change was applied:\n" + shown[-600:]


# ---- the replay gives a modified file its old bytes back ----------------------------------------------------
# @scenario SC-ai-contain-d185-apply-fix-kill-modified
def test_v2_a_killed_editor_gives_a_modified_file_its_old_bytes_back(tmp_path):
    """A MODIFIED file: the shipped kill rows write gen/new/x.c first and are killed before t.c, so the side
    folder's old bytes are never read back.  Here t.c is item 0 (z/new.c sorts after it): it holds the
    formatter's bytes at the kill, and the next start must put the old bytes back from the side folder."""
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "1", paths=(b"z/new.c",))
    assert (ws / "t.c").read_text() == FORMATTED_T, "t.c was not the first file written"
    assert not _exists(ws, "z/new.c")
    trace = _next_start(tmp_path, ws, lambda: (ws / "t.c").read_text() == RUN_X and not _exists(ws, "z"))
    assert (ws / "t.c").read_text() == RUN_X, "the old bytes of a modified file were not put back:\n" + trace[-600:]
    assert not _exists(ws, "z"), "a folder the plan made is still there"
    assert PUT_BACK_WORDS.search(trace) and not _apply_journals(tmp_path)


# @scenario SC-ai-contain-d185-apply-fix-replay-swapped
def test_a_replay_takes_away_the_file_it_looked_at_not_one_behind_a_link_swapped_in_after(tmp_path):
    """The next start is about to take away gen/x.c of a dead editor's apply when a link to a folder of the user's
    takes the name of gen.  The user's x.c there stays, and the apply's own goes from the folder that was opened."""
    ws = tmp_path / "ws"
    out = tmp_path / "outside"
    out.mkdir()
    (out / "x.c").write_text("the user's own\n")
    _kill_at(tmp_path, ws, "1", paths=(b"gen/x.c",))
    assert (ws / "gen" / "x.c").read_text() == PLANTED, "the apply did not write the file before the kill"
    swap = {"XWPE_TEST_FAULT": "revert-swap-after-check:1", "XWPE_TEST_SWAP_DIR": str(ws / "gen"),
            "XWPE_TEST_SWAP_TO": str(out)}
    trace = _next_start(tmp_path, ws, lambda: os.path.islink(str(ws / "gen")) and "menu open" in
                        _trace_text(tmp_path / "trace2.txt"), more=swap)
    assert os.path.islink(str(ws / "gen")), "the folder was not swapped, so the row shows nothing"
    assert (out / "x.c").exists(), "the replay took away the user's file behind the link:\n" + trace[-400:]
    assert not _exists(ws, "gen.orig/x.c"), "the file the apply made is still in the folder that was opened"


# ---- the kill windows the seams do not reach ----------------------------------------------------------------
# @scenario SC-ai-contain-d185-apply-fix-journal-first
def test_v9_a_kill_before_the_journal_leaves_no_folder_of_the_plan(tmp_path, monkeypatch):
    """The journal that names the folders is on the disk before the first folder is made: a kill at the first
    step of the journal (here: at wpe_journal_side_make) leaves nothing in the user's tree, and no later start
    has an empty folder of the plan to find."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/new/x.c"])
    _under_gdb(tmp_path, monkeypatch, GDB_KILL_AT % "wpe_journal_side_make")
    _apply_until_gone(tmp_path, ws)
    monkeypatch.undo()
    assert not _apply_journals(tmp_path), "a record was written before the kill"
    _next_start(tmp_path, ws, _replay_looked(tmp_path), tmo=20)
    assert not _exists(ws, "gen"), "the empty folders the plan made before its journal stay in the project"


# @scenario SC-ai-contain-d185-apply-fix-kill-before-folders
def test_v9b_a_kill_between_the_journal_and_the_folders_is_finished_by_the_next_start(tmp_path, monkeypatch):
    """The record names folders that were not made yet: a kill right after it is written leaves a record and no
    folder, and the next start finishes it without leaving anything behind."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/new/x.c"])
    _under_gdb(tmp_path, monkeypatch, GDB_KILL_AT % "wpe_write_folders_make")
    _apply_until_gone(tmp_path, ws)
    monkeypatch.undo()
    assert _apply_journals(tmp_path), "the record was not written before the folders"
    assert not _exists(ws, "gen"), "a folder was made before the kill"
    _next_start(tmp_path, ws, lambda: not _apply_journals(tmp_path))
    assert not _apply_journals(tmp_path), "the record stands after the next start"
    assert not _exists(ws, "gen") and (ws / "t.c").read_text() == RUN_X


# @scenario SC-ai-contain-d185-apply-fix-kill-mid-put-back
def test_v10_a_kill_in_the_middle_of_the_put_back_is_finished_by_the_next_start(tmp_path, monkeypatch):
    """The commit fails, the put-back removes z/new.c (reverse order) and the editor is killed before t.c gets
    its old bytes.  The next start finishes the put-back."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"z/new.c"])
    cmds = GDB_HEAD + """break ws_apply_item_put_back
ignore 1 1
commands 1
silent
python import os, signal; os.kill(gdb.selected_inferior().pid, signal.SIGKILL)
continue
end
run
"""
    _under_gdb(tmp_path, monkeypatch, cmds)
    _apply_until_gone(tmp_path, ws, FAILS_AT_INDEX)
    monkeypatch.undo()
    assert (ws / "t.c").read_text() == FORMATTED_T and not _exists(ws, "z/new.c"), "the kill did not land between the two put-backs"
    trace = _next_start(tmp_path, ws, lambda: (ws / "t.c").read_text() == RUN_X and not _exists(ws, "z"))
    assert (ws / "t.c").read_text() == RUN_X and not _exists(ws, "z"), trace[-600:]
    assert not _apply_journals(tmp_path)


# @scenario SC-ai-contain-d185-apply-fix-put-back-plural
def test_f10_the_replay_counts_one_file_and_two_files_in_their_own_words(tmp_path, monkeypatch):
    """One file put back is "1 file was put back", more are "N files were put back"."""
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "1")
    trace = _next_start(tmp_path, ws, lambda: not _exists(ws, "gen"))
    assert "1 file was put back" in trace, trace[-600:]
    assert "1 files" not in trace
    second = tmp_path / "two"
    second.mkdir()
    ws2 = second / "ws"
    _hooked(ws2, [b"z/new.c"])
    _under_gdb(second, monkeypatch, GDB_KILL_AT % "ws_apply_plan_put_back")
    _apply_until_gone(second, ws2, FAILS_AT_INDEX)
    monkeypatch.undo()
    assert (ws2 / "t.c").read_text() == FORMATTED_T and (ws2 / "z" / "new.c").exists(), "the kill did not land before the put-back"
    trace = _next_start(second, ws2, lambda: not _exists(ws2, "z"))
    assert "2 files were put back" in trace, trace[-600:]


# ---- the disk changes between the plan and the write ---------------------------------------------------------
# @scenario SC-ai-contain-d185-apply-fix-new-name-taken
def test_v7_a_file_the_user_makes_at_a_new_name_meanwhile_is_not_overwritten(tmp_path, monkeypatch):
    """A new file is written only where no name exists, and the write is held to the look the plan took: gdb
    makes n.c (the user's) after the plan judged the name and before the write."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"n.c"])
    py = "open(%r, 'w').write('the user\\n')" % str(ws / "n.c")
    _under_gdb(tmp_path, monkeypatch, GDB_PY_AT % ("ws_apply_plan_write", py))
    shown, trace = _apply(tmp_path, ws)
    assert (ws / "n.c").read_text() == "the user\n", "the apply overwrote a file the user made after the plan:\n" + shown[-600:]
    assert (ws / "t.c").read_text() == RUN_X, "the rest of the plan stands though one write was refused"


# @scenario SC-ai-contain-d185-apply-fix-folder-swapped
def test_v8_a_folder_swapped_for_a_link_inside_the_write_is_not_followed(tmp_path, monkeypatch):
    """gdb swaps the user's folder 'gen' for a link to a folder outside the workspace as the write of
    gen/x.c begins, after the plan opened its folder.  The file is written beneath the folder the plan
    opened, so nothing is written through the new link."""
    ws = tmp_path / "ws"
    out = tmp_path / "outside"
    out.mkdir()
    _hooked(ws, [b"gen/x.c"])
    (ws / "gen").mkdir()
    (ws / "gen" / "mine").write_text("mine\n")
    py = ("import os; os.rename(%r, %r); os.symlink(%r, %r)"
          % (str(ws / "gen"), str(ws / "gen.real"), str(out), str(ws / "gen")))
    cmds = GDB_HEAD + """break wpe_write_restore_text
break wpe_write_restore_text_at
commands 1-2
silent
python %s
disable 1-2
continue
end
run
""" % py
    _under_gdb(tmp_path, monkeypatch, cmds)
    shown, trace = _apply(tmp_path, ws)
    assert os.path.islink(str(ws / "gen")), "the swap did not happen"
    assert not (out / "x.c").exists(), "the apply wrote through a folder link planted inside its write:\n" + shown[-600:]


# ---- the put-back --------------------------------------------------------------------------------------------
# @scenario SC-ai-contain-d185-apply-fix-put-back-failed
def test_v12_a_put_back_that_fails_keeps_the_old_bytes_on_the_disk(tmp_path, monkeypatch):
    """When a file cannot be put back the editor names it and keeps the journal, which holds the only copy of
    its old bytes on the disk.  gdb puts a FIFO at t.c before its put-back, so the restore is refused."""
    ws = tmp_path / "ws"
    _format_only(ws)
    py = "import os; os.unlink(%r); os.mkfifo(%r)" % (str(ws / "t.c"), str(ws / "t.c"))
    _under_gdb(tmp_path, monkeypatch, GDB_PY_AT % ("ws_apply_item_put_back", py))
    shown, trace = _apply(tmp_path, ws, more=FAILS_AT_INDEX)
    assert "could not be put back" in shown, shown[-600:]
    assert "next start" in shown, "the user is not told the next start tries again:\n" + shown[-600:]
    assert _apply_journals(tmp_path), "the record with the old bytes was removed though a file kept the hooks' change"


# @scenario SC-ai-contain-d185-apply-fix-put-back-same-file
def test_f4_a_created_file_that_is_not_the_one_the_plan_wrote_is_not_removed(tmp_path, monkeypatch):
    """The put-back of a file the apply made removes it only while it is the file the plan wrote: gdb replaces
    n.c by the user's own file just before its put-back."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"n.c"])
    py = "import os; os.unlink(%r); open(%r, 'w').write('the user\\n')" % (str(ws / "n.c"), str(ws / "n.c"))
    cmds = GDB_HEAD + """break ws_apply_item_put_back
ignore 1 1
commands 1
silent
python %s
disable 1
continue
end
run
""" % py
    _under_gdb(tmp_path, monkeypatch, cmds)
    shown, trace = _apply(tmp_path, ws, more=FAILS_AT_INDEX)
    assert (ws / "n.c").read_text() == "the user\n", "the put-back removed a file that is not the one the apply made:\n" + shown[-600:]


# @scenario SC-ai-contain-d185-apply-fix-published-keeps-files
def test_f9_a_lost_answer_after_the_commit_was_published_keeps_the_files(tmp_path, monkeypatch):
    """The commit line moved the branch and its answer was lost (gdb makes the editor fail to read the commit's
    id from the line's output, after the line ran): the put-back asks the branch first, so no file is undone
    under a commit that exists, and the line says the commit was made."""
    if platform.machine() != "x86_64":
        pytest.skip("the row reads the second argument of a call from the x86-64 register")
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/new/x.c"])
    cmds = GDB_HEAD + """break ws_line_value if $_streq((char *)$rsi, "commit=")
commands 1
silent
return -1
continue
end
run
"""
    _under_gdb(tmp_path, monkeypatch, cmds)
    before = _head(ws, tmp_path)
    shown, trace = _apply(tmp_path, ws)
    monkeypatch.undo()
    after = _head(ws, tmp_path)
    assert after != before, "the commit line did not move the branch:\n" + shown[-600:]
    assert (ws / "gen" / "new" / "x.c").read_text() == PLANTED and (ws / "t.c").read_text() == FORMATTED_T, \
        "files under a published commit were put back:\n" + shown[-600:]
    assert "commit was made" in shown, shown[-600:]
    assert not _apply_journals(tmp_path), "the record of a finished apply stands"


# ---- the windows after an apply ------------------------------------------------------------------------------
def _esv(ws):
    return sorted(n for n in os.listdir(str(ws)) if "ESV" in n)


# @scenario SC-ai-contain-d185-apply-fix-no-recovery-file
def test_v4_a_put_back_leaves_no_modified_window_and_no_recovery_file(tmp_path):
    """After a put-back the window of t.c holds the disk's bytes and counts as saved, so the editor's end
    writes no recovery file."""
    ws = tmp_path / "ws"
    _format_only(ws)
    shown, trace = _apply(tmp_path, ws, more=FAILS_AT_INDEX)
    assert (ws / "t.c").read_text() == RUN_X and PUT_BACK_WORDS.search(shown), shown[-600:]
    assert not _esv(ws), "the editor wrote a recovery file of a window that holds the file's own bytes: %s" % _esv(ws)


# @scenario SC-ai-contain-d185-apply-fix-second-c
def test_v5_a_second_c_after_a_put_back_is_not_refused_as_unsaved(tmp_path):
    """After a put-back the window of t.c holds the disk's bytes, so the second c (the review is built again)
    applies the hooks' change of t.c again and does not refuse it as 'open with unsaved changes'."""
    ws = tmp_path / "ws"
    _format_only(ws)
    env, trace = _env(tmp_path, RUN_EDIT, FAILS_AT_INDEX)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        _end_of_commit(s, trace, count=2)
        shown = _screen(s)
        s.key("a", delay=0.8)
    text = _trace_text(trace)
    assert text.count(APPLIED) == 2, "the second c did not apply the hooks' change:\n" + shown[-800:]
    assert "unsaved" not in shown, shown[-800:]


# ---- two editors, one state folder ---------------------------------------------------------------------------
# @scenario SC-ai-contain-d185-apply-fix-second-editor
def test_v6_a_running_editors_apply_is_left_alone_by_a_second_editor(tmp_path):
    """Editor A waits after its first write.  Editor B starts in the same folder with the same state folder and
    opens the assistant: it must touch neither the record nor the files."""
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/new/x.c"])
    env, trace = _env(tmp_path, RUN_EDIT, {HOLD: "1"})
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as a:
        _open_review(a, trace)
        _press_c(a)
        _answer_the_question(a, trace, KEY_APPLY)
        expect_until(a, lambda: "apply hold 1" in _trace_text(trace), 90, "A to wait after its first write")
        before = _apply_journals(tmp_path)
        _next_start(tmp_path, ws, _replay_looked(tmp_path), tmo=20)
        assert _apply_journals(tmp_path) == before and before, "a second editor took a running editor's record"
        assert (ws / "gen" / "new" / "x.c").read_text() == PLANTED, "a second editor put back a running editor's apply"
        os.kill(a.proc.pid, 9)
