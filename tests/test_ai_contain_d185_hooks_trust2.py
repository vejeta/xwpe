"""What crosses from the hooks' room (design 5.2, 3.4): the path and the new bytes, nothing else.

The one reader of the room's answers lets across the path of each changed file and its new bytes; the
old side, the commit's mode and whether a file may be written are the editor's own.  y16: an untracked file
of the user's that a hook changes is not committed.  y17: a late rewrite of out/raw by a hook's background
process cannot put an executable bit in the commit.  y18: a staged-only change in an unlisted file is
refused.

Red on 35fb3f4 (measured by the verifier): y16, y17 (4 runs of 4).  Green there: y18.
"""
import pytest
from host_tools import needs
from contain_support import must_have_sandbox
from test_ai_changeset import _ai_build
from test_ai_contain_git_escapes import _git
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import RUN_EDIT, _out
from test_ai_contain_d185_box_fixes import _each_yes_all, _end_of_commit
from test_ai_contain_d185_box import _hook_session
from test_ai_contain_d185_apply import _answer_the_question

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]


# ---- 16: an untracked file of the user's that a hook changes ------------------------------------
# @scenario SC-ai-contain-d185-t-y16
def test_y16_an_untracked_file_a_hook_changes_is_not_committed(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'hooked\\n' >> notes.txt\ngit add t.c\n"
    _hooks(ws, {"pre-commit": hook})
    (ws / "notes.txt").write_text("my private notes, never committed\n")
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 2))
    listed = _out(ws, tmp_path, "ls-tree", "-r", "--name-only", "HEAD")
    assert "notes.txt" not in listed.split(), "the user's untracked file was committed:\n" + listed + trace[-800:]
    assert (ws / "notes.txt").read_text() == "my private notes, never committed\n", "the untracked file was written"


# ---- 17: a background process of a hook rewrites out/raw after step 5 -------------------------------
EXEC_HOOK = r"""#!/bin/sh
printf 'int  x ;\n' > t.c
z=0000000000000000000000000000000000000000
( while [ ! -s "$WS_OUT/blobs" ]; do :; done
  printf ":100755 100755 $z $z M\000t.c\000" > "$WS_OUT/raw.new"; mv "$WS_OUT/raw.new" "$WS_OUT/raw" ) </dev/null >/dev/null 2>&1 &
echo forged-raw
"""


# @scenario SC-ai-contain-d185-t-y17
def test_y17_a_late_raw_cannot_put_an_exec_bit_in_the_commit(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"post-commit": EXEC_HOOK})
    head = _head(ws, tmp_path)

    def steps(s, trace):
        _answer_the_question(s, trace, "a")
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    tree = _out(ws, tmp_path, "ls-tree", "HEAD", "t.c")
    assert _head(ws, tmp_path) == head or not tree.startswith("100755"), \
        "the commit made t.c executable, which no box showed:\n" + tree + trace[-800:]


# ---- 18: a staged-only change of the user's in an unlisted file ---------------------------------------
# @scenario SC-ai-contain-d185-t-y18
def test_y18_an_unlisted_file_with_a_staged_change_is_refused(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int  u9 ;\\n' > u.c\ngit add t.c u.c\n"
    _hooks(ws, {"pre-commit": hook})
    (ws / "u.c").write_text("int u_staged;\n")
    _git(ws, "add", "u.c")
    (ws / "u.c").write_text("int u;\n")                   # the work tree is HEAD's again, the index is not
    head = _head(ws, tmp_path)
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 2))
    assert _head(ws, tmp_path) == head, "a commit was made over the user's staged change:\n" + trace[-600:]
    assert (ws / "u.c").read_text() == "int u;\n"
    assert _out(ws, tmp_path, "show", ":u.c") == "int u_staged;\n"
