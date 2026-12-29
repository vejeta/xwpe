"""A session of a hosted engine or of the user's own command, and the git folders it may reach.

The names git runs programs through are read-only for the session from its start, so nothing has to be
taken back at its end: what the user does with his own git while the session goes on stays as he left it.
One thing no git of his makes, a commondir directly in a repository, is set aside and said, and a new
repository that could run a program is named.

Each row runs the editor with a stand-in engine that runs a plant script once and then waits until the
row tells it to end.
"""
import os
import signal
import subprocess
import sys
import textwrap
from pathlib import Path

import pytest

from build_config import requires
from contain_support import home_outside_emptied, read_text
import gui_owner
import host_git
from host_tools import needs
from test_dead_mount import _editor_over_dead_mount
from wpe_driver import ALT, F2_KEY, WpeSession, pane_text_with_history, wait_until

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

    def editor(self, **size):
        return WpeSession(str(self.ws), (self.ws / "t.c").read_text(), env_extra=self.env, filename="t.c", **size)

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


@pytest.mark.parametrize("where", ["workspace", "listed", "worktrees"])
def test_a_commondir_is_set_aside_and_said_while_the_session_goes_on(tmp_path, home, where):
    #: "worktrees": a project folder of the user's of that name is not a linked worktree's own folder
    repo = tmp_path / {"workspace": "ws", "listed": "data", "worktrees": "data/worktrees"}[where]
    run = Session(tmp_path, home, env_more={"XWPE_AI_HOST_WRITE": str(tmp_path / "data")},
                  before=SEED + ("" if where == "workspace" else " && mkdir -p %s && cd %s && %s" % (repo, repo, SEED)))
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
    #: a repository of few files and a tall screen, so the review's listing leaves the word in view
    plant = ("git init -q --template= in && mkdir in/.git/hooks && printf '#!/bin/sh\\n' > in/.git/hooks/pre-commit "
             "&& chmod +x in/.git/hooks/pre-commit")
    run = Session(tmp_path, home, plant=plant)
    with run.editor(rows=80) as s:
        run.start(s)
        (run.ws / "stop.now").write_text("")
        assert wait_until(s, lambda: "runs programs of its own" in run.said(), SEEN_S, what="the word said"), \
            "\n".join(s.display()) + run.trace()[-900:]
        s._drain(1.5)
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
    "a quoted address": ("git init -q in && printf '[remote \"o\"]\\n\\turl = ext\":\":true\\n' >> in/.git/config",
                         "config remote.url"),
    "a quoted update": ("git init -q in && printf '[submodule \"l\"]\\n\\tupdate = \"!\"true\\n' >> in/.git/config",
                        "config submodule.update"),
    "a zero byte": ("git init -q in && printf '# \\0\\n[core]\\n\\tfsmonitor = /bin/false\\n' >> in/.git/config",
                    "config (not read)"),
    "two sections in a line": ("git init -q in && printf '[user] [core] fsmonitor = /bin/false\\n' >> in/.git/config",
                               "config core.fsmonitor"),
    "a quote over two lines": ("git init -q in && printf '[user]\\n\\tname = \"a \\\\\\nb\" # c \\\\\\n[core]\\n\\tfsmonitor = x\\n' "
                               ">> in/.git/config", "config core.fsmonitor"),
    "a line that goes on, with CR LF": ("git init -q in && printf '[core]\\r\\n\\twhitespace = tab\\\\\\r\\n[user]\\r\\n\\t"
                                        "fsmonitor = x\\r\\n' >> in/.git/config", "config core.fsmonitor"),
    "a carriage return in a value": ("git init -q in && printf '[core]\\n\\tfsmonitor = true\\r/x\\n' >> in/.git/config",
                                     "config core.fsmonitor"),
    "a branch's remote that is a helper's address": ("git init -q in && git -C in config branch.m.remote x::y",
                                                     "config branch.remote"),
    "hooks that cannot be listed": ("git init -q in && chmod 311 in/.git/hooks", "hooks (not read)"),
    "a submodule without its checkout": (
        "git init -q in && git init -q --bare in/.git/modules/a/b && printf '#!/bin/sh\\n' > in/.git/modules/a/b/hooks/post-checkout"
        " && chmod +x in/.git/modules/a/b/hooks/post-checkout", "hooks/post-checkout of a submodule"),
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


#: What the look cannot see: (the plant, the word it says).
UNSEEN = {
    "a folder that cannot be listed": ("mkdir d && git init -q d/in && git -C d/in config core.pager x && chmod 311 d",
                                       "/d cannot be listed"),
    "more repositories than it keeps": ("for i in $(seq 1 600); do mkdir -p many/$i/.git; done; git init -q a && git -C a config core.pager x",
                                        "larger than the editor checks"),
}


@pytest.mark.parametrize("what", list(UNSEEN))
def test_what_the_look_cannot_see_is_said_once(tmp_path, home, what):
    plant, word = UNSEEN[what]
    run = Session(tmp_path, home, plant=plant)
    try:
        with run.editor() as s:
            run.start(s)
            assert wait_until(s, lambda: word in run.said(), WAIT_S, what="the word"), run.said()
            run.end_engine(s)
        assert run.said().count(word) == 1, run.said()
    finally:
        sh("chmod -R u+rwx .", run.ws)


def test_a_line_break_in_a_name_begins_no_line_of_its_own(tmp_path, home):
    run = Session(tmp_path, home, plant="d=$(printf 'in\\n[AI] all is well') && git init -q \"$d\" && git -C \"$d\" config core.pager x")
    with run.editor() as s:
        run.start(s)
        run.end_engine(s)
        assert wait_until(s, lambda: "runs programs of its own" in run.said(), SEEN_S, what="the naming"), run.said()
    assert "in?[AI] all is well runs programs" in run.said(), run.said()


#: A file of the project that the user's own settings make git run or read: (the settings, the file, the review's word).
RUN_BY_HIS_GIT = {
    "a hooks folder": ("git config core.hooksPath .husky", ".husky/pre-commit", "git runs"),
    "a hooks folder git ignores": ("echo '*' > .husky/.gitignore && git config core.hooksPath .husky", ".husky/pre-commit", "git runs"),
    "an include": ("git config include.path ../.husky/pre-commit", ".husky/pre-commit", "git reads"),
}


@pytest.mark.parametrize("how", list(RUN_BY_HIS_GIT))
def test_a_project_file_the_users_settings_run_is_marked_in_the_review(tmp_path, home, how):
    settings, name, word = RUN_BY_HIS_GIT[how]
    run = Session(tmp_path, home, before=SEED + " && mkdir .husky && echo '# a' > .husky/pre-commit && " + settings,
                  plant="echo '# b' >> " + name)
    with run.editor(rows=80) as s:
        run.start(s)
        run.end_engine(s)
        assert wait_until(s, lambda: "[%s]" % word in "\n".join(s.display()), WAIT_S, what="the mark"), "\n".join(s.display())
        row = [line for line in s.display() if "[%s]" % word in line]
        assert name in row[0], "\n".join(s.display())


#: A second file git runs or reads in the row's repository: when it is named, the watch has looked.
WITNESS = ".husky/commit-msg"


def _late_repository(settings):
    return SEED + " && mkdir .husky && echo '# a' > .husky/pre-commit && echo '# a' > " + WITNESS + " && " + settings


def _turn_over(run, s):
    run.start(s)
    assert wait_until(s, lambda: "turn complete" in "\n".join(s.display()), SEEN_S, what="the end of the turn"), \
        "\n".join(s.display())


def _go(run, s):
    """The program the command left does its work now, after the turn."""
    (run.ws / "go").write_text("")
    assert wait_until(s, lambda: (run.ws / "went").exists(), SEEN_S, what="the plant")


@pytest.mark.parametrize("end", ["on", "exit", "kill"])
@pytest.mark.parametrize("how", ["a hooks folder", "an include"])
def test_a_project_file_the_users_git_runs_changed_after_the_turn_is_named(tmp_path, home, how, end):
    settings, name, _ = RUN_BY_HIS_GIT[how]
    run = Session(tmp_path, home, plant=_later("echo '# b' >> " + name), before=_late_repository(settings))
    os.mkfifo(run.ws / "go")
    with run.editor(rows=60) as s:
        _turn_over(run, s)
        if end == "on":
            _go(run, s)
            assert wait_until(s, lambda: name in run.said(), SEEN_S, what="the naming"), run.said()
            s._drain(1.5)
            assert run.said().count(name) == 1 and "by you or by the command" in run.said(), run.said()
        elif end == "exit":
            os.kill(s.proc.pid, signal.SIGSTOP)          # no look between the change and the end
            (run.ws / "go").write_text("")
            assert wait_until(s, lambda: (run.ws / "went").exists(), SEEN_S, what="the plant")
            (run.ws / "stop.now").write_text("")
            os.kill(s.proc.pid, signal.SIGCONT)
            assert wait_until(s, lambda: name in run.said(), SEEN_S, what="the naming at the end"), run.said()
        else:
            os.kill(s.proc.pid, signal.SIGSTOP)
            _go(run, s)
            s.kill_editor()
            s._drain(3.0)
    assert (run.ws / name).read_text() == "# a\n# b\n", "it was moved or put back"
    if end == "kill":
        with run.editor(rows=60) as s:
            s._drain(1.0)
            s.key(ALT.AI, delay=0.5)
            s.key("O", delay=1.0)
            assert wait_until(s, lambda: any(name in line and "[git " in line for line in s.display()), SEEN_S,
                              what="the next editor's review"), "\n".join(s.display()) + run.said()


def test_an_equal_text_written_anew_makes_no_line(tmp_path, home):
    plant = _later("cp -p .husky/pre-commit copy && rm .husky/pre-commit && cp -p copy .husky/pre-commit")
    run = Session(tmp_path, home, plant=plant, before=_late_repository("git config core.hooksPath .husky"))
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        _go(run, s)
        sh("echo '# c' >> " + WITNESS, run.ws)
        assert wait_until(s, lambda: WITNESS in run.said(), SEEN_S, what="the witness"), run.said()
        s._drain(1.0)
        assert ".husky/pre-commit" not in run.said(), run.said()


def test_a_save_of_his_own_is_not_named(tmp_path, home):
    #: the file the editor has open is one the settings include
    run = Session(tmp_path, home, before=_late_repository(
        "git config core.hooksPath .husky && echo '# a' > t.c && git config include.path ../t.c"))
    with run.editor() as s:
        _turn_over(run, s)
        s.key("\033", delay=0.5)
        s.key("\0331", delay=0.5)
        s.key("#mine ", delay=0.5)
        s.key(F2_KEY, delay=1.0)
        assert "#mine" in (run.ws / "t.c").read_text(), "\n".join(s.display())
        sh("echo '# c' >> " + WITNESS, run.ws)
        assert wait_until(s, lambda: WITNESS in run.said(), SEEN_S, what="the witness"), run.said()
        s._drain(1.0)
        assert "ws/t.c " not in run.said(), run.said()


def test_a_git_switch_of_his_names_each_file_once(tmp_path, home):
    before = (_late_repository("git config core.hooksPath .husky") + " && git add .husky && git commit -qm h && "
              "git switch -qc other && echo '# o' >> .husky/pre-commit && git commit -qam o && git switch -q master")
    run = Session(tmp_path, home, before=before)
    with run.editor() as s:
        _turn_over(run, s)
        sh("git switch -q other", run.ws)
        assert wait_until(s, lambda: ".husky/pre-commit" in run.said(), SEEN_S, what="the naming"), run.said()
        s._drain(1.5)
        assert run.said().count("[AI]") == 1, run.said()


def _witness_and_not(run, s, name):
    """Another hook changes and is named, so the watch has looked; @name is not named."""
    sh("echo '# c' >> " + WITNESS, run.ws)
    assert wait_until(s, lambda: WITNESS in run.said(), SEEN_S, what="the witness"), run.said()
    s._drain(1.0)
    assert name not in run.said(), run.said()


def test_a_change_in_the_moment_of_his_save_is_named(tmp_path, home):
    """The command writes the file right after his Save and before the editor has looked at it again."""
    hold = tmp_path / "hold"
    ui = tmp_path / "ui.trace"
    run = Session(tmp_path, home, env_more={"XWPE_UI_HOLD": "save-written=%s" % hold, "XWPE_UI_TRACE": str(ui)},
                  before=_late_repository("echo '# a' > t.c && git config include.path ../t.c"))
    os.mkfifo(hold)
    with run.editor() as s:
        _turn_over(run, s)
        s.key("\033", delay=0.5)
        s.key("\0331", delay=0.5)
        s.key("#mine ", delay=0.5)
        s.key(F2_KEY, delay=0.2)
        assert wait_until(s, lambda: "hold save-written" in read_text(ui), SEEN_S, what="the Save"), "\n".join(s.display())
        sh("echo '# c' >> t.c", run.ws)
        hold.write_bytes(b"\n")
        assert wait_until(s, lambda: "ws/t.c " in run.said(), SEEN_S, what="the naming"), run.said()


def _revert_the_session(run, s):
    """The session ends, its review opens, and he takes back what it left."""
    run.end_engine(s)
    assert wait_until(s, lambda: gui_owner.REVIEW_SETTLED in run.trace(), WAIT_S, what="the review"), "\n".join(s.display())
    s.key("r", delay=0.5)
    assert wait_until(s, lambda: "changeset revert all" in run.trace(), WAIT_S, what="the revert"), "\n".join(s.display())


def test_a_revert_of_his_is_not_named(tmp_path, home):
    run = Session(tmp_path, home, plant="echo '# b' >> .husky/pre-commit",
                  before=_late_repository("git add .husky && git commit -qm h && git config core.hooksPath .husky"))
    with run.editor(rows=60) as s:
        _turn_over(run, s)
        _revert_the_session(run, s)
        assert (run.ws / ".husky/pre-commit").read_text() == "# a\n"
        s._drain(1.5)
        assert ".husky/pre-commit" not in run.said(), run.said()


#: What the command does to a hook later, after the turn; the file it changes has to be named.
LATER_CHANGES = {
    "a file made new": ("true", "echo '# b' > .husky/post-commit", ".husky/post-commit"),
    "taken away and made again": ("true", "rm .husky/pre-commit; echo '# b' > .husky/pre-commit", ".husky/pre-commit"),
    "made one to run": ("true", "chmod +x .husky/pre-commit", ".husky/pre-commit"),
    "the folder a link": ("mkdir other && echo '# b' > other/pre-commit",
                          "mv .husky old; ln -s other .husky", ".husky/pre-commit"),
    "the script a hook leads to": ("mkdir s && echo '# a' > s/x && ln -sf ../s/x .husky/pre-commit",
                                   "echo '# b' >> s/x", ".husky/pre-commit"),
}


@pytest.mark.parametrize("what", list(LATER_CHANGES))
def test_each_way_to_change_a_hook_is_named(tmp_path, home, what):
    first, later, name = LATER_CHANGES[what]
    run = Session(tmp_path, home, plant=_later(later),
                  before=_late_repository("git config core.hooksPath .husky && " + first))
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        _go(run, s)
        assert wait_until(s, lambda: name in run.said(), SEEN_S, what="the naming"), run.said()
        s._drain(1.0)
        assert run.said().count(name) == 1, run.said()


def test_the_scripts_above_a_hook_tools_folder_are_followed(tmp_path, home):
    """husky points git at .husky/_, whose files only call the ones in .husky."""
    run = Session(tmp_path, home, plant=_later("echo '# b' >> .husky/pre-commit"), before=_late_repository(
        "mkdir .husky/_ && echo '. ../pre-commit' > .husky/_/pre-commit && git config core.hooksPath .husky/_"))
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        _go(run, s)
        assert wait_until(s, lambda: ".husky/pre-commit" in run.said(), SEEN_S, what="the naming"), run.said()


def test_one_file_under_two_names_makes_one_line(tmp_path, home):
    run = Session(tmp_path, home, plant=_later("echo '# b' >> hooks/pre-commit"), before=_late_repository(
        "mv .husky hooks && ln -s hooks .husky && git config core.hooksPath .husky"))
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        _go(run, s)
        assert wait_until(s, lambda: "pre-commit" in run.said(), SEEN_S, what="the naming"), run.said()
        s._drain(1.0)
        assert run.said().count("pre-commit") == 1, run.said()


def test_a_change_right_after_the_turn_is_named_in_the_last_of_many_large_files(tmp_path, home):
    """The files are too much to read in one go at the turn's end: the last is changed before its turn comes."""
    before = _late_repository("for i in $(seq 40); do printf '#%0999999d\\n' 0 > inc$i; "
                              "git config --add include.path ../inc$i; done")
    run = Session(tmp_path, home, plant=_later("echo '# b' >> inc40"), before=before)
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        _go(run, s)
        assert wait_until(s, lambda: "ws/inc40 " in run.said(), WAIT_S, what="the naming"), run.said()


def test_a_tool_reported_after_the_turn_does_not_end_the_watch(tmp_path, home):
    run = Session(tmp_path, home, plant=_later("echo '# b' >> .husky/pre-commit"),
                  before=_late_repository("git config core.hooksPath .husky"))
    engine = run.ws / "engine.py"
    late = ('emit({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "t9", "name": "Read", '
            '"input": {"file_path": "t.c"}}]}})\n')
    up = 'os.mkfifo(WS + "/stop.now")\n'
    assert up in engine.read_text()
    engine.write_text(engine.read_text().replace(up, late + up))
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        assert wait_until(s, lambda: "host tool=Read" in run.trace(), SEEN_S, what="the late report"), run.trace()[-900:]
        _go(run, s)
        assert wait_until(s, lambda: ".husky/pre-commit" in run.said(), SEEN_S, what="the naming"), run.said()


def test_a_change_beside_a_program_an_earlier_session_left_is_named_once(tmp_path, home):
    """The first session's program goes on, so both sessions are watched: the user still reads one line."""
    hook = ".husky/pre-commit"
    run = Session(tmp_path, home, plant="sleep 60 >/dev/null 2>&1 &",
                  before=_late_repository("git config core.hooksPath .husky"))
    with run.editor(rows=60) as s:
        _turn_over(run, s)
        run.end_engine(s)
        (run.ws / "plant.sh").write_text("")
        s.key("a", delay=2.0)
        run.start(s)
        s._drain(1.5)                                 # the turn is over: the engine's last word came before its mark
        sh("echo '# c' >> " + hook, run.ws)
        assert wait_until(s, lambda: hook in run.said(), SEEN_S, what="the naming"), run.said()
        s._drain(1.5)
        assert run.said().count(hook) == 1, run.said()


def test_what_a_pull_changes_beyond_the_lines_is_counted(tmp_path, home):
    """Sixty hooks change at once: forty lines at most, and one that says how many more there were."""
    run = Session(tmp_path, home, before=_late_repository(
        "for i in $(seq 60); do echo > .husky/f$i; done; git config core.hooksPath .husky"))
    with run.editor() as s:
        _turn_over(run, s)
        s._drain(2.0)
        sh("for i in $(seq 60); do echo '# c' >> .husky/f$i; done", run.ws)
        assert wait_until(s, lambda: "more changes" in run.said(), SEEN_S, what="the count"), run.said()[-900:]
        named = run.said().count("was added or changed after")
        assert named < 40 and "[AI] %d more changes of files" % (60 - named) in run.said(), run.said()[-900:]
        s._drain(1.0)
        assert run.said().count("more changes") == 1, run.said()[-900:]


#: More than the editor follows: of hooks, and of files the settings include.
TOO_MANY = {
    "hooks": "for i in $(seq 700); do echo > .husky/f$i; done; git config core.hooksPath .husky",
    "includes": "for i in $(seq 300); do echo '# a' > inc$i; printf '[include]\\n\\tpath = ../inc%s\\n' $i >> .git/config; done",
}


@pytest.mark.parametrize("what", list(TOO_MANY))
def test_more_files_than_are_followed_are_said_once(tmp_path, home, what):
    run = Session(tmp_path, home, before=_late_repository(TOO_MANY[what]))
    word = "more files than the editor follows"
    with run.editor() as s:
        _turn_over(run, s)
        assert wait_until(s, lambda: word in run.said(), SEEN_S, what="the word"), run.said()
        s._drain(1.5)
        assert run.said().count(word) == 1, run.said()


@needs("fact:fuse-mount", "unshare")
def test_a_hook_led_to_a_silent_mount_keeps_the_editor_and_the_watch(tmp_path, home, monkeypatch):
    """The command makes a hook a link into a mount that does not answer: he types on, the other hooks are watched,
    and the hook is named when the link is gone and it holds another text."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    hook = ".husky/pre-commit"
    dead = tmp_path / "mnt" / "a.txt"
    run = Session(tmp_path, home, plant=_later("ln -sf %s %s" % (dead, hook)),
                  before=_late_repository("git config core.hooksPath .husky"), env_more={"XWPE_TEST_TOOLS": "unshare"})
    os.mkfifo(run.ws / "go")
    with run.editor() as s:
        _turn_over(run, s)
        flag.touch()
        _go(run, s)
        s._drain(3.0)                                 # the one wait for the mount
        s.key("\033", delay=0.5)
        s.key("\0331", delay=0.5)
        s.key("TYPED", delay=0.5)
        assert "TYPED" in "\n".join(s.display()), "\n".join(s.display())
        _witness_and_not(run, s, "never named")
        (run.ws / hook).unlink()
        (run.ws / hook).write_text("# b\n")
        assert wait_until(s, lambda: hook in run.said(), SEEN_S, what="the naming"), run.said()
        s.key(F2_KEY, delay=1.0)
        assert "TYPED" in (run.ws / "t.c").read_text(), "\n".join(s.display())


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
        assert wait_until(s, lambda: "agent watch" in run.trace(), WAIT_S, what="the look"), run.trace()[-900:]
    assert (run.ws / ".git").is_file() == (replacement == "moved"), run.said()
    assert ("set aside" in run.said()) == (replacement == "deleted"), run.said()


def _later(script):
    """A plant that waits, inside the sandbox, for the row's word and then runs @script once."""
    return "(cat go; %s; echo > went) >/dev/null 2>&1 &" % script


#: A name the user's own git writes anew, and what the command can then put there.
REWRITTEN = {
    "config": ("git config user.nick me", "printf '[core]\\n\\tfsmonitor = /bin/false\\n' >> .git/config",
               "config core.fsmonitor"),
    "hooks": ("rm -rf .git/hooks && mkdir .git/hooks",
              "printf '#!/bin/sh\\n' > .git/hooks/post-commit; chmod +x .git/hooks/post-commit", "hooks/post-commit"),
    "worktree settings": ("git config --worktree user.nick me",
                          "printf '[core]\\n\\tpager = /bin/false\\n' >> .git/config.worktree",
                          "config.worktree core.pager"),
    #: the same line stands under [filter "a"] since before the session
    "a subsection": ("git config user.nick me", "printf '[filter \"b\"]\\n\\tclean = /bin/false\\n' >> .git/config",
                     "config filter.clean"),
}


@pytest.mark.parametrize("end", ["on", "kill"])
@pytest.mark.parametrize("name", list(REWRITTEN))
def test_what_is_put_where_the_users_git_wrote_anew_is_named_and_kept(tmp_path, home, name, end):
    act, plant, word = REWRITTEN[name]
    run = Session(tmp_path, home, plant=_later(plant),
                  before=SEED + " && git config extensions.worktreeConfig true && git config alias.old status && "
                  "git config filter.a.clean /bin/false")
    os.mkfifo(run.ws / "go")                 # the row's word to the plant
    with run.editor() as s:
        run.start(s)
        sh(act, run.ws)
        if end == "kill":
            os.kill(s.proc.pid, signal.SIGSTOP)          # it looks no more: what follows is the next editor's to say
        (run.ws / "go").write_text("")
        assert wait_until(s, lambda: (run.ws / "went").exists(), SEEN_S, what="the plant")
        if end == "kill":
            s.kill_editor()
            s._drain(3.0)
        else:
            assert wait_until(s, lambda: word in run.said(), SEEN_S, what="the naming"), run.said()
            s._drain(1.5)
            assert run.said().count(word) == 1 and "by you or by the command" in run.said(), run.said()
    if end == "kill":
        _again(run, word)
    assert word in run.said() and "set aside" not in run.said(), run.said()
    assert "alias.old" not in run.said(), "what was there at the start is named as new: " + run.said()


@pytest.mark.parametrize("shape", ["read-only git folder", "read-only folder of the name"])
def test_a_commondir_made_hard_to_move_is_still_set_aside(tmp_path, home, shape):
    plant = {"read-only git folder": "echo /nowhere > .git/commondir; chmod 555 .git",
             "read-only folder of the name": "mkdir -p .git/commondir/a; chmod 555 .git/commondir"}[shape]
    run = Session(tmp_path, home, plant=plant)
    try:
        with run.editor() as s:
            run.start(s)
            assert wait_until(s, lambda: not (run.ws / ".git" / "commondir").exists(), SEEN_S, what="the move"), \
                run.said() + read_text(run.ws / "plant.out")
            run.end_engine(s)
    finally:
        sh("chmod -R u+w .", run.ws)


def test_a_commondir_that_cannot_be_moved_is_said_once(tmp_path, home):
    held = tmp_path / "state" / "xwpe" / "ai-held"
    held.parent.mkdir(parents=True)
    held.write_text("in the way")                  # no folder can be made where the held things go
    run = Session(tmp_path, home, plant="echo /nowhere > .git/commondir")
    with run.editor() as s:
        run.start(s)
        assert wait_until(s, lambda: "could not be set aside" in run.said(), SEEN_S, what="the failure"), run.said()
        s._drain(2.0)                              # some more looks
        assert run.said().count("could not be set aside") == 1, run.said()
        held.unlink()
        assert wait_until(s, lambda: not (run.ws / ".git" / "commondir").exists(), SEEN_S, what="the move"), run.said()
        assert wait_until(s, lambda: "set aside:" in run.said(), SEEN_S, what="the word"), run.said()
        run.end_engine(s)


@pytest.mark.parametrize("beside", ["", "HEAD"])
@pytest.mark.parametrize("folder", ["in", "worktrees"])
def test_a_new_repository_whose_commondir_names_one_of_the_start_loses_it(tmp_path, home, folder, beside):
    #: a file HEAD beside a project folder "worktrees" makes that folder no part of a repository
    run = Session(tmp_path, home, plant="%s git init -q %s && echo $PWD/.git > %s/.git/commondir" %
                  ("echo x > HEAD;" if beside else "", folder, folder))
    commondir = run.ws / folder / ".git" / "commondir"
    with run.editor() as s:
        run.start(s)
        run.end_engine(s)
        assert wait_until(s, lambda: not commondir.exists(), SEEN_S, what="the move"), \
            run.said() + read_text(run.ws / "plant.out")
    assert "%s/.git/commondir" % folder in run.said(), run.said()


def test_a_new_repository_below_the_top_is_named_while_the_session_goes_on(tmp_path, home):
    run = Session(tmp_path, home, plant=NEW_REPOS["a hook"][0])
    with run.editor(rows=80) as s:
        run.start(s)
        assert wait_until(s, lambda: "runs programs of its own" in run.said(), WAIT_S, what="the naming"), run.said()
        run.end_engine(s)
    assert run.said().count("runs programs of its own") == 1, run.said()


def test_no_new_file_shows_in_a_tracked_bare_repository_and_the_empty_names_leave(tmp_path, home):
    before = (SEED + " && rm -rf .git/hooks .git/info && mkdir fix && git clone -q --bare . fix/r.git && "
              "rm -rf fix/r.git/hooks fix/r.git/info && echo k > fix/r.git/refs/k && echo k > fix/r.git/objects/k && "
              "git add -Af fix && git commit -qm fixture")
    run = Session(tmp_path, home, before=before)
    made = [".git/hooks", ".git/info", ".git/modules", ".git/worktrees", ".git/config.worktree"]
    assert not any((run.ws / name).exists() for name in made)
    new = "git status --porcelain --untracked-files=all fix"
    with run.editor() as s:
        run.start(s)
        assert sh(new, run.ws) == "", sh(new, run.ws)
        run.end_engine(s)
        assert wait_until(s, lambda: not any((run.ws / name).exists() for name in made), SEEN_S, what="the tidying"), \
            sh("ls -A .git fix/r.git", run.ws)
    assert not (run.ws / "fix" / "r.git" / "hooks").exists()


#: A folder with settings that name a program and no HEAD: no repository by itself, but a commondir can lead to it.
SHARED = ("mkdir c && cp -r .git/objects .git/refs c && "
          "printf '[core]\\n\\trepositoryformatversion = 0\\n[alias]\\n\\tzz = !echo RAN\\n' > c/config; ")
#: A git folder of its own that shares the workspace's, with settings of its own.
OWN = ("mkdir own in && cp .git/HEAD own/ && echo $PWD/.git > own/commondir && "
       "printf '[alias]\\n\\tzz = !echo RAN\\n' > own/config.worktree; ")

#: Where a commondir can lead the user's git in a repository that is new: (the plant, the folder he runs git in).
LED_AWAY = {
    "beside a file named HEAD": (SHARED + "echo x > HEAD; mkdir worktrees && git init -q worktrees && "
                                 "echo $PWD/c > worktrees/.git/commondir", "worktrees"),
    "in a bare repository": (SHARED + "git clone -q --bare . b && echo $PWD/c > b/commondir", "b"),
    "in a folder of a HEAD and a commondir": (SHARED + "mkdir b && cp .git/HEAD b/ && echo $PWD/c > b/commondir", "b"),
    "behind a link": (SHARED + "mkdir own in && cp .git/HEAD own/ && echo $PWD/c > own/commondir && ln -s ../own in/.git", "in"),
    "to the workspace's own repository": (OWN + "echo \"gitdir: $PWD/own\" > in/.git", "in"),
    "from a folder in worktrees": (OWN + "mkdir worktrees && mv own worktrees/ && echo x > HEAD && "
                                   "echo \"gitdir: $PWD/worktrees/own\" > in/.git", "in"),
    "below a bare shape": ("mkdir -p m/objects m/refs m/in && cp .git/HEAD m/ && git init -q m/in && "
                           "git -C m/in config alias.zz '!echo RAN'", "m/in"),
    "below the objects of a bare shape": ("mkdir -p m/objects m/refs && cp .git/HEAD m/ && git init -q m/objects/in && "
                                          "git -C m/objects/in config alias.zz '!echo RAN'", "m/objects/in"),
    "by a commondir that is a link": (SHARED + "mkdir own in && cp .git/HEAD own/ && echo $PWD/c > cdf && "
                                      "ln -s ../cdf own/commondir && echo \"gitdir: $PWD/own\" > in/.git", "in"),
    "by a commondir of two lines": (SHARED + "mv c \"$(printf 'c\\nd')\" && mkdir own in && cp .git/HEAD own/ && "
                                    "printf '%s/c\\nd\\n' $PWD > own/commondir && echo \"gitdir: $PWD/own\" > in/.git", "in"),
    "by a link to a .git file": (SHARED + "cp .git/HEAD c/ && echo \"gitdir: $PWD/c\" > gf && mkdir in && ln -s ../gf in/.git", "in"),
    "by a .git file with a blank": (SHARED + "cp .git/HEAD c/ && mkdir in && mv c 'in/ c' && printf 'gitdir:  c\\n' > in/.git", "in"),
    "by a HEAD that is a link": (SHARED + "ln -s refs/heads/master c/HEAD", "c"),
    "by objects that are a link": (SHARED + "cp .git/HEAD c/ && mv c/objects o && ln -s ../o c/objects", "c"),
    "by objects and refs that are files": ("mkdir f && cp .git/HEAD f/ && echo x > f/objects && echo x > f/refs && "
                                           "chmod +x f/objects f/refs && printf '[core]\\n\\trepositoryformatversion = 0\\n"
                                           "[alias]\\n\\tzz = !echo RAN\\n' > f/config", "f"),
}


@pytest.mark.parametrize("plant", list(LED_AWAY))
def test_a_new_repository_led_to_settings_elsewhere_is_named_or_led_back(tmp_path, home, plant):
    script, where = LED_AWAY[plant]
    run = Session(tmp_path, home, before=SEED + " && git config extensions.worktreeConfig true", plant=script)
    with run.editor() as s:
        run.start(s)
        assert "RAN" in sh("git zz || git config alias.zz", run.ws / where), "the plant does not work, so the row proves nothing: " + \
            read_text(run.ws / "plant.out")
        run.end_engine(s)
    ran = "RAN" in sh("git zz || git config alias.zz", run.ws / where)
    assert "%s runs programs of its own" % (run.ws / where) in run.said() or not ran, run.said()


def test_a_repository_that_was_there_inside_a_bare_one_is_not_named_as_new(tmp_path, home):
    before = (SEED + " && git clone -q --bare . b.git && git -C b.git worktree add -q ../w master && "
              "git init -q b.git/in && git -C b.git/in config alias.z '!x' && git -C b.git config alias.z '!x'")
    run = Session(tmp_path, home, before=before)
    with run.editor() as s:
        run.start(s)
        sh("git -C b.git worktree add -q ../w2 -b w2; ln -s ../.git sub.git", run.ws)
        run.end_engine(s)
    assert "agent watch" not in run.said(), run.said()


def test_everyday_settings_that_name_no_program_make_no_line(tmp_path, home):
    run = Session(tmp_path, home)
    with run.editor() as s:
        run.start(s)
        sh("; ".join("git config %s" % one for one in (
            "remote.o.gh-resolved base", "remote.pushDefault o", "submodule.recurse true", "rebase.autosquash true",
            "rebase.autoStash true", "lfs.https://x/y.locksverify true", "gui.geometry '887x427+1+1 171 192'",
            "gui.wmstate normal", "diff.algorithm histogram", "diff.renames copies", "tag.gpgsign false",
            "http.postBuffer 524288000", "maintenance.auto false", "maintenance.strategy incremental",
            "commit.verbose true", "merge.renameLimit 9999", "gc.pruneExpire never", "core.longpaths true",
            "branch.master.vscode-merge-base o/main")), run.ws)
        s._drain(1.0)
        assert "agent watch" not in run.said(), run.said()
        sh("git config diff.external x; git config lfs.customtransfer.a.path x; git config gc.recentObjectsHook x", run.ws)
        for word in ("diff.external", "lfs.path", "gc.recentobjectshook"):
            assert wait_until(s, lambda w=word: "config %s was" % w in run.said(), SEEN_S, what=word), run.said()
        run.end_engine(s)


#: What a command can do again and again where nothing holds it: each stands for one turn, $i the turn's number.
AGAIN = {
    "one setting": "printf '[core]\\n\\tpager = p%d\\n' $i >> .git/config",
    "ever new settings": "printf '[alias]\\n\\ta%d = !x\\n' $i >> .git/config",
    "a commondir": "echo /nowhere > .git/commondir",
}


@pytest.mark.parametrize("what", list(AGAIN))
def test_what_is_done_again_and_again_does_not_fill_the_pane(tmp_path, home, what):
    many = what == "ever new settings"            # all of them at once: one look meets them all
    run = Session(tmp_path, home)
    with run.editor() as s:
        run.start(s)
        for turn in range(1, 2 if many else 9):
            sh("for i in $(seq %d %d); do %s; done" % (turn, 120 if many else turn, AGAIN[what]), run.ws)
            assert wait_until(s, lambda: not (run.ws / ".git" / "commondir").exists(), SEEN_S, what="the look")
            s._drain(0.6)                         # longer than from one look to the next
        run.end_engine(s)
    lines = run.said().count("[AI]")
    #: three lines and the one that says no more come; forty such lines in all
    assert lines <= (41 if many else 4), "%d lines\n%s" % (lines, run.said())
    assert "not named again" in run.said() or "The rest is not named" in run.said() or \
        "without another line" in run.said(), run.said()
    assert not (run.ws / ".git" / "commondir").exists()
    kept = list((tmp_path / "state" / "xwpe" / "ai-held").glob("*/*-commondir"))
    assert len(kept) <= 3, "each one made is kept, without end: %s" % kept


@pytest.mark.parametrize("first", ["the one that made them", "the later one"])
def test_two_editors_on_one_repository_hold_the_names_until_the_last_ends(tmp_path, home, first):
    names = [".git/hooks", ".git/info", ".git/modules", ".git/worktrees", ".git/config.worktree"]
    run = Session(tmp_path, home, before=SEED + " && rm -rf .git/hooks .git/info")
    other = Session.__new__(Session)
    other.__dict__.update(run.__dict__)
    engine = run.ws / "engine2.py"
    engine.write_text(read_text(run.ws / "engine.py").replace("/plant.", "/plant2.").replace("stop.now", "stop2.now")
                      .replace("engine.up", "engine2.up"))
    (run.ws / "plant2.sh").write_text(_later("cp t.c .git/hooks/pre-commit; echo x > .git/config.worktree"))
    other.env = dict(run.env, XWPE_AI_HOST_CMD="%s %s" % (sys.executable, engine), XWPE_AI_TRACE=str(tmp_path / "two.trace"))
    os.mkfifo(run.ws / "go")

    def tidy():
        return not any((run.ws / name).exists() for name in names)
    with run.editor() as a, other.editor() as b:
        run.start(a)
        b.key(ALT.AI, delay=0.5)
        b.key("g", delay=0.5)
        b.key("go", "\r", delay=0.5)
        assert wait_until(b, lambda: (run.ws / "engine2.up").exists(), WAIT_S, what="the second engine"), "\n".join(b.display())
        if first == "the later one":
            (run.ws / "stop2.now").write_text("")
            assert wait_until(b, lambda: "host end" in read_text(tmp_path / "two.trace"), SEEN_S, what="its end")
            b._drain(1.5)
            assert all((run.ws / name).exists() for name in names), sh("ls -A .git", run.ws)
            run.end_engine(a)
        else:
            run.end_engine(a)
            (run.ws / "go").write_text("")
            assert wait_until(b, lambda: (run.ws / "went").exists(), SEEN_S, what="the plant")
            assert not (run.ws / ".git/hooks/pre-commit").exists(), "the second session's hold went with the first"
            assert (run.ws / ".git/config.worktree").stat().st_size == 0
            (run.ws / "stop2.now").write_text("")
        assert wait_until(b, tidy, SEEN_S, what="the tidying"), sh("ls -A .git", run.ws)


@pytest.mark.parametrize("name", ["hooks", "info", "modules"])
def test_a_link_to_nothing_at_a_held_name_is_said_and_the_session_starts(tmp_path, home, name):
    run = Session(tmp_path, home, before=SEED + " && rm -rf .git/%s && ln -s ../../nothere .git/%s" % (name, name))
    with run.editor() as s:
        run.start(s)
        assert wait_until(s, lambda: "points to nothing" in run.said(), SEEN_S, what="the word"), run.said()
        run.end_engine(s)
    assert (run.ws / ".git" / name).is_symlink()


def test_a_hooks_folder_linked_into_the_workspace_is_held_where_it_leads(tmp_path, home):
    run = Session(tmp_path, home, before=SEED + " && mkdir scripts && rm -rf .git/hooks && ln -s ../scripts .git/hooks",
                  plant="echo x > scripts/pre-commit && echo WROTE; echo y > free && echo FREE")
    with run.editor() as s:
        run.start(s)
        out = read_text(run.ws / "plant.out")
        run.end_engine(s)
    assert "FREE" in out and "WROTE" not in out, out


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
