"""A file the user hid from git is never clean (design 3.4): the editor decides "clean" without trusting a bit of the index.

z4: a hook clears assume-unchanged / skip-worktree in its own copy and appends a line; the user's hidden
local edit is not committed.  z1: the bit hides the hook's change in the copy too, so it is not offered.  z2:
five odd names (quotes, command substitution, a leading dash, a semicolon) are one shell word each and run
nothing, and a clean unlisted file is applied by its own y.

Red on d0d9ff1 (measured by the verifier): z4, both bits.  Green there: z1, z2.
"""
import os

import pytest
from host_tools import needs
from wpe_driver import wait_until
from contain_support import must_have_sandbox
from test_ai_changeset import _ai_build, _trace_text
from test_ai_contain_git_escapes import _git
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import RUN_EDIT, _out, _session, _press_c
from test_ai_contain_d185_box_fixes import _each_yes_all
from test_ai_contain_d185_box import _hook_session

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]

LOCAL = "int u;\nchar *token = \"LOCAL-SECRET\";\n"


# ---- z1: the index bit hides the hook's change in the copy too -------------------------------------
# @scenario SC-ai-contain-d185-t-z1
@pytest.mark.parametrize("bit", ["--assume-unchanged", "--skip-worktree"])
def test_z1_local_edits_hidden_by_an_index_bit_are_not_committed(tmp_path, bit):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int hook;\\n' >> u.c\ngit add t.c\n"
    _hooks(ws, {"pre-commit": hook})
    (ws / "u.c").write_text(LOCAL)
    _git(ws, "update-index", bit, "u.c")
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 1))
    committed = _out(ws, tmp_path, "show", "HEAD:u.c")
    assert "LOCAL-SECRET" not in committed, "the user's hidden local edit was committed:\n" + committed + trace[-600:]


# ---- z4: a hook clears the bit in its copy; the editor's clean check still trusts the user's index ----
# @scenario SC-ai-contain-d185-t-z4
@pytest.mark.parametrize("bit", ["--assume-unchanged", "--skip-worktree"])
def test_z4_a_hook_that_clears_the_bit_in_its_copy_does_not_commit_the_hidden_edit(tmp_path, bit):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\ngit update-index --no%s u.c\nprintf 'int hook;\\n' >> u.c\n" % bit[1:]
    _hooks(ws, {"post-commit": hook})
    (ws / "u.c").write_text(LOCAL)
    _git(ws, "update-index", bit, "u.c")
    head = _head(ws, tmp_path)
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 1))
    committed = _out(ws, tmp_path, "show", "HEAD:u.c") if _head(ws, tmp_path) != head else ""
    assert "LOCAL-SECRET" not in committed, "the user's hidden local edit was committed:\n" + committed + trace[-600:]


# ---- z2: the clean check's path is a shell word -------------------------------------------------------
NAMES = ["a'b $(touch PWNED) `touch PWNED2` x.c", "-n.c", "--literal.c", "sp ace;touch PWNED3.c", "plain.c"]  # gnu-ok: file names that must never run, not commands the row runs


# @scenario SC-ai-contain-d185-t-z2
@pytest.mark.parametrize("name", NAMES, ids=["quote-subst", "dash", "ddash", "semicolon", "plain"])
def test_z2_an_odd_unlisted_name_is_judged_and_runs_nothing(tmp_path, name):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int hook;\\n' >> \"$NAME\"\ngit add t.c\n"
    escaped = name.replace("\\", "\\\\").replace('"', '\\"').replace("$", "\\$").replace("`", "\\`")
    _hooks(ws, {"pre-commit": hook.replace("$NAME", escaped)})
    (ws / name).write_text("int odd;\n")
    _git(ws, "add", "--", name)
    _git(ws, "-c", "core.hooksPath=/dev/null", "commit", "-q", "-m", "odd")   # the test's own commit runs no hook
    seen = {}

    def steps(s, tr):
        _press_c(s)
        assert wait_until(s, lambda: "box review-hook-apply settled" in _trace_text(tr), 60, what="q")
        seen["disk_at_question"] = (ws / name).read_text()
        s._drain(0.6)
        _each_yes_all(s, tr, 2)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert seen["disk_at_question"] == "int odd;\n", "the hook wrote the user's real file: %r" % seen["disk_at_question"]
    for marker in ("PWNED", "PWNED2", "PWNED3.c"):
        assert not os.path.lexists(str(ws / marker)), "a shell word of the name ran: " + marker
    assert _out(ws, tmp_path, "show", "HEAD:" + name) == "int odd;\nint hook;\n", \
        "the clean unlisted file was not applied by its own y:\n" + shown[-800:]
