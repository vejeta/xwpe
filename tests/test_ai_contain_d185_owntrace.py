"""The editor's own trace file is never a change of the user's hooks.

With XWPE_AI_TRACE (or XWPE_UI_TRACE) set to a file inside the workspace, the editor appends to it while the
hooks run, so the hooks' copy holds it too.  The review of the hooks' changes lists what the hooks changed, and
a file only the editor writes is not one: the question names the formatter's file alone, and `a` applies it
at once, without asking for the whole list.

The row asserts on the HOST (the trace file is not committed or reported, the formatted file is committed).
"""
import pytest
from host_tools import needs
from wpe_driver import WpeSession
from contain_support import must_have_sandbox
from test_ai_changeset import _ai_build, _trace_text, ORIG
from test_ai_contain_round13 import _hooks
from test_ai_contain_d185_commit import _env, _open_review, _press_c, _end_of_commit, RUN_EDIT, FORMAT_T
from test_ai_contain_d185_apply import _answer_the_question, KEY_APPLY, FORMATTED_T

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]

TRACE_NAME = "ai.trace"
OWN_ROW_WORDS = "not in the review"        # the line the review gives a path only the hooks' copy holds


def _run(tmp_path, ws, trace_var):
    """Run the hooks with the trace of @trace_var inside @ws; (the whole screen at the question, the trace)."""
    env, _unused = _env(tmp_path, RUN_EDIT)
    trace = ws / TRACE_NAME
    env.pop("XWPE_AI_TRACE")
    env[trace_var] = TRACE_NAME                # relative: the editor starts in @ws, as the X11 and Wayland rows do
    seen = {}
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        seen["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        _end_of_commit(s, trace)
    return seen["screen"], _trace_text(trace)


# @scenario SC-ai-contain-d185-own-trace
def test_the_trace_file_in_the_workspace_is_no_hook_change(tmp_path):
    """The review of the hooks' changes holds the formatter's file, and not the editor's trace file."""
    ws = tmp_path / "ws"
    # the hook's copy of the folder holds the trace file at its place; the hook writes to it, as the editor does
    # while the hooks run, so the copy and the real file differ the way they do when the trace grows meanwhile
    _hooks(ws, {"pre-commit": FORMAT_T + "echo more >> %s\n" % TRACE_NAME})
    screen, trace = _run(tmp_path, ws, "XWPE_AI_TRACE")
    assert OWN_ROW_WORDS not in screen, screen[-900:]
    assert TRACE_NAME not in screen, screen[-900:]
    assert "changeset commit applied hook changes n=1" in trace, trace[-600:]
    assert (ws / "t.c").read_text() == FORMATTED_T
