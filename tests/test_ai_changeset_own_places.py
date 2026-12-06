"""The editor's own folders inside a project are never the run's change.

The state folder holds the editor's sessions, the checkpoint's copies and the
approved start commands.  When the project holds it (a home folder inside the
project) and git ignores it, a file there that one of the user's tools runs
(a Makefile) is a file the review's record of ignored files would notice.  It
is the editor's bookkeeping, so the review leaves it out and lists only what
the run changed in the project.

Scenarios: SC-ai-agent-59.
"""
import subprocess

import pytest
from host_tools import needs
from wpe_driver import ALT, WpeSession, wait_trace
from test_ai_changeset import ORIG, _git_repo, _trace_text
from test_ai_changeset_bounds import (_ai_build, _messages, _screen, _start_agent, _trace_path,
                                      _env)

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git"),
]

TEN_LINES = "".join("int line%d;\n" % i for i in range(10))
STATE_REL = ".local/state/xwpe"
MARKED_NAME = "Makefile"           # a name another tool runs (we_runmark.c)


def _git(tmp_path, *args):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", *args],
                   cwd=tmp_path, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _ignored_state_with_a_marked_file(tmp_path):
    """A repository whose ignore file hides the state folder, holding a Makefile.
    Returns the Makefile's path."""
    _git_repo(tmp_path)
    (tmp_path / ".gitignore").write_text(".local/\n")
    _git(tmp_path, "add", ".gitignore")
    _git(tmp_path, "commit", "-qm", "ignore the state folder")
    marked = tmp_path / STATE_REL / MARKED_NAME
    marked.parent.mkdir(parents=True)
    marked.write_text("all:\n")
    return marked


# @scenario SC-ai-agent-59
def test_a_file_a_tool_runs_below_the_editors_ignored_state_folder_is_not_a_change(tmp_path):
    """The run appends to a Makefile in the state folder (uncontained, so the
    command can write it) and rewrites t.c.  Git ignores the state folder; the
    editor's record of ignored files that tools run walks it, and must not note
    what lies below a folder of the editor's own.  The review lists t.c alone."""
    marked = _ignored_state_with_a_marked_file(tmp_path)
    t = tmp_path / "t.c"
    trace = _trace_path(tmp_path)
    reply = ("TOOL run_command echo more >> %s@@TURN@@"
             "TOOL write_file %s\n%s@@END@@TURN@@DONE changed both" % (marked, t, TEN_LINES))
    env = _env(tmp_path, reply)
    del env["XDG_STATE_HOME"]                       # the state folder is below HOME, inside the project
    env["XWPE_AI_CONTAIN_FORCE"] = "none"
    with WpeSession(str(tmp_path), ORIG, env_extra=env, cols=160, rows=40) as s:
        _start_agent(s, "change both")
        assert wait_trace(s, trace, "changeset n=", 90), "the review never opened:\n" + _trace_text(trace)
        s._drain(1.0)
        review = _screen(s)
        s.key("a", delay=0.8)
    txt = _trace_text(trace)
    rows = [r for r in _messages(review) if ": [AI]" in r]
    assert "agent containment=UNCONTAINED" in txt, "the command was held, so it could not write:\n" + txt
    assert "more" in marked.read_text(), "the command did not write the file:\n" + txt
    assert "changeset n=1" in txt, "a file below the state folder was counted:\n" + txt
    assert rows and all(r.startswith("t.c:") for r in rows), "a row names something but t.c:\n" + "\n".join(rows)
