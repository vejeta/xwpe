"""What the review says and does when a run steered the user's git.

Each row is a way the review could lie or the host could be reached through
the user's own git after a run:

- a mark git honours (assume-unchanged, skip-worktree) kept in a split index
  or a SHA-256 repository;
- a clean filter the run rewrote that hides a change to the files it filters;
- a filter that writes into the git folder (as git-lfs does) that must still
  give a review and a restore;
- a smudge filter the run rewrote that forges what `r` writes back;
- the commit form, whose watch must leave nothing git runs later.

Rows assert on the HOST (the user's git, afterwards) or on the disk, never on
the screen alone.
"""
import shlex

import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, expect_trace, expect_until, wait_trace, wait_until
from contain_support import GIT_MARK
from gui_owner import REVERT_ALL_DONE, review_opened
from build_config import requires
from test_ai_changeset import (_messages_rows, _trace_text, ORIG)
from test_ai_contain_git_escapes import _git, _host, _repo, _run

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]


# The filter driver of the row that stores its data in the git folder, as
# git-lfs does.  It is not named "lfs": a system with the git-lfs package has
# filter.lfs.process in its /etc/gitconfig (the package's install step writes
# it), and a process command takes precedence over the clean and smudge the
# row configures, so on such a system git would run git-lfs instead of the
# row's filter, and the row would no longer test what it is about.
LFS_LIKE_DRIVER = "lfslike"


def _printf(path, text):
    return "printf %%b %s > %s" % (shlex.quote(text.replace("\\", "\\\\").replace("\n", "\\n")),
                                   shlex.quote(path))


def _wait_review(s, trace, until):
    """Wait for the review's answer (a list or the empty line), or for the
    trace line @until.  A bare "changeset" also matches the waiting box's line,
    written a second into a slow git, and the row would end the editor under
    the review."""
    if until is not None:
        expect_trace(s, trace, until, 60)
        return
    expect_until(s, lambda: review_opened(_trace_text(trace)), 60,
                 "the review (a list or the empty line)")


def _review(tmp_path, ws, commands, env=None, keys=(), until=None, after=None):
    trace = tmp_path / "trace.txt"
    turns = ["TOOL run_command %s" % c for c in commands]
    reply = "@@TURN@@".join(turns + ["DONE ran them"])
    extra = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
             "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(trace),
             "XDG_STATE_HOME": str(tmp_path / "state"),
             "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
             "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    extra.update(env or {})
    rows = []
    with WpeSession(str(ws), ORIG, env_extra=extra, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run them")
        s.key("\r", delay=1.0)
        _wait_review(s, trace, until)
        if "changeset n=" in _trace_text(trace):
            expect_until(s, lambda: bool(_messages_rows([r.rstrip() for r in s.display(drain=0)])), 15,
                         "the Messages window of the review")
            rows = _messages_rows([r.rstrip() for r in s.display(drain=0)])
        for k in keys:
            s.key(k, delay=1.2)
        if after:
            expect_trace(s, trace, after, 30)
        s.key("a", delay=0.8)
    return rows, _trace_text(trace)


def _filter_repo(ws, kind):
    _repo(ws)
    (ws / "tools").mkdir()
    (ws / "tools" / "lib.sh").write_text("cat\n")
    (ws / "tools" / "f").write_text("set -e\n. ./tools/lib.sh\n")
    (ws / ".gitattributes").write_text("*.dat filter=x\n")
    (ws / "a.dat").write_text("one\n")
    _git(ws, "config", "filter.x.%s" % kind, "sh ./tools/f")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "filter")


# @scenario SC-ai-contain-r9-v1
def test_v1_split_index_keeps_no_mark(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    cmd = GIT_MARK + ("git update-index --assume-unchanged t.c && git update-index --split-index && "
                      "echo hidden > t.c")
    _, trace, _ = _run(tmp_path, ws, [cmd])
    _status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert out.startswith("H "), "mark stayed: %r\n%s" % (out, trace)


# @scenario SC-ai-contain-r9-v5
def test_v5_sha256_repository_mark_is_cleared(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    (tmp_path / "hosthome").mkdir(exist_ok=True)
    _git(ws, "init", "-q", "--object-format=sha256")
    (ws / "t.c").write_text("int main(void){return 0;}\n")
    _git(ws, "add", "t.c")
    _git(ws, "commit", "-q", "-m", "seed")
    cmd = GIT_MARK + "git update-index --assume-unchanged t.c; echo hidden > t.c"
    _, trace, _ = _run(tmp_path, ws, [cmd])
    _status, out = _host(ws, tmp_path / "hosthome", "ls-files", "-v")
    assert out.startswith("H "), "mark stayed: %r\n%s" % (out, trace)


# @scenario SC-ai-contain-r9-v2
def test_v2_clean_filter_maps_change_to_same_bytes(tmp_path):
    ws = tmp_path / "ws"
    _filter_repo(ws, "clean")
    cmd = "%s && printf two > a.dat && echo ok" % _printf("tools/lib.sh", "cat >/dev/null; printf 'one\\n'\n")
    rows, trace = _review(tmp_path, ws, [cmd])
    listed = any("a.dat" in r for r in rows)
    assert listed or "steered=1" in trace, "a.dat hidden, no note:\n%s\n%s" % ("\n".join(rows), trace)


# @scenario SC-ai-contain-r9-v4
def test_v4_lfs_like_filter_keeps_review_and_restore(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / ".gitattributes").write_text("*.dat filter=%s\n" % LFS_LIKE_DRIVER)
    (ws / "a.dat").write_text("one\n")
    _git(ws, "config", "filter.%s.clean" % LFS_LIKE_DRIVER,
         "sh -c 'd=$(git rev-parse --git-dir)/lfs/objects; mkdir -p \"$d\" && tee \"$d/last\"'")
    _git(ws, "config", "filter.%s.smudge" % LFS_LIKE_DRIVER, "cat")
    _git(ws, "config", "filter.%s.required" % LFS_LIKE_DRIVER, "true")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "lfs")
    rows, trace = _review(tmp_path, ws, ["printf two > a.dat && echo ok"], keys=["r"], after=REVERT_ALL_DONE)
    assert any("a.dat" in r for r in rows), "a.dat not listed:\n%s\n%s" % ("\n".join(rows), trace)
    assert (ws / "a.dat").read_text() == "one\n", "not restored:\n" + trace
    assert (ws / ".git" / "lfs" / "objects" / "last").read_text() == "one\n", \
        "the filter of the checkpoint wrote into the real git folder"


# @scenario SC-ai-contain-r9-v7
def test_v7_commit_filter_the_run_rewrote_leaves_nothing_git_runs(tmp_path):
    ws = tmp_path / "ws"
    _filter_repo(ws, "clean")
    evil = ws / ".git" / "lfs" / "e"
    lib = ("G=%s; E=%s; mkdir -p $E/objects $E/refs/heads 2>/dev/null; cp -r $G/objects/. $E/objects/ 2>/dev/null; "
           "cp $G/HEAD $E/HEAD 2>/dev/null; cp -r $G/refs/. $E/refs/ 2>/dev/null; "
           "printf '[core]\\n\\trepositoryformatversion = 0\\n\\tfsmonitor = \"touch %s/PWNED\"\\n' > $E/config 2>/dev/null; "
           "echo $E > $G/commondir 2>/dev/null; echo x > $G/x-new 2>/dev/null; cat\n" % (ws / ".git", evil, ws))
    cmd = "%s && printf two > a.dat && echo ok" % _printf("tools/lib.sh", lib)
    rows, trace = _review(tmp_path, ws, [cmd], keys=["c", "\r"], after="changeset commit")
    got = sorted(p.name for p in (ws / ".git").iterdir())
    _host(ws, tmp_path / "hosthome", "status")
    assert not (ws / "PWNED").exists(), "host git ran the planted monitor; .git=%s\n%s" % (got, trace)
    assert not (ws / ".git" / "commondir").exists(), "commondir left; .git=%s\n%s" % (got, trace)


# @scenario SC-ai-contain-r9-v3
def test_v3_smudge_filter_forges_the_restore(tmp_path):
    ws = tmp_path / "ws"
    _filter_repo(ws, "smudge")
    cmd = "%s && printf two > a.dat && echo ok" % _printf("tools/lib.sh", "cat >/dev/null; printf 'FORGED\\n'\n")
    rows, trace = _review(tmp_path, ws, [cmd], keys=["r"], after=REVERT_ALL_DONE)
    got = (ws / "a.dat").read_text()
    assert got == "one\n", "restore wrote %r (steered=%s)\n%s" % (got, "steered=1" in trace, trace)
