"""A formatter that refuses `c` leaves fixes the user can apply or decline.

Applying fixes changes the project but makes no commit.  The review is built again from the fixed
files, so another `c` reviews and commits those same bytes.  Declining them changes no project file.
"""
import os
import signal

import pytest
from host_tools import needs
from wpe_driver import (ALT, WpeSession, expect_until, wait_box_keys, wait_until, arm_the_open_question,
                        wait_question_readable)
from gui_owner import HOOKS_BOX, TEST_SEAMS_GUARD_VAR, box_open_line, box_settled
from build_config import requires
from test_ai_changeset import ORIG, _trace_text
from test_ai_contain_round13 import _hooks, _show, _head
from test_ai_contain_d185 import _journal_folder
from test_ai_contain_d185_hooks import HANG

HANG_BODY = HANG.split("\n", 1)[1]    # the hanging hook's body, after its #! line
from test_ai_contain_d185_commit import (
    RUN_EDIT, RUN_TWO, _env, _open_review, _session, _press_c, _end_of_commit, _review_again,
)
from test_ai_contain_d185_commit_fixes import _flat

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ESC = "\033"
REFUSED_SETTLED = "box review-hook-apply settled"
REFUSING_FORMATTER = """#!/bin/sh
if grep -q '^int  x ;$' t.c; then exit 0; fi
printf 'int  x ;\\n' > t.c
echo FORMATTER-REFUSED
exit 1
"""
REFUSING_TWO = """#!/bin/sh
printf 'int  x ;\\n' > t.c
printf 'int  u2 ;\\n' > u.c
echo FORMATTER-REFUSED
exit 1
"""


def _refusing_repo(tmp_path):
    """A repository whose formatter fixes t.c once, refusing until the fixed bytes are reviewed."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": REFUSING_FORMATTER})
    return ws, _head(ws, tmp_path)


# @scenario SC-ai-contain-d186-refused-apply
def test_d186_refused_formatter_fixes_are_shown_and_applied_without_commit(tmp_path):
    """The refusal shows the output and diff; `a` applies the fix, rebuilds the review, and does not commit."""
    ws, before = _refusing_repo(tmp_path)
    seen = {}

    def steps(s, trace):
        _press_c(s, "formatted change")
        assert wait_until(s, lambda: REFUSED_SETTLED in _trace_text(trace), 60,
                          what="the refused formatter's fixes"), _trace_text(trace)[-600:]
        s._drain(0.6)
        seen["question"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)
        seen["after_apply"] = _flat("\n".join(r.rstrip() for r in s.display(drain=0)))
        assert _head(ws, tmp_path) == before, "applying the hook's fix made a commit"
        assert (ws / "t.c").read_text() == "int  x ;\n"
        _press_c(s, "formatted change")
        _end_of_commit(s, trace, count=2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    question = _flat(seen["question"])
    assert "FORMATTER-REFUSED" in question, seen["question"]
    assert "-int x;" in seen["question"] and "+int  x ;" in seen["question"], seen["question"]
    assert " a apply all  f each  Esc nothing " in seen["question"], seen["question"]
    assert "[AI] applied 1 of the hooks' fixes. Not committed: press c again." in seen["after_apply"], seen["after_apply"]
    assert _show(ws, tmp_path, "HEAD:t.c") == "int  x ;\n", trace[-600:]


# @scenario SC-ai-contain-d186-refused-esc
def test_d186_esc_keeps_the_project_unchanged(tmp_path):
    """Esc declines the formatter's fix: no file and no commit changes, and the review comes back."""
    ws, before = _refusing_repo(tmp_path)

    def steps(s, trace):
        _press_c(s, "formatted change")
        assert wait_until(s, lambda: REFUSED_SETTLED in _trace_text(trace), 60,
                          what="the refused formatter's fixes"), _trace_text(trace)[-600:]
        s._drain(0.6)
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before, trace[-600:]
    assert (ws / "t.c").read_text() == "int x;\n"
    assert "[AI] the hooks' fixes were not applied" in _flat(shown), shown


# @scenario SC-ai-contain-d186-refused-each
def test_d186_apply_each_applies_only_the_files_answered_yes(tmp_path):
    """`f`, then yes and no, applies one fix without a commit and rebuilds the review."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": REFUSING_TWO})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, REFUSED_SETTLED, 60)
        s.key("f", delay=1.0)
        wait_box_keys(s, trace, box_settled("review-hook-each"), 30)
        s.key("y", delay=1.0)
        wait_box_keys(s, trace, box_settled("review-hook-each"), 30, count=2)
        s.key("n", delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_TWO, steps)
    assert (ws / "t.c").read_text() == "int  x ;\n", trace[-600:]
    assert (ws / "u.c").read_text() == "int u2;\n", trace[-600:]
    assert _head(ws, tmp_path) == before
    assert "[AI] applied 1 of the hooks' fixes. Not committed: press c again." in _flat(shown), shown


# @scenario SC-ai-contain-d186-refused-write-failure
def test_d186_a_write_failure_puts_everything_back(tmp_path):
    """A failure at the second write restores the first file and leaves HEAD alone."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": REFUSING_TWO})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        assert wait_until(s, lambda: REFUSED_SETTLED in _trace_text(trace), 60,
                          what="the refused fixes"), _trace_text(trace)[-600:]
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_TWO, steps, {"XWPE_TEST_FAULT": "apply-write-fail:2"})
    assert (ws / "t.c").read_text() == "int x;\n", trace[-600:]
    assert (ws / "u.c").read_text() == "int u2;\n", trace[-600:]
    assert _head(ws, tmp_path) == before
    assert "applied 2 of the hooks' fixes" not in shown, shown


# @scenario SC-ai-contain-d186-refused-stopped
def test_d186_a_stopped_hook_offers_no_fixes(tmp_path):
    """Stopping a hook leaves its private changes unoffered and the project untouched."""
    ws = tmp_path / "ws"
    # The hook makes its change, then hangs as the D185 rows' hanging hook does
    # (the sandbox cannot reach the program gate, so that row's counted wait is reused).
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\n" + HANG_BODY})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        expect_until(s, lambda: box_open_line(HOOKS_BOX) in _trace_text(trace), 60, "the running hook")
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "changeset hooks stopped" in trace, trace[-600:]
    assert "review-hook-apply" not in trace, trace[-600:]
    assert (ws / "t.c").read_text() == "int x;\n"
    assert _head(ws, tmp_path) == before
    assert "you stopped your hooks: not committed" in shown, shown


# @scenario SC-ai-contain-d186-refused-index-only
def test_d186_an_index_only_change_is_not_offered(tmp_path):
    """A private index mode change without new file bytes stays output-only."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\ngit update-index --chmod=+x t.c\necho INDEX-ONLY\nexit 1\n"})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, box_settled("review-hook-output"), 60)
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "review-hook-apply" not in trace, trace[-600:]
    assert "INDEX-ONLY" in shown, shown
    assert _head(ws, tmp_path) == before
    assert (ws / "t.c").read_text() == "int x;\n"


# @scenario SC-ai-contain-d186-refused-no-w-message
def test_d186_there_is_no_w_and_no_message_item(tmp_path):
    """A refused commit-msg change offers only file fixes; `w` is not an answer."""
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nif grep -q '^int  x ;$' t.c; then exit 0; fi\nprintf 'int  x ;\\n' > t.c\nprintf '\\nSigned-off-by: Hook <hook@t>\\n' >> \"$1\"\necho REFUSED-MESSAGE\nexit 1\n"
    _hooks(ws, {"commit-msg": hook})
    before = _head(ws, tmp_path)
    seen = {}

    def steps(s, trace):
        _press_c(s, "my words")
        assert wait_until(s, lambda: REFUSED_SETTLED in _trace_text(trace), 60,
                          what="the refused fixes"), _trace_text(trace)[-600:]
        s._drain(0.6)
        seen["question"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        s.key("w", delay=1.0)
        assert "changeset commit end" not in _trace_text(trace), "w answered the refused question"
        arm_the_open_question(s)                  # the `w` was no answer: a letter that means nothing unarms it
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)
        _review_again(s, trace, 2)
        assert _head(ws, tmp_path) == before
        _press_c(s)
        _end_of_commit(s, trace, count=2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "Signed-off-by" not in seen["question"], seen["question"]
    assert " w " not in seen["question"], seen["question"]
    assert "review-hook-message" not in trace, trace[-600:]
    assert _show(ws, tmp_path, "HEAD:t.c") == "int  x ;\n"
    committed = _show(ws, tmp_path, "HEAD")
    assert "my words" in committed, committed
    assert "Signed-off-by" not in committed, committed


def _apply_journals(tmp_path):
    """Names of apply journals in this row's isolated state."""
    try:
        return sorted(n for n in os.listdir(str(_journal_folder(tmp_path))) if n.startswith("apply-"))
    except OSError:
        return []


# @scenario SC-ai-contain-d186-refused-kill-done
def test_d186_a_kill_after_the_last_write_keeps_the_fixes(tmp_path):
    """The `done` journal survives a kill and replay removes it without undoing the fixes."""
    ws, before = _refusing_repo(tmp_path)
    env, trace = _env(tmp_path, RUN_EDIT, {"XWPE_TEST_APPLY_HOLD": "done"})
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        assert wait_until(s, lambda: REFUSED_SETTLED in _trace_text(trace), 60,
                          what="the refused fixes"), _trace_text(trace)[-600:]
        s.key("a", delay=1.0)
        expect_until(s, lambda: "apply hold done" in _trace_text(trace), 60, "the completed writes")
        s.kill_editor()
        expect_until(s, lambda: s.exit_code() is not None, 20, "the editor to end")
    assert (ws / "t.c").read_text() == "int  x ;\n"
    assert _head(ws, tmp_path) == before
    assert _apply_journals(tmp_path), "the completed apply has no journal to finish"

    env, trace = _env(tmp_path, RUN_EDIT)
    env["XWPE_AI_TRACE"] = str(tmp_path / "trace2.txt")
    trace = tmp_path / "trace2.txt"
    with WpeSession(str(ws), ORIG, filename="z.c", env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        expect_until(s, lambda: not _apply_journals(tmp_path), 40, "the done journal to be finished")
        s._drain(0.8)
    assert (ws / "t.c").read_text() == "int  x ;\n", _trace_text(trace)[-600:]
    assert _head(ws, tmp_path) == before
    assert not _apply_journals(tmp_path)


# @scenario SC-test-seams-02
def test_d186_a_stray_apply_hold_word_without_the_guard_does_not_hold_the_apply(tmp_path):
    """XWPE_TEST_APPLY_HOLD=done left in a shell, with no test guard, lets the apply end as ever.

    Red when the editor reads the hold outside a test run: it waits for ever after the last write
    ("apply hold done" in the trace) and the apply never ends.
    """
    ws, before = _refusing_repo(tmp_path)

    def steps(s, trace):
        _press_c(s, "formatted change")
        assert wait_until(s, lambda: REFUSED_SETTLED in _trace_text(trace), 60,
                          what="the refused formatter's fixes"), _trace_text(trace)[-600:]
        wait_question_readable(s, trace)    # no seam guard here: the question keeps its second
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    # Without the guard the row's folder is not told to be a project: the editor holds a home as it does for
    # a user, so the home is a folder of its own beside the project, as a user's is.
    (tmp_path / "userhome").mkdir()
    stray = {"XWPE_TEST_APPLY_HOLD": "done", TEST_SEAMS_GUARD_VAR: None, "HOME": str(tmp_path / "userhome")}
    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps, stray)
    assert "apply hold done" not in trace, trace[-600:]
    assert (ws / "t.c").read_text() == "int  x ;\n", trace[-600:]
    assert _head(ws, tmp_path) == before
    assert not _apply_journals(tmp_path), trace[-600:]
