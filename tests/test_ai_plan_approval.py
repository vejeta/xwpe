"""Contract tests for the AI multi-file approval box (Alt-A f)."""
import os
import subprocess
import pytest
from build_config import requires
import deep_folder
from mode_premise import file_mode_is_obeyed
from wpe_driver import WpeSession, ALT, WPE_BIN, read_box, read_pane, strip_row_mark, \
    wait_screen, wait_trace, wait_until

ORIG = "int a = 1;\nint b = 2;\nint c = 3;\n"
NEW = "int a = 1;\nint b = 22;\nint c = 3;\n"
# The Multi-file edit has one name everywhere: the pane lines carry it as a
# prefix and the approval box carries it as its title.
PREFIX = "[Multi-file edit]"
BOX_TITLE = "Multi-file edit -"


pytestmark = requires("enable-ai")


def _env(tmp_path, reply):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_TRACE": str(tmp_path / "e.trace"),
    }


def _screen_words(s):
    """The pane's text as one line of single-spaced words.

    After a Multi-file accept the Messages window docks beside the pane and
    halves its width, so a pane line wraps at a word boundary; a phrase is
    then read across the wrapped rows, inside the pane's frame, not on one
    screen row.
    """
    return " ".join(" ".join(strip_row_mark(r) for r in read_pane(s)).split())


def _wait_words(s, needle, tmo=12):
    return wait_until(s, lambda: needle in _screen_words(s), tmo)


def _start_plan(s, task):
    s.key(ALT.AI)
    s.key("f")
    s._drain(0.5)
    s.key(task)
    s.key("\r", delay=0.8)


def _click_text(s, text):
    disp = s.display()
    for y, row in enumerate(disp):
        x = row.find(text)
        if x >= 0:
            cx = x + 2
            cy = y + 1
            s.key("\033[<0;%d;%dM" % (cx, cy), delay=0.2)
            s.key("\033[<0;%d;%dm" % (cx, cy), delay=0.4)
            return True
    return False


# @scenario SC-ai-edit-42
def test_plan_reports_task_scope_and_no_proposals(tmp_path):
    with WpeSession(str(tmp_path), ORIG,
                    env_extra=_env(tmp_path, "I would change t.c like this")) as s:
        _start_plan(s, "explain why this file is fine")
        assert wait_screen(s, PREFIX + " task:"), "task+scope line not shown"
        assert wait_screen(s, PREFIX + " the model proposed no file changes"), \
            "missing 'no proposals' message"
        disp = "\n".join(s.display())
        assert "scope:" in disp and "files" in disp, "scope count not visible:\n" + disp
        s.save()
        assert s.text() == ORIG, "a prose plan reply changed the file"


# @scenario SC-ai-edit-43
def test_plan_approval_lists_counts_and_cancel_keys_leave_everything_unchanged(tmp_path):
    (tmp_path / "other.c").write_text("int other = 1;\n")
    plan = (
        "PROPOSE t.c\n" + NEW + "@@END\n"
        "PROPOSE other.c\nint other = 2;\n@@END\n"
        "@@PLAN-DONE two files\n"
    )
    for i, cancel in enumerate(("q", "\033")):
        case = tmp_path / ("case%d" % i)
        case.mkdir()
        (case / "other.c").write_text("int other = 1;\n")
        with WpeSession(str(case), ORIG, env_extra=_env(case, plan), filename="t.c") as s:
            _start_plan(s, "bump both files")
            assert wait_screen(s, BOX_TITLE), "approval box did not open"
            disp = "\n".join(s.display())
            assert "t.c" in disp and "other.c" in disp, "approval list is incomplete:\n" + disp
            assert "(+1 -1)" in disp, "per-file +/- counts are missing:\n" + disp
            s.key(cancel, delay=0.8)
            s._drain(0.6)
            after = "\n".join(s.display())
            assert BOX_TITLE not in after, "approval box stayed open after cancel"
            assert PREFIX + " cancelled" in after, "cancel feedback missing"
            s.save()
            assert s.text() == ORIG, "t.c changed after cancelling approval"
        assert (case / "other.c").read_text() == "int other = 1;\n", \
            "other.c changed after cancelling approval"


# @scenario SC-ai-edit-44
def test_plan_apply_all_opens_files_without_writing_disk_and_refuses_directories(tmp_path):
    (tmp_path / "other.c").write_text("int other = 1;\n")
    (tmp_path / "sub").mkdir()
    plan = (
        "PROPOSE t.c\n" + NEW + "@@END\n"
        "PROPOSE other.c\nint other = 2;\n@@END\n"
        "PROPOSE sub\nint x;\n@@END\n"
        "@@PLAN-DONE mixed targets\n"
    )
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
        _start_plan(s, "apply all file updates")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        s.key("a", delay=0.9)
        assert _wait_words(s, PREFIX + " applied 2 of 3 files"), \
            "applied/total count did not report the directory as not-applied"
        assert "could not open sub" in _screen_words(s), "directory path refusal message missing"
        disp = "\n".join(s.display())
        assert " other.c " in disp, "a new window for unopened other.c was not shown"

        with open(s.path, "rb") as fh:
            assert fh.read() == ORIG.encode("utf-8"), "t.c was written to disk before Save"
        with open(tmp_path / "other.c", "rb") as fh:
            assert fh.read() == b"int other = 1;\n", "other.c was written to disk before Save"

        s.key("\x15", delay=0.8)   # undo active proposal window
        s._drain(0.5)
        if _click_text(s, " t.c "):
            s.key("\x15", delay=0.8)   # undo t.c window too
            s._drain(0.5)
        assert os.path.isdir(tmp_path / "sub"), "directory proposal touched the directory path"


# @scenario SC-ai-edit-44
def test_plan_whose_diff_has_no_memory_is_not_counted_and_apply_all_applies_nothing(tmp_path):
    """The diff of a proposal runs short of memory (the seam diff:1 refuses its first allocation and every
    one after): the box's row says the change was not counted, never (+0 -0), and Apply all leaves the
    window as it was, says the diff was not made and counts no file applied.  Mutation: the count and
    Apply all as on e169ad65, where the row read (+0 -0) and the last line said 1 of 1 files applied."""
    plan = "PROPOSE t.c\n" + NEW + "@@END\n@@PLAN-DONE one file\n"
    env = dict(_env(tmp_path, plan), XWPE_TEST_FAULT="diff:1")
    with WpeSession(str(tmp_path), ORIG, env_extra=env, filename="t.c") as s:
        _start_plan(s, "bump b")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        box = "\n".join(s.display())
        assert "(not counted: out of memory)" in box and "(+0 -0)" not in box, \
            "the row does not say the change was not counted:\n" + box
        s.key("a", delay=0.9)
        assert _wait_words(s, PREFIX + " applied 0 of 1 file"), \
            "the last line counts a file the diff could not apply:\n" + _screen_words(s)
        s.save()
        assert s.text() == ORIG, "the window changed although the diff was not made"


# @scenario SC-ai-edit-44c
def test_plan_apply_all_skips_a_file_the_system_refuses_and_names_the_reason(tmp_path):
    """A plan that proposes a change to other.c (0000): apply all says "could
    not open other.c: Permission denied" in the pane, raises no box that would
    stop the loop, applies t.c, and other.c is as it was.  On the unfixed
    tree a padlocked empty other.c window was "applied" (2 of 2) with the
    proposal pasted into an empty buffer."""
    file_mode_is_obeyed(str(tmp_path), 0o000, os.O_RDONLY)
    other = tmp_path / "other.c"
    other.write_text("int other = 1;\n")
    os.chmod(str(other), 0o000)
    plan = (
        "PROPOSE t.c\n" + NEW + "@@END\n"
        "PROPOSE other.c\nint other = 2;\n@@END\n"
        "@@PLAN-DONE two files\n"
    )
    try:
        with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
            _start_plan(s, "bump both files")
            assert wait_screen(s, BOX_TITLE), "approval box did not open"
            s.key("a", delay=0.9)
            assert _wait_words(s, PREFIX + " applied 1 of 2 files"), \
                "the refused file was counted as applied:\n" + "\n".join(s.display())
            assert "could not open other.c: Permission denied" in _screen_words(s), \
                "the pane does not say why other.c was skipped:\n" + "\n".join(s.display())
            assert "Cannot open file" not in "\n".join(s.display()), \
                "a box was raised for the refused file"
            assert " other.c " not in "\n".join(s.display()), "a window opened for other.c"
    finally:
        os.chmod(str(other), 0o600)
    assert other.read_text() == "int other = 1;\n", "other.c changed"


# @scenario SC-ai-edit-44b
def test_plan_review_file_by_file_uses_the_same_hunk_review_box(tmp_path):
    plan = "PROPOSE t.c\n" + NEW + "@@END\n@@PLAN-DONE one file\n"
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
        _start_plan(s, "review one file")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        s.key("f", delay=0.8)
        assert wait_screen(s, "Proposed change"), "file-by-file review did not open hunk box"
        disp = "\n".join(s.display())
        assert "y apply  n skip  a all  q stop  Esc drop all" in disp, \
            "review hint differs from ordinary edit hunk review:\n" + disp
        s.key("q", delay=0.8)
        s._drain(0.5)
        s.save()
        assert s.text() == ORIG, "cancelling file-by-file review changed disk"


def _trace(tmp_path):
    p = tmp_path / "e.trace"
    return p.read_text() if p.exists() else ""


def _wait_trace(s, tmp_path, needle, tmo=12):
    return wait_trace(s, tmp_path / "e.trace", needle, tmo)


# @scenario SC-ai-edit-43
def test_plan_counts_follow_the_unsaved_buffer_and_apply_all_replaces_it(tmp_path):
    """The (+a -b) of the box is counted against the buffer as it is now.

    An unsaved "ZZZ" typed into t.c before the plan turns line 1 into
    "ZZZint a = 1;", so the proposal (NEW) now changes two lines, not one: the
    box must say (+2 -2), and Apply all must replace that live buffer as one
    undo step, so one Ctrl-U brings the ZZZ back.  Before the fix the counts
    were taken from the file on disk (+1 -1) and the unsaved edit was lost
    without ever having been counted or shown.
    """
    plan = "PROPOSE t.c\n" + NEW + "@@END\n@@PLAN-DONE bumped b\n"
    with WpeSession(str(tmp_path), ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
        s.key("ZZZ", delay=0.3)
        assert wait_screen(s, "ZZZint a = 1;", tmo=4), "the unsaved edit did not reach the buffer"
        _start_plan(s, "bump b")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        box = "\n".join(s.display())
        assert "(+2 -2)" in box, "counts ignore the unsaved buffer:\n" + box
        assert "(+1 -1)" not in box, "counts were taken from the disk, not the buffer:\n" + box
        s.key("a", delay=0.9)
        assert _wait_trace(s, tmp_path, "plan done applied=1"), "apply all did not finish:\n" + _trace(tmp_path)
        after = "\n".join(s.display())
        assert "ZZZ" not in after, "apply all did not replace the live buffer:\n" + after
        assert "int b = 22;" in after, "the proposal did not reach the buffer:\n" + after
        with open(s.path, "rb") as fh:
            assert fh.read() == ORIG.encode("utf-8"), "t.c was written to disk before Save"
        s.key("\x15", delay=0.8)   # Ctrl-U: one step back to the unsaved buffer
        assert wait_screen(s, "ZZZint a = 1;", tmo=4), \
            "one Ctrl-U did not bring the unsaved edit back:\n" + "\n".join(s.display())


# A workspace longer than the 1200 bytes the open-window lookup once held its path in.
LONG_WORKSPACE_BYTES = 1500


# @scenario SC-ai-edit-43
def test_plan_counts_follow_the_unsaved_buffer_of_a_long_workspace(tmp_path):
    """The (+a -b) of a relative proposal in a 1500-byte workspace counts the unsaved buffer.

    The plan names t.c relative to the workspace; the window table holds it by
    its absolute path.  The lookup made the name absolute in a buffer of 1200
    bytes, so in a longer workspace it found no window, counted against the
    disk (+1 -1) and left the typed "ZZZ" out of the count.
    """
    deep_folder.held(tmp_path, LONG_WORKSPACE_BYTES)
    ws = deep_folder.folder_of_length(tmp_path, LONG_WORKSPACE_BYTES)
    plan = "PROPOSE t.c\n" + NEW + "@@END\n@@PLAN-DONE bumped b\n"
    with WpeSession(ws, ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
        s.key("ZZZ", delay=0.3)
        assert wait_screen(s, "ZZZint a = 1;", tmo=4), "the unsaved edit did not reach the buffer"
        _start_plan(s, "bump b")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        box = "\n".join(s.display())
        assert "(+2 -2)" in box, "counts ignore the unsaved buffer:\n" + box
        s.key("\033", delay=0.5)


# @scenario SC-ai-edit-45
def test_plan_path_outside_the_workspace_is_marked_in_the_box_and_named_on_apply(tmp_path):
    """A proposal for a file outside the workspace is flagged, not refused.

    The box row carries a visible mark and the words "outside the workspace",
    and when the user applies it anyway the pane names the file and says it
    went outside.  Before the fix "../outside.c" was listed and applied like
    any other file, with no warning anywhere.
    """
    proj = tmp_path / "proj"
    proj.mkdir()
    plan = "PROPOSE ../outside.c\nint outside;\n@@END\n@@PLAN-DONE add a file\n"
    with WpeSession(str(proj), ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
        _start_plan(s, "add outside.c")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        box = "\n".join(s.display())
        row = [r for r in s.display() if "../outside.c" in r and "(+" in r]
        assert row, "the proposal row is missing:\n" + box
        assert "outside the workspace" in row[0], "the row does not say it is outside:\n" + row[0]
        assert "! ../outside.c" in row[0], "the row carries no visible mark before the path:\n" + row[0]
        assert "[new file]" in row[0], "a file that does not exist is not marked new:\n" + row[0]
        s.key("a", delay=0.9)
        assert _wait_trace(s, tmp_path, "plan done applied=1"), "apply all did not finish:\n" + _trace(tmp_path)
        pane = _screen_words(s)
        assert "outside.c" in pane and "outside the workspace" in pane, \
            "the pane did not name the file that went outside:\n" + pane
        assert not os.path.exists(tmp_path / "outside.c"), "the new file was written before Save"
        with open(s.path, "rb") as fh:
            assert fh.read() == ORIG.encode("utf-8"), "t.c changed for a proposal that named another file"


# A workspace so deep that a name climbing out of it passes the editor's path size.
CLIMB_WORKSPACE_BYTES = 3950
TOO_LONG_WORDS = "name too long, nothing will be written"
# The mark the diff box puts at the start of a row that goes on from the row above.
ROW_GOES_ON = "\\"


def _compact(text):
    """@text with every blank and every row-continuation mark taken out."""
    return "".join(text.replace(ROW_GOES_ON, "").split())


def _box_words(s, title):
    """The text of the box titled @title as the session shows it, compact
    (_compact), so words the box wrapped in the middle of a long path are
    found whole."""
    return _compact(read_box(s, title))


# @scenario SC-ai-edit-45
def test_plan_path_past_the_limit_that_climbs_out_still_says_outside(tmp_path):
    """A proposal whose name climbs out of a 3950-byte workspace with "../"
    keeps the words "outside the workspace", not "name too long".

    The judge cannot make the name absolute, but a Multi-file edit opens it
    all the same, relative to the workspace, in a window F2 saves: it is a
    file beyond the tree, and saying that nothing will be written would hide
    it.  Red when the plan row takes the write box's too-long words.
    """
    deep_folder.held(tmp_path, CLIMB_WORKSPACE_BYTES)
    ws = deep_folder.folder_of_length(tmp_path, CLIMB_WORKSPACE_BYTES)
    depth = len(os.path.relpath(ws, str(tmp_path)).split(os.sep))
    (tmp_path / "out.c").write_text("int outside;\n")
    plan = "PROPOSE %sout.c\nint outside = 2;\n@@END\n@@PLAN-DONE climb\n" % ("../" * depth)
    with WpeSession(ws, ORIG, env_extra=_env(tmp_path, plan), filename="t.c") as s:
        _start_plan(s, "climb out")
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        box = _box_words(s, BOX_TITLE + " 1 file")
        assert _compact("outside the workspace") in box, "the row does not say it is outside:\n" + box
        assert _compact(TOO_LONG_WORDS) not in box, "the row hides a file beyond the tree:\n" + box
        s.key("a", delay=0.9)
        assert _wait_trace(s, tmp_path, "plan done applied=1"), "apply all did not finish:\n" + _trace(tmp_path)
        # the proposed line is in no workspace file, so a window showing it is
        # the outside file; its title is no proof, because a long test folder
        # shortens the title past the file name
        assert wait_screen(s, "int outside = 2;"), "the premise: the outside file opened in a window"
        pane = _screen_words(s)
        assert TOO_LONG_WORDS not in pane, "the pane hides a file beyond the tree:\n" + pane
