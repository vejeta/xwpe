"""AI assistant -- checkpoint + changeset review in a git workspace.

An auto-policy agent rewrites a committed file; the changeset lands in
Messages as `path:line: [AI] +a -b` (registered for Alt-T / Alt-V) and the
review loop can revert everything back to the checkpoint or keep it.

The later cases run in a workspace that is NOT a git tree, where the
checkpoint is snapshot copies and the revert writes the file itself.  The last
three are the ways that promise can break: a restore the workspace refuses, a
file the run created in a directory that will not let it go, and a checkpoint
that could not save a single before image.  Each one asserts the ground truth
on disk first, then that the user is told, then that neither the pane, the
review's summary nor the trace claims work that did not happen.
"""
import os
import re
import shutil
import subprocess
import pytest
import host_git
import procinfo
from build_config import requires
from host_tools import needs
from wpe_driver import OwnWaySession, WpeSession, ALT, WPE_BIN, picture_pane_rows, pane_rows_drawn, pane_text_with_history, \
    pty_holds, wait_box_keys, wait_command, wait_screen, wait_settled, wait_trace, wait_until, \
    without_own_paths, PaneFrameNotWhole, read_box, REVIEW_ROW
from gui_owner import QUESTION_WAITS, REVERT_ALL_DONE, REVIEW_SETTLED, OwnerTimeout, Stopwatch, set_pty_size, \
    trace_text, wait_for, wait_scale
import gui_owner
from mode_premise import special_bits_settable, workdir_in_my_group
from seen_premise import proves_age, reports_birth_time
from seen_reuse import fs_type, make_folder_with_number


pytestmark = [
    requires("enable-ai"),
    needs("git"),
]

ORIG = "int main(void){return 0;}\n"

# The last trace line of a commit.  "changeset commit" alone is the start of
# the lines the commit writes while it verifies and runs the hooks, so a row
# that reads git on it reads before the commit exists.
COMMIT_ENDS = "changeset commit end"

# The "changeset revert ..." trace lines that do not name a file: the revert
# box's wait lines and the summary of a revert of everything.
REVERT_NOT_A_FILE = ("changeset revert wait ", "changeset revert all ")


def _git_repo(tmp_path):
    def g(*a):
        # commit.gpgsign=false: the host's ~/.gitconfig may force signed commits,
        # which fail non-interactively (no pinentry) -- the test must not depend
        # on the developer's GPG setup.
        host_git.run([*host_git.IDENTITY,
                      "-c", "commit.gpgsign=false", *a],
                     cwd=tmp_path, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    g("init", "-q")
    host_git.name_its_user(tmp_path)       # the commit of a review is the editor's, and has no -c of the row's
    (tmp_path / "t.c").write_text(ORIG)
    g("add", "t.c")
    g("commit", "-q", "-m", "seed")


# The last row the review paints before it reads its answer
# (ws_show_review_keys in we_ai_ws.c).  A key that reaches the editor before
# that row is on the screen is type-ahead, and the review drops it: the row
# that sent it then waits for an answer that never came.  The `f` row and not
# the `a` one because it is painted last, and the words both of its spellings
# share (a git workspace adds `c = commit`) because they stay whole in the
# 38-column Messages window the docked pane leaves at 80 columns.
REVIEW_KEY_ROW = "f = file by file"
# An idle host paints the review a second after the run ends; this is the
# ceiling the file's other screen wait uses, stretched by the wait scale.
REVIEW_OPEN_S = 30


def _wait_review(s):
    """Wait until the review says on the screen that it takes a key.

    The review is the event, not a time: a row that sends its key after a
    fixed delay loses the key on a loaded host, where the paint has not
    reached the screen yet.
    """
    return wait_screen(s, REVIEW_KEY_ROW, REVIEW_OPEN_S)


def _review_missing(s):
    """The screen a row shows when the review's own row never came up."""
    return "the review never came up:\n" + "\n".join(s.display(drain=0))


def _run(tmp_path, review_key):
    _git_repo(tmp_path)
    t = tmp_path / "t.c"
    # keep the trace OUTSIDE the git workspace so it is not part of the changeset
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    reply = ("TOOL write_file %s\nint main(void){return 99;}\n@@END" % t
             + "@@TURN@@DONE rewrote it")
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)           # submit -> checkpoint -> run -> review
        assert _wait_review(s), _review_missing(s)
        s.key(review_key, delay=1.5)     # a = keep all / r = revert all
        if review_key == "r":            # the revert is done when the editor says so, never after a clock
            assert wait_trace(s, trace, REVERT_ALL_DONE, 60), \
                "the revert never ended:\n" + (trace.read_text() if trace.exists() else "")
        s._drain(1.0)
        shown = s.display(drain=0)
    return trace.read_text() if trace.exists() else "", t, shown


def test_ai_changeset_revert_all(tmp_path):
    txt, t, shown = _run(tmp_path, "r")
    assert "checkpoint git" in txt, txt
    assert "changeset n=1" in txt, txt
    assert "changeset revert all" in txt, txt
    assert t.read_text() == ORIG, "revert did not restore the file:\n" + t.read_text()
    # the window the user is looking at is reloaded from the restored file, so
    # the screen says what the disk holds
    window = "\n".join(picture_pane_rows(shown, "t.c"))
    assert ORIG.strip() in window, \
        "the open window still shows the text the revert took away:\n" + window


def test_ai_changeset_keep_all(tmp_path):
    txt, t, _shown = _run(tmp_path, "a")
    assert "changeset n=1" in txt, txt
    assert "changeset keep all" in txt, txt
    assert "return 99" in t.read_text()


# @scenario SC-ai-agent-61
def test_ai_changeset_esc_at_the_top_leaves_the_review_for_later(tmp_path):
    """Esc at the review's prompt answers nothing: the review waits, and r is still his.

    Only `a` keeps and only `r` reverts.  An Esc that kept everything ended the
    review without a word and took his way back with it.
    """
    txt, t, _shown = _run(tmp_path, "\033")
    assert "changeset n=1" in txt, txt
    assert "changeset review left" in txt and "changeset keep all" not in txt, txt
    assert "review question waits for the user" in txt, txt
    assert "changeset revert" not in without_own_paths(txt, tmp_path), \
        "Esc reverted the change:\n" + txt
    assert "return 99" in t.read_text(), \
        "Esc at the review took the change away:\n" + t.read_text()


def _trace_text(path):
    return trace_text(path)


# A wait for a trace line that ends when the trace stops moving, not when one clock runs out: git's steps
# after a commit key take long under load but write a line every few turns.
STALLED_TURNS = 75           # turns of 0.4 s (30 s, stretched by the scale) the trace may stand still
PROGRESS_LIMIT_S = 600       # the most the whole wait may take, so a trace that never ends still ends


def _wait_trace_moving(s, trace, needle):
    """True once the trace holds @needle; False when it stood still for STALLED_TURNS turns, or the
    whole wait took PROGRESS_LIMIT_S.  Every new line gives the trace its turns again."""
    seen = {"size": -1, "still": 0}

    def ready():
        text = _trace_text(trace)
        if needle in text:
            return True
        if len(text) != seen["size"]:
            seen["size"], seen["still"] = len(text), 0
            return False
        seen["still"] += 1
        return seen["still"] >= STALLED_TURNS

    ended = wait_until(s, ready, PROGRESS_LIMIT_S, what="%r in the trace, while it moves" % needle)
    return bool(ended) and needle in _trace_text(trace)


# A file of the workspace looks owned by another user: the system refuses to change its bits.
NOT_HIS_FILE = {"XWPE_TEST_FAULT": "revert-not-his:1"}


def test_ai_changeset_revert_reports_a_file_it_could_not_restore(tmp_path):
    """A revert that could not write the file says so instead of claiming it did.

    The workspace is not a git tree, so the checkpoint is snapshot copies and
    the revert writes the file itself.  The file is read-only and looks owned by
    another user (r writes into a read-only file of his own) once the review is waiting for its key: the restore is refused, the file keeps the
    change, and the pane names the file and the reason the system gave.  The
    review's own summary must not say everything went back.
    """
    t = tmp_path / "t.c"
    # keep the trace OUTSIDE the workspace so it is not part of the changeset
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    reply = ("TOOL write_file %s\nint main(void){return 99;}\n@@END" % t
             + "@@TURN@@DONE rewrote it")
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(tmp_path / "state"),   # where the copies go
        **NOT_HIS_FILE,
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)          # submit -> checkpoint -> run -> review
        wait_box_keys(s, trace, REVIEW_SETTLED)
        t.chmod(0o444)                  # the restore cannot write the file now
        s.key("r", delay=1.0)           # r = revert all
        assert wait_trace(s, trace, REVERT_ALL_DONE, 30), \
            "the revert never ran:\n" + _trace_text(trace)
        pane = pane_text_with_history(s, ["could not restore",
                                          "Permission denied"])
        disp = "\n".join(s.display(drain=0))

    # ground truth: the write really was refused, the change is still there
    assert "return 99" in t.read_text(), \
        "the file was restored after all:\n" + t.read_text()

    text = "\n".join(pane)
    assert "could not restore" in text, \
        "the pane does not say the file kept the change:\n" + text
    assert "Permission denied" in text, \
        "the pane does not say why the file kept the change:\n" + text
    # the pane wraps a long path over rows, so the spaces a wrap added are
    # dropped before the path is looked for
    assert str(t) in text.replace(" ", "").replace("\n", ""), \
        "the pane does not name the file it could not restore:\n" + text

    txt = _trace_text(trace)
    assert "changeset n=1" in txt, txt
    assert "changeset revert failed" in txt, \
        "the trace does not say the revert failed:\n" + txt
    lying = [l for l in txt.splitlines()
             if l.startswith("changeset revert ") and "failed" not in l]
    assert not lying, "the trace claims a revert that did not happen: %r" % lying

    assert "ALL changes reverted" not in disp, \
        "the review still says everything went back:\n" + disp
    assert "1 file not put back" in disp, \
        "the review does not say the file kept the change:\n" + disp


def _pane_lines_with(pane, needle):
    """The pane's logical lines holding `needle`, with the spaces a wrap added
    dropped from each.

    Scoped to the lines that say the failure, so the line announcing the write
    (which names the same file) cannot stand in for them.  Flattened because
    the review's Messages window halves the pane and the wrapper then cuts a
    long path over rows; a path cut in two is still whole once the spaces go.
    """
    return "\n".join(l.replace(" ", "") for l in pane if needle in l)


def _lying_revert_lines(txt):
    """Trace lines that claim one file went back, with no failure on them.

    Only the per-file line "changeset revert <path>" is a claim.  The revert
    box writes "changeset revert wait open ..." and "... wait ignored=..."
    when the revert takes over a second, and the summary writes "changeset
    revert all ...": none of these says a file went back."""
    return [l for l in txt.splitlines()
            if l.startswith("changeset revert ")
            and not l.startswith(REVERT_NOT_A_FILE)
            and "failed" not in l]


def test_ai_changeset_revert_reports_a_git_restore_the_workspace_refused(tmp_path):
    """A git restore the workspace refused is said, not swallowed.

    The workspace is a git tree, so the checkpoint is a git ref and putting a
    file back means reading its old content from git (`git show <ref>:<file>`)
    and writing it into the very file, which keeps its inode, its other names
    and its permission bits.  The file is read-only and another user's once the review waits
    for its key: the write is refused in the system's own words, and the file
    keeps the change.  The pane must name the file and carry that reason, and
    the review's summary must count the file instead of claiming that
    everything went back.

    A read-only DIRECTORY no longer provokes this: nothing is unlinked or
    recreated, so the write into the file goes through.  The file is what has
    to refuse.
    """
    _git_repo(tmp_path)
    t = tmp_path / "t.c"
    # keep the trace OUTSIDE the git workspace so it is not part of the changeset
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    reply = ("TOOL write_file %s\nint main(void){return 99;}\n@@END" % t
             + "@@TURN@@DONE rewrote it")
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        **NOT_HIS_FILE,
    }
    try:
        with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
            s.key(ALT.AI)
            s.key("g")
            s.key("rewrite it")
            s.key("\r", delay=2.0)           # submit -> checkpoint -> run -> review
            wait_box_keys(s, trace, REVIEW_SETTLED)
            t.chmod(0o444)                  # the restore cannot write the file now
            s.key("r", delay=1.0)            # r = revert all
            assert wait_trace(s, trace, REVERT_ALL_DONE, 30), \
                "the revert never ran:\n" + _trace_text(trace)
            pane = pane_text_with_history(s, ["could not restore",
                                              "Permission denied"])
            disp = "\n".join(s.display(drain=0))
            alive = s.alive()
    finally:
        os.chmod(tmp_path, 0o755)            # pytest has to clean this up

    # ground truth: the restore really was refused, the change is still there
    assert "return 99" in t.read_text(), \
        "the file was restored after all:\n" + t.read_text()

    text = "\n".join(pane)
    assert "could not restore" in text, \
        "the pane does not say the file kept the change:\n" + text
    assert "Permission denied" in text, \
        "the pane does not carry the reason the workspace gave:\n" + text
    # matched against the failure line itself, so the pane line that announced
    # the write cannot stand in for it
    said = _pane_lines_with(pane, "could not restore")
    assert str(t) in said, \
        "the failure line does not name the file it could not restore:\n" + text

    txt = _trace_text(trace)
    assert "checkpoint git" in txt, txt
    assert "changeset n=1" in txt, txt
    assert "changeset revert failed" in txt, \
        "the trace does not say the revert failed:\n" + txt
    assert not _lying_revert_lines(txt), \
        "the trace claims a revert that did not happen:\n" + txt

    assert "ALL changes reverted" not in disp, \
        "the review still says everything went back:\n" + disp
    assert "1 file not put back" in disp, \
        "the review does not say the file kept the change:\n" + disp
    assert alive, "a restore the workspace refused ended the editor"


def test_ai_changeset_revert_reports_a_created_file_it_could_not_remove(tmp_path):
    """A file the run created, in a directory that will not let it go.

    The workspace is not a git tree, so the checkpoint is snapshot copies and
    putting back a file the run created means taking it away.  The directory is
    made read-only once the review waits for its key: the delete is refused and
    the file is still there.  The user must be told that, instead of reading a
    summary that says every change went back over a file that did not.
    """
    new = tmp_path / "out.txt"
    # keep the trace and the state folder OUTSIDE the workspace: it is about to
    # become read-only, and neither belongs in the changeset
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "TOOL write_file out.txt\nhello agent\n@@END"
                              "@@TURN@@DONE wrote it",
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
        **NOT_HIS_FILE,                      # nor his folder: r writes into a read-only one of his own
    }
    try:
        # taller than 24 rows: the review that opens again is below the sentence looked for, and a long path
        # takes it more rows
        with WpeSession(str(tmp_path), ORIG, env_extra=env, rows=40) as s:
            s.key(ALT.AI)
            s.key("g")
            s.key("write a file")
            s.key("\r", delay=2.0)           # submit -> checkpoint -> run -> review
            wait_box_keys(s, trace, REVIEW_SETTLED)
            os.chmod(tmp_path, 0o555)        # the file cannot be unlinked now
            s.key("r", delay=1.0)            # r = revert all
            assert wait_trace(s, trace, REVERT_ALL_DONE, 30), \
                "the revert never ran:\n" + _trace_text(trace)
            pane = pane_text_with_history(s, ["could not remove",
                                              "Permission denied"])
            disp = "\n".join(s.display(drain=0))
            alive = s.alive()
    finally:
        os.chmod(tmp_path, 0o755)            # pytest has to clean this up

    # ground truth: the delete really was refused, the file is still there
    assert new.exists(), "the file the run created was removed after all"
    assert "hello agent" in new.read_text(), new.read_text()

    text = "\n".join(pane)
    assert "could not remove" in text, \
        "the pane does not say the file is still there:\n" + text
    assert "Permission denied" in text, \
        "the pane does not say why the file is still there:\n" + text
    said = _pane_lines_with(pane, "could not remove")
    assert str(new) in said, \
        "the failure line does not name the file it could not remove:\n" + text

    txt = _trace_text(trace)
    assert "changeset n=1" in txt, txt
    assert "changeset revert failed" in txt, \
        "the trace does not say the revert failed:\n" + txt
    assert not _lying_revert_lines(txt), \
        "the trace claims a revert that did not happen:\n" + txt

    assert "ALL changes reverted" not in disp, \
        "the review still says everything went back:\n" + disp
    assert "1 file not put back" in disp, \
        "the review does not say the file kept the change:\n" + disp
    assert alive, "a delete the directory refused ended the editor"


NO_CHECKPOINT_LINE = "[AI] no checkpoint: r in the review will not bring anything back this time"


def _run_without_a_before_image(tmp_path):
    """Run a rewrite with XDG_STATE_HOME below a regular file.

    The folder the snapshot copies would go into cannot be created, so the
    checkpoint is refused.  Returns (the pane's lines, the screen, whether the
    editor is alive, the trace text) and leaves the written file and the
    blocked state path for the caller to read.
    """
    blocker = tmp_path / "blocker"
    blocker.write_text("a regular file, where a directory was needed\n")
    state = blocker / "state"
    t = tmp_path / "t.c"
    # keep the trace OUTSIDE the workspace so it is not part of the changeset
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    reply = ("TOOL write_file %s\nint main(void){return 99;}\n@@END" % t
             + "@@TURN@@DONE rewrote it")
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)               # submit -> checkpoint -> run
        assert wait_trace(s, trace, "agent done", 60), \
            "the run never finished:\n" + _trace_text(trace)
        pane = pane_text_with_history(s, ["could not create the folder",
                                          "Not a directory", "revertible",
                                          "no checkpoint"])
        disp = "\n".join(s.display(drain=0))
        alive = s.alive()
    return pane, disp, alive, _trace_text(trace)


def test_ai_checkpoint_without_a_before_image_offers_no_revert(tmp_path):
    """No checkpoint is better than one that cannot put anything back.

    XDG_STATE_HOME points below a regular file, so the folder the snapshot
    copies would go into cannot be created.  The checkpoint used to activate
    anyway, with no before image in it: the review then opened over a file the
    run had changed and offered a revert that could only restore nothing, and
    the pane had already promised the changes were revertible.  Now the
    checkpoint stays off, the pane says the folder could not be created, and
    nothing on screen offers or claims a revert.
    """
    pane, disp, alive, txt = _run_without_a_before_image(tmp_path)
    t = tmp_path / "t.c"
    state = tmp_path / "blocker" / "state"

    # ground truth: the change is on disk and no before image exists anywhere
    assert "return 99" in t.read_text(), t.read_text()
    assert not state.exists(), "the snapshot folder was created after all"

    text = "\n".join(pane)
    assert "could not create the folder" in text, \
        "the pane does not say the checkpoint folder is missing:\n" + text
    assert "Not a directory" in text, \
        "the pane does not say why it is missing:\n" + text
    assert "revertible" not in text, \
        "the pane still promises a revert that cannot happen:\n" + text
    assert "ALL changes reverted" not in disp, \
        "the screen claims a revert that cannot happen:\n" + disp

    assert "changeset" not in without_own_paths(txt, tmp_path), \
        "a review opened over a checkpoint that holds no before image:\n" + txt
    assert not _lying_revert_lines(txt), \
        "the trace claims a revert that did not happen:\n" + txt
    assert alive, "a checkpoint that could not be saved ended the editor"


def _holds_folder_open(s, folder):
    """Does the editor the session started have a descriptor on `folder`?
    Asked of the process-information owner about the editor the session
    started: /proc on Linux, lsof elsewhere."""
    targets = procinfo.descriptor_targets(s.proc.pid)
    assert targets is not None, "the editor is gone: no descriptors to list"
    return str(folder) in targets


# @scenario SC-name-identity-29
def test_a_checkpoint_holds_its_workspace_folder_until_it_is_refused_or_ends(tmp_path):
    """While a checkpoint is live the editor keeps the workspace folder open, so
    the folder cannot be removed and made again with its inode number.  A
    checkpoint that is refused after its folder was taken (here no before image
    could be saved) lets the folder go at once: no descriptor outlives it."""
    with _auto_run(tmp_path, "snapshot", WRITE_REPLY % (tmp_path / "t.c")) as (s, t, trace):
        assert _holds_folder_open(s, tmp_path), "a live checkpoint does not hold its folder open"
    blocker = tmp_path.parent / (tmp_path.name + "-refused")
    blocker.mkdir()
    (blocker / "regular").write_text("a regular file, where a directory was needed\n")
    refused_trace = tmp_path.parent / (tmp_path.name + "-refused.trace")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": WRITE_REPLY % (blocker / "t.c"),
           "XWPE_AI_TRACE": str(refused_trace), "XDG_STATE_HOME": str(blocker / "regular" / "state")}
    with WpeSession(str(blocker), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        assert wait_trace(s, refused_trace, "checkpoint refused", 60), \
            "the checkpoint was not refused:\n" + _trace_text(refused_trace)
        assert not _holds_folder_open(s, blocker), \
            "a refused checkpoint still holds its workspace folder open"
    assert "checkpoint holds workspace folder" in _trace_text(refused_trace), \
        "the refused checkpoint never held its folder, so this row proves nothing:\n" + \
        _trace_text(refused_trace)


# @scenario SC-ai-agent-65
def test_a_run_without_a_checkpoint_says_it_cannot_be_reverted(tmp_path):
    """The pane says what a refused checkpoint costs, not only why it failed.

    The folder error told the user what to fix; nothing connected it to the
    consequence, that the edits this run makes cannot be undone through the
    review.  The pane says so in its own line, after the folder error and
    before the first write: r will not bring anything back this time.
    """
    pane, disp, alive, txt = _run_without_a_before_image(tmp_path)
    text = "\n".join(pane)
    assert "could not create the folder" in text, \
        "the pane does not say the checkpoint folder is missing:\n" + text
    assert NO_CHECKPOINT_LINE in text, \
        "the pane does not say the run cannot be reverted:\n" + text
    assert text.index("could not create the folder") < text.index(NO_CHECKPOINT_LINE), \
        "the consequence came before its cause:\n" + text
    assert "checkpoint taken" not in text, \
        "the pane promises a checkpoint it refused:\n" + text
    assert "checkpoint refused" in txt, txt
    assert alive, "a refused checkpoint ended the editor"


# ---- where a row points, and where its jump lands ---------------------------
#
# A twenty-line file whose line 10 the run rewrites, wide enough that the
# Messages window shows a row whole.  Both checkpoint modes go through the same
# helper, because the row and the jump are two views of one place and only a
# test that reads both can see them disagree.

TWENTY = "\n".join("int l%02d = %d;" % (i, i) for i in range(1, 21)) + "\n"
TEN_CHANGED = TWENTY.replace("int l10 = 10;", "int l10 = 1010;")
CHANGED_LINE = 10
ALT_T = "\033t"
WIDE_COLS, WIDE_ROWS = 200, 40


def _git(tmp_path, *args):
    """Run git in the workspace under the test's own identity.

    `commit.gpgsign=false` for the reason `_git_repo` gives: a host that signs
    by default must not decide whether these tests can run.
    """
    host_git.run([*host_git.IDENTITY,
                  "-c", "commit.gpgsign=false", *args],
                 cwd=tmp_path, check=True,
                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _git_commit(tmp_path, message):
    """Commit the workspace as it stands, a file it has not seen included."""
    _git(tmp_path, "add", "-A")
    _git(tmp_path, "commit", "-qm", message)


def _row_line(rows):
    """The line a changeset row names, read from `<path>:<line>: [AI] ...`.

    None when no row is on screen, so a missing row fails as a missing row
    instead of as a line number that happens to be wrong.
    """
    for r in rows:
        m = re.search(r":(\d+): \[AI\]", r)
        if m:
            return int(m.group(1))
    return None


def _status_row(rows):
    """The file window's status row: its bottom border carrying line:column.

    Read the way the other AI contract files read it, so a jump is judged by
    the editor's own answer to "where is the cursor" and not by the text on
    screen, which a narrow window scrolls and a wide one shows twice.  The
    Messages and pane borders carry no line:column field, so they cannot pass
    for it.
    """
    for i, row in enumerate(rows):
        if row.startswith("m") and re.search(r"\s\d+:\d+\s", row):
            return i
    return -1


def _cursor_line(rows):
    """The 1-based line the status row shows, or None when there is no such row."""
    i = _status_row(rows)
    if i < 0:
        return None
    return int(re.search(r"\s(\d+):(\d+)\s", rows[i]).group(1))


def _run_changed_line(tmp_path, git, cols=WIDE_COLS, rows=WIDE_ROWS):
    """Rewrite line 10 of a twenty-line file under a run, keep it, then jump.

    Returns (the review's screen rows, the rows after Alt-T, the trace text,
    whether the editor is still alive).  The trace and the snapshot folder are
    kept outside the workspace in both modes, so neither is counted as a change
    of the run and the changeset stays the one file the run rewrote.
    """
    t = tmp_path / "t.c"
    if git:
        _git_repo(tmp_path)
        t.write_text(TWENTY)
        _git_commit(tmp_path, "twenty")
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = ("TOOL write_file %s\n%s@@END@@TURN@@DONE changed one line"
             % (t, TEN_CHANGED))
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
    }
    with WpeSession(str(tmp_path), TWENTY, env_extra=env,
                    cols=cols, rows=rows) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("change line ten")
        s.key("\r", delay=1.0)               # submit -> checkpoint -> run -> review
        assert wait_trace(s, trace, "changeset n=", 60), \
            "the review never opened:\n" + _trace_text(trace)
        # The trace line is written before the review paints (its git runs in a
        # sandbox, a few milliseconds a step), so the row waits for the review's
        # own text and for its Messages window before it reads the rows or
        # answers the review.
        assert _wait_review(s), _review_missing(s)
        assert wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])),
                          15, what="the Messages window of the review"), _review_missing(s)
        wait_box_keys(s, trace, REVIEW_SETTLED)   # a key sent before the question settles is dropped
        review = [r.rstrip() for r in s.display(drain=0)]
        s.key("a", delay=0.8)                # keep all, the review closes
        s.key(ALT_T, delay=0.8)              # the jump the row promises
        jumped = [r.rstrip() for r in s.display(drain=0)]
        alive = s.alive()
    return review, jumped, _trace_text(trace), alive


# @scenario SC-ai-agent-58
@pytest.mark.parametrize("git", [True, False], ids=["git", "snapshot"])
def test_ai_changeset_row_points_at_the_first_changed_line(tmp_path, git):
    """The row names the first changed line, and Alt-T goes to that line.

    A run rewrote line 10 of a twenty-line file.  In a git workspace the row
    used to name line 7 and the jump landed there, because the diff was read
    with its three lines of context and a hunk starts at the first of them; a
    snapshot workspace named 10 and landed on 10.  The two modes are one
    contract, and the row and the jump are read together so they cannot each
    be right about a different place.
    """
    review, jumped, txt, alive = _run_changed_line(tmp_path, git)
    row = _row_line(review)
    at = _cursor_line(jumped)
    assert row == CHANGED_LINE, \
        "the row names line %r, the change is on %d:\n%s" % (
            row, CHANGED_LINE, "\n".join(review))
    assert at == CHANGED_LINE, \
        "Alt-T put the cursor on line %r, the change is on %d:\n%s" % (
            at, CHANGED_LINE, "\n".join(jumped))
    assert "changeset n=1" in txt, txt
    assert alive, "stepping the changeset ended the editor"


# ---- a row the default layout can show -------------------------------------
#
# At 80 columns the pane is docked beside Messages, which is then 38 columns
# wide and cuts a row at its border instead of wrapping it.  A row that names
# the file by its absolute path is all path by then: no line, no counts.

def _messages_rows(rows):
    """The Messages window's own rows, read through its frame.

    The window is read rather than the screen, because at 80 columns a screen
    row carries a Messages row and a pane row side by side, and the pane's text
    would answer a question asked of Messages.
    """
    return [r.rstrip() for r in picture_pane_rows(rows, "Messages")]


def _messages_now(s):
    """The Messages window's own rows as the session shows them, read once its
    frame is drawn whole (pane_rows_drawn): a look right after a trace line
    can come in the middle of the repaint that line started."""
    return [r.rstrip() for r in pane_rows_drawn(s, "Messages")]


def _changeset_row(rows):
    """The row Messages shows for one change, "" when it shows none.

    Found as the row under the review's header, which ends in "===" on its
    first row or a later one, not as the row carrying the "[AI]" mark: a row
    the window's width cut can have lost the mark, the line and the counts,
    and losing them is one of the things this is read for.
    """
    messages = [_row_text(r) for r in _messages_rows(rows)]
    heads = [i for i, r in enumerate(messages) if r.startswith("=== AI changeset")]
    if not heads:
        return ""
    for i in range(heads[0], len(messages) - 1):
        if messages[i].endswith(" ==="):
            return messages[i + 1]
    return ""


def _row_text(row):
    """A Messages row without the cursor block and frame edge the window may
    paint after its text when it is the active window."""
    return re.sub(r"(\s|▮)+x?$", "", row)


# @scenario SC-ai-agent-60
def test_ai_changeset_row_fits_the_messages_window_at_80_columns(tmp_path):
    """A row shows the line and the counts in the default layout, and still jumps.

    80 columns with the pane docked, so Messages is 38 columns wide and cuts a
    row at its border.  Naming the file by its path under the workspace root,
    the way a compiler run from the root reports one, is what leaves room for
    the line and the counts; the absolute path filled the window on its own.
    The jump is asserted with the row, because the row is what the user reads
    and the list behind Alt-T is what the editor opens: making the row relative
    must not move the jump.
    """
    review, jumped, txt, alive = _run_changed_line(tmp_path, git=True,
                                                   cols=80, rows=30)
    row = _changeset_row(review)
    want = "t.c:%d: [AI] +1 -1" % CHANGED_LINE
    assert row == want, \
        "Messages shows %r, the row should read %r:\n%s" % (
            row, want, "\n".join(_messages_rows(review)))
    at = _cursor_line(jumped)
    assert at == CHANGED_LINE, \
        "Alt-T put the cursor on line %r, the row named %d:\n%s" % (
            at, CHANGED_LINE, "\n".join(jumped))
    assert "changeset n=1" in txt, txt
    assert alive, "stepping the changeset ended the editor"


# ---- Esc inside the file-by-file prompt ------------------------------------

T_NEW = "int main(void){return 99;}\n"
U_ORIG = "int u(void){return 0;}\n"
U_NEW = "int u(void){return 9;}\n"
ESC = "\033"


def _two_file_repo(tmp_path):
    """A git workspace with two committed files, so the review has two rows."""
    _git_repo(tmp_path)
    (tmp_path / "u.c").write_text(U_ORIG)
    _git_commit(tmp_path, "two files")


def _review_two_files(tmp_path, keys):
    """Rewrite two committed files under a run, then answer the review with `keys`.

    Returns (the Messages rows the review left, the trace text, whether the
    editor is alive).  The trace and the snapshot folder stay outside the
    workspace so neither joins the changeset, which is then exactly the two
    files the run rewrote.
    """
    t, u = tmp_path / "t.c", tmp_path / "u.c"
    _two_file_repo(tmp_path)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "@@TURN@@".join([
        "TOOL write_file %s\n%s@@END" % (t, T_NEW),
        "TOOL write_file %s\n%s@@END" % (u, U_NEW),
        "DONE changed two files"])
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("change two files")
        s.key("\r", delay=1.0)               # submit -> checkpoint -> run -> review
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.goes_to_questions = False          # the review he leaves stays left: opened again, it covers what was said
        for k in keys:
            s.key(k, delay=0.8)
        ended = wait_trace(s, trace, "changeset file-by-file", 20)
        messages = _messages_now(s)
        alive = s.alive()
    return messages, _trace_text(trace), alive, ended


# @scenario SC-ai-agent-62
def test_ai_changeset_esc_in_file_by_file_keeps_the_files_it_never_asked_about(tmp_path):
    """Esc at a per-file question leaves the rest for later.

    Two files changed, `f` asks about the first, Esc backs out.  Esc means the
    same here as at the top of the review: nothing is answered.  Both files
    still hold the change, nothing was reverted, the review waits, and Messages
    says how many files wait in it.
    """
    t, u = tmp_path / "t.c", tmp_path / "u.c"
    messages, txt, alive, ended = _review_two_files(tmp_path, ["f", ESC])
    shown = "\n".join(messages)

    # ground truth: both files kept the change, and neither was put back
    assert t.read_text() == T_NEW, "the first file lost the change:\n" + t.read_text()
    assert u.read_text() == U_NEW, "the file never asked about lost the change:\n" + u.read_text()

    assert ended, "Esc did not end the review, it is still waiting:\n" + shown
    assert "changeset n=2" in txt, txt
    assert "changeset revert" not in txt, \
        "Esc reverted a file it was asked to keep:\n" + txt
    assert not _lying_revert_lines(txt), \
        "the trace claims a revert that did not happen:\n" + txt

    assert "changeset review left" in txt, "the review is over and r is gone:\n" + txt
    assert "[AI] Esc: 2 files left for later" in shown, \
        "Messages does not say how many files were left unreviewed:\n" + shown
    # the question names the file the way its row does: at 80 columns the
    # Messages window is 38 wide, and an absolute path there hid the y/n hint
    assert "keep t.c ?  y = keep  n = revert" in shown, \
        "the file-by-file question does not fit the Messages window:\n" + shown
    assert alive, "backing out of a per-file question ended the editor"


# ---- what `c` commits -------------------------------------------------------

HAND_ORIG = "int hand(void){return 0;}\n"
HAND_EDIT = "int hand(void){return 7;}\n"
A_TXT = "AAA\n"


def _git_out(tmp_path, *args):
    """git's own answer as text: what a commit holds is read from git, not from
    the screen, which shows only what the review chose to say about it."""
    return host_git.run(list(args), cwd=tmp_path, check=True,
                        stdout=subprocess.PIPE, text=True).stdout


def _committed_paths(tmp_path):
    """The paths in HEAD's commit, sorted."""
    return sorted(_git_out(tmp_path, "show", "--pretty=format:", "--name-only",
                           "HEAD").split())


# @scenario SC-ai-agent-63
def test_ai_changeset_commit_covers_the_reviewed_files_only(tmp_path):
    """`c` commits the files the review listed, and leaves the user's own edit out.

    The workspace holds an edit the user made before the run and never
    committed.  Staging everything in the workspace put that edit into the
    commit as well, so a commit that should read as one run's change carried a
    change of the user's that they had deliberately left uncommitted.  The
    changeset's own files are staged instead: the file the run created and the
    one it rewrote go in, and the user's edit stays unstaged on disk.
    """
    t = tmp_path / "t.c"
    hand = tmp_path / "hand.c"
    _git_repo(tmp_path)                       # commits t.c holding ORIG
    hand.write_text(HAND_ORIG)
    _git_commit(tmp_path, "two files")
    hand.write_text(HAND_EDIT)                # the user's own edit, uncommitted
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "@@TURN@@".join([
        "TOOL write_file a.txt\n%s@@END" % A_TXT,
        "TOOL write_file %s\n%s@@END" % (t, T_NEW),
        "DONE wrote two files"])
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
        "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
        "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("write two files")
        s.key("\r", delay=1.0)               # submit -> checkpoint -> run -> review
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)                # commit, then take the default message
        s.key("\r", delay=1.0)
        made = wait_trace(s, trace, COMMIT_ENDS, 30)
        messages = _messages_now(s)
        alive = s.alive()

    assert made, "the commit never ran:\n%s\ntrace:\n%s" % (
        "\n".join(messages), _trace_text(trace))
    txt = _trace_text(trace)
    assert "changeset n=2" in txt, txt
    assert _committed_paths(tmp_path) == ["a.txt", "t.c"], \
        "the commit holds the wrong files:\n%s" % _git_out(tmp_path, "show",
                                                           "--stat", "HEAD")
    status = _git_out(tmp_path, "status", "--porcelain")
    assert " M hand.c" in status, \
        "the user's own edit was staged or committed:\n" + status
    assert hand.read_text() == HAND_EDIT, \
        "the user's edit did not survive the commit:\n" + hand.read_text()
    assert (tmp_path / "a.txt").read_text() == A_TXT
    assert alive, "committing the changeset ended the editor"


# @scenario SC-ai-agent-63
def test_ai_changeset_commit_leaves_the_users_staged_edit_in_the_index(tmp_path):
    """`c` commits the listed files even when the user had staged other work.

    Staging the listed files and then committing the whole index carried
    whatever the user had already staged into the agent's commit.  The commit
    now names the same paths it staged, so the user's staged edit stays in the
    index, uncommitted, exactly as they left it.
    """
    t = tmp_path / "t.c"
    hand = tmp_path / "hand.c"
    _git_repo(tmp_path)                       # commits t.c holding ORIG
    hand.write_text(HAND_ORIG)
    _git_commit(tmp_path, "two files")
    hand.write_text(HAND_EDIT)
    _git(tmp_path, "add", "hand.c")           # the user's own edit, staged
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (t, T_NEW)
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
        "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
        "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key("\r", delay=1.0)
        made = wait_trace(s, trace, COMMIT_ENDS, 30)
        messages = _messages_now(s)
        alive = s.alive()

    assert made, "the commit never ran:\n%s\ntrace:\n%s" % (
        "\n".join(messages), _trace_text(trace))
    assert _committed_paths(tmp_path) == ["t.c"], \
        "the commit holds the wrong files:\n%s" % _git_out(tmp_path, "show",
                                                           "--stat", "HEAD")
    status = _git_out(tmp_path, "status", "--porcelain")
    assert "M  hand.c" in status, \
        "the user's staged edit is no longer staged and uncommitted:\n" + status
    assert hand.read_text() == HAND_EDIT
    assert alive, "committing beside a staged edit ended the editor"


# ---- the keys the review offers ---------------------------------------------
#
# The review's key line is read as Messages rows, because that window is where
# the user reads it, and at 80 columns with the pane docked it is 38 columns
# wide and cuts a row at its border.

KEYS_ROW_1 = "   a = keep all   r = REVERT all"
KEYS_ROW_2_GIT = "   f = file by file   c = commit"
KEYS_ROW_2_SNAPSHOT = "   f = file by file"


def _key_rows(review):
    """The Messages rows after the changeset rows: the review's key rows, as the
    window shows them, cursor block and frame edge removed."""
    messages = _messages_rows(review)
    rows = []
    for i, r in enumerate(messages):
        if r.startswith("=== AI changeset"):
            rows = [_row_text(x) for x in messages[i + 1:]]
            break
    return [r for r in rows if r.strip().startswith(("a = ", "f = "))]


# @scenario SC-ai-agent-70
@pytest.mark.parametrize("git", [True, False], ids=["git", "snapshot"])
def test_the_review_keys_fit_the_messages_window(tmp_path, git):
    """The review's keys are two rows the narrowest Messages window shows whole,
    and `c = commit` is offered only where a commit can be made.

    One 72-character row was cut at 38 columns before `c = commit (git)`, so
    the one key the manual presents as the point of a git workspace was
    invisible in the default layout.  Two rows of the same words fit; and in a
    snapshot workspace, where `c` does nothing, the second row ends at
    `f = file by file`, so no key that does nothing is shown.  The git case is
    read at 80 columns with the pane docked, the snapshot case at 200, where a
    stray `c = commit` would have room to appear.
    """
    if git:
        review, _, txt, alive = _run_changed_line(tmp_path, git=True,
                                                  cols=80, rows=30)
        want = [KEYS_ROW_1, KEYS_ROW_2_GIT]
    else:
        review, _, txt, alive = _run_changed_line(tmp_path, git=False)
        want = [KEYS_ROW_1, KEYS_ROW_2_SNAPSHOT]
    rows = _key_rows(review)
    assert rows == want, \
        "the review's key rows read %r, expected %r:\n%s" % (
            rows, want, "\n".join(_messages_rows(review)))
    assert "changeset n=1" in txt, txt
    assert alive, "the review ended the editor"


# ---- a commit git refused after the add -------------------------------------

HOOK_SAYS_NO = "#!/bin/sh\necho 'pre-commit hook says no' >&2\nexit 1\n"
STAY_STAGED_LINE = "the listed files stay staged"
ENTER_KEY = chr(13)


# @scenario SC-ai-agent-63
@pytest.mark.parametrize("held", ["", "no-bwrap"], ids=["private-copy", "no-private-copy"])
def test_a_refused_commit_stages_nothing_and_says_why(tmp_path, held):
    """When git refuses the commit, the pane gives git's line and nothing is staged.

    The commit is first made in a private copy (where the user's hooks run),
    so a refusal there (here a locked branch: the lock file of the ref the
    commit must move) stops before anything touches the real index: the pane
    gives git's line, Messages says no commit was made, and the listed file
    is not staged.  Where the system cannot make the copy (macOS, a Linux
    without bubblewrap: held is "no-bwrap") the repository has no hook to run,
    so the editor makes the one commit on the real repository, which git
    refuses at the ref in the same way and leaves the index as it was.
    """
    t = tmp_path / "t.c"
    _git_repo(tmp_path)                       # commits t.c holding ORIG
    branch = _git_out(tmp_path, "symbolic-ref", "HEAD").strip()
    lock = tmp_path / ".git" / (branch + ".lock")
    lock.write_text("")
    force = {"XWPE_AI_CONTAIN_FORCE": held} if held else {}
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (t, T_NEW)
    env = {**force,
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state),
        "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
        "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
    }
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key("\r", delay=1.0)
        refused = _wait_trace_moving(s, trace, "changeset not committed")
        # The pane's last line says where the answer waits; read its history once that is there.
        wait_settled(s, lambda: REVIEW_ROW in "\n".join(s.display(drain=0)), 10,
                     what="the pane's last line")
        pane = pane_text_with_history(
            s, ["could not commit the changeset: ", "Unable to create",
                STAY_STAGED_LINE])
        messages = _messages_now(s)
        alive = s.alive()

    assert refused, "the refusal never reached the trace:\n" + _trace_text(trace)
    text = "\n".join(pane)
    assert "could not commit the changeset: " in text and "Unable to create" in text, \
        "the pane does not give git's reason:\n" + text
    assert STAY_STAGED_LINE not in text, \
        "the pane says files were staged though the copy took the refusal:\n" + text
    assert any("[AI] not committed" in r for r in messages), \
        "Messages does not say the commit was not made:\n" + "\n".join(messages)
    assert _git_out(tmp_path, "log", "--oneline").count("\n") == 1, \
        "a commit was made after all:\n" + _git_out(tmp_path, "log", "--oneline")
    assert "M  t.c" not in _git_out(tmp_path, "status", "--porcelain"), \
        "the real index was staged by a commit that was refused in the copy:\n" + \
        _git_out(tmp_path, "status", "--porcelain")
    assert alive, "a refused commit ended the editor"


# @scenario SC-ai-agent-63
@pytest.mark.parametrize("answer,hook_exit", [("y", 0), ("y", 1), ("n", 0)],
                         ids=["yes-hook-passes", "yes-hook-refuses", "no"])
def test_a_commit_hook_runs_once_on_the_users_files_only_when_he_says_so(tmp_path, answer, hook_exit):
    """Where the system cannot make the private copy the hooks run in (macOS, a Linux without
    bubblewrap), `c` in a repository with a commit hook asks once what will happen.  On yes it makes one
    commit with the hook, and the hook ran once; a hook that refuses leaves no commit and nothing staged
    in the real index; on no the hook never runs and nothing is staged."""
    t = tmp_path / "t.c"
    _git_repo(tmp_path)
    ran = tmp_path / "hook-ran"
    hook = tmp_path / ".git" / "hooks" / "pre-commit"
    hook.write_text("#!/bin/sh\necho ran >> '%s'\necho 'hook said no' >&2\nexit %d\n" % (ran, hook_exit))
    hook.chmod(0o755)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (t, T_NEW)
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap", "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(state), "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key(ENTER_KEY, delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key(ENTER_KEY, delay=1.0)
        asked = wait_screen(s, "This repository's hooks run at a commit", tmo=30)
        wait_box_keys(s, trace, gui_owner.box_settled("commit-hooks-on-your-files"), 30)
        screen = read_box(s, "hooks on your files?").replace("\\", "")
        s.key(answer, delay=1.0)
        end = wait_trace(s, trace, "changeset commit end", 60)
    assert asked, "the question about the hooks never came:\n" + _trace_text(trace)
    assert "run on your own files" in screen, screen
    assert end, "the commit never ended:\n" + _trace_text(trace)
    status = _git_out(tmp_path, "status", "--porcelain")
    commits = _git_out(tmp_path, "log", "--oneline").count("\n")
    if answer == "y" and hook_exit == 0:
        assert ran.read_text() == "ran\n", "the hook did not run exactly once: %r" % ran.read_text()
        assert commits == 2, "no commit was made:\n" + _git_out(tmp_path, "log", "--oneline")
        assert not any(l[3:] == "t.c" for l in status.splitlines()), "t.c is not committed whole:\n" + status
    elif answer == "y":
        assert ran.read_text() == "ran\n"
        assert commits == 1, "a commit was made past a hook that refused"
    else:
        assert not ran.exists(), "the hook ran though the user said no"
        assert commits == 1
    if not (answer == "y" and hook_exit == 0):
        assert "M  t.c" not in status, "the real index was staged:\n" + status


# The commit's gits after the review: its version, the stage, the attributes the last commit holds, how it signs,
# then the hooks.
ATTRS_QUESTION_START = 3
HOOKS_QUESTION_START = 5


# @scenario SC-ai-agent-63
def test_an_esc_in_the_question_about_attributes_is_told_as_his_stop(tmp_path):
    """An Esc while git is asked which attributes the last commit holds stops the commit, and the pane says it
    was stopped; it does not say that git gave no answer."""
    text = _esc_in_a_question_of_the_commit(tmp_path, ATTRS_QUESTION_START)
    assert "git did not say" not in text, text


# @scenario SC-ai-agent-63
def test_an_esc_in_the_question_about_hooks_stops_the_commit_and_names_no_hook(tmp_path):
    """Where no private copy can be made, the editor asks git whether the repository has a commit hook.  An Esc
    in that question stops the commit and the pane says it was stopped; it does not say that the repository
    has a commit hook when it has none."""
    text = _esc_in_a_question_of_the_commit(tmp_path, HOOKS_QUESTION_START)
    assert "commit hook" not in text and "private copy" not in text, text


def _esc_in_a_question_of_the_commit(tmp_path, start):
    """Esc while the git number @start of a commit is held: the pane's text, which says the commit was stopped."""
    from git_standin import KthGit
    t = tmp_path / "t.c"
    _git_repo(tmp_path)
    git = KthGit(tmp_path)
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (t, T_NEW)
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap", "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
           "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state")), "GIT_AUTHOR_NAME": "t",
           "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    env.update(git.env())
    trace = git.trace_path
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key(ENTER_KEY, delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        git.arm(git.starts_so_far() + start)
        s.key("c", delay=0.3)
        assert wait_until(s, lambda: git.held_pids() or "Commit message" in "\n".join(s.display(drain=0)), 40,
                          what="the hold or the message")
        if not git.held_pids():
            s.key(ENTER_KEY, delay=0.1)
        assert wait_until(s, lambda: git.held_pids(), 60, what="the question held"), _trace_text(trace)
        s._drain(1.6)                                   # past the quiet second: the box is up
        s.key("\033", delay=2.0)
        git.release()
        assert wait_trace(s, trace, "changeset not committed", 60), _trace_text(trace)
        pane = pane_text_with_history(s, ["commit stopped, nothing was committed", "commit hook", "private copy",
                                          "git did not say"])
    text = "\n".join(pane)
    assert "commit stopped, nothing was committed" in text, text
    assert _git_out(tmp_path, "log", "--oneline").count("\n") == 1, "a commit was made"
    return text


# @scenario SC-ai-agent-63
@pytest.mark.parametrize("answer", ["exit 3", "exit 0", "echo --path-format=absolute"],
                         ids=["no-output-and-a-status", "empty-answer", "the-word-of-an-older-git-back"])
def test_a_git_that_does_not_answer_the_question_about_hooks_is_not_called_a_hook(tmp_path, answer):
    """Where no private copy can be made, git that gives no answer to the question about hooks (it ends with
    a status and no output, says nothing, or prints back the word an older git does not know) leaves the
    commit unmade, and the pane says that git did not say: it does not make the commit past a hook it did not
    look for, and does not say that the repository has a commit hook when it has none."""
    t = tmp_path / "t.c"
    _git_repo(tmp_path)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    standin = tmp_path.parent / (tmp_path.name + ".gbin")
    standin.mkdir()
    prog = standin / "git"
    armed = standin / "armed"
    # a git that gives @answer when it is asked where the hooks are once the row has armed it (after the review
    # is on screen), and is the real one otherwise
    prog.write_text("#!/bin/sh\ncase \"$*\" in *\"--git-path hooks\"*) [ -e %s ] && { %s; } ;; esac\nexec %s \"$@\"\n"
                    % (armed, answer, host_git.real_path()))
    prog.chmod(0o755)
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE rewrote it" % (t, T_NEW)
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap", "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state")), "GIT_AUTHOR_NAME": "t",
           "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
           "PATH": str(standin) + ":" + os.environ.get("PATH", ""), "XWPE_AI_CONTAIN_READ": str(standin)}
    with WpeSession(str(tmp_path), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key(ENTER_KEY, delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        armed.write_text("")
        s.key("c", delay=0.8)
        s.key(ENTER_KEY, delay=1.0)
        assert wait_trace(s, trace, "changeset not committed", 60), _trace_text(trace)
        pane = pane_text_with_history(s, ["did not say whether your repository has a commit hook",
                                          "cannot run it in a private copy"])
    # The sentence breaks where the pane is wide enough, and the break depends on the length of the folder's name
    # in the line before it: the rows are joined as one text, and the words asked for start after the first one.
    text = " ".join(" ".join(pane).split())
    assert "did not say whether your repository has a commit hook" in text, text
    assert "cannot run it in a private copy" not in text, text      # what it says of a hook that is there
    assert _git_out(tmp_path, "log", "--oneline").count("\n") == 1, "a commit was made"


def _hooks_lines(trace):
    return "\n".join(l for l in trace.splitlines() if "changeset hooks" in l or "review settled" in l)


def _around(trace, needle, before=14, after=3):
    lines = trace.splitlines()
    at = [i for i, l in enumerate(lines) if needle in l]
    return lines[max(0, at[0] - before):at[0] + after] if at else ["(no %r in the trace)" % needle]


def _hooks_on_real_files(tmp_path, hook, files=None, setup=None, answer="y", after_question=None, wait_for=None,
                         esc_on=None, hook_name="pre-commit", quit_instead=False, after_stop=None, sub=None):
    """Drive `c` where there is no private copy, with @hook as the repository's pre-commit.
    @files: {name: text} the assistant writes (default t.c); @setup(tmp_path, g): prepare the repository after the
    seed commit; @sub: the project is this folder below the repository's top (its own t.c is committed);
    returns what the question said, the pane and Messages text, git's status and its log."""
    _git_repo(tmp_path)
    g = lambda *a: host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", *a], cwd=tmp_path,
                                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    work = tmp_path / sub if sub else tmp_path
    if sub:
        work.mkdir()
        (work / "t.c").write_text(ORIG)
        g("add", "%s/t.c" % sub)
        g("commit", "-q", "-m", "sub")
    if setup:
        setup(tmp_path, g)
    hk = tmp_path / ".git" / "hooks" / hook_name
    hk.write_text("#!/bin/sh\n" + hook)
    hk.chmod(0o755)
    files = files or {"t.c": T_NEW}
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    turns = ["TOOL write_file %s\n%s@@END" % (work / n, text) for n, text in files.items()]
    reply = "@@TURN@@".join(turns + ["DONE rewrote it"])
    env = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap", "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(state), "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    out = {}
    with WpeSession(str(work), ORIG, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key(ENTER_KEY, delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=0.8)
        s.key(ENTER_KEY, delay=1.0)
        if answer is None:
            out["asked"] = False
            out["end"] = wait_trace(s, trace, wait_for or "changeset not committed", 30)
        else:
            out["asked"] = wait_screen(s, "This repository's hooks run at a commit", tmo=30)
            wait_box_keys(s, trace, gui_owner.box_settled("commit-hooks-on-your-files"), 30)
            out["question"] = read_box(s, "hooks on your files?").replace("\\", "")
            s.key(answer, delay=1.0)
            if esc_on:
                assert wait_until(s, lambda: esc_on.exists(), 30, what="the hook to start")
                s.owned.refresh_tree()                   # note the hooks' processes while they run
                s.key(chr(27), delay=1.0)
                # No key of his from here: the editor says by itself that the hooks have ended.
                out["gone"] = wait_trace(s, trace, "changeset hooks output gone", 60)
                out["sentence"] = wait_trace(s, trace, "changeset hooks said [AI] your stopped hooks have ended", 15)
                out["read_again"] = wait_trace(s, trace, "changeset review settled", 90, count=2)  # it reads again after the stop
                if after_stop:
                    after_stop(tmp_path)                  # what he does in his shell before his next act
                try:
                    out["screen_after_stop"] = "\n".join(r.rstrip() for r in s.display() if r.strip())
                except AssertionError as shown:     # the frame of the pane is drawn in two steps; the words stay
                    out["screen_after_stop"] = str(shown)[:1500]
                if quit_instead:
                    # Esc = later lets the review box go (the review reads again when it was stopped meanwhile and
                    # may need a second Esc); Alt-X then asks the quit's question.  A key the box does not know
                    # answers nothing, so he leaves the review first, as a user does.
                    for _ in range(3):
                        s.key(ESC, delay=2.0)
                        s.key("\033x", delay=2.0)
                        out["screen_after_quit"] = "\n".join(r.rstrip() for r in s.display(drain=0) if r.strip())
                        if "Quit xwpe?" in out["screen_after_quit"]:
                            break
                    s.key(ENTER_KEY, delay=1.0)           # and Enter takes the answer that loses nothing: save
                    out["end"] = wait_until(s, lambda: not s.alive(), 60, what="the editor to close")
                else:
                    s.key(ALT.AI)
                    s.key("o", delay=2.0)                 # Alt-A O answers the question that waits
                    s.key("c", delay=1.5)                 # his next act: a commit settles first what they left
                    s.key(ENTER_KEY, delay=1.0)
                    out["end"] = wait_trace(s, trace, "changeset hooks end", 60)
                    out["asked_again"] = wait_trace(s, trace, "changeset hooks asked", 60, count=2)   # it comes again
                    try:
                        s.key("n", delay=1.0)             # and he declines the question about the hooks
                    except PaneFrameNotWhole:             # its box covers a corner of the pane's frame: the key was sent
                        pass
                    s._drain(1.0)
            else:
                out["end"] = wait_trace(s, trace, wait_for or "changeset commit end", 60)
        if after_question:
            after_question(s)
        s._drain(0.5)
        if s.alive():
            out["pane"] = "\n".join(pane_text_with_history(s, ["not committed", "branch moved", "committed", "refused"]))
            out["messages"] = "\n".join(_messages_now(s))
        else:
            out["pane"] = out["messages"] = ""
    noise = ("?? .xwpe/", "?? wpe.log", "?? t.c.ESV")        # what the editor itself leaves in the folder
    out["status"] = "".join(l + "\n" for l in _git_out(tmp_path, "status", "--porcelain").splitlines()
                            if l not in noise)
    out["log"] = _git_out(tmp_path, "log", "--format=%s")
    out["trace"] = _trace_text(trace)
    return out


# @scenario SC-ai-agent-63
def test_a_formatter_hook_that_stages_its_work_leaves_no_second_version_staged(tmp_path):
    """A hook that formats the file and runs `git add` leaves the index at the bytes before it; after
    the commit only the user's own staged files may remain staged."""
    r = _hooks_on_real_files(
        tmp_path, "echo '/* fmt */' >> t.c\ngit add t.c\nexit 0\n",
        setup=lambda p, g: ((p / "other.c").write_text("int o;\n"), g("add", "other.c")))
    assert r["end"], r["trace"]
    assert r["log"].splitlines()[0] != "seed", "no commit was made:\n" + r["log"]
    assert r["status"] == "A  other.c\n", "the index is not as the user had it:\n" + r["status"]


# @scenario SC-ai-agent-63
def test_a_new_file_stays_new_and_unstaged_when_the_hook_refuses(tmp_path):
    """A file the assistant created is made known to git for the commit (`add -N`); when a hook refuses,
    it is put back as it was: untracked, not an intent-to-add entry."""
    r = _hooks_on_real_files(tmp_path, "echo no >&2\nexit 1\n", files={"t.c": T_NEW, "n.c": U_NEW})
    assert r["end"], r["trace"]
    assert r["log"] == "seed\n", "a commit was made past a refusing hook:\n" + r["log"]
    assert "?? n.c" in r["status"] and " A n.c" not in r["status"], "n.c is not back as it was:\n" + r["status"]


# @scenario SC-ai-agent-63
def test_a_file_he_staged_and_edited_again_after_a_stopped_commit_keeps_its_staging(tmp_path):
    """The commit was made and the post-commit hook was stopped.  Before his next act he stages t.c himself and
    edits it again (`MM`).  Settling the stopped run takes back only an entry the commit line left; an entry
    with another blob is his, and stays staged."""
    started = tmp_path.parent / (tmp_path.name + ".started")

    def he_stages_and_edits(p):
        (p / "t.c").write_text("int staged_by_him;\n")
        host_git.run([*host_git.IDENTITY, "add", "t.c"], cwd=p, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        (p / "t.c").write_text("int edited_after;\n")
    r = _hooks_on_real_files(tmp_path, GRANDCHILD_HOOK % started, esc_on=started, hook_name="post-commit",
                             after_stop=he_stages_and_edits)
    assert r["end"], _hooks_lines(r["trace"])
    assert "MM t.c" in r["status"].splitlines(), r["status"]


# @scenario SC-ai-agent-63
def test_the_users_other_staged_files_stay_staged_through_the_commit(tmp_path):
    """`git commit --only` takes the reviewed files and leaves what the user staged himself."""
    r = _hooks_on_real_files(
        tmp_path, "exit 0\n", setup=lambda p, g: ((p / "other.c").write_text("int o;\n"), g("add", "other.c")))
    assert r["log"].splitlines()[0] != "seed", r["log"]
    assert r["status"] == "A  other.c\n", r["status"]
    assert "other.c" not in _git_out(tmp_path, "show", "--name-only", "--format=").split()


# @scenario SC-ai-agent-63
def test_the_question_names_a_reviewed_file_the_user_had_staged_another_version_of(tmp_path):
    """The commit takes the disk's bytes of a reviewed file; the staged version of it is gone.  The
    question says which file that is."""
    def stage_mine(p, g):
        (p / "t.c").write_text("int main(void){return 5;}\n")
        g("add", "t.c")
        (p / "t.c").write_text(ORIG)
    r = _hooks_on_real_files(tmp_path, "exit 0\n", setup=stage_mine)
    assert r["asked"], r["trace"]
    assert "staged version of t.c" in r["question"], r["question"]


# @scenario SC-ai-agent-63
def test_a_head_moved_by_another_git_during_the_hooks_is_said_and_nothing_is_ours(tmp_path):
    """A `reset --soft` during the hooks moves the branch; no commit of ours is in it, and the editor says
    so in its own words, not that git refused."""
    def two_commits(p, g):
        (p / "x.c").write_text("int x;\n")
        g("add", "x.c")
        g("commit", "-q", "-m", "second")
    r = _hooks_on_real_files(tmp_path, "git update-ref HEAD HEAD~1\nexit 0\n", setup=two_commits)
    assert r["end"], r["trace"]
    assert "branch moved while the hooks ran" in (r["pane"] + r["messages"]), r["pane"] + r["messages"]


# @scenario SC-ai-agent-63
@pytest.mark.parametrize("which,made", [("pre-commit", False), ("post-commit", True)],
                         ids=["esc-in-pre-commit", "esc-in-post-commit"])
def test_an_esc_while_the_hooks_work_leaves_no_lock_and_says_what_git_did(tmp_path, which, made):
    """Esc stops the commit line.  In a pre-commit git leaves nothing (no lock, no commit, the new file back
    as untracked); in a slow post-commit the commit is made and the index is in step with it.  The words come
    from git's head after the group has ended, never from a guess."""
    started = tmp_path.parent / (tmp_path.name + ".started")
    r = _hooks_on_real_files(tmp_path, "touch '%s'\nexec tail -f /dev/null\n" % started, files={"t.c": T_NEW, "n.c": U_NEW},
                             esc_on=started, hook_name=which)
    git = tmp_path / ".git"
    assert r["end"], "the stopped hooks were never settled:\n" + _hooks_lines(r["trace"]) + "\n" + r.get("screen_after_stop", "")
    assert not (git / "index.lock").exists(), "the stop left index.lock"
    assert not list(git.glob("next-index-*.lock")), "the stop left a temporary index"
    said = r["pane"] + r["messages"]
    if made:
        assert r["log"].splitlines()[0] != "seed", r["log"]
        assert not any(l.endswith(" t.c") or l.endswith(" n.c") for l in r["status"].splitlines()), r["status"]
        assert "after the commit was made" in said, said
    else:
        assert r["log"] == "seed\n", r["log"]
        assert "?? n.c" in r["status"] and " A n.c" not in r["status"], \
            r["status"] + "\n".join(_around(r["trace"], "count unknown"))
        assert "nothing was committed by the editor" in said, said


# @scenario SC-ai-agent-63
def test_the_users_own_intent_to_add_of_a_new_file_survives_a_refusing_hook(tmp_path):
    """A new file the user had already staged is known to git, so the editor does not make it known and
    does not take it away: after a refusing hook his staged entry is as he left it."""
    def mine(p, g):
        (p / "n.c").write_text("int mine;\n")
        g("add", "n.c")
    r = _hooks_on_real_files(tmp_path, "exit 1\n", files={"n.c": U_NEW}, setup=mine)
    assert r["end"], r["trace"]
    assert r["log"] == "seed\n", r["log"]
    assert any(l.startswith("A") and l.endswith(" n.c") for l in r["status"].splitlines()), r["status"]


# @scenario SC-ai-agent-63
def test_an_esc_in_a_slow_post_commit_takes_back_what_the_formatter_staged(tmp_path):
    """The formatter of the pre-commit staged its work and the user stops the slow post-commit: the line ends
    before its last look at the index, and the settle still knows what git itself had left there."""
    started = tmp_path.parent / (tmp_path.name + ".started")

    def formatter(p, g):
        hook = p / ".git" / "hooks" / "pre-commit"
        hook.write_text("#!/bin/sh\necho '/* fmt */' >> t.c\ngit add t.c\n")
        hook.chmod(0o755)
        (p / "other.c").write_text("int o;\n")
        g("add", "other.c")
    r = _hooks_on_real_files(tmp_path, "touch '%s'\nexec tail -f /dev/null\n" % started, files={"t.c": T_NEW, "n.c": U_NEW},
                             setup=formatter, esc_on=started, hook_name="post-commit")
    assert r["end"], _hooks_lines(r["trace"])
    assert r["log"].splitlines()[0] != "seed", r["log"]
    assert r["status"] == "A  other.c\n", "the index is not as the user had it:\n" + r["status"]


def _crlf_in_the_repository(p, g, how):
    """t.c committed with CR LF line ends, in a repository that then converts line ends by @how."""
    (p / "t.c").write_bytes(ORIG.replace("\n", "\r\n").encode())
    g("add", "t.c")
    g("commit", "-q", "-m", "crlf")
    if how == "autocrlf":
        g("config", "core.autocrlf", "true")
    else:
        (p / ".gitattributes").write_text("* text=auto\n")
        g("add", ".gitattributes")
        g("commit", "-q", "-m", "attributes")


def _an_executable_bit_git_ignores(p, g):
    g("config", "core.fileMode", "false")
    (p / "t.c").chmod(0o755)


# What git itself leaves in the index differs from the bytes on disk, or from its mode: the repository's settings.
INDEX_OF_ITS_OWN = {
    "autocrlf": lambda p, g: _crlf_in_the_repository(p, g, "autocrlf"),
    "text-auto": lambda p, g: _crlf_in_the_repository(p, g, "text=auto"),
    "filemode-false": _an_executable_bit_git_ignores,
    "executable": lambda p, g: (p / "t.c").chmod(0o755),
}


# @scenario SC-ai-agent-63
@pytest.mark.parametrize("repo", sorted(INDEX_OF_ITS_OWN))
def test_an_esc_in_a_slow_post_commit_knows_what_git_left_by_its_settings(tmp_path, repo):
    """As the row before, where the entry git makes is not the file's bytes and bits as they stand."""
    started = tmp_path.parent / (tmp_path.name + ".started")

    def setup(p, g):
        INDEX_OF_ITS_OWN[repo](p, g)
        hook = p / ".git" / "hooks" / "pre-commit"
        hook.write_text("#!/bin/sh\nprintf '/* fmt */\\r\\n' >> t.c\ngit add t.c\n")
        hook.chmod(0o755)
    text = T_NEW.replace("\n", "\r\n") if repo in ("autocrlf", "text-auto") else T_NEW
    r = _hooks_on_real_files(tmp_path, "touch '%s'\nexec tail -f /dev/null\n" % started, files={"t.c": text},
                             setup=setup, esc_on=started, hook_name="post-commit")
    assert b"return 99" in (tmp_path / "t.c").read_bytes()
    assert r["end"], _hooks_lines(r["trace"])
    if repo in ("autocrlf", "text-auto"):
        assert b"return 99;}\r\n" in (tmp_path / "t.c").read_bytes(), "the run left no CR LF: the row asks nothing"
    left = [line for line in r["status"].splitlines() if not line.endswith(".ai-bak")]      # the write door's own copy
    assert left == [], "the index is not in step with the commit:\n" + r["status"]


# `set -m` puts the background job in a process group of its own: the stop ends the hook's group and not it.
GRANDCHILD_HOOK ="touch '%s'\nset -m\nsleep 3 &\nexec tail -f /dev/null\n"


# @scenario SC-ai-agent-63
def test_the_editor_says_by_itself_when_a_program_of_the_stopped_hooks_has_ended(tmp_path):
    """A hook leaves a program of its own that outlives the stop and holds the hooks' output for 3 s.  With no key
    of his, the status row then says that the stopped hooks have ended; his next act (Alt-A O) settles what git
    did: no commit, the new file back as untracked."""
    started = tmp_path.parent / (tmp_path.name + ".started")
    r = _hooks_on_real_files(tmp_path, GRANDCHILD_HOOK % started, files={"t.c": T_NEW, "n.c": U_NEW}, esc_on=started)
    assert r["gone"], "the editor never noticed that nothing held the hooks' output:\n" + r["trace"][-1500:]
    assert r["sentence"], "the status row never said that the hooks have ended"
    assert r["end"], "the next act did not settle the stopped run:\n" + _hooks_lines(r["trace"]) + "\n" + r.get("screen_after_stop", "")
    assert r["log"] == "seed\n", r["log"]
    assert "?? n.c" in r["status"] and " A n.c" not in r["status"], r["status"]


# @scenario SC-ai-agent-63
def test_the_stopped_hooks_are_settled_by_the_review_before_the_editor_can_be_quit(tmp_path):
    """He stops the hooks, leaves the review for later and quits.  The review's next round, which Esc runs,
    has settled the stopped run before the quit can be asked (the review box holds his keys until then): no
    commit, no lock, and the new file the assistant made is untracked again, not left as an intent-to-add
    entry in his index."""
    started = tmp_path.parent / (tmp_path.name + ".started")
    r = _hooks_on_real_files(tmp_path, GRANDCHILD_HOOK % started, files={"t.c": T_NEW, "n.c": U_NEW},
                             esc_on=started, quit_instead=True)
    git = tmp_path / ".git"
    assert r["end"], "the editor did not close:\n" + r.get("screen_after_quit", "")
    assert not (git / "index.lock").exists() and not list(git.glob("next-index-*.lock")), "a lock was left"
    assert r["log"] == "seed\n", r["log"]
    assert "changeset hooks end" in r["trace"], "nothing settled the stopped hooks before the editor closed"
    assert "?? n.c" in r["status"] and " A n.c" not in r["status"], r["status"]
    assert " M t.c" in r["status"], r["status"]


# @scenario SC-ai-agent-63
def test_a_formatter_hook_is_put_right_when_the_project_is_a_folder_below_the_top(tmp_path):
    """The project is repo/sub.  A formatter hook changes sub/t.c and stages it; after the commit nothing of the
    file is left staged beside the commit (no `MM`): the entries are named from the repository's top, whatever
    folder the project is."""
    r = _hooks_on_real_files(tmp_path, "echo '/* fmt */' >> sub/t.c\ngit add sub/t.c\nexit 0\n", sub="sub")
    assert r["end"], r["trace"]
    assert r["log"].splitlines()[0] != "sub", "no commit was made:\n" + r["log"]
    assert not [l for l in r["status"].splitlines() if l[3:] == "sub/t.c"], "the index is not put right:\n" + r["status"]


# @scenario SC-ai-agent-63
def test_a_new_file_he_staged_and_then_deleted_keeps_his_staged_text(tmp_path):
    """After Esc he stages n.c himself and deletes the file.  The editor takes away only an entry that is still
    its own intent to add; his staged text is not in that class, whatever the work tree now says."""
    started = tmp_path.parent / (tmp_path.name + ".started")

    def he_stages_and_deletes(p):
        host_git.run([*host_git.IDENTITY, "add", "n.c"], cwd=p, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        (p / "n.c").unlink()
    r = _hooks_on_real_files(tmp_path, GRANDCHILD_HOOK % started, files={"t.c": T_NEW, "n.c": U_NEW},
                             esc_on=started, after_stop=he_stages_and_deletes)
    assert r["end"], _hooks_lines(r["trace"])
    assert "AD n.c" in r["status"].splitlines(), r["status"]
    assert _git_out(tmp_path, "show", ":n.c") == U_NEW, "his staged text is gone"


# @scenario SC-ai-agent-63
def test_a_file_he_stages_in_his_shell_after_the_stop_stays_staged(tmp_path):
    """After Esc he runs `git add n.c` himself.  The editor takes away only the entry it made (an intent to
    add); his own staging of the file is not touched when the stopped run is settled."""
    started = tmp_path.parent / (tmp_path.name + ".started")

    def he_stages(p):
        host_git.run([*host_git.IDENTITY, "add", "n.c"], cwd=p, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    r = _hooks_on_real_files(tmp_path, GRANDCHILD_HOOK % started, files={"t.c": T_NEW, "n.c": U_NEW},
                             esc_on=started, after_stop=he_stages)
    assert r["end"], _hooks_lines(r["trace"])
    assert "A  n.c" in r["status"].splitlines(), r["status"]


# @scenario SC-ai-agent-63
def test_the_question_counts_the_reviewed_files_he_had_staged(tmp_path):
    """Two reviewed files of which he staged a version: the question says so for both, not for the first only."""
    def stage_two(p, g):
        for name in ("t.c", "u.c"):
            (p / name).write_text("int staged_%s;\n" % name[0])
        (p / "u.c").write_text("int staged_u;\n")
        g("add", "t.c", "u.c")
        (p / "t.c").write_text(ORIG)
        (p / "u.c").write_text(U_ORIG)
    r = _hooks_on_real_files(tmp_path, "exit 0\n", files={"t.c": T_NEW, "u.c": U_NEW}, setup=stage_two)
    assert r["asked"], r["trace"]
    assert "1 more file" in r["question"], r["question"]


# @scenario SC-ai-agent-63
def test_a_merge_in_progress_is_refused_before_the_question(tmp_path):
    """git refuses a partial commit during a merge: the editor says so at once and asks nothing."""
    def merging(p, g):
        (p / ".git" / "MERGE_HEAD").write_text(_git_out(p, "rev-parse", "HEAD"))
    r = _hooks_on_real_files(tmp_path, "exit 0\n", setup=merging, answer=None)
    assert not r["asked"]
    assert "finish or abort it first" in (r["pane"] + r["messages"]), r["pane"] + r["messages"]
    assert r["log"] == "seed\n"


# @scenario SC-ai-agent-63
def test_names_that_look_like_patterns_are_committed_exactly(tmp_path):
    """A listed file called `a[b].c` is one file, not a pattern; the user's `ab.c` is left alone."""
    def friend(p, g):
        (p / "ab.c").write_text("int ab;\n")
        g("add", "ab.c")
        g("commit", "-q", "-m", "ab")
        (p / "ab.c").write_text("int ab2;\n")        # his own unstaged edit
    r = _hooks_on_real_files(tmp_path, "exit 0\n", files={"a[b].c": U_NEW}, setup=friend)
    shown = _git_out(tmp_path, "show", "--name-only", "--format=").split()
    assert shown == ["a[b].c"], shown
    assert " M ab.c" in r["status"], r["status"]


# --- the assistant's write is a Save; the revert puts back what the file was ---

import contextlib
import stat

WORKSPACES = ["snapshot", "git"]
REVERT_WAIT_S = 30
# The hook of the owner of "is this the file I saw": every look drops the birth
# time, as on OpenBSD, ext3 or most FUSE.
NO_BIRTH_ENV = {"XWPE_TEST_FAULT": "seen-no-birth:1"}
CHANGED_WORDS = "was changed or replaced since this window read it"
REPLACED_WORDS = "was replaced on disk since this window read it"
REFUSED_SETGID_WORDS = ("it was changed or replaced since the window showed it, and it has a "
                        "setuid, setgid or sticky bit")


@contextlib.contextmanager
def _auto_run(tmp_path, workspace, reply, seed=ORIG, prepare=None, answer=None, sub=None,
              env_extra=None, review=True, answers=(), args=(), during=None):
    """An unattended run over t.c, stopped at the review's prompt.

    Yields (session, t.c, trace).  `workspace` is "git" (a committed t.c, so the
    checkpoint is a git ref) or "snapshot" (a plain folder, so the checkpoint is
    copies).  `prepare(t)` runs once the editor has read the file and before the
    run starts: where a row sets up the file's bits or another name for it.  The
    trace and the state folder stay outside the workspace, so neither is a change.
    `answer` is a key for the question the write asks first (a file with several
    names asks at every dial); it is pressed once the question is on screen.
    `sub` names a folder under tmp_path that is the workspace, with the editor
    started one folder above it (a row that removes the workspace folder must
    not leave the editor standing in it, which would keep its inode alive).
    `env_extra` adds to the editor's environment (a row that plays a system
    with no birth time).  `review` False is a run whose write is refused, so the
    review has nothing to offer: the row waits for the empty review's trace line
    instead of its prompt.  `answers` is a pair of keys for a file with several
    names that the window cannot prove its own: the names question, then the
    "changed or replaced" box (see _answer_linked_then_changed).  `args` are
    command-line words put before the file name (files opened first, so one
    outside the workspace is in scope).
    """
    t = tmp_path / "t.c" if sub is None else tmp_path / sub / "t.c"
    if sub is not None:
        (tmp_path / sub).mkdir()
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(state)}
    env.update(env_extra or {})
    if workspace == "git":
        _git_repo(tmp_path)
        if isinstance(seed, bytes):
            raise ValueError("a git row seeds its file with the commit's own text")
    filename = "t.c" if sub is None else sub + "/t.c"
    with WpeSession(str(tmp_path), seed, env_extra=env, filename=filename, args=args) as s:
        if prepare:
            prepare(t)
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        if during:
            during(trace, s)    # something outside the run, while the run's command waits
        if answer:
            assert wait_trace(s, trace, "agent write linked", 60), \
                "the write never asked about the file's names:\n" + _trace_text(trace)
            s.key(answer, delay=0.8)
        if answers:
            _answer_linked_then_changed(s, trace, answers)
        if review:
            wait_box_keys(s, trace, REVIEW_SETTLED)
        else:
            assert wait_trace(s, trace, "changeset empty", 60), \
                "the run did not end with an empty review:\n" + _trace_text(trace)
        yield s, t, trace


def _answer_linked_then_changed(s, trace, answers):
    """Answer the two questions of a file with several names whose status the
    window cannot prove (no birth time): the names question, then the box that
    says the file was "changed or replaced since this window read it" and never
    "replaced on disk"."""
    first, second = answers
    assert wait_trace(s, trace, "agent write linked", 60), \
        "the write never asked about the file's names:\n" + _trace_text(trace)
    s.key(first, delay=0.8)
    assert wait_trace(s, trace, "agent write replaced", 60), \
        "no second question about the file the window read:\n" + _trace_text(trace)
    assert wait_screen(s, CHANGED_WORDS, 30), \
        "the second box does not say changed or replaced:\n" + "\n".join(s.display())
    assert REPLACED_WORDS not in "\n".join(s.display()), \
        "the second box claims a replacement it cannot know"
    s.key(second, delay=0.8)


def _revert_all(s, trace):
    s.key("r", delay=1.0)
    assert wait_trace(s, trace, REVERT_ALL_DONE, REVERT_WAIT_S), \
        "the revert never ran:\n" + _trace_text(trace)
    s._drain(1.0)


def _set_setgid(t):
    """Make `t` a setgid program, or say by name why this user cannot."""
    folder = os.path.dirname(t)
    workdir_in_my_group(folder)
    special_bits_settable(folder, stat.S_ISGID)
    os.chmod(t, 0o2755)


WRITE_REPLY = ("TOOL write_file %s\nint main(void){return 99;}\n@@END"
               "@@TURN@@DONE rewrote it")


# @scenario SC-write-owner-A-06
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_revert_puts_back_the_bits_the_file_had(tmp_path, workspace):
    """A program stays a program through the run and its revert.

    The file is setgid before the run.  The assistant's write keeps the bit (it
    is a Save); the revert puts the before image back wearing the bits recorded
    before the first write, in the very same file, in a git workspace (the
    content comes from git) as in a plain folder (from the checkpoint's copy).

    Where the system keeps no birth time the file, made setgid after the window
    read it, is not proven to be the window's own: the write is refused, there
    is nothing to review and nothing to revert (_refused_setgid_run).
    """
    if not reports_birth_time(tmp_path.parent, {}):
        _refused_setgid_run(tmp_path, workspace, WRITE_REPLY % (tmp_path / "t.c"), 0o2755)
        return
    ino = []

    def prepare(t):
        _set_setgid(t)
        ino.append(os.stat(t).st_ino)

    with _auto_run(tmp_path, workspace, WRITE_REPLY % (tmp_path / "t.c"),
                   prepare=prepare) as (s, t, trace):
        assert stat.S_IMODE(t.stat().st_mode) == 0o2755, \
            "the write took the setgid bit off before the review: %o" % \
            stat.S_IMODE(t.stat().st_mode)
        _revert_all(s, trace)
    assert t.read_text() == ORIG, "the revert did not restore the text:\n" + t.read_text()
    assert stat.S_IMODE(t.stat().st_mode) == 0o2755, \
        "the revert did not put the file's bits back: %o" % stat.S_IMODE(t.stat().st_mode)
    assert t.stat().st_ino == ino[0], "the revert made a new file"


# @scenario SC-write-owner-A-06
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_revert_puts_back_the_recorded_bits_after_a_command_took_them_off(tmp_path, workspace):
    """The bits come from the record made before the first write, not from what
    the file has when the revert runs.

    The run writes the setgid file (the record is made then) and then a command
    of the run takes every special bit off.  The revert puts the text back and
    the record's bits with it.

    Where the system keeps no birth time the write is refused (the file, made
    setgid after the window read it, is not proven the window's own), so the
    command only takes the bits off a file whose text never changed
    (_refused_setgid_run).
    """
    t = tmp_path / "t.c"
    reply = (WRITE_REPLY % t).replace("@@TURN@@DONE rewrote it",
                                      "@@TURN@@TOOL run_command chmod 0755 %s@@TURN@@DONE rewrote it" % t)
    if not reports_birth_time(tmp_path.parent, {}):
        _refused_setgid_run(tmp_path, workspace, reply, 0o755)
        return
    with _auto_run(tmp_path, workspace, reply, prepare=_set_setgid) as (s, t, trace):
        assert stat.S_IMODE(t.stat().st_mode) == 0o755, \
            "the command did not take the bits off: %o" % stat.S_IMODE(t.stat().st_mode)
        _revert_all(s, trace)
    assert t.read_text() == ORIG
    assert stat.S_IMODE(t.stat().st_mode) == 0o2755, \
        "the revert did not give back the recorded bits: %o" % stat.S_IMODE(t.stat().st_mode)


# @scenario SC-write-owner-H2a-12
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_revert_keeps_the_bits_of_a_file_only_a_command_changed(tmp_path, workspace):
    """A file the run never wrote has no record: the revert leaves its bits as
    they are (here 0600, which git's 100644 would have widened).  The command
    changes the file's text; the assistant's own write goes to another file.

    Where the system keeps no birth time the file, chmod'ed after the window
    read it, is not proven the window's own, so the revert is refused
    (_revert_refused_for_a_touched_window_file)."""
    if not reports_birth_time(tmp_path.parent, {}):
        _revert_refused_for_a_touched_window_file(tmp_path, workspace, {})
        return
    t = tmp_path / "t.c"
    reply = ("TOOL run_command printf 'int main(void){return 5;}\\n' > %s@@TURN@@DONE changed it" % t)
    with _auto_run(tmp_path, workspace, reply, prepare=lambda p: os.chmod(p, 0o600)) as (s, t, trace):
        assert "return 5" in t.read_text(), "the command did not change the file"
        _revert_all(s, trace)
    assert t.read_text() == ORIG
    assert stat.S_IMODE(t.stat().st_mode) == 0o600, \
        "the revert gave the file another file's bits: %o" % stat.S_IMODE(t.stat().st_mode)


def _refused_setgid_run(tmp_path, workspace, reply, mode_after):
    """A run over a setgid t.c that the window read before it was made setgid,
    on a system with no birth time: the write is refused with the reason, the
    review is empty and there is no revert.  The text and the .bak are as they
    were, the file's mode is `mode_after` (the bit the file had, or what a
    command left)."""
    ino = []

    def prepare(t):
        _set_setgid(t)
        ino.append(os.stat(t).st_ino)

    with _auto_run(tmp_path, workspace, reply, prepare=prepare, review=False) as (s, t, trace):
        txt = _trace_text(trace)
        assert "agent write failed" in txt and REFUSED_SETGID_WORDS in txt, \
            "the refusal is not counted and named:\n" + txt
    assert t.read_text() == ORIG, "the write changed a file it could not prove the window's"
    assert stat.S_IMODE(t.stat().st_mode) == mode_after, \
        "the file's mode is not %o: %o" % (mode_after, stat.S_IMODE(t.stat().st_mode))
    assert t.stat().st_ino == ino[0], "the run made a new file"
    assert not (tmp_path / "t.bak").exists(), "a refused write left a .bak"


def _revert_refused_for_a_touched_window_file(tmp_path, workspace, env_extra):
    """On a system that records no time of making, a file the window read and a
    program then touched in place (here its mode) cannot be told from a new file
    with its number.  The revert puts nothing back into it, says it was changed
    or replaced, and leaves the file as the command left it.  The outcome of
    test_revert_keeps_the_bits_of_a_file_only_a_command_changed with no birth time."""
    t = tmp_path / "t.c"
    reply = ("TOOL run_command printf 'int main(void){return 5;}\\n' > %s@@TURN@@DONE changed it" % t)
    with _auto_run(tmp_path, workspace, reply, prepare=lambda p: os.chmod(p, 0o600),
                   env_extra=env_extra) as (s, t, trace):
        assert "return 5" in t.read_text(), "the command did not change the file"
        _revert_all(s, trace)
        pane = " ".join(pane_text_with_history(s, ["changed or replaced"]))
    txt = _trace_text(trace)
    assert "return 5" in t.read_text(), "the revert wrote into a file it could not prove the window's"
    assert "changeset revert failed" in txt and "changed or replaced" in txt, \
        "the refused revert is not counted and named:\n" + txt
    assert "changed or replaced" in pane, "the pane does not name the refusal:\n" + pane


# @scenario SC-name-identity-25
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_revert_of_a_window_file_touched_since_the_read_is_refused_without_a_birth_time(
        tmp_path, workspace):
    """The no-birth outcome of test_revert_keeps_the_bits_of_a_file_only_a_command_changed,
    forced on a host that does have a birth time."""
    _revert_refused_for_a_touched_window_file(tmp_path, workspace, NO_BIRTH_ENV)


# @scenario SC-write-owner-A-07
@pytest.mark.parametrize("workspace", WORKSPACES)
def test_an_agent_write_leaves_no_bak_and_the_revert_restores_the_text(tmp_path, workspace):
    """The checkpoint holds the old text of t.c (git's, or a copy), so the write leaves no
    .bak beside the file (neither t.bak nor t.c.bak), the review lists one change (t.c),
    and `r` puts the old text back from the checkpoint."""
    with _auto_run(tmp_path, workspace, WRITE_REPLY % (tmp_path / "t.c")) as (s, t, trace):
        assert t.read_text() != ORIG, "the run did not write t.c"
        left = sorted(n for n in os.listdir(tmp_path) if "bak" in n or n.startswith(".xwpe-old"))
        assert not left, "a copy is left beside a file the checkpoint holds: %r" % left
        txt = _trace_text(trace)
        assert "changeset n=1" in txt, "the review lists more than the one file:\n" + txt
        _revert_all(s, trace)
    assert t.read_text() == ORIG, "r did not restore the old text"
    assert not (tmp_path / "t.bak").exists() and not (tmp_path / "t.c.ai-bak").exists(), "the revert left a copy"


# @scenario SC-write-owner-H2a-10
def test_snapshot_revert_puts_back_a_before_image_that_holds_a_nul_byte(tmp_path):
    """A before image with a NUL byte comes back whole: the checkpoint copied it
    byte for byte and the revert writes all of it, never up to the first NUL."""
    image = b"a\x00b\nint main(void){return 0;}\n"
    with _auto_run(tmp_path, "snapshot", WRITE_REPLY % (tmp_path / "t.c"), seed=image) as (s, t, trace):
        assert b"return 99" in t.read_bytes(), "the run did not write the file"
        _revert_all(s, trace)
    assert t.read_bytes() == image, "the revert cut the before image short: %r" % t.read_bytes()


def _commit_all(tmp_path, message):
    """Commit what a row set up after the workspace was made."""
    for args in (("add", "-A"), ("commit", "-q", "-m", message)):
        host_git.run([*host_git.IDENTITY,
                      "-c", "commit.gpgsign=false", *args],
                     cwd=tmp_path, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _victim(tmp_path):
    """A file of the user's outside the workspace, which no revert may touch."""
    victim = tmp_path.parent / (tmp_path.name + ".victim")
    victim.write_text("USER DATA\n")
    return victim


# @scenario SC-write-owner-H2a-16
def test_tracked_file_replaced_by_link_to_outside(tmp_path):
    """A command of the run replaces the tracked t.c by a link to a file outside.
    The revert must not write through the link: the outside file keeps its bytes
    and t.c is a regular file with the committed text again."""
    victim = _victim(tmp_path)
    reply = "TOOL run_command ln -sf %s t.c@@TURN@@DONE ok" % victim
    with _auto_run(tmp_path, "git", reply) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert victim.read_text() == "USER DATA\n", \
        "the revert wrote into a file outside the workspace:\n" + victim.read_text()
    assert not os.path.islink(t) and t.read_text() == ORIG, \
        "t.c is not the committed file again"
    assert "changeset revert failed" not in without_own_paths(
        _trace_text(trace), tmp_path), _trace_text(trace)


# @scenario SC-write-owner-H2a-17
def test_tracked_symlink_retargeted(tmp_path):
    """A tracked link retargeted by a command comes back as the link it was; the
    file it was retargeted to is not written."""
    def prepare(t):
        (tmp_path / "other.c").write_text("OTHER\n")
        os.symlink("t.c", tmp_path / "l.c")
        _commit_all(tmp_path, "link")

    reply = "TOOL run_command ln -sfn other.c l.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply, prepare=prepare) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (tmp_path / "other.c").read_text() == "OTHER\n", "the revert wrote into other.c"
    link = tmp_path / "l.c"
    assert os.path.islink(link) and os.readlink(link) == "t.c", \
        "the link did not come back where it was"


# @scenario SC-write-owner-H2a-18
def test_tracked_symlink_replaced_by_file(tmp_path):
    """A tracked link replaced by a regular file comes back as the link, not as a
    file holding the link's target string."""
    def prepare(t):
        os.symlink("t.c", tmp_path / "l.c")
        _commit_all(tmp_path, "link")

    reply = "TOOL run_command rm l.c && printf 'x\\n' > l.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply, prepare=prepare) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    link = tmp_path / "l.c"
    assert os.path.islink(link) and os.readlink(link) == "t.c", \
        "the link did not come back: %r" % (link.read_text() if link.exists() else None)


# @scenario SC-write-owner-H2a-19
@pytest.mark.parametrize("target", ["there", "gone"])
def test_snapshot_revert_takes_a_planted_link_away_and_never_follows_it(tmp_path, target):
    """In a plain folder a command plants a link to a file outside at t.c.  The
    pane says that r puts the checkpoint's copy back, and it does, as in a git
    workspace: the link goes, his file is there again as a file, and the
    outside file keeps its bytes, or is not made when the link led nowhere."""
    victim = _victim(tmp_path)
    if target == "gone":
        victim.unlink()
    reply = "TOOL run_command ln -sf %s t.c@@TURN@@DONE ok" % victim
    with _auto_run(tmp_path, "snapshot", reply) as (s, t, trace):
        s.key("r", delay=1.0)
        assert wait_trace(s, trace, REVERT_ALL_DONE, REVERT_WAIT_S), _trace_text(trace)
    outside = victim.read_text() if victim.exists() else None
    assert outside == ("USER DATA\n" if target == "there" else None), \
        "the revert wrote outside the workspace: %r" % outside
    assert not os.path.islink(t), "the planted link is still there"
    assert t.read_text() == ORIG, "his file did not come back: %r" % t.read_text()
    assert "changeset revert failed" not in _trace_text(trace), _trace_text(trace)[-800:]


FOLDER_LINK_WORDS = "link has taken the place of a folder"


def _outside_folder(tmp_path):
    """A folder of the user's outside the workspace, which no revert may touch."""
    out = tmp_path.parent / (tmp_path.name + ".out")
    out.mkdir()
    return out


def _seed_sub(tmp_path):
    """A tracked sub/t.c, committed."""
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "t.c").write_text(ORIG)
    _commit_all(tmp_path, "sub")


def _plant_folder_link(out):
    """The run's command: sub moves aside and a link to `out` takes its name."""
    return "TOOL run_command mv sub sub.x && ln -s %s sub@@TURN@@DONE ok" % out


# @scenario SC-write-owner-H2a-20
def test_git_parent_link_regular(tmp_path):
    """A command replaces the tracked folder sub by a link to a folder outside the
    workspace, which holds its own t.c.  The revert takes the run's link away and
    brings sub back as a folder with its t.c as it was; the outside file keeps
    its bytes (nothing was written through the link)."""
    out = _outside_folder(tmp_path)
    (out / "t.c").write_text("USER DATA\n")
    with _auto_run(tmp_path, "git", _plant_folder_link(out),
                   prepare=lambda t: _seed_sub(tmp_path)) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (out / "t.c").read_text() == "USER DATA\n", \
        "the revert wrote through a link planted in place of a folder"
    assert (tmp_path / "sub").is_dir() and not os.path.islink(tmp_path / "sub"), \
        "sub did not come back as a folder"
    assert (tmp_path / "sub" / "t.c").read_text() == ORIG, "sub/t.c is not the committed file"


def _swap_after_the_check(tmp_path, out):
    """The editor's environment for a revert whose folder sub is replaced by a
    link to `out` after the revert judged the way to it, as a program racing the
    editor would do (the seam's swap moves sub to sub.orig)."""
    return {"XWPE_TEST_FAULT": "revert-swap-after-check:1",
            "XWPE_TEST_SWAP_DIR": str(tmp_path / "sub"), "XWPE_TEST_SWAP_TO": str(out)}


# @scenario SC-write-owner-H2a-22
def test_snapshot_restore_goes_to_the_folder_judged_not_to_a_link_swapped_in_after(tmp_path):
    """The run changes sub/t.c; after the revert judged sub, a link to a folder of
    the user's takes its name.  The before image goes into the folder that was
    judged (now sub.orig), and the user's t.c keeps its bytes.  Red if the write
    goes by name again after the judgement."""
    out = _outside_folder(tmp_path)
    (out / "t.c").write_text("USER DATA\n")

    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "t.c").write_text(ORIG)
    reply = WRITE_REPLY % (tmp_path / "sub" / "t.c")
    with _auto_run(tmp_path, "snapshot", reply,
                   env_extra=_swap_after_the_check(tmp_path, out)) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (out / "t.c").read_text() == "USER DATA\n", \
        "the revert wrote through the link swapped in after the check:\n" + (out / "t.c").read_text()
    assert (tmp_path / "sub.orig" / "t.c").read_text() == ORIG, \
        "the before image did not go into the folder that was judged"


# @scenario SC-write-owner-H2a-22
def test_snapshot_removal_goes_to_the_folder_judged_not_to_a_link_swapped_in_after(tmp_path):
    """The run makes sub/new.c; after the revert judged sub, a link to a folder
    of the user's, which holds its own new.c, takes its name.  The file the run
    made is taken away in the folder that was judged, and the user's new.c stays.
    Red if the removal goes by name again after the judgement."""
    out = _outside_folder(tmp_path)
    (out / "new.c").write_text("USER DATA\n")

    (tmp_path / "sub").mkdir()
    reply = "TOOL run_command printf 'MADE\\n' > sub/new.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "snapshot", reply,
                   env_extra=_swap_after_the_check(tmp_path, out)) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (out / "new.c").read_text() == "USER DATA\n", \
        "the revert removed a file of the folder the swapped-in link leads to"
    assert not (tmp_path / "sub.orig" / "new.c").exists(), \
        "the file the run made was not taken away in the folder that was judged"


# @scenario SC-write-owner-H2a-link-swap
def test_git_a_link_the_run_put_goes_in_the_folder_judged_not_through_a_link_swapped_in_after(tmp_path):
    """The run puts a link in the place of the tracked sub/t.c.  When the revert is about to take
    that link away, a link to a folder of the user's takes the name of sub: the t.c there is the
    user's and stays as it is."""
    out = _outside_folder(tmp_path)
    (out / "t.c").write_text("USER DATA\n")
    reply = "TOOL run_command ln -sf /nonexistent sub/t.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply, prepare=lambda t: _seed_sub(tmp_path),
                   env_extra=_swap_after_the_check(tmp_path, out)) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert os.path.islink(tmp_path / "sub"), "the folder was not swapped, so the row shows nothing"
    assert (out / "t.c").exists(), "the revert took away the user's file behind the link"
    assert (out / "t.c").read_text() == "USER DATA\n", "the revert wrote through the link swapped in"
    assert not os.path.islink(tmp_path / "sub.orig" / "t.c"), \
        "the link the run put is still in the folder that was judged"


def _folder_with_files(tmp_path, workspace):
    """sub (bits 0750) holding a.c and deep/b.c, in the workspace before the run."""
    deep = tmp_path / "sub" / "deep"
    deep.mkdir(parents=True)
    (tmp_path / "sub" / "a.c").write_text("A OWN\n")
    (deep / "b.c").write_text("B OWN\n")
    os.chmod(tmp_path / "sub", 0o750)
    if workspace == "git":
        return lambda t: _commit_all(tmp_path, "sub")
    return None


def _assert_folder_back(tmp_path):
    assert (tmp_path / "sub" / "a.c").read_text() == "A OWN\n", "sub/a.c did not come back"
    assert (tmp_path / "sub" / "deep" / "b.c").read_text() == "B OWN\n", "sub/deep/b.c did not come back"
    assert os.stat(tmp_path / "sub").st_mode & 0o7777 == 0o750, \
        "sub came back with %o, not its own 750" % (os.stat(tmp_path / "sub").st_mode & 0o7777)


# @scenario SC-write-owner-H2a-26
def test_git_revert_all_brings_back_the_files_of_a_removed_folder(tmp_path):
    """The run removes sub, which holds a file and a nested folder with one.
    Revert all makes the folders again and puts both files back as git had
    them.  Red when a folder that is gone ends the revert of the files in it."""
    with _auto_run(tmp_path, "git", "TOOL run_command rm -rf sub@@TURN@@DONE ok",
                   prepare=_folder_with_files(tmp_path, "git")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    _assert_folder_back(tmp_path)


# @scenario SC-write-owner-H2a-26
def test_git_revert_all_brings_back_the_files_of_a_renamed_folder(tmp_path):
    """The run renames sub to sub2: the files come back under their old names."""
    with _auto_run(tmp_path, "git", "TOOL run_command mv sub sub2@@TURN@@DONE ok",
                   prepare=_folder_with_files(tmp_path, "git")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    _assert_folder_back(tmp_path)


# @scenario SC-write-owner-H2a-26
def test_git_a_removed_private_folder_does_not_come_back_open_to_others(tmp_path):
    """The run removes sub, which was 0700.  The folder comes back with its
    files and is not open to the group or to others: it is made for the owner
    alone and wears the bits the checkpoint knows, else stays 0700."""
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "a.c").write_text("A OWN\n")
    os.chmod(tmp_path / "sub", 0o700)
    with _auto_run(tmp_path, "git", "TOOL run_command rm -rf sub@@TURN@@DONE ok",
                   prepare=lambda t: _commit_all(tmp_path, "sub")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (tmp_path / "sub" / "a.c").read_text() == "A OWN\n", "sub/a.c did not come back"
    assert os.stat(tmp_path / "sub").st_mode & 0o077 == 0, \
        "the folder came back open to others: %o" % (os.stat(tmp_path / "sub").st_mode & 0o7777)


# @scenario SC-write-owner-H2a-26
def test_git_a_removed_folder_comes_back_with_its_bits_or_the_pane_says_it_is_private(tmp_path):
    """The run removes sub, which was 0775.  The folder comes back with its
    files, and either wears 0775 again or the pane names it and says it was made
    for its owner only: a folder is never left 0700 in silence."""
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "a.c").write_text("A OWN\n")
    os.chmod(tmp_path / "sub", 0o775)
    with _auto_run(tmp_path, "git", "TOOL run_command rm -rf sub@@TURN@@DONE ok",
                   prepare=lambda t: _commit_all(tmp_path, "sub")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
        pane = " ".join(pane_text_with_history(s, ["for its owner only"]))
    assert (tmp_path / "sub" / "a.c").read_text() == "A OWN\n", "sub/a.c did not come back"
    bits = os.stat(tmp_path / "sub").st_mode & 0o7777
    assert bits == 0o775 or "for its owner only" in pane, \
        "the folder came back %o and the pane says nothing:\n%s" % (bits, pane)


# @scenario SC-write-owner-H2a-26
def test_git_a_file_replaced_by_a_folder_with_the_runs_files_comes_back_as_the_file(tmp_path):
    """The run replaces the file sub by a folder sub that holds a file of its own.
    Revert all takes away the run's file, then its folder, and the file sub is
    back as it was.  Red when the revert refuses the folder the run made."""
    (tmp_path / "sub").write_text("SUB OWN\n")
    reply = "TOOL run_command rm sub && mkdir sub && printf 'MADE\\n' > sub/new.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply,
                   prepare=lambda t: _commit_all(tmp_path, "sub")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (tmp_path / "sub").is_file(), "sub did not come back as a file"
    assert (tmp_path / "sub").read_text() == "SUB OWN\n", "sub is not the committed text"


# @scenario SC-write-owner-H2a-26
def test_git_a_file_replaced_by_a_folder_with_a_file_of_the_users_keeps_the_folder(tmp_path):
    """The folder the run put where the file was holds a file the run made and
    one the user put there while the review waited.  The folder stays with the
    user's file, and the revert says it left it (the file does not come back
    over it)."""
    (tmp_path / "sub").write_text("SUB OWN\n")
    reply = "TOOL run_command rm sub && mkdir sub && printf 'MADE\\n' > sub/new.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply,
                   prepare=lambda t: _commit_all(tmp_path, "sub")) as (s, t, trace):
        (tmp_path / "sub" / "mine.txt").write_text("MINE\n")
        _revert_all(s, trace)
        s._drain(1.0)
    assert (tmp_path / "sub" / "mine.txt").read_text() == "MINE\n", "the user's file was taken away"
    assert (tmp_path / "sub").is_dir(), "the folder with the user's file was removed"
    assert "changeset revert failed" in _trace_text(trace), _trace_text(trace)


DEEP_PARTS = 20       # more folders one over the other than a revert once made again


# @scenario SC-write-owner-H2a-26
def test_git_a_removed_deep_folder_comes_back_whatever_its_depth(tmp_path):
    """The run removes d1, which holds %d folders one in the other with a file
    at the bottom: the file comes back, in all of them.""" % DEEP_PARTS
    deep = tmp_path.joinpath(*["d%d" % i for i in range(1, DEEP_PARTS + 1)])
    deep.mkdir(parents=True)
    (deep / "f.c").write_text("F OWN\n")
    with _auto_run(tmp_path, "git", "TOOL run_command rm -rf d1@@TURN@@DONE ok",
                   prepare=lambda t: _commit_all(tmp_path, "deep")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (deep / "f.c").read_text() == "F OWN\n", "the file at the bottom did not come back"


# @scenario SC-write-owner-H2a-26
def test_git_a_folder_replaced_by_a_file_comes_back_as_the_folder(tmp_path):
    """The run replaces sub by a file of its own.  The file the run made is
    taken away first, then the folder and its files come back."""
    reply = "TOOL run_command rm -rf sub && printf 'X\\n' > sub@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply,
                   prepare=_folder_with_files(tmp_path, "git")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    _assert_folder_back(tmp_path)


# @scenario SC-write-owner-H2a-26
def test_git_a_folder_replaced_by_a_link_comes_back_and_the_link_target_is_left(tmp_path):
    """The run replaces sub by a link to a folder of the user's.  The link is
    taken away, the folder and its files come back, and the user's folder keeps
    what it held."""
    out = _outside_folder(tmp_path)
    (out / "a.c").write_text("USER DATA\n")
    reply = "TOOL run_command rm -rf sub && ln -s %s sub@@TURN@@DONE ok" % out
    with _auto_run(tmp_path, "git", reply,
                   prepare=_folder_with_files(tmp_path, "git")) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    _assert_folder_back(tmp_path)
    assert not os.path.islink(tmp_path / "sub"), "the run's link is still where the folder was"
    assert (out / "a.c").read_text() == "USER DATA\n", "the folder the link led to was written"


# @scenario SC-write-owner-H2a-22
def test_git_link_restore_goes_to_the_folder_judged_not_to_a_link_swapped_in_after(tmp_path):
    """A tracked link sub/l.c is retargeted by the run; after the revert judged
    sub, a link to a folder of the user's, which holds its own l.c, takes its
    name.  The link comes back in the folder that was judged, and the user's l.c
    stays a file with its bytes.  Red if the restore goes by name again."""
    out = _outside_folder(tmp_path)
    (out / "l.c").write_text("USER DATA\n")

    def prepare(t):
        (tmp_path / "sub").mkdir()
        os.symlink("t.c", tmp_path / "sub" / "l.c")
        _commit_all(tmp_path, "link")

    reply = "TOOL run_command ln -sfn other.c sub/l.c@@TURN@@DONE ok"
    with _auto_run(tmp_path, "git", reply, prepare=prepare,
                   env_extra=_swap_after_the_check(tmp_path, out)) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (out / "l.c").read_text() == "USER DATA\n" and not os.path.islink(out / "l.c"), \
        "the restore replaced a file of the folder the swapped-in link leads to"
    back = tmp_path / "sub.orig" / "l.c"
    assert os.path.islink(back) and os.readlink(back) == "t.c", \
        "the link did not come back in the folder that was judged"


# @scenario SC-write-owner-H2a-21
def test_git_parent_link_leaf_link(tmp_path):
    """The folder link leads to a folder where t.c is itself a link to a user's
    file.  Neither the file nor the link outside is touched, and sub comes back
    as a folder with its t.c as it was."""
    out = _outside_folder(tmp_path)
    (out / "victim").write_text("USER DATA\n")
    os.symlink(out / "victim", out / "t.c")
    with _auto_run(tmp_path, "git", _plant_folder_link(out),
                   prepare=lambda t: _seed_sub(tmp_path)) as (s, t, trace):
        _revert_all(s, trace)
        s._drain(1.0)
    assert (out / "victim").read_text() == "USER DATA\n"
    assert os.path.islink(out / "t.c"), "the revert replaced a file outside the workspace"
    assert (tmp_path / "sub").is_dir() and not os.path.islink(tmp_path / "sub"), \
        "sub did not come back as a folder"
    assert (tmp_path / "sub" / "t.c").read_text() == ORIG, "sub/t.c is not the committed file"


ROOT_LINK_WORDS = "workspace folder was replaced by a link"
ROOT_LINK_PANE_WORDS = "workspace folder was"


HOLD_FILE = "go"


def _hold_command():
    """The run's command: it waits, without a clock of its own, until a file
    called `go` is in its folder.

    The workspace is swapped for a link by someone outside the run (as an
    attacker outside the sandbox would): a command of the run cannot do it, for
    in its sandbox the workspace is a mount and the folders above it are not
    there.  The command only keeps the run open while the row does the swap."""
    return "TOOL run_command until [ -e %s ]; do :; done@@TURN@@DONE ok" % HOLD_FILE


def _swap_root_then_release(s, trace, tmp_path, out):
    """While the run's command waits: move the workspace folder aside and put a
    link to `out` at its name, then let the command end (the `go` file is made in
    the moved folder, which the command's mount still is)."""
    assert wait_command(s, trace), \
        "the run's command never started:\n" + _trace_text(trace)
    aside = str(tmp_path) + ".x"
    os.rename(str(tmp_path), aside)
    os.symlink(str(out), str(tmp_path))
    with open(os.path.join(aside, HOLD_FILE), "w"):
        pass


def _outside_with_files(tmp_path):
    """A folder of the user's outside the workspace: a t.c with their bytes and a
    v.txt that no revert may remove."""
    out = _outside_folder(tmp_path)
    (out / "t.c").write_text("USER DATA\n")
    (out / "v.txt").write_text("VICTIM\n")
    return out


def _assert_root_swap_refused(out, trace, pane):
    assert (out / "t.c").read_text() == "USER DATA\n", \
        "the revert wrote into the folder the link leads to:\n" + (out / "t.c").read_text()
    assert (out / "v.txt").exists(), "the revert removed a file of the folder the link leads to"
    txt = _trace_text(trace)
    assert "changeset revert failed" in txt, "the refused revert is not counted:\n" + txt
    assert ROOT_LINK_WORDS in txt, "the trace does not name the refusal:\n" + txt
    # the pane wraps the sentence at the window's width, so only its first
    # words are looked for there
    assert ROOT_LINK_PANE_WORDS in pane, "the pane does not name the refusal:\n" + pane


# @scenario SC-write-owner-H2a-23
def test_snapshot_workspace_root_swapped_for_link(tmp_path):
    """Plain folder.  The run's command moves the workspace folder aside and puts
    a link to a folder of the user's in its place.  The revert writes nothing
    and removes nothing there, and says why."""
    out = _outside_with_files(tmp_path)
    during = lambda trace, s: _swap_root_then_release(s, trace, tmp_path, out)
    with _auto_run(tmp_path, "snapshot", _hold_command(), during=during) as (s, t, trace):
        _revert_all(s, trace)
        pane = " ".join(pane_text_with_history(s, [ROOT_LINK_WORDS]))
    _assert_root_swap_refused(out, trace, pane)


# @scenario SC-write-owner-H2a-24
def test_git_workspace_root_swapped_for_link(tmp_path):
    """The same in a git workspace, where the folder the link leads to is a
    repository of its own with a changed t.c and a new v.txt."""
    out = _outside_with_files(tmp_path)
    (out / "v.txt").unlink()
    _git_repo(out)
    (out / "t.c").write_text("USER DATA\n")
    (out / "v.txt").write_text("VICTIM\n")
    during = lambda trace, s: _swap_root_then_release(s, trace, tmp_path, out)
    with _auto_run(tmp_path, "git", _hold_command(), during=during) as (s, t, trace):
        _revert_all(s, trace)
        pane = " ".join(pane_text_with_history(s, [ROOT_LINK_WORDS]))
    _assert_root_swap_refused(out, trace, pane)


# @scenario SC-write-owner-H2a-25
def test_snapshot_workspace_link_retargeted(tmp_path):
    """The workspace is opened through the user's own link ln -> real, on the
    absolute name ln/t.c.  The run retargets ln to a folder of the user's
    outside.  The workspace's real folder has not changed, so only the check
    that every folder on the way still leads where the review listed it stands
    between the revert and that folder: its t.c keeps its bytes, its v.txt is
    not removed, and both refusals are counted and named."""
    real = tmp_path / "real"
    real.mkdir()
    ln = tmp_path / "ln"
    os.symlink(real, ln)
    out = _outside_with_files(tmp_path)
    reply = _hold_command()       # the retarget is made from outside, below
    trace = tmp_path / "retarget.trace"
    state = tmp_path / "retarget.state"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(state)}
    with WpeSession(str(ln), ORIG, filename=str(ln / "t.c"), env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        assert wait_command(s, trace), \
            "the run's command never started:\n" + _trace_text(trace)
        # retarget ln from outside the run, as someone outside the sandbox would
        # (in it the folders above the workspace are not there to change)
        os.symlink(str(out), str(tmp_path / "ln.new"))
        os.replace(str(tmp_path / "ln.new"), str(ln))
        with open(str(real / HOLD_FILE), "w"):
            pass
        wait_box_keys(s, trace, REVIEW_SETTLED)
        _revert_all(s, trace)
        pane = " ".join(pane_text_with_history(s, [FOLDER_LINK_WORDS]))
    assert (out / "t.c").read_text() == "USER DATA\n", \
        "the revert wrote into the folder the retargeted link leads to"
    assert (out / "v.txt").exists(), "the revert removed a file of the folder the link leads to"
    txt = _trace_text(trace)
    assert "changeset revert failed %s" % (ln / "t.c") in txt, txt
    if not proves_age(tmp_path):          # else it is older than the run: "moved here", and r never tries
        assert ("changeset revert failed %s" % (ln / "v.txt") in txt
                or "%s was changed by the run or by you: nothing shows which. r leaves it" % (ln / "v.txt") in txt), txt
    assert FOLDER_LINK_WORDS in pane, "the pane does not name the refusal:\n" + pane


# @scenario SC-write-owner-H2a-27
def test_a_workspace_without_git_says_in_the_pane_what_is_not_copied(tmp_path):
    """A run in a folder with no git says, in the assistant's pane and in one
    short line, that a file a command changes is not copied: the user does not
    learn it from the revert, afterwards.  It is said once, in the pane only
    (not also in Messages)."""
    with _auto_run(tmp_path, "snapshot", WRITE_REPLY % (tmp_path / "t.c")) as (s, t, trace):
        pane = " ".join(pane_text_with_history(s, ["No git checkpoint"]))
        shown = "\n".join(s.display(drain=0))
    assert "No git checkpoint" in pane and "No git here" not in pane, pane
    assert shown.count("No git checkpoint") <= 1, "the line is said in two places:\n" + shown


# @scenario SC-write-owner-H2a-22
def test_snapshot_parent_link(tmp_path):
    """The same in a plain folder: the outside file keeps its bytes."""
    out = _outside_folder(tmp_path)
    (out / "t.c").write_text("USER DATA\n")
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "t.c").write_text(ORIG)
    with _auto_run(tmp_path, "snapshot", _plant_folder_link(out)) as (s, t, trace):
        _revert_all(s, trace)
    assert (out / "t.c").read_text() == "USER DATA\n", \
        "the revert wrote through a link planted in place of a folder"


# @scenario SC-write-owner-H2a-11
def test_git_revert_keeps_the_inode_and_the_other_names(tmp_path):
    """The git revert writes git's copy into the very file: the inode is the same
    after it, and a second name of the file shows the restored text too (a
    checkout would have made a new file and left the other name with the change).

    Where the system keeps no birth time the name made after the window read the
    file moves its status time, so the write asks a second question, "changed or
    replaced", and the row answers both."""
    ino = []

    def prepare(t):
        os.link(t, tmp_path / "h.c")
        ino.append(os.stat(t).st_ino)

    # one more key than before the question existed: the write to a file with
    # two names asks first, and this row is about the revert that follows a yes
    asking = {"answer": "y"}
    if not reports_birth_time(tmp_path.parent, {}):
        asking = {"answers": ("y", "y")}
    with _auto_run(tmp_path, "git", WRITE_REPLY % (tmp_path / "t.c"), prepare=prepare,
                   **asking) as (s, t, trace):
        _revert_all(s, trace)
    assert t.read_text() == ORIG
    assert t.stat().st_ino == ino[0], "the revert made a new file"
    h = tmp_path / "h.c"
    assert h.stat().st_ino == ino[0] and h.read_text() == ORIG, \
        "the other name of the file does not show the restored text:\n" + h.read_text()


OTHERS_TEXT = "somebody else's t.c\n"


REMADE_WORKSPACE = "ws"
REMADE_FILE = "n.c"     # a file the run creates, which no window has open


def _remake_the_folder_with_its_number(folder):
    """With the review open: remove the workspace folder and make another under
    its name, keeping every folder that lands below the old number aside until
    one has it, and put an n.c of somebody else's in it.  Returns whether the new
    folder has the old folder's number (it cannot while the checkpoint holds the
    old folder open)."""
    old = os.stat(folder).st_ino
    shutil.rmtree(folder)
    fillers, reached = make_folder_with_number(folder, old)
    (folder / REMADE_FILE).write_text(OTHERS_TEXT)
    for filler in fillers:
        os.rmdir(filler)
    return reached


# @scenario SC-name-identity-10
def test_a_workspace_folder_made_again_with_its_number_is_not_the_checkpoints(tmp_path):
    """The review is open.  The folder the checkpoint saw is removed and another
    is made under its name, with the old folder's inode number when the file
    system gives it back.  The revert touches nothing in the new folder: the
    checkpoint holds the old one open, so no other folder can take its number
    (the new folder has another), and the name no longer leads to the held
    folder.

    Red on the tree before the checkpoint held its folder: nothing held the old
    folder, the file system gave its number to the new one on ext4, the number
    alone said "the same folder" and the revert removed the n.c it found there
    as "the file the run created".  The editor stands one folder above the
    workspace, so the editor itself does not keep the old inode from being
    given back, and the file is one no window has open (a window's own identity
    check would refuse the revert by itself)."""
    ws = tmp_path / REMADE_WORKSPACE
    n = ws / REMADE_FILE
    print("row SC-name-identity-10 ran on %s" % fs_type(tmp_path.parent))
    with _auto_run(tmp_path, "snapshot", WRITE_REPLY % n, sub=REMADE_WORKSPACE) as (s, t, trace):
        assert "checkpoint holds workspace folder %s" % ws in _trace_text(trace), \
            "the checkpoint does not hold its workspace folder:\n" + _trace_text(trace)
        _remake_the_folder_with_its_number(ws)
        _revert_all(s, trace)
    assert n.exists() and n.read_text() == OTHERS_TEXT, \
        "the revert removed a file of a folder that only had the checkpoint's number (%s):\n%s" \
        % (fs_type(tmp_path.parent), _trace_text(trace))


# ---- A review that writes more than a pty holds ----------------------------

# A gate sets this variable to 1: a row whose premise is not met then fails
# with its numbers instead of skipping, so a skip cannot pass a gate.
PREMISE_REQUIRED_VAR = "XWPE_TEST_REQUIRE_PREMISE"
# How much more than the pty holds the review must have written for the row
# to prove anything: a row that read less than this never filled the pty.
PTY_HOLD_MARGIN = 2
# The screen and the number of changed files that make the review write about
# four times what a pty holds here (84 KB against 20 KB on Linux 7.3).  The
# screen's size is what grows the output; files beyond what it lists add
# little.
FULL_PTY_COLS, FULL_PTY_ROWS = 400, 120
FULL_PTY_FILES = 60
# The columns the terminal is given right after the review is opened: the repaint that follows writes
# about 2.6 pty's worth at 600 columns, past the 2x the premise asks for.
FULL_PTY_GROWS_BY = 200
# The wait under test, and the reading that follows it whatever it said: this
# many seconds of reading, done by the session itself so that the number of
# bytes the review wrote does not depend on the wait under test.
FULL_PTY_READ_S = 60
# The review is done when its `changeset n=` line is in the trace.  It is
# judged by progress, not by how long it takes: it starts about 230 sandboxed
# git commands, so its length follows the load of the host, and it writes a
# trace line for each.  A stalled review (the editor blocked in its write to a
# terminal nobody reads) writes nothing.  The wait fails when the trace has
# not grown for FULL_PTY_QUIET_S seconds; FULL_PTY_CEILING_S only guards a
# review that keeps writing and never ends.
FULL_PTY_QUIET_S = 10
FULL_PTY_CEILING_S = 240


def _read_until_reached(s, trace):
    """Read the editor until its trace holds the review's line or
    FULL_PTY_READ_S seconds have been read; True when the line is there.

    The session reads here, not the wait under test, so what the review wrote
    is measured whatever that wait did.  The answer goes to
    _require_the_pty_premise, which names the missing line."""
    return wait_trace(s, trace, "changeset n=", FULL_PTY_READ_S)


def _full_pty_repo(tmp_path):
    """A git workspace with FULL_PTY_FILES committed files and the reply that
    rewrites each of them; returns the names and the reply."""
    _git_repo(tmp_path)
    names = [tmp_path / ("f%02d.c" % n) for n in range(FULL_PTY_FILES)]
    for name in names:
        name.write_text(U_ORIG)
    _git_commit(tmp_path, "many files")
    turns = ["TOOL write_file %s\n%s@@END" % (name, U_NEW) for name in names]
    return names, "@@TURN@@".join(turns + ["DONE changed the files"])


FULL_PTY_BUDGET_S = 180       # forty files are read at the run's end and twice for the review he opens


def _full_pty_review(tmp_path, wait):
    """Run a review that writes more than a pty holds, and wait for its
    `changeset n=` line with @wait(session, trace).

    The key that opens the review is sent with no read after it, so the editor writes the review
    into a terminal nobody reads.  A wait that only sleeps leaves the editor
    blocked in its own write, before the line it waits for; a wait that reads,
    as a user's terminal does, lets it go on.  @wait returns when the line is
    there and may raise an OwnerTimeout when it is not; the session then reads
    to the line anyway, so what the review wrote is measured whatever the wait
    did.  Returns (the OwnerTimeout or None, the bytes the review wrote after
    the Enter, the bytes the pty holds, the trace's path, whether the
    session's own reading reached the line)."""
    held = pty_holds()
    names, reply = _full_pty_repo(tmp_path)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_POLICY": "auto",
           "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state)}
    with OwnWaySession(str(tmp_path), ORIG, env_extra=env,
                       cols=FULL_PTY_COLS, rows=FULL_PTY_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("change the files")
        s.key("\r")
        assert wait_trace(s, trace, QUESTION_WAITS, 60), trace_text(trace)[-500:]
        s.key(ALT.AI)
        s.burst("o", delay=0)                # he goes to the review: no read after the key
        # The review used to bring the pane in front and repaint the whole screen; it now writes one
        # box, about what a pty holds, since it no longer changes the window in front.  The terminal
        # is made to need a whole repaint, with no read, so the editor still writes more into it than
        # it holds: the row's meaning is a full terminal nobody reads, and how it fills is its recipe.
        set_pty_size(s.master_fd, FULL_PTY_COLS + FULL_PTY_GROWS_BY, FULL_PTY_ROWS)
        before = len(s.raw)
        error = None
        try:
            wait(s, trace)
        except OwnerTimeout as timeout:
            error = timeout
        reached = _read_until_reached(s, trace)
        grown = len(s.raw) - before
    return error, grown, held, trace, reached


def _require_the_pty_premise(grown, held, reached):
    """Skip, or fail when the gate sets XWPE_TEST_REQUIRE_PREMISE=1, when the
    review never wrote its `changeset n=` line, or wrote less than
    PTY_HOLD_MARGIN times what the pty holds: such a run never filled the pty
    and proves nothing."""
    assert reached, ("the review never wrote its `changeset n=` line to the "
                     "trace (it wrote %d bytes, the pty holds %d)" % (grown, held))
    if grown < PTY_HOLD_MARGIN * held:
        unmet = ("premise not met: the review wrote %d bytes, the pty "
                 "holds %d" % (grown, held))
        if os.environ.get(PREMISE_REQUIRED_VAR) == "1":
            pytest.fail(unmet, pytrace=False)
        pytest.skip(unmet)


def _review_has_settled_or_stalled(trace):
    """A predicate for a wait: true once the trace holds the review's
    `changeset n=` line, false while the trace is still growing, and an
    OwnerTimeout when it has not grown for FULL_PTY_QUIET_S seconds (stretched
    by the wait scale).

    A slow host makes the review slow, never silent; an editor blocked in its
    write to a full terminal is silent.  So a wait built on this fails for
    the block and not for the load."""
    quiet_s = FULL_PTY_QUIET_S * wait_scale()
    seen = {"size": -1, "since": Stopwatch()}

    def settled_or_stalled():
        text = trace_text(trace)
        if "changeset n=" in text:
            return True
        if len(text) != seen["size"]:
            seen["size"], seen["since"] = len(text), Stopwatch()
        elif seen["since"].took() >= quiet_s:
            raise OwnerTimeout(
                "the review wrote nothing to the trace for %d s (%d bytes) "
                "and has not reached `changeset n=`" % (quiet_s, len(text)))
        return False
    return settled_or_stalled


def _wait_for_the_review_with_wait_trace(s, trace):
    """The wait of a driver's wait_until: it reads the session itself."""
    reached = wait_until(s, _review_has_settled_or_stalled(trace),
                         FULL_PTY_CEILING_S,
                         what="`changeset n=` in the trace")
    if not reached:
        raise OwnerTimeout("the review never ended within %d s"
                           % FULL_PTY_CEILING_S)


def _wait_for_the_review_with_the_owner(s, trace):
    """The owner's wait (wait_for), which a row with no session to hand it
    uses: it reads the terminals that asked to be read."""
    wait_for(_review_has_settled_or_stalled(trace),
             "`changeset n=` in the trace", FULL_PTY_CEILING_S)


# @scenario SC-harness-trace-wait-W1
@pytest.mark.wpe_row_budget(FULL_PTY_BUDGET_S)
def test_a_wait_for_the_review_reads_the_terminal_the_review_fills(tmp_path):
    """The row waits for `changeset n=` while the review writes more than a
    pty holds, and the editor reaches that line.  The row measures what its
    own pty holds and what the review wrote, and skips when the review did
    not write enough to prove it (it fails instead when the gate sets
    XWPE_TEST_REQUIRE_PREMISE=1)."""
    error, grown, held, trace, reached = _full_pty_review(
        tmp_path, _wait_for_the_review_with_wait_trace)
    _require_the_pty_premise(grown, held, reached)
    assert error is None, \
        "the wait never reached the review (wrote %d bytes, the pty holds %d):\n%s" \
        % (grown, held, _trace_text(trace)[-500:])


# @scenario SC-harness-trace-wait-W3
@pytest.mark.wpe_row_budget(FULL_PTY_BUDGET_S)
def test_the_owners_wait_reads_the_terminal_the_review_fills(tmp_path):
    """The same review, waited for with `gui_owner.wait_for`: the owner reads
    the editor's terminal while it waits, so the editor is not left blocked
    in its write.  Red (an OwnerTimeout) when the owner's turn only sleeps
    (M2, M3), with the premise met."""
    error, grown, held, trace, reached = _full_pty_review(
        tmp_path, _wait_for_the_review_with_the_owner)
    _require_the_pty_premise(grown, held, reached)
    if error is not None:
        raise AssertionError(
            "the owner's wait never reached the review (wrote %d bytes, the "
            "pty holds %d): %s\n%s" % (grown, held, error,
                                       _trace_text(trace)[-500:])) from error
