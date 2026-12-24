"""AI assistant -- the git folder is shown read-only when its overlay cannot be mounted.

The checkpoint and the review read the git folder through a private layer
(an overlay).  Bubblewrap before 0.12 passes the options of one mount in one
page (4096 bytes), and the options carry the git folder's path and the paths
of both layers, so a deep workspace or a deep temporary folder makes a mount
it refuses.  The editor decides beforehand: when the options would not fit
it shows the git folder read-only whole, says so in the trace, and the
checkpoint is still git's and the review still lists the edit.

The layers live under the editor's private folder, which is made under
TMPDIR, so a deep TMPDIR makes the options long without making git's own
paths long.  Where the system accepts long options anyway, the proof of the
decision is the trace line and the fall back, not a refused mount.
"""
import os

import pytest
import deep_folder
import gui_owner
import premise
from host_tools import needs
from wpe_driver import WpeSession, ALT, read_pane, strip_row_mark, wait_box_keys, wait_until
from gui_owner import REVIEW_SETTLED
from build_config import requires
from test_ai_changeset import (_git, _git_commit, _trace_text, _messages_rows,
                               TWENTY, CHANGED_LINE, WIDE_COLS, WIDE_ROWS)
from test_ai_changeset_scope import _edit_reply
from test_ai_contain_d185_commit import RUN_EDIT, _end_of_commit, _press_c, _session
from test_ai_contain_git_escapes import _repo

pytestmark = [
    requires("enable-ai"),
    needs("git"),
    needs("fact:namespaces"),
]

# Two layer paths of this length each, with the git folder's own, pass the page.
DEEP_TMPDIR_BYTES = 2300
FOLDER_NAME_BYTES = 200
OVERLAY_LONG_TRACE = "contain overlay too long, shown read-only"


def _deep_tmpdir(tmp_path):
    """A folder whose path is DEEP_TMPDIR_BYTES long, to be the TMPDIR of a start."""
    base = tmp_path.parent / (tmp_path.name + ".deep")
    base.mkdir()
    return deep_folder.at_least(base, DEEP_TMPDIR_BYTES, component=FOLDER_NAME_BYTES)


RUN_FOLDER_WAIT_S = 30


def _skip_unless_run_folder_is_deep(ui_path, deep):
    """Skip a row whose premise failed: the editor's run folder is not under the deep TMPDIR.

    The editor decides whether it takes the TMPDIR it is given (we_places.c: a folder on the way
    that is neither ours nor root's refuses it, as a user namespace makes of every folder made
    outside it) and says so in its trace.  The row starts the editor, asks where its run folder is,
    and skips with the editor's own line when it is not below the deep TMPDIR: the layers are then
    short and there is no long overlay to decide about.  Bare, the row tests what it claims."""
    folder = gui_owner.editor_run_folder(ui_path, RUN_FOLDER_WAIT_S)
    below = os.path.realpath(folder).startswith(os.path.realpath(str(deep)) + os.sep)
    premise.skip_unless(below, gui_owner.run_folder_refusal(ui_path)
                        or "run folder " + folder)


def _drive_deep_tmp(tmp_path, workdir, reply):
    """Run the mock assistant in `workdir` with a deep TMPDIR; return (review rows, assistant trace, editor trace)."""
    deep = _deep_tmpdir(tmp_path)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    ui_trace = tmp_path.parent / (tmp_path.name + ".ui")
    env = {
        "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state), "TMPDIR": str(deep), "XWPE_UI_TRACE": str(ui_trace),
    }
    with WpeSession(str(workdir), TWENTY, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        _skip_unless_run_folder_is_deep(ui_trace, deep)
        s.key(ALT.AI)
        s.key("g")
        s.key("change it")
        s.key("\r", delay=1.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        assert wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])),
                          15, what="the Messages window of the review")
        review = _messages_rows(s.display(drain=0))
    return review, _trace_text(trace), _trace_text(ui_trace)


# @scenario SC-ai-agent-99
def test_a_git_folder_whose_overlay_would_pass_the_page_is_shown_read_only_and_reviewed(tmp_path):
    """The editor decides the read-only form itself, and the review still works.

    Red on a tree with no such decision: no trace line names it, and where the
    system refuses the long options the checkpoint falls back to copies.
    """
    _git(tmp_path, "init", "-q")
    (tmp_path / "t.c").write_text(TWENTY)
    _git_commit(tmp_path, "seed")
    review, txt, ui = _drive_deep_tmp(tmp_path, tmp_path, _edit_reply(tmp_path / "t.c"))
    shown = "\n".join(review)
    assert OVERLAY_LONG_TRACE in ui, "no decision about the long overlay:\n" + ui[-800:]
    assert "checkpoint git ref=" in txt, "the checkpoint was not git's:\n" + txt[-800:]
    assert "t.c:%d: [AI] +1 -1" % CHANGED_LINE in shown, shown


# The seam row that gives the sandbox's wrapper an overlay with no source,
# so bubblewrap stops before the helper runs and the start is one no helper answered.
WRAPPER_BROKEN = {"XWPE_TEST_FAULT": "contain-wrapper:1"}
SANDBOX_REFUSED_TRACE = "checkpoint through git not run: the sandbox refused the start"
SANDBOX_REFUSED_PANE = "the sandbox that holds git could not be started on this system"
PATH_TOO_DEEP_PANE = ("path is too deep for the sandbox's private copy of git on this system (mount",
                      "options over 4096 bytes); move the workspace to a shorter path")
PATH_TOO_DEEP_TRACE = "contain start unstarted: overlay options past the mount page"
UNSTARTED_TRACE = "contain start unstarted"


def _squeezed(text):
    """The screen text with its borders and line breaks gone, so a sentence the pane wrapped reads whole."""
    return " ".join(text.replace("│", " ").split())


# @scenario SC-ai-agent-99
def test_a_checkpoint_the_sandbox_will_not_start_says_so_in_the_pane_and_the_trace(tmp_path):
    """A start that ends with the sandbox's own refusal is told as that, by its exit number.

    Red when the refusal is forced to 0: the pane then says git failed.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    seen = {}

    def look(s, trace):
        s._drain(1.0)
        seen["screen"] = _squeezed("\n".join(r.rstrip() for r in s.display(drain=0)))

    more = dict(WRAPPER_BROKEN)
    more["XWPE_UI_TRACE"] = str(tmp_path / "ui-trace.txt")
    _, trace = _session(tmp_path, ws, RUN_EDIT, look, more=more)
    assert SANDBOX_REFUSED_TRACE in trace, "no refusal in the trace:\n" + trace[-800:]
    assert SANDBOX_REFUSED_PANE in seen["screen"], seen["screen"][-800:]
    # The pane's sentence is chosen before anything else is asked of the refused sandbox:
    # the checkpoint's one refused start is the only one in the whole session's trace.
    # (A wait box is not required: once nothing more is started after the refusal,
    # the checkpoint ends before the box's delay.)
    ui = _trace_text(tmp_path / "ui-trace.txt")
    assert ui.count(UNSTARTED_TRACE) == 1, "the refused sandbox was started again:\n" + ui[-1200:]


# @scenario SC-ai-agent-99
def test_c_in_a_workspace_whose_copy_of_git_cannot_be_mounted_says_the_path_is_too_deep(tmp_path):
    """A commit whose hooks' copy has options past the page, started on a bubblewrap that refuses it, says why.

    The checkpoint reads git folder read-only (its copy does not fit and has a
    fall back), the commit has none and starts anyway; the wrapper is broken
    the way an old bubblewrap breaks on the options, and the pane says what
    to do.  Red when the note is not carried: the pane then says nothing of it.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    more = dict(WRAPPER_BROKEN)
    deep = _deep_tmpdir(tmp_path)
    more["TMPDIR"] = str(deep)
    more["XWPE_UI_TRACE"] = str(tmp_path / "ui-trace.txt")
    seen = {}

    def press_c(s, trace):
        _skip_unless_run_folder_is_deep(tmp_path / "ui-trace.txt", deep)
        _press_c(s)
        _end_of_commit(s, trace)
        seen["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        seen["pane"] = " ".join(" ".join(strip_row_mark(r) for r in read_pane(s)).split())

    _session(tmp_path, ws, RUN_EDIT, press_c, more=more)
    ui = _trace_text(tmp_path / "ui-trace.txt")
    sentence = " ".join(PATH_TOO_DEEP_PANE)       # the pane wraps the sentence: it is read across its rows
    assert sentence in seen["pane"], seen["screen"][-1200:]
    assert PATH_TOO_DEEP_TRACE in ui, "no note in the trace:\n" + ui[-800:]
