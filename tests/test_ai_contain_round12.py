"""New dot paths are review rows, and a name the run chose is a row.

The rows of this file:

- a dot file or folder the run CREATES (.envrc, a workflow, a hook folder) is
  a row with its tool's mark, and `r` takes it away;
- a name that only looks like one of the editor's own (.ai-hook-<n>,
  .xwpe-ai-session) is a row when the run made it (the editor hides only what
  it made itself, see test_ai_contain_round13.py).

(The rows of a commit a hook refuses are in test_ai_contain_round13.py: the
hooks run in a private copy.)

A row asserts on the HOST's git or the disk afterwards, never on the screen
alone.
"""
import pytest
from host_tools import needs
from contain_support import must_have_sandbox
from test_ai_changeset import _ai_build
from test_ai_contain_git_escapes import _repo
from test_ai_contain_round10 import _printf
from test_ai_contain_round11 import _review_then

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]


WORKSPACE_MODES = ["git", "snapshot"]   # the checkpoint of a repository, and of a folder git does not own


def _workspace(tmp_path, mode):
    """A workspace of @mode: a repository, or a plain folder (the walk reads it whole)."""
    ws = tmp_path / "ws"
    if mode == "git":
        _repo(ws)
    else:
        ws.mkdir()
    return ws


def _created_dot(tmp_path, ws, rel, text):
    """Run a command that creates @rel; return (rows of the review, the trace) after r."""
    cmd = "mkdir -p %s && %s && echo ok" % (rel.rsplit("/", 1)[0] if "/" in rel else ".", _printf(rel, text))
    return _review_then(tmp_path, ws, cmd, key="r")


def _row_of(rows, name):
    for r in rows:
        if name in r:
            return r
    return ""


# @scenario SC-ai-contain-r12-dot-new
@pytest.mark.parametrize("rel,mark", [(".newrc", None), (".envrc", "shell runs"),
                                      (".github/workflows/x.yml", "CI runs"),
                                      (".husky/pre-commit", "git runs")])
@pytest.mark.parametrize("mode", WORKSPACE_MODES)
def test_a_new_dot_file_is_a_row_with_its_mark_and_r_takes_it_away(tmp_path, rel, mark, mode):
    ws = _workspace(tmp_path, mode)
    rows, _trace = _created_dot(tmp_path, ws, rel, "echo planted\n")
    row = _row_of(rows, rel.rsplit("/", 1)[-1])
    assert row, "the new %s has no review row:\n%s" % (rel, "\n".join(rows))
    if mark:
        assert "[%s]" % mark in row, "the row of %s has no [%s]:\n%s" % (rel, mark, "\n".join(rows))
    assert not (ws / rel).exists(), "r left the new %s as the run wrote it" % rel


# @scenario SC-ai-contain-r12-dot-new-folder
@pytest.mark.parametrize("mode", WORKSPACE_MODES)
def test_a_new_dot_folder_with_a_hook_is_a_row_and_r_takes_the_folder_away(tmp_path, mode):
    ws = _workspace(tmp_path, mode)
    cmd = "mkdir -p .husky && %s && %s && echo ok" % (_printf(".husky/pre-commit", "echo hook\n"),
                                                      _printf(".husky/_helper", "echo help\n"))
    rows, _trace = _review_then(tmp_path, ws, cmd, key="r")
    assert _row_of(rows, "pre-commit"), "the new hook has no review row:\n" + "\n".join(rows)
    assert _row_of(rows, "_helper"), "the new helper has no review row:\n" + "\n".join(rows)
    assert not (ws / ".husky" / "pre-commit").exists(), "r left the new hook"
    assert not (ws / ".husky" / "_helper").exists(), "r left the new helper"


# @scenario SC-ai-contain-r12-own-names
@pytest.mark.parametrize("mode", WORKSPACE_MODES)
def test_names_that_only_look_like_the_editors_own_are_rows(tmp_path, mode):
    ws = _workspace(tmp_path, mode)
    cmd = "%s && %s && echo ok" % (_printf(".ai-hook-1-1", "x\n"), _printf(".xwpe-ai-session", "x\n"))
    rows, _trace = _review_then(tmp_path, ws, cmd)
    assert _row_of(rows, ".ai-hook-"), "a name the run chose is no row:\n" + "\n".join(rows)
    assert _row_of(rows, ".xwpe-ai-session"), "a name the run chose is no row:\n" + "\n".join(rows)

