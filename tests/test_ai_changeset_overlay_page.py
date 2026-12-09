"""AI assistant -- the git folder is shown read-only when its overlay cannot be mounted.

The checkpoint and the review read the git folder through a private layer
(an overlay).  The system takes the options of one mount in one page (4096
bytes), and the options carry the git folder's path and the paths of both
layers, so a deep workspace or a deep temporary folder makes a mount the
system refuses.  The editor decides beforehand: when the options would not fit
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
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_box_keys, wait_until
from gui_owner import REVIEW_SETTLED
from test_ai_changeset import (_ai_build, _git, _git_commit, _trace_text, _messages_rows,
                               TWENTY, CHANGED_LINE, WIDE_COLS, WIDE_ROWS)
from test_ai_changeset_scope import _edit_reply

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git"),
    needs("fact:namespaces"),
]

# Two layer paths of this length each, with the git folder's own, pass the page.
DEEP_TMPDIR_BYTES = 2300
FOLDER_NAME_BYTES = 200
OVERLAY_LONG_TRACE = "contain overlay too long, shown read-only"


def _drive_deep_tmp(tmp_path, workdir, reply):
    """Run the mock assistant in `workdir` with a deep TMPDIR; return (review rows, assistant trace, editor trace)."""
    base = tmp_path.parent / (tmp_path.name + ".deep")
    base.mkdir()
    deep = deep_folder.at_least(base, DEEP_TMPDIR_BYTES, component=FOLDER_NAME_BYTES)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    ui_trace = tmp_path.parent / (tmp_path.name + ".ui")
    env = {
        "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(state), "TMPDIR": str(deep), "XWPE_UI_TRACE": str(ui_trace),
    }
    with WpeSession(str(workdir), TWENTY, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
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
