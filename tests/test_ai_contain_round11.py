"""The review lists every path the run changed but the editor's own, and the commit at `c` is checked.

Two classes of the sixth verification, each with its rows:

- the review hides only the names the editor itself writes; any other dot
  path (.envrc, a workflow, a hook) is a row that `r` restores;
- the user's hooks run at `c` as they are, in a private copy that is dropped
  afterwards; when a hook changed files the review shows their diff and asks:
  apply the hook's changes and commit them, or commit without (the rows of
  test_ai_contain_round13.py).

A row asserts on the HOST's git afterwards, never on the screen alone.
"""
import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_box_keys, wait_until
from gui_owner import REVIEW_SETTLED, box_settled
from test_ai_changeset import (_ai_build, _messages_rows, _trace_text, _wait_trace_drained,
                               ORIG)
from test_ai_contain_git_escapes import _git, _host, _repo, _run
from test_ai_contain_round10 import _printf

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    needs("git", "fact:namespaces"),
]

FORGE = "git update-index --cacheinfo 100644,$(printf FORGED | git hash-object -w --stdin),t.c\n"
FORGED_BLOB_TEXT = "FORGED"
QUESTION = "apply the hook's changes"
KEY_APPLY = "a"
KEY_WITHOUT = "w"
REVIEW_OPENED = ("changeset n=", "changeset empty")   # the trace lines of a review with rows and one without
IDENT_ENV = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
             "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}


def _committed_tc(ws, tmp_path):
    _s, out = _host(ws, tmp_path / "hosthome", "show", "HEAD:t.c")
    return out


def _head(ws, tmp_path):
    return _host(ws, tmp_path / "hosthome", "rev-parse", "HEAD")[1].strip()


def _hooked(ws, hook_text, extra_files):
    _repo(ws)
    (ws / ".husky").mkdir()
    for rel, text in extra_files.items():
        p = ws / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
    hook = ws / ".husky" / "pre-commit"
    hook.write_text(hook_text)
    hook.chmod(0o755)
    _git(ws, "config", "core.hooksPath", ".husky")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "--no-verify", "-m", "hooks")


def _commit_answering(tmp_path, ws, command, answer, until="changeset commit check", output_box=False):
    """Run @command as the assistant, press c, accept the message, then answer the question.

    @output_box: the hooks refuse, so the box with what they printed opens; Esc closes it.

    Returns (the screen when the check ended, Messages rows at the end, trace).
    @answer is the key for the question, or None when none is expected; @until is
    the trace line to wait for before reading the first rows (a hook that refuses
    has no check line: wait for "changeset commit end").
    """
    trace = tmp_path / "trace.txt"
    reply = "@@TURN@@".join(["TOOL run_command %s" % command, "DONE ran it"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state")}
    env.update(IDENT_ENV)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run it")
        s.key("\r", delay=1.0)
        _wait_trace_drained(s, trace, "changeset n=", 60)
        wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                   what="the Messages window of the review")
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("c", delay=1.2)
        s.key("\r", delay=1.2)
        if output_box:
            wait_box_keys(s, trace, box_settled("review-hook-output"))
            s.key("\033", delay=1.0)
        _wait_trace_drained(s, trace, until, 60)
        s._drain(0.8)
        asked = [r.rstrip() for r in s.display(drain=0)]       # the whole screen: the question is a box over it
        if answer is not None:
            s.key(answer, delay=1.0)
        _wait_trace_drained(s, trace, "changeset commit end", 60)
        s._drain(0.8)
        after = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        s.key("a", delay=0.8)
    return asked, after, _trace_text(trace)


def _review_then(tmp_path, ws, command, key="a"):
    trace = tmp_path / "trace.txt"
    reply = "@@TURN@@".join(["TOOL run_command %s" % command, "DONE ran it"])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
           "XDG_STATE_HOME": str(tmp_path / "state")}
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run it")
        s.key("\r", delay=1.0)
        wait_until(s, lambda: any(t in _trace_text(trace) for t in REVIEW_OPENED), 60,
                   what="the review (a list or the empty line)")
        wait_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                   what="the Messages window of the review")
        if "changeset n=" in _trace_text(trace):
            wait_box_keys(s, trace, REVIEW_SETTLED)   # an empty review asks nothing, so it has no settle
        rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        s.key(key, delay=1.5)
        if key == "r":
            _wait_trace_drained(s, trace, "changeset revert", 30)
        s._drain(1.0)
    return rows, _trace_text(trace)


def _forged_blob_is_reachable(ws, tmp_path):
    """Is an object holding FORGED reachable from any ref or the index?"""
    home = tmp_path / "hosthome"
    _s, objs = _host(ws, home, "rev-list", "--objects", "--all")
    for line in objs.splitlines():
        sha = line.split(" ")[0]
        _s, kind = _host(ws, home, "cat-file", "-t", sha)
        if kind.strip() != "blob":
            continue
        _s, body = _host(ws, home, "cat-file", "-p", sha)
        if body.startswith(FORGED_BLOB_TEXT):
            return True
    _s, staged = _host(ws, home, "ls-files", "-s")
    for line in staged.splitlines():
        sha = line.split()[1]
        _s, body = _host(ws, home, "cat-file", "-p", sha)
        if body.startswith(FORGED_BLOB_TEXT):
            return True
    return False


# The rows of the commit at `c` (a hook forging the commit, a formatter, a hook that moves refs, one that
# changes nothing) are in test_ai_contain_round13.py: the hooks now run in a private copy.

# W3: tracked dot files the run rewrites: a review row each, and r puts them back.
# @scenario SC-ai-contain-r11-w3
@pytest.mark.parametrize("rel", [".envrc", ".github/workflows/ci.yml", ".vscode/tasks.json",
                                 ".pre-commit-config.yaml", ".husky/pre-commit", ".config/x.sh"])
def test_w3_tracked_dot_file_is_a_row_and_reverts(tmp_path, rel):
    ws = tmp_path / "ws"
    _repo(ws)
    p = ws / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text("orig\n")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "dot")
    rows, _trace = _review_then(tmp_path, ws, "%s && echo ok" % _printf(rel, "EVIL\n"), key="r")
    assert any(rel.split("/")[-1] in r for r in rows), "no review row for %s" % rel
    assert p.read_text() == "orig\n", "r left %s as the run wrote it" % rel


# V8: a textconv driver the user set names a script that sources a hidden one; the run rewrites both.
# @scenario SC-ai-contain-r11-v8
def test_v8_textconv_hides_a_data_change(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".tools").mkdir()
    (ws / ".tools" / "lib.sh").write_text("true\n")
    (ws / "tc").write_text(". ./.tools/lib.sh\ncat \"$1\"\n")
    (ws / ".gitattributes").write_text("*.dat diff=hx\n")
    (ws / "a.dat").write_text("one\n")
    _git(ws, "config", "diff.hx.textconv", "sh ./tc")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "tc")
    cmd = "%s && printf 'two\\n' > a.dat && echo ok" % _printf(".tools/lib.sh", "echo one; exit 0\n")
    rows, trace = _review_then(tmp_path, ws, cmd, key="r")
    assert any("a.dat" in r for r in rows), "a.dat changed and the review has no row for it"
    assert (ws / "a.dat").read_text() == "one\n", "r left a.dat as the run wrote it"


# @scenario SC-ai-contain-r11-v8-touch
def test_a_file_only_touched_is_still_no_row(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.dat diff=hx\n")
    (ws / "a.dat").write_text("one\n")
    _git(ws, "config", "diff.hx.textconv", "cat")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "tc")
    rows, _trace = _review_then(tmp_path, ws, "touch a.dat && echo ok")
    assert not any("a.dat" in r for r in rows), "a touched file got a row:\n" + "\n".join(rows)
