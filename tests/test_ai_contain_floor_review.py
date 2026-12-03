"""What the step without bubblewrap leaves writable is covered by the review.

A command that runs without bubblewrap may rewrite a file at the workspace's
top (the folder is opened up entry by entry, see the floor rows): a file the
editor itself runs later, such as `xwperc`, is one of them.  The review of the
run is where the user sees it, with the same mark the edit tool's own write of
that file gets: the list of such files is we_runmark.c's, not a second one.
"""
import subprocess

import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until
from test_ai_changeset import (_ai_build, _messages_rows, _trace_text, _wait_trace_drained, ORIG)

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git"),
]

WIDE_COLS = 160
WIDE_ROWS = 40
RUN_REVIEW_S = 60


def _repo_with(tmp_path, name, text):
    def g(*a):
        subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", *a],
                       cwd=tmp_path, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    g("init", "-q")
    (tmp_path / "t.c").write_text(ORIG)
    (tmp_path / name).write_text(text)
    g("add", "t.c", name)
    g("commit", "-q", "-m", "seed")


def _review_rows_after_a_contained_write(tmp_path, name, old_text):
    """Run a command without bubblewrap that rewrites @name at the workspace's top; the review's rows."""
    _repo_with(tmp_path, name, old_text)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    home = tmp_path.parent / (tmp_path.name + ".home")
    home.mkdir()
    reply = "@@TURN@@".join(["TOOL run_command (printf 'new\\n' > %s)" % name, "DONE wrote it"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state),
           "XWPE_AI_CONTAIN_FORCE": "no-bwrap", "HOME": str(home)}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("write it")
        s.key("\r", delay=1.0)
        assert _wait_trace_drained(s, trace, "changeset n=", RUN_REVIEW_S), \
            "the review never opened:\n" + _trace_text(trace) + "\n".join(s.display(drain=0))
        wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                   what="the Messages window of the review")
        rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        s.key("a", delay=0.8)
    return rows


# @scenario SC-ai-contain-floor-review-mark
def test_a_contained_write_to_a_file_your_tools_run_is_marked_by_the_review(tmp_path):
    """The file is one the edit tool asks about too (the table's `ask` entries, with xwperc): the same
    list, so the mark a contained write gets is the mark the edit tool's own write of it would get.
    (xwperc itself is not used: a workspace's xwperc is read when the editor starts.)"""
    name = ".pre-commit-config.yaml"
    rows = _review_rows_after_a_contained_write(tmp_path, name, "repos: []\n")
    text = "\n".join(rows)
    marked = [r for r in rows if name + ":" in r]
    assert marked, "the contained write is not in the review:\n" + text
    assert "[git runs]" in marked[0], "the file a tool runs has no mark in the review:\n" + text
