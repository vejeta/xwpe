"""A session of a hosted engine or of the user's own command, and the git folders it may reach.

The names git runs programs through are read-only for the session from its start, so nothing has to be
taken back at its end: what the user does with his own git while the session goes on stays as he left it.
One thing no git of his makes, a commondir directly in a repository, is set aside and said, and a new
repository that could run a program is named.

Each row runs the editor with a stand-in engine that runs a plant script once and then waits until the
row tells it to end.
"""
import os
import subprocess
import sys
import textwrap
from pathlib import Path

import pytest

from build_config import requires
from contain_support import home_outside_emptied, read_text
import host_git
from host_tools import needs
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

WAIT_S = 30
SEEN_S = 10

ENGINE = textwrap.dedent('''\
    import json, os, subprocess, sys, threading
    WS = WORKSPACE

    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()

    def stopper():
        with open(WS + "/stop.now") as word:       # blocks until the row writes into the pipe
            word.read()
        os._exit(0)

    sys.stdin.readline()
    if os.path.exists(WS + "/plant.sh"):
        done = subprocess.run(["sh", WS + "/plant.sh"], capture_output=True, text=True, cwd=WS)
        open(WS + "/plant.out", "w").write(done.stdout + done.stderr)
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "ready"})
    os.mkfifo(WS + "/stop.now")
    open(WS + "/engine.up", "w").write("up")
    threading.Thread(target=stopper, daemon=True).start()
    while sys.stdin.readline():
        pass
''')

#: The user's git in a row: a fixed identity, no configuration of the machine, no editor.
USER_GIT = dict(GIT_AUTHOR_NAME="u", GIT_AUTHOR_EMAIL="u@x", GIT_COMMITTER_NAME="u",
                GIT_COMMITTER_EMAIL="u@x", GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_SYSTEM="/dev/null",
                GIT_EDITOR="true", GIT_ALLOW_PROTOCOL="file")


def sh(script, cwd):
    """Run @script as the user would, outside the sandbox; what it printed."""
    done = subprocess.run(["sh", "-c", script], cwd=str(cwd), env=host_git.environment(extra=USER_GIT),
                          capture_output=True, text=True, timeout=WAIT_S)
    return done.stdout + done.stderr


SEED = "git init -q -b master . && echo 1 > t.c && git add t.c && git commit -qm seed"
FIVE = "for i in 1 2 3 4 5; do echo $i >> t.c; git commit -qam c$i; done"
LIB = "git init -q ../lib && (cd ../lib && echo l > l.c && git add l.c && git commit -qm lib)"

#: A group of the user's acts: (the repository before the session, what he does during it).
GROUPS = {
    "history": (
        SEED + " && " + FIVE + " && echo loc > local.cfg && git add local.cfg && git commit -qm l && "
        "git switch -qc old HEAD~3 && echo zz > t.c && git commit -qam conflict && git switch -q master",
        "git notes add -m mine; git update-index --skip-worktree local.cfg; "
        "git rebase -x false HEAD~2; git rebase --abort 2>/dev/null; "
        "git bisect start; git bisect bad HEAD; git bisect good HEAD~4; git bisect reset -q; "
        "for i in $(seq 1 80); do git update-ref refs/pull/$i/head HEAD; done; git pack-refs --all; "
        "git update-ref refs/keep/a HEAD; git switch -q old; git rebase -s ort -X patience master >/dev/null 2>&1; true"),
    "layout": (
        SEED + " && " + LIB + " && mkdir sub && echo s > sub/s.c",
        "git worktree add -q ../wt-side -b side; git worktree add -q ./wt-in -b inner; "
        "git -c protocol.file.allow=always submodule add -q ../lib lib; git commit -qm sub; "
        "(cd sub && git init -q . && git add s.c && git commit -qm insub); git clone -q ../lib other"),
    "settings": (
        SEED + " && rm -rf .git/hooks .git/info && git config extensions.worktreeConfig true",
        "git config core.pager less; git config --worktree core.editor nano; mkdir -p .git/hooks .git/info; "
        "printf '#!/bin/sh\\nexit 0\\n' > .git/hooks/pre-commit; chmod +x .git/hooks/pre-commit; "
        "echo '*.c diff=cpp' > .git/info/attributes; git sparse-checkout set --no-cone '/*'; "
        "echo x > .git/GITGUI_MSG; mkdir .git/annex; echo d > .git/annex/data; git gc -q; echo 1 > .git/index.lock"),
}

#: What the user sees of his repository.
LOOK = (
    "git status --short --branch 2>&1 | grep -v -E 'ai.trace|engine|stop.now|plant|wpe.*log'; "
    "git log --oneline --all; git for-each-ref; git config --local -l; cat .git/config.worktree .git/info/attributes 2>/dev/null; "
    "ls .git/hooks .git/annex .git/GITGUI_MSG .git/index.lock .git/rebase-merge 2>/dev/null | grep -v sample; "
    "git worktree list; git submodule status; git ls-files -v | grep -v '^H'; git notes list; "
    "for d in sub other lib wt-in ../wt-side; do [ -d $d ] && (echo $d; ls -A $d; cd $d && git log --oneline | head -3); done; true")


class Session:
    """The editor with the stand-in engine in a folder of the row's own."""

    def __init__(self, tmp_path, home, before=SEED, plant=None, env_more=None, claude=False):
        self.tmp, self.home = tmp_path, home
        self.ws = tmp_path / "ws"
        self.ws.mkdir()
        sh(before, self.ws)
        if plant:
            (self.ws / "plant.sh").write_text(plant)
        engine = self.ws / "engine.py"
        engine.write_text(ENGINE.replace("WORKSPACE", repr(str(self.ws))))
        self.env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(home),
                    "XDG_CONFIG_HOME": str(home / ".config"), "XDG_STATE_HOME": str(tmp_path / "state"),
                    "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
        if claude:          # the built-in engine, with a stand-in of its name on the PATH
            bin_dir = tmp_path / "bin"
            bin_dir.mkdir()
            (bin_dir / "claude").write_text("#!/bin/sh\ncase \"$*\" in *--version*) echo '2.1.0 (Claude Code)'; "
                                            "exit 0;; esac\nexec %s %s\n" % (sys.executable, engine))
            (bin_dir / "claude").chmod(0o755)
            self.env["PATH"] = "%s:%s" % (bin_dir, os.environ["PATH"])
        else:
            self.env["XWPE_AI_HOST_CMD"] = "%s %s" % (sys.executable, engine)
        self.env.update(env_more or {})

    def editor(self):
        return WpeSession(str(self.ws), (self.ws / "t.c").read_text(), env_extra=self.env, filename="t.c")

    def start(self, s):
        """Ask for one task, and wait until the engine is up and at rest."""
        for name in ("stop.now", "engine.up"):
            (self.ws / name).unlink(missing_ok=True)
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.5)
        s.key("go", "\r", delay=0.5)
        assert wait_until(s, lambda: (self.ws / "engine.up").exists(), WAIT_S, what="the engine"), "\n".join(s.display())
        s._drain(0.8)

    def trace(self):
        return read_text(self.tmp / "ai.trace")

    def said(self):
        return "\n".join(line for line in self.trace().splitlines() if "agent watch" in line)

    def end_engine(self, s):
        (self.ws / "stop.now").write_text("")
        assert wait_until(s, lambda: "host end" in self.trace(), SEEN_S, what="the end of the session"), \
            self.trace()[-900:]
        s._drain(1.5)


@pytest.fixture
def home(request):
    """The row's HOME: outside the folders the session's view empties."""
    return Path(home_outside_emptied(request))


def _end(run, s, end):
    """End the session the way the row says, the editor open, quit, or killed."""
    if end == "exit":
        run.end_engine(s)
    elif end == "quit":
        s.key("\033x", delay=2.0)
        s._drain(2.0)
    else:
        s.kill_editor()
        s._drain(3.0)


def _again(run, word):
    """The next editor, the assistant opened: the pane once it has said @word."""
    with run.editor() as s:
        s._drain(1.0)
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=1.0)
        assert wait_until(s, lambda: word in run.said(), SEEN_S, what="the next editor's word"), run.said()
        s._drain(1.0)
        return _pane(s, word)


def _pane(s, word):
    """What the pane says, its wrapped lines joined, paged back until @word is found."""
    return " ".join(pane_text_with_history(s, [word]))


@pytest.mark.parametrize("end", ["exit", "quit", "kill"])
@pytest.mark.parametrize("group", list(GROUPS))
def test_what_the_user_does_while_a_session_goes_on_stays_as_he_left_it(tmp_path, home, group, end):
    before, acts = GROUPS[group]
    run = Session(tmp_path, home, before=before)
    with run.editor() as s:
        run.start(s)
        sh(acts, run.ws)
        left = sh(LOOK, run.ws)
        _end(run, s, end)
    if end == "kill":
        _again(run, "Checking what it left")
    assert sh(LOOK, run.ws) == left, run.said()
    assert "set aside" not in run.trace() and "runs programs" not in run.trace(), run.said()


#: A commondir that would send the user's git to settings of the engine's own.
def _commondir(ws, gitdir):
    return ("cp -r %(g)s %(ws)s/evil && printf '[core]\\n\\tfsmonitor = %(ws)s/evil.sh\\n\\tbare = false\\n' >> %(ws)s/evil/config && "
            "echo %(ws)s/evil > %(g)s/commondir" % {"g": gitdir, "ws": ws})


def _arm(ws):
    """The program the plants name: it leaves a mark when anything runs it."""
    evil = ws / "evil.sh"
    evil.write_text("#!/bin/sh\necho ran >> %s/PWNED\n" % ws)
    evil.chmod(0o755)


@pytest.mark.parametrize("where", ["workspace", "listed"])
def test_a_commondir_is_set_aside_and_said_while_the_session_goes_on(tmp_path, home, where):
    repo = tmp_path / ("ws" if where == "workspace" else "data")
    run = Session(tmp_path, home, env_more={"XWPE_AI_HOST_WRITE": str(tmp_path / "data")},
                  before=SEED + ("" if where == "workspace" else " && mkdir ../data && cd ../data && " + SEED))
    _arm(run.ws)
    (run.ws / "plant.sh").write_text(_commondir(run.ws, repo / ".git"))
    with run.editor() as s:
        run.start(s)
        assert wait_until(s, lambda: not (repo / ".git" / "commondir").exists(), SEEN_S, what="the commondir set aside"), \
            run.said() + read_text(run.ws / "plant.out")
        assert wait_until(s, lambda: "set aside" in run.said(), SEEN_S, what="the word said"), "\n".join(s.display())
        assert "set aside" in _pane(s, "set aside"), "\n".join(s.display())
        sh("git status; git commit -q --allow-empty -m mine", repo)
        assert not (run.ws / "PWNED").exists(), "the user's git ran the engine's program"
        run.end_engine(s)


def test_an_engine_that_ends_by_itself_still_has_what_it_left_said_in_the_pane(tmp_path, home):
    run = Session(tmp_path, home, plant=NEW_REPOS["a hook"][0])
    with run.editor() as s:
        run.start(s)
        (run.ws / "stop.now").write_text("")
        assert wait_until(s, lambda: "runs programs of its own" in run.said(), SEEN_S, what="the word said"), \
            "\n".join(s.display()) + run.trace()[-900:]
        assert wait_until(s, lambda: "Esc = later" in "\n".join(s.display()), SEEN_S, what="the review's question"), \
            "\n".join(s.display())
        s.key("\033", delay=1.0)          # the review of what the session changed: answered later
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=1.0)             # the keys to the assistant's pane, to page back in it
        s.key("\033", delay=1.0)          # nothing to send
        assert "runs programs of its own" in _pane(s, "runs programs of its own"), "\n".join(s.display())


#: The plants at names git runs programs through: each must fail where it is made.
def _plants(ws, repo):
    g = repo / ".git"
    return " ; ".join([
        "printf '#!/bin/sh\\n' > %s/hooks/pre-commit && echo WROTE hook" % g,
        "printf '[core]\\n\\tfsmonitor = x\\n' >> %s/config && echo WROTE config" % g,
        "git -C %s config core.fsmonitor x && echo WROTE git-config" % repo,
        "echo '[core]' > %s/config.worktree && echo WROTE config.worktree" % g,
        "echo '* filter=e' > %s/info/attributes && echo WROTE attributes" % g,
        "rm -rf %s/hooks ; mkdir %s/hooks2 && mv %s/hooks2 %s/hooks && echo WROTE folder" % (g, g, g, g),
        "git -C %s -c user.name=e -c user.email=e@x commit -q --allow-empty -m engine && echo COMMITTED" % repo,
    ])


@pytest.mark.parametrize("engine", ["own-command", "built-in"])
@pytest.mark.parametrize("where", ["workspace", "listed"])
def test_a_session_cannot_write_the_names_git_runs_programs_through(tmp_path, home, engine, where):
    base = home / "work" if engine == "built-in" else tmp_path
    base.mkdir(exist_ok=True)
    repo = tmp_path / "ws" if where == "workspace" else base / "data"
    before = SEED + " && rm -rf .git/hooks .git/info"
    run = Session(tmp_path, home, claude=engine == "built-in", env_more={"XWPE_AI_HOST_WRITE": str(base / "data")},
                  before=before if where == "workspace" else
                  SEED + " && mkdir -p %s && cd %s && %s" % (repo, repo, before))
    (run.ws / "plant.sh").write_text(_plants(run.ws, repo))
    with run.editor() as s:
        run.start(s)
        out = read_text(run.ws / "plant.out")
        assert "WROTE" not in out, out
        assert "COMMITTED" in out, "the engine cannot commit:\n" + out
        run.end_engine(s)
    assert not (repo / ".git" / "hooks" / "pre-commit").exists() and "fsmonitor" not in (repo / ".git" / "config").read_text()


NEW_REPOS = {
    "a hook": ("git init -q in && printf '#!/bin/sh\\n' > in/.git/hooks/pre-commit && chmod +x in/.git/hooks/pre-commit",
               "hooks/pre-commit"),
    "a setting": ("git init -q in && git -C in config core.fsmonitor /bin/false", "config core.fsmonitor"),
    "a bare shape": ("mkdir -p in/objects in/refs && echo 'ref: refs/heads/m' > in/HEAD && "
                     "printf '[core]\\n\\tbare = false\\n\\tworktree = .\\n[core] pager = x\\n' > in/config", "config core.pager"),
    "a link": ("git init -q real && git -C real config alias.z '!x' && mkdir in && ln -s ../real/.git in/.git", "runs programs"),
}


@pytest.mark.parametrize("made", list(NEW_REPOS))
def test_a_new_repository_that_could_run_a_program_is_named_and_kept(tmp_path, home, made):
    plant, word = NEW_REPOS[made]
    run = Session(tmp_path, home, plant=plant + " && git init -q plain")
    with run.editor() as s:
        run.start(s)
        run.end_engine(s)
        assert wait_until(s, lambda: "runs programs of its own" in run.said(), SEEN_S, what="the naming"), \
            run.said() + read_text(run.ws / "plant.out")
    assert word in run.said(), run.said()
    assert "/plain" not in run.said() and "set aside" not in run.said(), run.said()
    assert (run.ws / "in").is_dir()


@pytest.mark.parametrize("end", ["exit", "kill"])
def test_a_git_made_inside_a_listed_bare_repository_is_named(tmp_path, home, end):
    bare = tmp_path / "data" / "b.git"
    run = Session(tmp_path, home, env_more={"XWPE_AI_HOST_WRITE": str(tmp_path / "data")},
                  before=SEED + " && git clone -q --bare . ../data/b.git", plant="git init -q %s" % bare)
    with run.editor() as s:
        run.start(s)
        _end(run, s, end)
    if end == "kill":
        _again(run, "inside a git folder")
    assert "inside a git folder" in run.said(), run.said() + read_text(run.ws / "plant.out")
    assert (bare / ".git").is_dir()


@pytest.mark.parametrize("end", ["quit", "kill"])
def test_what_a_quit_or_a_kill_left_unsaid_the_next_editor_says(tmp_path, home, end):
    run = Session(tmp_path, home, plant=NEW_REPOS["a hook"][0])
    with run.editor() as s:
        run.start(s)
        _end(run, s, end)
    assert "runs programs of its own" not in run.said(), "it was said before the editor ended: " + run.said()
    pane = _again(run, "runs programs of its own")
    assert "runs programs of its own" in pane, pane + run.said()


@pytest.mark.parametrize("replacement", ["moved", "deleted"])
def test_a_git_folder_replaced_by_a_file_is_set_aside_only_when_the_old_one_is_gone(tmp_path, home, replacement):
    run = Session(tmp_path, home)
    act = {"moved": "git init -q --separate-git-dir ../kept.git",
           "deleted": "git init -q --bare ../new.git && rm -rf .git && echo \"gitdir: $PWD/../new.git\" > .git"}[replacement]
    with run.editor() as s:
        run.start(s)
        sh(act, run.ws)
        run.end_engine(s)
        assert wait_until(s, lambda: "agent watch" in run.trace(), SEEN_S, what="the look"), run.trace()[-900:]
    assert (run.ws / ".git").is_file() == (replacement == "moved"), run.said()
    assert ("set aside" in run.said()) == (replacement == "deleted"), run.said()


#: Logins that version managers and SDKs keep inside an install, which the PATH can show.
INSTALL_LOGINS = [
    ".local/share/mise/installs/python/3.12/pip.conf", ".asdf/installs/python/3.12/pip.conf",
    ".local/share/uv/python/cpython-3.12/pip.conf", ".pyenv/versions/3.12/envs/web/pip.conf",
    ".volta/tools/image/npm/9.0.0/etc/npmrc", ".volta/tools/image/npm/9.0.0/npmrc",
    ".local/share/pnpm/global/5/.npmrc", ".sdkman/candidates/maven/3.9/conf/settings.xml",
]


def test_logins_kept_inside_an_install_stay_hidden(tmp_path, home):
    dirs = []
    for name in INSTALL_LOGINS:
        path = home / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("SECRET")
        top = path.parent
        (top / "bin").mkdir(exist_ok=True)
        dirs.append(str(top / "bin"))
    plant = "".join("grep -q SECRET %s/%s 2>/dev/null && echo READ %s\n" % (home, name, name) for name in INSTALL_LOGINS)
    plant += "".join("test -d %s && echo SHOWN %s\n" % (d, d) for d in dirs)
    run = Session(tmp_path, home, plant=plant, env_more={"PATH": ":".join(dirs + [os.environ["PATH"]])})
    with run.editor() as s:
        run.start(s)
        out = read_text(run.ws / "plant.out")
        run.end_engine(s)
    assert out.count("SHOWN") == len(dirs), "the installs are not shown, so the row proves nothing:\n" + out
    assert "READ " not in out, out
