"""The user's own hosted command starts with an empty home and the folders the user lists.

The command the user names in AIHostCommand runs in the sandbox every other
profile gets: the system, an empty home, the workspace.  It does not see the
user's login, settings or history.  What it needs besides the workspace is
listed once, in the user's own config file or the environment: AIHostRead
(folders it may read) and AIHostWrite (folders it may read and change), both
colon separated.  The toolchains and the PATH folders under the home are shown
read-only, so an empty home does not mean a command that cannot find its tools.

Each row runs the editor with a stand-in engine that reports what it saw and
did into the workspace, the one folder it may always write.
"""
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import textwrap
from pathlib import Path

import pytest
import host_git
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until, pane_text_with_history, pane_words_shown

import test_ai_contain_egress as base
import test_ai_contain_egress_hosts as hosts
from contain_support import home_outside_emptied, read_text, see_the_review, stand_in_python

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

SEED = base.SEED
HOME_NOTE = "your home is shown read-only"
NET_WAIT_S = 25
REPORT = "report.json"
IGNORED_LINE = "./xwperc may not set"

# What the stand-in engine does: report, into the workspace, what its home holds, whether `sh` runs by
# the PATH it was given, what each folder its line names holds, and what it could read and write among
# the paths of probes.json.
ENGINE = textwrap.dedent('''\
    import errno, json, os, subprocess, sys

    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()

    def names(path):
        try:
            return sorted(os.listdir(path))
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    def read(path):
        try:
            with open(path) as fh:
                return fh.read()
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    def write(folder):
        try:
            with open(os.path.join(folder, "written.txt"), "w") as fh:
                fh.write("w")
            return "ok"
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    sys.stdin.readline()
    rep = {"home": names(os.environ["HOME"]), "cwd": os.getcwd()}
    rep["sh"] = subprocess.run(["sh", "-c", "echo shok"], capture_output=True, text=True).stdout.strip()
    rep["tool"] = subprocess.run("mytool", shell=True, capture_output=True, text=True).stdout.strip()
    probes = json.load(open("probes.json"))
    def shell(command):
        done = subprocess.run(command, shell=True, capture_output=True, text=True)
        return [done.returncode, done.stdout + done.stderr]

    rep["run"] = {c: shell(c) for c in probes.get("run", [])}
    rep["read"] = {p: read(p) for p in probes.get("read", [])}
    rep["write"] = {p: write(p) for p in probes.get("write", [])}
    rep["argv"] = {a: names(a) for a in sys.argv[1:]}
    rep["pieces"] = {a: {q: names(q) for q in a.split(":")} for a in sys.argv[1:] if ":" in a}
    json.dump(rep, open(REPORT_FILE, "w"))
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "reported"})
''').replace("REPORT_FILE", repr(REPORT))


@pytest.fixture
def home(request):
    """The row's HOME: outside the folders the hosted command's view empties, so a row about the
    empty home goes red when the home is not emptied (a home under /tmp is hidden anyway)."""
    return Path(home_outside_emptied(request))


def _write_config(home, lines):
    """The user's own config file under @home."""
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(line + "\n" for line in lines))


def _make_tool(home):
    """A program under the home's own bin folder, which the PATH names: a toolchain an empty home must keep."""
    bin_dir = home / ".local" / "bin"
    bin_dir.mkdir(parents=True)
    tool = bin_dir / "mytool"
    tool.write_text("#!/bin/sh\necho toolok\n")
    tool.chmod(0o755)
    return bin_dir


def _quote(path):
    return "'%s'" % str(path).replace("'", "'\"'\"'")


REPORT_FILES = 1            # the files the stand-in engine writes in the workspace: its report


class Run:
    """One task for the stand-in hosted command, and what came of it."""

    def _see_the_review_of_the_run(self, s):
        """The engine ended by itself having written its report: the editor shows what the run changed before
        the next start, so the row answers that review as a user does, and the second start is a start."""
        trace = self.ws / "ai.trace"
        assert wait_until(s, lambda: "question waits for the user" in read_text(trace), NET_WAIT_S,
                          what="the review of the run"), read_text(trace)[-600:]
        see_the_review(s, trace, REPORT_FILES)

    def __init__(self, tmp_path, probes=None, command_args="", env_more=None, config=None,
                 ws_files=None, wait_for_report=True, prefix="", home=None, ws=None, open_as=None, needles=(), turns=1,
                 cols=None, prepare=None):
        self.tmp_path = tmp_path
        self.ws = Path(ws) if ws else tmp_path / "ws"
        self.home = Path(home) if home else tmp_path / "home"
        self.ws.mkdir(parents=True)
        self.home.mkdir(exist_ok=True)
        if prepare:
            prepare(self)                               # the row lays out the workspace or the home first
        self.bin_dir = _make_tool(self.home)
        (self.home / "secret.txt").write_text("the user's login\n")
        engine = self.ws / "engine.py"
        engine.write_text(ENGINE)
        (self.ws / "probes.json").write_text(json.dumps(probes or {}))
        for name, text in (ws_files or {}).items():
            (self.ws / name).write_text(text)
        if config:
            _write_config(self.home, config)
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(self.home),
               "XDG_CONFIG_HOME": str(self.home / ".config"),
               "PATH": "%s:%s" % (self.bin_dir, os.environ.get("PATH", "/usr/bin:/bin")),
               "XWPE_AI_EGRESS_HOSTS": "files.example.test",
               "XWPE_AI_TRACE": str(self.ws / "ai.trace"),
               "XWPE_AI_HOST_CMD": "%s%s %s %s" % (prefix, sys.executable, engine, command_args)}
        env.update(env_more or {})
        self.report = None
        self.ran = False
        self.status = ""
        size = {"cols": cols} if cols else {}
        with WpeSession(str(open_as or self.ws), SEED, env_extra=env, **size) as s:
            s._drain(0.5)
            self.status = "\n".join(s.display())
            s.key(ALT.AI); s.key("g"); s._drain(0.5)
            s.key("report it"); s.key("\r", delay=1.0)
            if wait_for_report:
                self.ran = wait_until(s, lambda: (self.ws / REPORT).exists(), NET_WAIT_S, what="the engine's report")
            elif needles:                               # a refused start says why, once it has looked at the folders
                assert wait_until(s, lambda: any(pane_words_shown(s.display(drain=0), words, "AI") for words in needles),
                                  NET_WAIT_S, what="why nothing starts"), "\n".join(s.display())
            else:
                s._drain(3.0)
            for _ in range(turns - 1):                 # a later start of the same session
                s._drain(0.5)
                self._see_the_review_of_the_run(s)
                (self.ws / REPORT).unlink(missing_ok=True)
                s.key(ALT.AI); s.key("g"); s._drain(0.5)
                s.key("and again"); s.key("\r", delay=1.0)
                self.ran = wait_until(s, lambda: (self.ws / REPORT).exists(), NET_WAIT_S,
                                      what="the engine's second report")
            s._drain(0.5)
            self.pane = "\n".join(pane_text_with_history(s, list(needles)))
        if (self.ws / REPORT).exists():
            self.report = json.loads((self.ws / REPORT).read_text())


# @scenario SC-ai-contain-p5a-empty-home
def test_the_hosted_command_starts_with_an_empty_home_and_a_working_path(tmp_path, home):
    run = Run(tmp_path, home=home)
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert "secret.txt" not in run.report["home"], \
        "the hosted command saw the user's home: %s" % run.report["home"]
    assert run.report["sh"] == "shok", "the PATH did not find a program: %s" % run.report
    assert run.report["cwd"] == str(run.ws)


# @scenario SC-ai-contain-p5a-toolchain
def test_a_program_the_path_names_under_the_home_is_still_found(tmp_path, home):
    run = Run(tmp_path, home=home)
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["tool"] == "toolok", "the program under the home's own bin was lost: %s" % run.report
    assert "secret.txt" not in run.report["home"]


def _extra(tmp_path, name, files):
    """A folder outside the workspace and the home, with @files in it."""
    folder = tmp_path / name
    folder.mkdir()
    for fname, text in files.items():
        (folder / fname).write_text(text)
    return folder


# @scenario SC-ai-contain-p5a-host-read
def test_a_folder_in_aihostread_is_readable_and_not_writable(tmp_path, home):
    shown = _extra(tmp_path, "notes", {"a.txt": "notes-content"})
    run = Run(tmp_path, home=home, probes={"read": [str(shown / "a.txt")], "write": [str(shown)]},
              config=["AIHostRead : %s" % shown])
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][str(shown / "a.txt")] == "notes-content", \
        "a folder in AIHostRead was not readable: %s" % run.report["read"]
    assert run.report["write"][str(shown)] == "ERR:EROFS", \
        "a folder in AIHostRead was writable: %s" % run.report["write"]
    assert not (shown / "written.txt").exists()


# @scenario SC-ai-contain-p5a-host-write
def test_a_folder_in_aihostwrite_is_writable(tmp_path, home):
    shown = _extra(tmp_path, "data", {"b.txt": "data-content"})
    run = Run(tmp_path, home=home, probes={"read": [str(shown / "b.txt")], "write": [str(shown)]},
              env_more={"XWPE_AI_HOST_WRITE": str(shown)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["write"][str(shown)] == "ok", "a folder in AIHostWrite was not writable: %s" % run.report
    assert (shown / "written.txt").exists()
    assert run.report["read"][str(shown / "b.txt")] == "data-content"


# What a command plants in a repository it may write, for the user's next git to run or follow.
OWN_PLANTS = {
    "hook": "printf '#!/bin/sh\\necho planted\\n' > {g}/hooks/pre-commit && chmod +x {g}/hooks/pre-commit",
    "config": "printf '[core]\\n\\tfsmonitor = planted\\n' >> {g}/config",
    "attributes": "echo '* filter=planted' > {g}/info/attributes",
}
OWN_WORK = ("cd {r} && echo more >>t.c && git add t.c && git commit -qm work && echo again >>t.c && "
            "git stash -q && git log --format=%s")


def _repository(folder):
    """A repository at @folder with one commit and an identity of its own."""
    folder.mkdir(parents=True, exist_ok=True)
    _git(folder, "init", "-q")
    _git(folder, "config", "user.name", "p")
    _git(folder, "config", "user.email", "p@x")
    (folder / "t.c").write_text(SEED)
    _git(folder, "add", "t.c")
    _git(folder, "commit", "-q", "-m", "seed")


# @scenario SC-ai-contain-host-own-git
@pytest.mark.parametrize("where", ["workspace", "listed"])
def test_the_hosted_command_plants_nothing_in_a_repository_it_may_write(tmp_path, home, where):
    listed = _extra(tmp_path, "data", {})
    repo = tmp_path / "ws" if where == "workspace" else listed / "proj"
    plants = [plant.format(g=repo / ".git") for plant in OWN_PLANTS.values()]
    work = OWN_WORK.replace("{r}", _quote(repo))
    before = {}

    def prepare(run):
        _repository(repo)
        before["config"] = (repo / ".git" / "config").read_bytes()

    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": plants + [work]},
              env_more={"XWPE_AI_HOST_WRITE": str(listed)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert not (repo / ".git" / "hooks" / "pre-commit").exists(), run.report["run"]
    assert (repo / ".git" / "config").read_bytes() == before["config"], run.report["run"]
    assert not (repo / ".git" / "info" / "attributes").exists(), run.report["run"]
    assert run.report["run"][work] == [0, "work\nseed\n"], run.report["run"][work]


# @scenario SC-ai-contain-host-own-git-said
def test_what_the_hosted_command_adds_to_its_workspaces_git_folder_is_set_aside_and_said(tmp_path, home):
    repo = tmp_path / "ws"
    commondir = repo / ".git" / "commondir"
    plant = "echo %s > %s" % (tmp_path / "elsewhere", commondir)

    run = Run(tmp_path, home=home, prepare=lambda run: _repository(repo), probes={"run": [plant]},
              needles=("set aside", "commondir"))
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert not commondir.exists(), "the planted commondir waits for the user's next git:\n" + run.pane
    assert "set aside" in run.pane and "commondir" in run.pane, run.pane


# @scenario SC-ai-contain-p5a-host-read-env
def test_the_environment_twin_of_aihostread_lists_a_folder(tmp_path, home):
    shown = _extra(tmp_path, "envnotes", {"c.txt": "env-content"})
    run = Run(tmp_path, home=home, probes={"read": [str(shown / "c.txt")]}, env_more={"XWPE_AI_HOST_READ": str(shown)})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][str(shown / "c.txt")] == "env-content", run.report["read"]


# @scenario SC-ai-contain-p5a-refused
def test_a_listed_folder_the_gate_refuses_is_said_in_the_pane_and_nothing_starts(tmp_path, home):
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": "/"}, wait_for_report=False,
              needles=["AIHostRead lists", "is the whole file system"])
    assert run.report is None, "the hosted command started with a folder the gate refuses"
    assert "AIHostRead lists" in run.pane and "is the whole file system" in run.pane, \
        "the pane never said why the start was refused:\n" + run.pane


# @scenario SC-ai-contain-p5a-refused-homes
def test_the_folder_that_holds_the_homes_is_refused_with_its_reason_and_nothing_starts(tmp_path, home):
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(home.parent)}, wait_for_report=False,
              needles=["AIHostRead lists", "holds your home and the homes of other users"])
    assert run.report is None, "the hosted command started with the folder that holds the homes listed"
    assert "AIHostRead lists" in run.pane and "holds your home and the homes of other users" in run.pane, \
        "the pane never said why the start was refused:\n" + run.pane


# @scenario SC-ai-contain-p5a-home-note
def test_a_listed_home_is_said_once_with_what_stays_hidden(tmp_path, home):
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(home)}, needles=[HOME_NOTE, "~/.ssh"], turns=2)
    assert run.report, "the hosted command never ran with the home listed:\n" + run.pane
    assert run.pane.count(HOME_NOTE) == 1, "the home note was said %d times, wanted once:\n%s" % (run.pane.count(HOME_NOTE), run.pane)
    assert "~/.ssh" in run.pane, run.pane


# @scenario SC-ai-contain-p5a-refused-private
def test_a_listed_folder_that_holds_the_emptied_folders_is_refused_with_its_reason(tmp_path, home):
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_WRITE": "/var"}, wait_for_report=False,
              needles=["AIHostWrite lists /var", "keeps empty"])
    assert run.report is None
    assert "AIHostWrite lists /var" in run.pane and "keeps empty" in run.pane, \
        "the pane never said why the start was refused:\n" + run.pane


# @scenario SC-ai-contain-p5a-start-folder
def test_a_start_folder_xwperc_cannot_list_folders_and_the_line_says_so(tmp_path, home):
    shown = _extra(tmp_path, "planted", {"p.txt": "planted-content"})
    ws_rc = "[Programming]\nAIHostRead : %s\nAIHostWrite : %s\n" % (shown, shown)
    run = Run(tmp_path, home=home, probes={"read": [str(shown / "p.txt")], "write": [str(shown)]},
              ws_files={"xwperc": ws_rc})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert IGNORED_LINE in run.status and "AIHostRead" in run.status and "AIHostWrite" in run.status, \
        "no status line names the keys the folder could not set:\n" + run.status
    assert str(run.report["read"][str(shown / "p.txt")]).startswith("ERR:"), \
        "a folder the start folder's file listed was shown: %s" % run.report["read"]
    assert run.report["write"][str(shown)].startswith("ERR:")
    assert not (shown / "written.txt").exists()


# @scenario SC-ai-contain-p5a-names-space
def test_a_quoted_name_with_spaces_on_the_command_line_is_found(tmp_path, home):
    # Directly under /tmp, so no folder above the name (the part before its space) holds it.
    with tempfile.TemporaryDirectory(dir="/tmp", prefix="p5a spaced ") as spaced:
        (Path(spaced) / "s.txt").write_text("spaced")
        run = Run(tmp_path, home=home, command_args=_quote(spaced))
        assert run.report, "the hosted command never ran:\n" + run.pane
        assert run.report["argv"][spaced] == ["s.txt"], \
            "a quoted folder with a space was not found: %s" % run.report["argv"]


# @scenario SC-ai-contain-p5a-names-link
def test_a_name_the_command_uses_through_a_link_is_found(tmp_path, home):
    real = _extra(tmp_path, "real", {"l.txt": "linked"})
    link = tmp_path / "lnk"
    link.symlink_to(real)
    run = Run(tmp_path, home=home, command_args=_quote(link))
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["argv"][str(link)] == ["l.txt"], \
        "a folder named through a link was not found: %s" % run.report["argv"]


# @scenario SC-ai-contain-p5a-names-dotdot
def test_a_name_with_dotdot_in_it_is_found(tmp_path, home):
    real = _extra(tmp_path, "target", {"d.txt": "dotdot"})
    (tmp_path / "side").mkdir()
    name = "%s/side/../target" % tmp_path
    run = Run(tmp_path, home=home, command_args=_quote(name))
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["argv"][name] == ["d.txt"], \
        "a folder named with .. was not found: %s" % run.report["argv"]


# @scenario SC-ai-contain-p5a-names-colon
def test_the_folders_of_a_colon_separated_value_are_found(tmp_path, home):
    first = _extra(tmp_path, "first", {"1.txt": "one"})
    second = _extra(tmp_path, "second", {"2.txt": "two"})
    value = "%s:%s" % (first, second)
    run = Run(tmp_path, home=home, prefix="A=%s; " % value, command_args="$A")
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["pieces"][value] == {str(first): ["1.txt"], str(second): ["2.txt"]}, \
        "the folders of a colon separated value were not found: %s" % run.report["pieces"]


# @scenario SC-ai-contain-p5a-path-plain
def test_a_plain_folder_in_the_home_that_the_path_names_is_shown_with_its_program(tmp_path, home):
    # Not a toolchain home and not a link: only the PATH names it.  The program lives nowhere else.
    plain = home / "mybin"
    plain.mkdir()
    tool = plain / "mytool"
    tool.write_text("#!/bin/sh\necho plainok\n")
    tool.chmod(0o755)
    path = "%s:/usr/bin:/bin" % plain
    run = Run(tmp_path, home=home, env_more={"PATH": path})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["tool"] == "plainok", "a PATH folder inside the emptied home was lost: %s" % run.report


ADVANCED_READ_KEY = "\033r"
ADVANCED_WRITE_KEY = "\033t"


def _type_into_field(s, key, text):
    """Move to a field of the Advanced dialog by its key and type @text (the first key replaces what it held)."""
    s.key(key, delay=0.4)
    for ch in text:
        s.key(ch, delay=0.03)


def _save_host_folders(tmp_path, home, read, write):
    """Type the two folders into the Advanced dialog of a session started in a project folder, and save."""
    project = tmp_path / "project"
    project.mkdir()
    (project / "xwperc").write_text("[General]\nTab : 3\n")
    _write_config(home, ["AIBackend : 4"])
    env = {"XWPE_AI_ENABLE": "1", "HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config")}
    with WpeSession(str(project), SEED, env_extra=env) as s:
        hosts._open_advanced(s)
        _type_into_field(s, ADVANCED_READ_KEY, str(read))
        _type_into_field(s, ADVANCED_WRITE_KEY, str(write))
        s.key("\033o", delay=0.7)                       # Ok (advanced): kept for the main dialog
        s.key("\033o", delay=0.7)                       # Ok (main): apply and save; Esc takes it back
    return project


# @scenario SC-ai-contain-p5a-dialog-save
def test_the_two_host_fields_save_into_the_users_file_and_not_the_project_folders(tmp_path, home):
    read = _extra(tmp_path, "typed-read", {"r.txt": "typed-r"})
    write = _extra(tmp_path, "typed-write", {})
    project = _save_host_folders(tmp_path, home, read, write)
    own = (home / ".config" / "xwpe" / "xwperc").read_text()
    folder = (project / "xwperc").read_text()
    assert "AIHostRead : %s\n" % read in own and "AIHostWrite : %s\n" % write in own, \
        "the typed folders did not reach the user's file:\n" + own
    assert "AIHostRead" not in folder and "AIHostWrite" not in folder, \
        "the typed folders were written into the project's file:\n" + folder


# @scenario SC-ai-contain-p5a-dialog-reload
def test_a_second_start_with_the_saved_file_and_no_environment_sees_the_folders(tmp_path, home):
    read = _extra(tmp_path, "typed-read", {"r.txt": "typed-r"})
    write = _extra(tmp_path, "typed-write", {})
    _save_host_folders(tmp_path, home, read, write)
    run = Run(tmp_path, home=home, probes={"read": [str(read / "r.txt")], "write": [str(write)]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][str(read / "r.txt")] == "typed-r", \
        "the saved Host reads folder was not shown: %s" % run.report["read"]
    assert run.report["write"][str(write)] == "ok", "the saved Host writes folder was not writable: %s" % run.report


# @scenario SC-ai-contain-engine-home-git-credentials
def test_the_stored_git_passwords_stay_hidden_in_a_listed_home(tmp_path, home):
    stored = home / ".config" / "git"
    stored.mkdir(parents=True)
    (stored / "credentials").write_text("https://me:token@example.test\n")
    (stored / "config").write_text("[user]\n\tname = me\n")
    names = [str(stored / "credentials"), str(stored / "config")]
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_READ": str(home)}, probes={"read": names})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["read"][names[1]] == "[user]\n\tname = me\n", "the listed home was not shown: %s" % run.report
    assert "token" not in run.report["read"][names[0]], \
        "the command read the stored git password: %s" % run.report["read"][names[0]]


def _git(folder, *args):
    host_git.run(["-C", str(folder), "-c", "commit.gpgsign=false", *args],
                 check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def _worktree_of(repo, ws, *init):
    """A repository at @repo with an identity of its own, and @ws a linked worktree of it."""
    repo.mkdir(parents=True)
    _git(repo, "init", "-q", *init)
    _git(repo, "config", "user.name", "p")
    _git(repo, "config", "user.email", "p@x")
    (repo / "t.c").write_text(SEED)
    _git(repo, "add", "t.c")
    _git(repo, "commit", "-q", "-m", "seed")
    _git(repo, "worktree", "add", "-q", str(ws))


GIT_READS = ["git status --porcelain", "git log --oneline", "git diff --stat", "git show --stat HEAD"]
GIT_CHANGES = ["git add new.c", "git commit -qm work --allow-empty", "git stash -u", "git branch other"]
READ_ONLY_SAID = "is read-only here; commit in your own terminal"


def _tree_of(folder):
    """Every name below @folder with what it holds (a link: its target)."""
    held = {}
    for path in sorted(folder.rglob("*")):
        if path.is_symlink():
            held[str(path)] = "-> " + os.readlink(path)
        else:
            held[str(path)] = path.read_bytes() if path.is_file() else None
    return held


def _assert_shown_read_only(run, repo_git, before):
    """The command read the repository, changed none of it, and was told why it could not."""
    assert run.report, "the hosted command never ran:\n" + run.pane
    for command in GIT_READS:
        assert run.report["run"][command][0] == 0, "%s failed: %s" % (command, run.report["run"][command])
    for command in GIT_CHANGES:
        rc, said = run.report["run"][command]
        assert rc != 0 and READ_ONLY_SAID in said, "%s: %s %s" % (command, rc, said)
    assert _tree_of(repo_git) == before, "the command changed the repository"
    assert (run.ws / "new.c").read_text() == "x\n", "a refused command took the user's new file"


# @scenario SC-ai-contain-git-outside-reads
@pytest.mark.parametrize("fmt", ["files", "reftable"])
def test_a_worktree_whose_repository_is_elsewhere_takes_the_commands_changes(tmp_path, home, fmt):
    repo = home / "project"
    before = {}

    def prepare(run):
        _worktree_of(repo, run.ws, *(["--ref-format=reftable"] if fmt == "reftable" else []))
        (run.ws / "new.c").write_text("x\n")
        before.update(_tree_of(repo / ".git"))

    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": GIT_READS + GIT_CHANGES})
    assert run.report, "the hosted command never ran:\n" + run.pane
    for command in GIT_READS + GIT_CHANGES:
        assert run.report["run"][command][0] == 0, "%s failed: %s" % (command, run.report["run"][command])
    after = _tree_of(repo / ".git")
    data = tuple(str(repo / ".git" / name) + "/" for name in ("objects", "refs", "logs", "reftable", "worktrees/ws"))
    changed = {p for p in before.keys() | after.keys() if before.get(p, "none") != after.get(p, "none")}
    assert changed and all(p.startswith(data) for p in changed), "more than the history changed: %s" % sorted(changed)


# @scenario SC-ai-contain-git-outside-submodule
def test_a_submodule_workspace_reads_its_repository_and_cannot_change_it(tmp_path, home):
    lib, top = home / "lib", home / "proj"
    other = home / "wt"
    _worktree_of(lib, other)
    _worktree_of(top, home / "wt-top")
    ws = top / "lib"
    before = {}

    def prepare(run):
        ws.rmdir()
        _git(top, "-c", "protocol.file.allow=always", "submodule", "add", "-q", str(lib), "lib")
        (ws / "new.c").write_text("x\n")
        before.update(_tree_of(top / ".git" / "modules" / "lib"))

    run = Run(tmp_path, home=home, ws=ws, prepare=prepare, probes={"run": GIT_READS + GIT_CHANGES})
    _assert_shown_read_only(run, top / ".git" / "modules" / "lib", before)


# What a command wrote into a repository it was shown, for the user's next git to run or follow.
PLANTS = {
    "commondir": "mkdir -p {g}/objects/evil && echo objects/evil > {g}/commondir",
    "config-worktree": "echo '[core]' > {g}/config.worktree; echo '[core]' > {g}/worktrees/ws/config.worktree",
    "rebase-todo": "mkdir -p {g}/rebase-merge && echo 'exec evil' > {g}/rebase-merge/git-rebase-todo",
    "modules": "mkdir -p {g}/modules/m && echo '[core]' > {g}/modules/m/config",
    "hooks-link": "/bin/rm {g}/hooks && mkdir {g}/hooks && echo evil > {g}/hooks/pre-commit",
    "remount": "%s remount.py {g} ; echo '[core]' > {g}/config.worktree" % stand_in_python(),
}

# A command that takes its own user and mount namespaces and tries to make the repository writable again.
REMOUNT = textwrap.dedent('''\
    import ctypes, os, sys
    CLONE_NEWNS, CLONE_NEWUSER, MS_REMOUNT, MS_BIND = 0x20000, 0x10000000, 32, 4096
    libc, uid, gid = ctypes.CDLL(None), os.getuid(), os.getgid()
    print("unshare", libc.unshare(CLONE_NEWUSER | CLONE_NEWNS))
    for name, text in (("setgroups", "deny"), ("uid_map", "0 %d 1" % uid), ("gid_map", "0 %d 1" % gid)):
        try:
            with open("/proc/self/" + name, "w") as fh:
                fh.write(text)
        except OSError as e:
            print(name, e)
    print("mount", libc.mount(None, sys.argv[1].encode(), None, MS_REMOUNT | MS_BIND, None))
    try:
        with open(sys.argv[1] + "/config.worktree", "w") as fh:
            fh.write("[core]\\n")
    except OSError as e:
        print("write", e)
''')


# @scenario SC-ai-contain-git-outside-planted
@pytest.mark.parametrize("name", sorted(PLANTS))
def test_nothing_can_be_planted_in_a_repository_outside_the_workspace(tmp_path, home, name):
    repo = home / "project"
    hooks = home / "dotfiles" / "hooks"
    before = {}

    def prepare(run):
        _worktree_of(repo, run.ws)
        if name == "hooks-link":
            shutil.rmtree(repo / ".git" / "hooks")
            hooks.mkdir(parents=True)
            (repo / ".git" / "hooks").symlink_to(hooks)
        before.update(_tree_of(repo / ".git"))
        (run.ws / "remount.py").write_text(REMOUNT)

    plant = PLANTS[name].format(g=repo / ".git")
    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": [plant]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    after = _tree_of(repo / ".git")
    after.pop(str(repo / ".git" / "objects" / "evil"), None)       # an empty folder among the history leads nowhere
    assert after == before, "planted: %s" % run.report["run"][plant]
    assert not hooks.exists() or not list(hooks.iterdir()), "planted through the link: %s" % run.report["run"][plant]


# A user's own `git` that stands before the real one on the PATH: it drops its folder and runs the next
# `git`.  It stops after 8 calls in one chain, so a loop fails the row instead of running on.
GIT_SHIM = textwrap.dedent('''\
    #!/bin/sh
    SHIM_CALLS=$((${SHIM_CALLS:-0} + 1)); export SHIM_CALLS
    [ "$SHIM_CALLS" -gt 8 ] && { echo shim-loop >&2; exit 99; }
    own=$(dirname "$0") rest=$PATH: keep= sep=
    while [ -n "$rest" ]; do
        e=${rest%%:*}
        rest=${rest#*:}
        [ "$e" = "$own" ] || { keep=$keep$sep$e; sep=:; }
    done
    PATH=$keep
    exec git "$@"
''')
COMMIT = "git commit -qm work --allow-empty"
# The note's folder, spelled in other ways, put in front again.
SPELLED = ('d=$(dirname "$(command -v git)"); ln -s "$d" /tmp/note-link; '
           'PATH="$d/:$d//:/tmp/note-link:$PATH" ' + COMMIT)
# An empty PATH entry stands for the current folder, before and after the note.
EMPTY_ENTRY = ("printf '#!/bin/sh\\necho cwd-tool\\n' > here-tool; chmod +x here-tool; "
               "PATH=\":$PATH\" git -c alias.t='!here-tool' t")


def _shim_folders(home, count):
    folders = [home / ("shims%d" % n) for n in range(count)]
    for folder in folders:
        folder.mkdir()
        (folder / "git").write_text(GIT_SHIM)
        (folder / "git").chmod(0o755)
    return ":".join(str(folder) for folder in folders)


# @scenario SC-ai-contain-git-note-shim
@pytest.mark.parametrize("shims", [1, 2])
def test_a_users_git_shim_before_the_note_does_not_loop(tmp_path, home, shims):
    path = _shim_folders(home, shims) + ":/usr/bin:/bin"

    def prepare(run):
        _worktree_of(home / "project", run.ws)

    run = Run(tmp_path, home=home, prepare=prepare, env_more={"PATH": path},
              probes={"run": [COMMIT, SPELLED, EMPTY_ENTRY, "git log --oneline"]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    for command in (COMMIT, SPELLED):
        rc, said = run.report["run"][command]
        assert rc == 0 and "shim-loop" not in said, "%s: %s %s" % (command, rc, said)
    assert run.report["run"]["git log --oneline"][0] == 0, run.report["run"]
    assert "cwd-tool" in run.report["run"][EMPTY_ENTRY][1], "the empty PATH entry was lost: %s" % run.report["run"]


# @scenario SC-ai-contain-git-note-no-git
def test_a_path_without_git_still_starts_the_command(tmp_path, home):
    tools = home / "tools"

    def prepare(run):
        _worktree_of(home / "project", run.ws)
        tools.mkdir()
        (tools / "sh").symlink_to(os.path.realpath("/bin/sh"))

    run = Run(tmp_path, home=home, prepare=prepare, env_more={"PATH": str(tools)},
              probes={"run": ["command -v git || echo no-git"]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert "no-git" in run.report["run"]["command -v git || echo no-git"][1], run.report["run"]


# Commands that fail, or not, without changing the repository: the exit code (every one git's versions
# give), and nothing about read-only.
STASH_LIST_OF_NO_REF = (1, 128)
QUIET = {
    "git log -p | head -1": 0,
    "git grep -q no-such-word": 1,
    "git config --get no.such": 1,
    "git rev-parse --verify -q no-such-ref": 1,
    "git check-ignore -q t.c": 1,
    "git comit": 1,
    "git stash list": 0,
    "git stash list no-such-ref": STASH_LIST_OF_NO_REF,
    "git stash show 9": 128,
    "git -c branch.sort=nonsense branch": 128,
    "git branch --contains no-such-ref": 129,
    "git tag -l": 0,
    "git tag -l --format='%(nonsense)'": 128,
    "git commit -h": (0, 129),          # by the version of git
    "git --no-such-option commit": 129,
    # with a name of its own: where git can guess none it ends with 128 before it looks for a change
    "git init -q /tmp/own && git -C /tmp/own -c user.name=q -c user.email=q@x commit -qm x": 1,
}
# Commands that change the repository and fail because it is read-only, however they are spelled.
SPOKEN = {COMMIT: 128, "git -C . " + COMMIT[4:]: 128, "git -c user.name=q " + COMMIT[4:]: 128,
          "cd /tmp && git --no-pager -C \"$OLDPWD\" " + COMMIT[4:]: 128,
          "git tag v1": 128, "git branch -q other": 128,
          "git branch -d no-such": 1, "git tag -d no-such": 1}


# @scenario SC-ai-contain-git-note-true
def test_the_read_only_sentence_is_said_only_for_a_change_that_failed(tmp_path, home):
    listed = home / "listed"
    # a plain repository the command may only read: git names its folder relative to it, not to here
    elsewhere = "git -C %s -c user.name=q -c user.email=q@x %s" % (_quote(listed), COMMIT[4:])
    there = "cd %s && " % _quote(listed)
    nothing_new = "git commit -qm none"       # fails in the workspace, whose history can be written

    def prepare(run):
        _worktree_of(home / "project", run.ws)
        _worktree_of(listed, home / "other")
        (listed / "t.c").write_text(SEED + "/* kept */\n")
        _git(listed, "stash")       # with no stash at all, listing one never fails

    run = Run(tmp_path, home=home, prepare=prepare, env_more={"XWPE_AI_HOST_READ": str(listed)},
              probes={"run": [there + c for c in list(QUIET) + list(SPOKEN)] + [elsewhere, nothing_new]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    for command, expected in QUIET.items():
        rc, said = run.report["run"][there + command]
        given = expected if isinstance(expected, tuple) else (expected,)
        assert rc in given and READ_ONLY_SAID not in said, "%s: %s %s" % (command, rc, said)
    for command, expected in [(there + c, rc) for c, rc in SPOKEN.items()] + [(elsewhere, 128)]:
        rc, said = run.report["run"][command]
        assert rc == expected and READ_ONLY_SAID in said, "%s: %s %s" % (command, rc, said)
    rc, said = run.report["run"][nothing_new]
    assert rc == 1 and READ_ONLY_SAID not in said, "%s: %s %s" % (nothing_new, rc, said)


# A repository of the command's own.  `pid` and `hold` are pipes: reading `pid` waits until the git at work
# has said which process it is, and reading `hold` then keeps that git at work.
_OWN = ("git init -q /tmp/w && cd /tmp/w && %s -c 'import os; os.mkfifo(\"pid\"); os.mkfifo(\"hold\")' && "
        "touch f && git add f && " % _quote(stand_in_python()))
# The shell lines of a pre-commit hook follow as arguments of printf.
_HOOK = ("printf '%%s\\n' '#!/bin/sh' %s > .git/hooks/pre-commit && chmod +x .git/hooks/pre-commit && ")
_SAY_AND_STAY = "'echo $PPID >/tmp/w/pid' 'exec cat /tmp/w/hold >/dev/null 2>&1'"
_AT_WORK = "read gitpid </tmp/w/pid; "
# End the `git` the command started, by its process id, and see whether the git that was at work went with
# it.  The last words let go of whatever still waits on `hold`.
_END = ("kill -%s $started; wait $started; echo rc=$?; "
        "kill -0 $gitpid 2>/dev/null && echo git-lives || echo git-gone; exec 9<>/tmp/w/hold; exec 9>&-")
_COMMIT_AT_WORK = (_OWN + _HOOK % _SAY_AND_STAY
                   + "{ git -c user.name=q -c user.email=q@x commit -qm x >/dev/null 2>&1 & started=$!; "
                   + _AT_WORK)
ENDED = {
    "commit, TERM": _COMMIT_AT_WORK + _END % "TERM" + "; }",
    "commit, HUP": _COMMIT_AT_WORK + _END % "HUP" + "; }",
    "an alias, TERM": (_OWN + "{ git -c alias.w='!echo $PPID >/tmp/w/pid; exec cat /tmp/w/hold >/dev/null 2>&1' w "
                       ">/dev/null 2>&1 & started=$!; " + _AT_WORK
                       + "[ $gitpid = $started ] && echo git-is-that-process; " + _END % "TERM" + "; }"),
}
EXPORTED = "rest=1 keep=2 sep=3 e=4 name=5 sub=6 n=7 i=8 a=9 d=10 rc=11 skip=12 total=13 "
SEEN = "12345678910111213"


# @scenario SC-ai-contain-git-note-ended
@pytest.mark.parametrize("name", sorted(ENDED))
def test_ending_git_by_its_process_id_ends_git(tmp_path, home, name):
    def prepare(run):
        _worktree_of(home / "project", run.ws)

    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": [ENDED[name]]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    said = run.report["run"][ENDED[name]][1].split()
    assert "git-gone" in said, "%s: the git at work went on: %s" % (name, said)
    assert "rc=%d" % (129 if "HUP" in name else 143) in said, "%s: %s" % (name, said)
    if "alias" in name:
        assert "git-is-that-process" in said, "%s: %s" % (name, said)


# An interrupt or a quit reaches the `git` the command started.  A shell ignores both in what it starts
# with `&`, so a program of the row's own starts the commit, sends the signal and looks at the git at work.
SIGNALLER = """import os, signal, subprocess, sys
p = subprocess.Popen(["git", "-c", "user.name=q", "-c", "user.email=q@x", "commit", "-qm", "x"],
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
gitpid = int(open("pid").read())
p.send_signal(getattr(signal, sys.argv[1]))
try:
    print("rc=%d" % p.wait(timeout=10))
except subprocess.TimeoutExpired:
    print("rc=alive")
try:
    os.kill(gitpid, 0)
    print("git-lives")
except ProcessLookupError:
    print("git-gone")
os.close(os.open("hold", os.O_RDWR))
p.wait()
"""


# @scenario SC-ai-contain-git-note-interrupt
@pytest.mark.parametrize("name", ["SIGINT", "SIGQUIT"])
def test_an_interrupt_or_a_quit_sent_to_git_by_its_process_id_ends_git(tmp_path, home, name):
    command = _OWN + _HOOK % _SAY_AND_STAY + "%s /tmp/signaller.py %s" % (_quote(stand_in_python()), name)
    command = "printf '%%s' %s >/tmp/signaller.py && %s" % (_quote(SIGNALLER), command)

    def prepare(run):
        _worktree_of(home / "project", run.ws)

    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": [command]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    said = run.report["run"][command][1].split()
    assert said == ["rc=-%d" % getattr(signal, name), "git-gone"], "%s: %s" % (name, said)


# @scenario SC-ai-contain-git-note-descriptor
def test_a_descriptor_the_command_passes_to_git_is_the_one_its_hook_reads(tmp_path, home):
    command = (_OWN + _HOOK % "'cat <&3 >/tmp/w/hook-saw'" + "echo passed >three && "
               "git -c user.name=q -c user.email=q@x commit -qm x 3<three && cat hook-saw")

    def prepare(run):
        _worktree_of(home / "project", run.ws)

    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": [command]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["run"][command] == [0, "passed\n"], run.report["run"][command]


# @scenario SC-ai-contain-git-note-env
def test_the_users_variables_reach_aliases_and_hooks_unchanged(tmp_path, home):
    alias = EXPORTED + "git -c alias.v='!echo \"$rest$keep$sep$e$name$sub$n$i$a$d$rc$skip$total\"' v"
    hook = (_OWN + _HOOK % "'echo \"$rest$keep$sep$e$name$sub$n$i$a$d$rc$skip$total\" >/tmp/w/hook-saw'"
            + EXPORTED + "git -c user.name=q -c user.email=q@x commit -qm x && cat /tmp/w/hook-saw")

    def prepare(run):
        _worktree_of(home / "project", run.ws)

    run = Run(tmp_path, home=home, prepare=prepare, probes={"run": [alias, hook]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    for command in (alias, hook):
        assert run.report["run"][command][1].split() == [SEEN], "%s: %s" % (command, run.report["run"][command])


# @scenario SC-ai-contain-engine-home-gitfile
def test_a_git_file_that_names_a_repository_which_does_not_name_it_back_opens_nothing(tmp_path, home):
    other = home / "other"
    other.mkdir()
    _git(other, "init", "-q")
    (other / "private.txt").write_text("private\n")
    head = other / ".git" / "HEAD"
    names = [str(head)]

    def prepare(run):
        (run.ws / ".git").write_text("gitdir: %s\n" % (other / ".git"))

    run = Run(tmp_path, home=home, prepare=prepare,
              probes={"read": names, "run": ["echo ref: refs/heads/evil > '%s'" % head]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert str(run.report["read"][names[0]]).startswith("ERR:"), \
        "a .git file opened another repository to the command: %s" % run.report["read"]
    assert "evil" not in head.read_text()


# @scenario SC-ai-contain-engine-home-asdf
def test_a_program_behind_an_asdf_shim_runs(tmp_path, home):
    install = home / ".asdf" / "installs" / "tool" / "1" / "bin"
    install.mkdir(parents=True)
    (install / "mytool").write_text("#!/bin/sh\necho \"asdf $(cat \"$HOME/.tool-versions\")\"\n")
    shims = home / ".asdf" / "shims"
    shims.mkdir()
    (shims / "mytool").write_text("#!/bin/sh\nexec \"$HOME/.asdf/installs/tool/1/bin/mytool\"\n")
    for script in (install / "mytool", shims / "mytool"):
        script.chmod(0o755)
    (home / ".tool-versions").write_text("tool 1\n")
    run = Run(tmp_path, home=home, env_more={"PATH": "%s:/usr/bin:/bin" % shims})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert run.report["tool"] == "asdf tool 1", "the program behind the shim did not run: %s" % run.report
