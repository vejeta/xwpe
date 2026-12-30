"""xwpe-contain under the name git is the real git to everything that calls it.

The table of the lines that ask is held by test_ai_gitacts; here a line it passes is run by the real git
with the settings read-only, so a line that writes them cannot hide in the passing ones.
"""
import os
import subprocess

import pytest

import host_git
import procinfo
from build_config import default_binary, requires
from host_tools import needs

pytestmark = [requires("enable-ai")]

ENV = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "LC_ALL": "C", "GIT_CONFIG_NOSYSTEM": "1",
       "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@x", "GIT_COMMITTER_NAME": "t",
       "GIT_COMMITTER_EMAIL": "t@x"}

#: Lines of everyday work that pass without a question.
PASSES = ["status", "commit --allow-empty -qm x", "stash", "fetch -q", "gc -q", "repack -adq",
          "add -A", "log --oneline", "diff", "branch", "branch -a", "branch x",
          "checkout -q -b y", "checkout -q main", "switch -q -c z", "switch -q main", "push -q origin main",
          "remote -v", "remote get-url origin", "remote prune origin", "config --get user.name",
          "config -l", "submodule status", "worktree list", "merge -q y", "tag v1", "reset -q --hard"]


@pytest.fixture
def wpe_bin():
    """The editor under test; its helper lies beside it."""
    return os.path.abspath(default_binary())


def _git(words):
    """The real git's command line for @words."""
    return host_git.argv(words)


def _repo(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    for line in ("init -q --bare ../up.git", "init -qb main .", "commit -q --allow-empty -m seed",
                 "remote add origin ../up.git", "push -qu origin main"):
        host_git.run(line.split(), cwd=ws, env=dict(ENV, HOME=str(tmp_path)), check=True, timeout=60)
    return ws


def _run(tmp_path, ws, argv, real=None, **kw):
    """@argv run with its status and both outputs kept; @real is the git a front is told to become."""
    env = dict(ENV, HOME=str(tmp_path))
    if real:
        env["XWPE_GIT_REAL"] = real
    return subprocess.run(argv, cwd=ws, env=env, capture_output=True, timeout=60, **kw)


def _front(tmp_path, wpe_bin, name):
    link = tmp_path / "bin" / name
    link.parent.mkdir(exist_ok=True)
    link.symlink_to(os.path.join(os.path.dirname(wpe_bin), "xwpe-contain"))
    return str(link)


@pytest.mark.parametrize("words", [
    ["status", "--short"], ["-C", ".", "-c", "a.b=c", "config", "--get", "a.b"], ["log", "-1", "--format=%s"],
    ["no-such-command"], ["status", "--no-such-option"], ["rev-parse", "--verify", "-q", "nothing"],
])
def test_the_front_gives_the_bytes_and_status_of_git(tmp_path, wpe_bin, words):
    ws = _repo(tmp_path)
    front = _front(tmp_path, wpe_bin, "git")
    real = _run(tmp_path, ws, _git(words))
    ours = _run(tmp_path, ws, [front] + _git(words)[1:], host_git.real_path())
    assert (ours.returncode, ours.stdout, ours.stderr) == (real.returncode, real.stdout, real.stderr)


def test_the_front_keeps_the_name_it_was_called_by(tmp_path, wpe_bin):
    ws = _repo(tmp_path)
    words = ["--advertise-refs", "."]
    ours = _run(tmp_path, ws, [_front(tmp_path, wpe_bin, "git-upload-pack")] + words, host_git.real_path())
    real = _run(tmp_path, ws, [host_git.real_path() + "-upload-pack"] + words)
    assert ours.stdout and (ours.returncode, ours.stdout) == (real.returncode, real.stdout)


def test_the_front_becomes_git(tmp_path, wpe_bin):
    """The same process runs on as git, so the terminal, the signals and Ctrl-C are git's own."""
    ws = _repo(tmp_path)
    words = ["sh", "-c", 'echo $$; exec "$0" "$@"', _front(tmp_path, wpe_bin, "git"), "-c", "alias.w=!echo $PPID", "w"]
    out = _run(tmp_path, ws, words, host_git.real_path())
    started, as_git = out.stdout.split()
    assert started == as_git, out


# The front stands in git's place only in a sandbox, which only Linux has: elsewhere it need not know its own file.
KNOWS_ITSELF = pytest.mark.skipif(not procinfo.has_procfs(), reason="this system does not name a program's own file")


@pytest.mark.parametrize("named,status", [("none", 127), pytest.param("itself", 126, marks=KNOWS_ITSELF)])
def test_a_real_git_that_cannot_start_is_said(tmp_path, wpe_bin, named, status):
    ws = _repo(tmp_path)
    front = _front(tmp_path, wpe_bin, "git")
    out = _run(tmp_path, ws, [front, "status"], front if named == "itself" else str(tmp_path / named))
    assert out.returncode == status and b"cannot start" in out.stderr, out


@needs("fact:namespaces")
def test_no_passing_line_writes_the_settings(tmp_path):
    ws = _repo(tmp_path)
    config = str(ws / ".git" / "config")
    held = ["bwrap", "--bind", "/", "/", "--dev", "/dev", "--ro-bind", config, config, "--chdir", str(ws), "--"]
    check = _run(tmp_path, ws, held + _git(["config", "a.b", "c"]))
    assert check.returncode != 0 and b"config" in check.stderr, check
    before = (ws / ".git" / "config").read_bytes()
    said = {}
    for line in PASSES:
        out = _run(tmp_path, ws, held + _git(line.split()), input=b"")
        if b"could not write config" in out.stderr or b"could not lock config" in out.stderr:
            said[line] = out.stderr
    assert not said
    assert (ws / ".git" / "config").read_bytes() == before
