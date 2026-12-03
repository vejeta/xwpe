"""The user's commit hooks at the review's `c`, and the marks of an index only git reads.

The commit the review makes runs the user's own hooks, inside the sandbox,
whatever the run changed; the commit is checked afterwards (the rows of
test_ai_contain_round11.py).  Each row asserts on what the user's git and the
screen show afterwards, never on the screen alone.

The index rows of the same round (a split index and a SHA-256 repository) are
in test_ai_contain_round9.py; the rows here add the skip-worktree half and
both marks in one repository.
"""
import shlex

import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until
from contain_support import GIT_MARK, must_have_sandbox
from test_ai_changeset import (_ai_build, _messages_rows, _trace_text, _wait_trace_drained, _wait_review_settled,
                               ORIG)
from test_ai_contain_git_escapes import _git, _host, _repo, _run

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]

HOOK_MARKER = "HOOKMARK"
HOOK_TEXT = "#!/bin/sh\n. ./tools/lib.sh\necho " + HOOK_MARKER + "\ntouch hook-wrote 2>/dev/null\nexit 0\n"
NOT_RUN = "your hooks were not run because the assistant changed "


def _printf(path, text):
    return "printf %%b %s > %s" % (shlex.quote(text.replace("\\", "\\\\").replace("\n", "\\n")),
                                   shlex.quote(path))


def _hook_repo(ws):
    """A repository whose pre-commit hook (kept in .husky, named by core.hooksPath) sources tools/lib.sh."""
    _repo(ws)
    (ws / "tools").mkdir()
    (ws / "tools" / "lib.sh").write_text("true\n")
    (ws / ".husky").mkdir()
    hook = ws / ".husky" / "pre-commit"
    hook.write_text(HOOK_TEXT)
    hook.chmod(0o755)
    _git(ws, "config", "core.hooksPath", ".husky")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "--no-verify", "-m", "hooks")


def _commit_after(tmp_path, ws, command, answer=None):
    """Run @command as the assistant, press c and accept the message; (Messages rows after, trace).

    A hook that writes a file of its own in the copy changes what the hooks leave, so the question
    about their changes comes; @answer is the key for it (w: commit without them)."""
    trace = tmp_path / "trace.txt"
    reply = "@@TURN@@".join(["TOOL run_command %s" % command, "DONE ran it"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state"),
           "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run it")
        s.key("\r", delay=1.0)
        _wait_trace_drained(s, trace, "changeset n=", 60)
        wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                   what="the Messages window of the review")
        _wait_review_settled(s, trace)
        s.key("c", delay=1.2)
        s.key("\r", delay=1.2)
        if answer:
            _wait_trace_drained(s, trace, "box review-hook-apply settled", 60)
            s.key(answer, delay=1.0)
        _wait_trace_drained(s, trace, "changeset commit end", 60)
        rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        s.key("a", delay=0.8)
    return rows, _trace_text(trace)


# @scenario SC-ai-contain-r10-d180a
def test_d180_unchanged_hooks_run_at_c_contained(tmp_path):
    ws = tmp_path / "ws"
    _hook_repo(ws)
    rows, trace = _commit_after(tmp_path, ws, "printf two > a.txt && echo ok", answer="w")
    assert any(HOOK_MARKER in r for r in rows), "the user's pre-commit did not run:\n%s\n%s" % ("\n".join(rows), trace)
    assert "changeset hooks run=1" in trace, trace
    assert not any(NOT_RUN in r for r in rows), "the line was said though no hook changed:\n" + "\n".join(rows)
    assert not (ws / "hook-wrote").exists(), "the hook wrote into the work tree: it was not contained"
    _status, log = _host(ws, tmp_path / "hosthome", "log", "--oneline")
    assert log.count("\n") == 3, "no commit was made:\n" + log


# @scenario SC-ai-contain-r10-d180b
def test_d183_a_hook_the_run_changed_runs_contained_and_the_commit_is_checked(tmp_path):
    ws = tmp_path / "ws"
    _hook_repo(ws)
    evil = "#!/bin/sh\necho " + HOOK_MARKER + "\ntouch PWNED 2>/dev/null\nexit 0\n"
    cmd = "%s && printf two > a.txt && echo ok" % _printf(".husky/pre-commit", evil)
    rows, trace = _commit_after(tmp_path, ws, cmd, answer="w")
    assert any(HOOK_MARKER in r for r in rows), "the user's hook did not run:\n%s\n%s" % ("\n".join(rows), trace)
    assert not any(NOT_RUN in r for r in rows), "the old refusal line is back:\n" + "\n".join(rows)
    assert not (ws / "PWNED").exists(), "the hook wrote into the work tree: it was not contained"
    assert "changeset commit check differs" in trace, trace      # the file the hook made is offered, and `w` declined it


# @scenario SC-ai-contain-r10-d180c
def test_d183_a_script_the_hook_sources_that_the_run_changed_runs_contained(tmp_path):
    ws = tmp_path / "ws"
    _hook_repo(ws)
    cmd = "%s && printf two > a.txt && echo ok" % _printf("tools/lib.sh", "touch PWNED\n")
    rows, trace = _commit_after(tmp_path, ws, cmd, answer="w")
    assert any(HOOK_MARKER in r for r in rows), "the user's hook did not run:\n%s\n%s" % ("\n".join(rows), trace)
    assert not (ws / "PWNED").exists(), "the script the run wrote wrote into the work tree"
    assert "changeset commit check differs" in trace, trace


# @scenario SC-ai-contain-r10-i1
def test_the_two_marks_in_one_sha256_repository_are_both_cleared(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    (tmp_path / "hosthome").mkdir(exist_ok=True)
    _git(ws, "init", "-q", "--object-format=sha256")
    (ws / "t.c").write_text("int main(void){return 0;}\n")
    (ws / "u.c").write_text("int u(void){return 0;}\n")
    _git(ws, "add", "t.c", "u.c")
    _git(ws, "commit", "-q", "-m", "seed")
    cmd = GIT_MARK + ("git update-index --assume-unchanged t.c; git update-index --skip-worktree u.c; "
                      "echo hidden > t.c; echo hidden > u.c")
    _, trace, _ = _run(tmp_path, ws, [cmd])
    _status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert out.splitlines() == ["H t.c", "H u.c"], "a mark stayed: %r\n%s" % (out, trace)
    assert "gitwatch index by git" in trace, "the marks were not read through git:\n" + trace


# @scenario SC-ai-contain-r10-i2
def test_a_split_index_skip_worktree_mark_is_cleared(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = GIT_MARK + ("git update-index --skip-worktree t.c && git update-index --split-index && "
                      "echo hidden > t.c")
    _, trace, _ = _run(tmp_path, ws, [cmd])
    _status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert out.startswith("H "), "mark stayed: %r\n%s" % (out, trace)


# @scenario SC-ai-contain-r10-i3
def test_a_plain_index_keeps_the_in_process_path(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = GIT_MARK + "git update-index --assume-unchanged t.c; echo hidden > t.c"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    _status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert out.startswith("H "), "mark stayed: %r\n%s" % (out, trace)
    assert "gitwatch index by git" not in trace, "a plain SHA-1 index was handed to git:\n" + trace
