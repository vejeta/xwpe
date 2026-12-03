"""The review marks the files your own tools run, lists them first and counts them.

The sandbox protects the system and git's own folders.  A file of the project
that one of the user's tools runs later (a Makefile, a CI file, a script) is a
file the assistant may write like any other, so the review of the run is where
it is seen: its row carries the tool that runs it, marked rows come before the
others, and one line says how many there are.  Nothing is asked or blocked.
"""
import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until
from test_ai_changeset import (_ai_build, _git_repo, _messages_rows, _trace_text, _wait_trace_drained,
                               ORIG)

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git"),
]

WIDE_COLS = 160
WIDE_ROWS = 40


def _run_writing(tmp_path, files):
    """Run an agent that writes each of @files (name, text) in order and ends;
    returns the Messages rows of the review."""
    _git_repo(tmp_path)
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    state = tmp_path.parent / (tmp_path.name + ".state")
    turns = ["TOOL write_file %s\n%s@@END" % (tmp_path / name, text) for name, text in files]
    reply = "@@TURN@@".join(turns + ["DONE wrote them"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace), "XDG_STATE_HOME": str(state)}
    with WpeSession(str(tmp_path), ORIG, env_extra=env, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("write them")
        s.key("\r", delay=1.0)
        assert _wait_trace_drained(s, trace, "changeset n=", 60), \
            "the review never opened:\n" + _trace_text(trace)
        wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                   what="the Messages window of the review")
        rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        s.key("a", delay=0.8)
    return rows


def _index_of(rows, needle):
    for i, r in enumerate(rows):
        if needle in r:
            return i
    return -1


# @scenario SC-ai-contain-r5-marks
def test_the_review_marks_lists_first_and_counts_the_files_your_tools_run(tmp_path):
    """R4: a notes file, a Makefile and a script that is executable (written
    through the tool: not executable, but starting with #!).  The notes file
    is written first; the review shows the two files a tool runs before it."""
    rows = _run_writing(tmp_path, [("notes.txt", "hello\n"), ("Makefile", "all:\n\ttrue\n"),
                                   ("run.sh", "#!/bin/sh\ntrue\n")])
    text = "\n".join(rows)
    notes, make, script = (_index_of(rows, "notes.txt:"), _index_of(rows, "Makefile:"),
                           _index_of(rows, "run.sh:"))
    assert min(notes, make, script) >= 0, "a row is missing:\n" + text
    assert "[make runs]" in rows[make], "the Makefile row has no mark:\n" + text
    assert "[runs]" in rows[script], "the script row has no mark:\n" + text
    assert "[" not in rows[notes].split(": ", 1)[1].split("[AI]")[0], "the notes row has a mark:\n" + text
    assert make < notes and script < notes, "marked rows do not come first:\n" + text
    assert _index_of(rows, "2 of 3 changed files are run by your tools (make 1, runs 1)") >= 0, \
        "the summary line is missing:\n" + text


# @scenario SC-ai-contain-r5-marks-none
def test_a_review_with_no_file_your_tools_run_has_no_summary_line(tmp_path):
    rows = _run_writing(tmp_path, [("notes.txt", "hello\n")])
    assert _index_of(rows, "run by your tools") < 0, "a summary line for no marked file:\n" + "\n".join(rows)
