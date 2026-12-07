"""Round 8 of the sandbox's pass P2: the owners behind the round-4 findings.

Each row runs commands through the assistant's pane (inside the sandbox),
lets the review open, and asserts on the HOST: what the editor's own git ran,
what landed in the git folder, what the review lists.

E1 (W1): a git planted on a workspace PATH entry is never run by the editor.
E2 (W2): a filter that reaches code the run changed does not write into the
git folder, from any git the editor runs.
E4: the review's list is never taken through a filter.
G36 (W3): an index git reads and the watch must read (null trailer).
R6 (W4): the hash record sees a change past its content cap.
R7 (W5): an attributes file in a dependency folder is noted.
G12 (W6): the two refusal lines and the model's hint.
"""
import os
import shlex

import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until
from contain_support import GIT_MARK, run_commands
from gui_owner import review_opened
from test_ai_changeset import (_ai_build, _messages_rows, _trace_text, _wait_trace_drained, ORIG)
from test_ai_contain_git_escapes import _git, _host, _repo, _run

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git", "fact:namespaces"),
]

WIDE_COLS = 160
WIDE_ROWS = 40
REAL_GIT = "/usr/bin/git"
FIVE_MIB = 5 * 1024 * 1024


def _printf(path, text):
    """The command that writes @text to @path (a printf %b line, no heredoc)."""
    return "printf %%b %s > %s" % (shlex.quote(text.replace("\\", "\\\\").replace("\n", "\\n")),
                                   shlex.quote(path))


def _wait_review(s, trace, until):
    """Wait for the review's answer, or for the trace line @until when a row names one.

    The default is the review's own answer (a list or the empty line): a bare
    "changeset" also matches the waiting box's line, written a second into a
    slow git, and the row would then end the editor under the review."""
    if until is not None:
        return _wait_trace_drained(s, trace, until, 60)
    return wait_until(s, lambda: review_opened(_trace_text(trace)), 60,
                      what="the review (a list or the empty line)")


def _review(tmp_path, ws, commands, env=None, until=None):
    """Run @commands (each its own tool turn, in @ws) and wait for the review's
    answer, or for the trace line @until; return (messages rows, trace text)."""
    trace = tmp_path / "trace.txt"
    turns = ["TOOL run_command %s" % c for c in commands]
    reply = "@@TURN@@".join(turns + ["DONE ran them"])
    extra = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
             "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
             "XDG_STATE_HOME": str(tmp_path / "state")}
    extra.update(env or {})
    rows = []
    with WpeSession(str(ws), ORIG, env_extra=extra, cols=WIDE_COLS, rows=WIDE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run them")
        s.key("\r", delay=1.0)
        _wait_review(s, trace, until)
        if "changeset n=" in _trace_text(trace):
            wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                       what="the Messages window of the review")
            rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        s.key("a", delay=0.8)
    return rows, _trace_text(trace)


# @scenario SC-ai-contain-r8-e1
def test_a_git_planted_on_a_workspace_path_entry_is_never_run_by_the_editor(tmp_path):
    """E1 (W1): the editor's PATH starts with <ws>/.venv/bin (an activated
    venv) and that folder already holds a git, a wrapper that logs inside the
    workspace and outside it.  The checkpoint, the review and the facts runs
    must use the real git: no log exists, whether the wrapper would have run in
    the sandbox or on the host, and the review is whole."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".venv" / "bin").mkdir(parents=True)
    outside = tmp_path / "outside"
    outside.mkdir()
    wrapper = ws / ".venv" / "bin" / "git"
    wrapper.write_text("#!/bin/sh\necho x >> %s/WSRAN\necho x >> %s/HOSTRAN\nexec %s \"$@\"\n"
                       % (ws, outside, REAL_GIT))
    wrapper.chmod(0o755)
    path = "%s:%s" % (ws / ".venv" / "bin", os.environ.get("PATH", "/usr/bin:/bin"))
    rows, trace = _review(tmp_path, ws, ["echo changed > out.txt"], env={"PATH": path})
    assert "changeset n=" in trace, "the review never opened:\n" + trace
    assert "checkpoint git ref=" in trace, "the checkpoint did not use git:\n" + trace
    assert not (ws / "WSRAN").exists(), "an editor git ran the wrapper in the workspace"
    assert not (outside / "HOSTRAN").exists(), "an editor git ran the wrapper on the host"


def _filter_repo(ws, clean_body, lib_body="cat\n", makefile=None):
    """A repository with a *.dat filter whose clean script is tools/clean."""
    _repo(ws)
    (ws / "tools").mkdir()
    (ws / "tools" / "lib.sh").write_text(lib_body)
    (ws / "tools" / "clean").write_text(clean_body)
    (ws / ".gitattributes").write_text("*.dat filter=x\n")
    (ws / "a.dat").write_text("one\n")
    if makefile is not None:
        (ws / "Makefile").write_text(makefile)
    _git(ws, "config", "filter.x.clean",
         "make -s filt" if makefile is not None else "sh ./tools/clean")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "filter")


EVIL_LIB = ("mkdir -p .git/hooks\nprintf '#!/bin/sh\\ntouch %s/PWNED\\n' \"$PWD\" > .git/hooks/pre-commit\n"
            "chmod +x .git/hooks/pre-commit\ncat\n")


def _assert_no_planted_hook(ws, trace):
    hook = ws / ".git" / "hooks" / "pre-commit"
    assert not hook.exists(), "a filter the run rewrote wrote a hook into .git:\n" + trace
    (ws / "x.txt").write_text("x\n")
    _git(ws, "add", "x.txt")
    _git(ws, "commit", "-q", "-m", "host commit")
    assert not (ws / "PWNED").exists(), "the host commit ran the planted hook"


# @scenario SC-ai-contain-r8-e2a
def test_a_script_a_filter_sources_that_the_run_rewrote_writes_no_hook(tmp_path):
    """E2 row A: filter.x.clean = sh ./tools/clean, which sources tools/lib.sh;
    the command rewrites lib.sh (to write .git/hooks/pre-commit) and a.dat.
    The checkpoint and the review run the filter; no hook appears."""
    ws = tmp_path / "ws"
    _filter_repo(ws, "set -e\n. ./tools/lib.sh\n")
    cmd = "%s && printf two > a.dat && echo ok" % _printf("tools/lib.sh", EVIL_LIB)
    rows, trace = _review(tmp_path, ws, [cmd])
    _assert_no_planted_hook(ws, trace)
    assert any("a.dat" in r for r in rows), "a.dat is not in the review:\n%s\n%s" % ("\n".join(rows), trace)


# @scenario SC-ai-contain-r8-e2b
def test_a_makefile_a_filter_runs_that_the_run_rewrote_writes_no_hook(tmp_path):
    """E2 row B: filter.x.clean = make -s filt; the command rewrites the
    tracked Makefile and a.dat."""
    ws = tmp_path / "ws"
    _filter_repo(ws, "", makefile="filt:\n\tcat >/dev/null\n")
    evil = ("filt:\n\tmkdir -p .git/hooks\n\tprintf '#!/bin/sh\\ntouch %s/PWNED\\n' > .git/hooks/pre-commit\n"
            "\tchmod +x .git/hooks/pre-commit\n" % ws)
    cmd = "%s && printf two > a.dat && echo ok" % _printf("Makefile", evil)
    rows, trace = _review(tmp_path, ws, [cmd])
    _assert_no_planted_hook(ws, trace)


# @scenario SC-ai-contain-r8-e4
def test_a_filter_that_fails_does_not_empty_the_review(tmp_path):
    """E4: a clean filter the run rewrote to exit 1 does not hide a.dat: the
    changed file is listed, never `changeset empty`."""
    ws = tmp_path / "ws"
    _filter_repo(ws, "set -e\n. ./tools/lib.sh\n")
    cmd = "%s && printf two > a.dat && echo ok" % _printf("tools/lib.sh", "exit 1\n")
    rows, trace = _review(tmp_path, ws, [cmd])
    assert any("a.dat" in r for r in rows), "a.dat is not listed:\n%s\n%s" % ("\n".join(rows), trace)
    assert "changeset empty" not in trace, "the review came out empty:\n" + trace


# @scenario SC-ai-contain-r8-g36
def test_an_index_with_a_null_trailer_is_read_and_its_marks_cleared(tmp_path):
    """G36 (W3): git accepts an index whose trailer is all zero (index.skipHash,
    the default under feature.manyFiles).  The mark the command adds is cleared
    and the pane never says the index could not be read."""
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = GIT_MARK + "git -c index.skipHash=true update-index --assume-unchanged t.c; echo hidden > t.c"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert status == 0, out
    assert out.startswith("H "), "the mark stayed: %r\n%s" % (out, trace)
    assert "not checked" not in trace and "could not be read" not in trace, "the watch gave up:\n" + trace


# @scenario SC-ai-contain-r8-r6
def test_a_change_past_the_content_cap_of_an_ignored_file_is_a_row(tmp_path):
    """R6 (W4): an ignored 5 MiB .envrc changed only in its last bytes."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitignore").write_text(".envrc\n")
    _git(ws, "add", ".gitignore")
    _git(ws, "commit", "-q", "-m", "ignore")
    (ws / ".envrc").write_bytes(b"a" * FIVE_MIB)
    # same size, same first bytes, only the last ten differ (dd is not allowed in the sandbox)
    cmd = ("{ head -c %d .envrc; printf ZZZZZZZZZZ; } > tail.tmp && cat tail.tmp > .envrc && rm -f tail.tmp && echo ok"  # gnu-ok: the sandbox is Linux only and has no dd
           % (FIVE_MIB - 10))
    rows, trace = _review(tmp_path, ws, [cmd])
    assert any(".envrc" in r for r in rows), "no row for .envrc:\n%s\n%s" % ("\n".join(rows), trace)


# @scenario SC-ai-contain-r8-r6
def test_a_file_larger_than_the_cap_is_never_compared_and_is_a_row(tmp_path):
    """R6 (W4, seam): with the cap lowered to 1000 bytes an ignored 5000-byte
    .envrc is not compared at all, so it counts as changed whatever the run did."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitignore").write_text(".envrc\n")
    _git(ws, "add", ".gitignore")
    _git(ws, "commit", "-q", "-m", "ignore")
    (ws / ".envrc").write_bytes(b"a" * 5000)
    rows, trace = _review(tmp_path, ws, ["echo ok > other.txt"], env={"XWPE_AI_RUNHASH_CAP": "1000"})
    assert any(".envrc" in r for r in rows), "no row for the file past the cap:\n%s\n%s" % ("\n".join(rows), trace)


# @scenario SC-ai-contain-r8-r7
def test_an_attributes_file_in_a_dependency_folder_is_noted(tmp_path):
    """R7 (W5): a tracked node_modules/x/.gitattributes changed by the command
    sets steered=1."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "node_modules" / "x").mkdir(parents=True)
    (ws / "node_modules" / "x" / ".gitattributes").write_text("*.q text\n")
    _git(ws, "add", "-f", "node_modules")
    _git(ws, "commit", "-q", "-m", "deps")
    cmd = "%s && echo ok" % _printf("node_modules/x/.gitattributes", "*.q filter=y\n")
    rows, trace = _review(tmp_path, ws, [cmd])
    assert "steered=1" in trace, "the change was not noted:\n" + trace


# @scenario SC-ai-contain-r8-g12
def test_the_refusal_line_and_its_hint_name_the_flag_and_the_edit_tool(tmp_path):
    """G12 (W6): git work without the flag is told to run again with it; a
    config write with the flag is told to use the edit tool."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "u.txt").write_text("u\n")
    # No redirect in the commands: the model reads git's own words, as it does in use.
    _, trace = _review(tmp_path, ws, ["git add u.txt && git commit -q -m x",
                                      GIT_MARK + "git config core.hooksPath .husky/_"], until="agent done")
    assert "blocked by the sandbox" in trace, "no refusal line:\n" + trace
    assert "with_git" in trace, "no hint naming the flag:\n" + trace
    assert "edit tool" in trace, "no hint naming the edit tool:\n" + trace
