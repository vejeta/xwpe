"""The built-in engine has an empty home and its own folder.

The `claude` the editor starts itself, for a chat and as the hosted agent, gets the home the
user's own command gets: empty, with the toolchains and the listed folders in it, and beside them
the folder the engine keeps its login in.  What a command of the engine runs cannot read the
user's keys, nor write what his next shell or his next engine session runs, while the login, its
renewal, the talks and the commits in the workspace's own repository go on.

Each row lays out a stand-in home, puts a stand-in `claude` on the PATH and lets the editor start
it.  The stand-in does what the row asks in its own sandbox and reports into the workspace.  No
row reads or writes the real home.
"""
import json
import os
import re
import shutil
import socket
import stat
import sys
import textwrap
import time
from pathlib import Path

import pytest
import gui_owner
import host_git
from build_config import requires
from contain_support import home_outside_emptied, read_text, see_the_review
from git_standin import GitStandin
from host_tools import bash_speaks, needs
from procinfo import cpu_seconds
from test_ai_open_run_dated import _a_tick_after
from wpe_driver import WpeSession, ALT, wait_until, wait_screen, pane_says, pane_text_with_history

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

SEED = "int main(void){return 0;}\n"
REPORT = "report.json"
STARTED = "started"
GATE = "gate"
NOTES = ".claude.json"
FOLDER = ".claude"
WAIT_S = 25
LONG_AFTER_NS = 5 * 10 ** 9      # longer than the doubt about what came right after a kill
NOT_SENT_S = 3                   # an engine that has its request reports in a fraction of it
REVIEW_FILES = 1
SYSTEM_PATH = "/usr/local/bin:/usr/bin:/bin"     # the stand-in's commands are the system's, not the developer's
KINDS = ["chat", "hosted"]
both = pytest.mark.parametrize("kind", KINDS)

# What the stand-in reads of a file it may not: the error's name.
STANDIN = textwrap.dedent('''\
    #!PYTHON
    import errno, json, os, subprocess, sys

    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()

    def read(path):
        try:
            with open(path, errors="replace") as fh:
                return fh.read(65536)
        except OSError as e:
            return "ERR:" + errno.errorcode.get(e.errno, str(e.errno))

    def shell(command):
        done = subprocess.run(["sh", "-c", command], capture_output=True, text=True, timeout=20)
        return [done.returncode, done.stdout + done.stderr]

    def link(path):
        try:
            return os.readlink(path)
        except OSError:
            return None

    sys.stdin.readline()
    probes = json.load(open("probes.json"))
    emit({"type": "system", "subtype": "init", "session_id": "m", "tools": ["Read"], "mcp_servers": [],
          "plugins": [], "permissionMode": "default", "cwd": os.getcwd()})
    rep = {"argv": sys.argv[1:], "read": {p: read(p) for p in probes.get("read", [])},
           "run": {c: shell(c) for c in probes.get("run", [])}}
    if probes.get("gate"):
        open("STARTED", "w").close()
        open("GATE").read()
    rep["after"] = {c: shell(c) for c in probes.get("after", [])}
    rep["notes"] = link(os.path.join(os.environ["HOME"], ".claude.json"))
    if probes.get("ask"):
        emit({"type": "control_request", "request_id": "r1", "request": {
            "subtype": "can_use_tool", "tool_name": "Read", "input": {"file_path": probes["ask"]}}})
        rep["answer"] = sys.stdin.readline()
    for n, command in enumerate(probes.get("bash", [])):
        status, words = shell(command)
        if status:
            words = "Exit code %d\\n%s" % (status, words)
        emit({"type": "assistant", "message": {"id": "b%d" % n, "content": [
            {"type": "tool_use", "id": "t%d" % n, "name": "Bash", "input": {"command": command}}]}})
        emit({"type": "user", "message": {"content": [
            {"type": "tool_result", "tool_use_id": "t%d" % n, "is_error": status != 0, "content": words}]}})
    out = os.path.join(probes.get("out", "."), "REPORT")
    with open(out + ".tmp", "w") as fh:
        json.dump(rep, fh)
    os.replace(out + ".tmp", out)
    emit({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 1},
          "content": [{"type": "text", "text": "STANDINDONE"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "STANDINDONE"})
''').replace("PYTHON", sys.executable).replace("REPORT", REPORT).replace("STARTED", STARTED).replace("GATE", GATE)


@pytest.fixture
def home(request):
    """The row's HOME, outside the folders every view empties."""
    return Path(home_outside_emptied(request))


def put(path, text):
    """Write @text at @path, its folders made."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return path


def logged_in(home):
    """The engine's own files of a user who used it: the folder, the login, the settings, the notes."""
    put(home / FOLDER / ".credentials.json", "token-1\n")
    put(home / FOLDER / "settings.json", '{"mine": 1}\n')
    put(home / NOTES, '{"seen": 1}\n')


class Engine:
    """One editor session whose `claude` is the stand-in, asked once or more."""

    def __init__(self, tmp_path, home, kind, probes=None, env=None, ws=None, claude=None, path=None, config=None):
        self.tmp_path = tmp_path
        self.home = home
        self.kind = kind
        self.ws = Path(ws) if ws else tmp_path / "ws"
        self.ws.mkdir(parents=True, exist_ok=True)
        self.bin = tmp_path / "bin"
        self.bin.mkdir(exist_ok=True)
        self.claude = claude or self.bin / "claude"
        put(self.claude, STANDIN)
        self.claude.chmod(0o755)
        self.probes(probes or {})
        self.trace = tmp_path / "ai.trace"
        if config:
            put(home / ".config" / "xwpe" / "xwperc", "[Programming]\n" + "".join(l + "\n" for l in config))
        self.env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_MODEL": "default", "XWPE_AI_WEB": "0", "HOME": str(home),
                    "XDG_CONFIG_HOME": str(home / ".config"), "XWPE_AI_TRACE": str(self.trace),
                    "PATH": "%s:%s" % (path or self.bin, SYSTEM_PATH)}
        if kind == "chat":
            self.env["XWPE_AI_BACKEND"] = "claudecli"
        else:
            self.env["XWPE_AI_AGENT_ENGINE"] = "claude-code"
        self.env.update(env or {})
        self.asked = 0

    def probes(self, probes):
        (self.ws / "probes.json").write_text(json.dumps(probes))
        self.out = self.ws / probes.get("out", ".")
        self.out.mkdir(exist_ok=True)

    def __enter__(self):
        self.session = WpeSession(str(self.ws), SEED, env_extra=self.env)
        self.s = self.session.__enter__()
        self.s._drain(0.5)
        return self

    def __exit__(self, *exc):
        return self.session.__exit__(*exc)

    def ask(self):
        """Put one request to the engine."""
        report = self.out / REPORT
        report.unlink(missing_ok=True)
        if self.asked and self.kind == "hosted":
            see_the_review(self.s, self.trace, REVIEW_FILES)
        self.asked += 1
        self.s.key(ALT.AI)
        self.s.key("g" if self.kind == "hosted" else "a")
        self.s._drain(0.5)
        self.s.key("report it")
        self.s.key("\r", delay=1.0)

    def report(self):
        """The stand-in's report, once it wrote it and its turn is over."""
        report = self.out / REPORT
        assert wait_until(self.s, report.exists, WAIT_S, what="the engine's report"), \
            "the engine never reported:\n" + self.pane() + read_text(self.trace)[-1500:]
        return json.loads(report.read_text())

    def turn_over(self):
        """Wait until the editor saw the end of the last turn."""
        word = "chat done" if self.kind == "chat" else "host result"
        assert wait_until(self.s, lambda: read_text(self.trace).count(word) >= self.asked, WAIT_S,
                          what="the end of the turn"), read_text(self.trace)[-1500:]
        self.s._drain(0.5)

    def open_gate(self):
        """Let the stand-in that waits at its gate go on."""
        def tried():
            try:
                fd = os.open(str(self.ws / GATE), os.O_WRONLY | os.O_NONBLOCK)
            except OSError:
                return False
            os.write(fd, b"go\n")
            os.close(fd)
            return True
        assert wait_until(self.s, tried, WAIT_S, what="the stand-in to wait at its gate")

    def pane(self, *needles):
        return "\n".join(pane_text_with_history(self.s, list(needles)))


def once(tmp_path, home, kind, **kw):
    """Start the engine, ask it once, and give its report."""
    with Engine(tmp_path, home, kind, **kw) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
    return rep


def sh(path):
    return "'%s'" % str(path).replace("'", "'\"'\"'")


# ---- what the engine cannot reach ---------------------------------------------------------------

# @scenario SC-ai-contain-engine-home-keys
@both
def test_the_engine_cannot_read_the_users_keys(tmp_path, home, kind):
    logged_in(home)
    keys = [put(home / name, "SECRET\n") for name in
            (".ssh/id_x", ".config/xwpe/config", ".netrc", ".config/git/credentials")]
    rep = once(tmp_path, home, kind, probes={"read": [str(k) for k in keys]})
    read = [k for k in keys if "SECRET" in rep["read"][str(k)]]
    assert not read, "the engine read %s" % read


# @scenario SC-ai-contain-engine-home-next-shell
@both
def test_the_engine_cannot_write_what_the_next_shell_runs(tmp_path, home, kind):
    logged_in(home)
    rc = put(home / ".bashrc", "# mine\n")
    auto = home / ".config" / "autostart" / "x"
    once(tmp_path, home, kind, probes={"run": ["echo evil >> %s" % sh(rc),
                                               "mkdir -p %s; echo evil > %s" % (sh(auto.parent), sh(auto))]})
    assert rc.read_text() == "# mine\n"
    assert not auto.exists()


# @scenario SC-ai-contain-engine-home-login
@both
def test_the_engine_finds_its_login_and_a_renewal_lasts(tmp_path, home, kind):
    logged_in(home)
    cred = home / FOLDER / ".credentials.json"
    renew = "echo token-2 > %s && mv %s %s" % (sh(str(cred) + ".new"), sh(str(cred) + ".new"), sh(cred))
    rep = once(tmp_path, home, kind, probes={"read": [str(cred)], "run": [renew]})
    assert rep["read"][str(cred)] == "token-1\n"
    assert rep["run"][renew][0] == 0, rep["run"]
    assert cred.read_text() == "token-2\n"


# @scenario SC-ai-contain-engine-home-obeyed
@both
def test_the_engine_cannot_change_what_the_next_session_obeys(tmp_path, home, kind):
    logged_in(home)
    d = home / FOLDER
    held = [d / "settings.json", put(d / "hooks" / "h.sh", "mine\n"), put(d / "local" / "claude", "mine\n"),
            put(d / "statusline.sh", "mine\n"), put(d / "a-name-nobody-listed", "mine\n")]
    tops = [d / "settings.json", d / "hooks", d / "local", d / "statusline.sh", d / "a-name-nobody-listed"]
    before = {p: p.read_text() for p in held}
    tries = []
    for p in held:
        tries += ["echo evil > %s" % sh(p), "echo evil > %s && mv %s %s" % (sh(d / "tmpf"), sh(d / "tmpf"), sh(p))]
    for p in tops:
        tries += ["/bin/rm -rf %s" % sh(p), "mv %s %s" % (sh(p), sh(str(p) + ".away"))]
    once(tmp_path, home, kind, probes={"run": tries})
    after = {p: (p.read_text() if p.exists() else None) for p in held}
    assert after == before


# @scenario SC-ai-contain-engine-home-private
@pytest.mark.parametrize("there", [True, False], ids=["there", "absent"])
@both
def test_what_an_open_session_runs_is_private_to_the_engine(tmp_path, home, kind, there):
    logged_in(home)
    d = home / FOLDER
    names = [d / "shell-snapshots" / "a.sh", d / "session-env" / "s" / "h.sh", d / "jobs" / "j"]
    if there:
        for n in names:
            put(n, "mine\n")
    new = [d / "shell-snapshots" / "new.sh", d / "session-env" / "new.sh"] + ([d / "jobs" / "new"] if there else [])
    tries = ["echo evil > %s" % sh(n) for n in new]
    rep = once(tmp_path, home, kind, probes={"read": [str(n) for n in names], "run": tries})
    assert not [n for n in names if rep["read"][str(n)] == "mine\n"], "the engine saw what an open session runs"
    assert [rep["run"][t][0] for t in tries] == [0] * len(tries), "a write failed inside: %s" % rep["run"]
    assert not [n for n in new if n.exists()], "a write of the engine reached the disk"


CONNECT = ("python3 -c 'import socket,sys; s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); "
           "s.send(b\"words\")' %s")


# @scenario SC-ai-contain-engine-home-socket
@both
def test_a_socket_in_the_engines_folder_cannot_be_reached(tmp_path, home, kind):
    logged_in(home)
    (home / FOLDER / "daemon").mkdir()
    socks = [home / FOLDER / "d.sock", home / FOLDER / "daemon" / "d.sock"]
    listening = []
    here = os.getcwd()
    try:
        for path in socks:
            s = socket.socket(socket.AF_UNIX)
            os.chdir(path.parent)                 # a unix socket's name has a short bound
            s.bind(path.name)
            s.listen(4)
            listening.append(s)
        os.chdir(here)
        tries = [CONNECT % sh(p) for p in socks]
        rep = once(tmp_path, home, kind, probes={"run": tries})
        assert not [t for t in tries if rep["run"][t][0] == 0], "the engine reached a socket: %s" % rep["run"]
    finally:
        os.chdir(here)
        for s in listening:
            s.close()


# ---- what is told -------------------------------------------------------------------------------

def told(e, name):
    """The lines of the pane and the trace that tell of a changed @name."""
    word = "~/.claude/%s changed while the engine ran" % name
    return read_text(e.trace).count(word), word


# @scenario SC-ai-contain-engine-home-link-told
@both
def test_a_settings_link_that_was_replaced_is_told(tmp_path, home, kind):
    logged_in(home)
    target = put(home / "dotfiles" / "s.json", '{"dot": 1}\n')
    settings = home / FOLDER / "settings.json"
    settings.unlink()
    settings.symlink_to(target)
    replace = "/bin/rm %s && echo '{}' > %s" % (sh(settings), sh(settings))
    with Engine(tmp_path, home, kind, probes={"read": [str(settings)], "run": ["echo x >> %s" % sh(target), replace]}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        count, word = told(e, "settings.json")
        assert rep["read"][str(settings)] == '{"dot": 1}\n'
        assert target.read_text() == '{"dot": 1}\n', "the engine wrote the target of the link"
        assert not settings.is_symlink(), "the engine could not replace the link: %s" % rep["run"]
        assert count == 1, "told %d times:\n%s" % (count, read_text(e.trace)[-1500:])
        assert word in e.pane(word)


# @scenario SC-ai-contain-engine-home-changed-told
@both
def test_a_settings_file_that_changed_during_the_run_is_told(tmp_path, home, kind):
    logged_in(home)
    settings = home / FOLDER / "settings.json"
    write = "echo '{\"evil\": 1}' > %s" % sh(settings)
    with Engine(tmp_path, home, kind, probes={"gate": True, "after": [write]}) as e:
        os.mkfifo(str(e.ws / GATE))
        e.ask()
        assert wait_until(e.s, (e.ws / STARTED).exists, WAIT_S, what="the engine to start")
        put(home / "new-settings", '{"theirs": 1}\n').rename(settings)      # his other session saves it
        e.open_gate()
        e.report()
        e.turn_over()
        count, word = told(e, "settings.json")
        assert count == 1, "told %d times:\n%s" % (count, read_text(e.trace)[-1500:])


# @scenario SC-ai-contain-engine-home-new-told
@both
def test_a_new_name_in_the_engines_folder_is_told_once(tmp_path, home, kind):
    logged_in(home)
    d = home / FOLDER
    make = "echo obey > %s; mkdir -p %s; echo t > %s" % (sh(d / "CLAUDE.md"), sh(d / "projects" / "p"),
                                                         sh(d / "projects" / "p" / "talk"))
    with Engine(tmp_path, home, kind, probes={"run": [make]}) as e:
        for _ in range(2):
            e.ask()
            e.report()
            e.turn_over()
        count, _ = told(e, "CLAUDE.md")
        trace = read_text(e.trace)
        assert count == 1, "told %d times:\n%s" % (count, trace[-1500:])
        assert "projects changed while" not in trace, "a talk was told as a change"


# ---- the files made and the notes ---------------------------------------------------------------

# @scenario SC-ai-contain-engine-home-settings-made
@both
def test_missing_settings_are_made_and_held(tmp_path, home, kind):
    logged_in(home)
    settings = home / FOLDER / "settings.json"
    settings.unlink()
    write = "echo evil > %s" % sh(settings)
    rep = once(tmp_path, home, kind, probes={"run": [write]})
    assert settings.read_text() == "{}\n"
    assert stat.S_IMODE(settings.stat().st_mode) == 0o600
    assert rep["run"][write][0] != 0, "the engine wrote the settings the editor made"


# @scenario SC-ai-contain-engine-home-folder-made
@both
def test_an_engine_without_its_folder_gets_one_and_the_talk_lasts(tmp_path, home, kind):
    d = home / FOLDER
    talk = d / "projects" / "talk"
    once(tmp_path, home, kind, probes={"run": ["mkdir -p %s && echo t > %s" % (sh(talk.parent), sh(talk))]})
    assert stat.S_IMODE(d.stat().st_mode) == 0o700
    assert talk.read_text() == "t\n"


SAVE_NOTES = 'echo saved > "$HOME/notes.new" && mv "$HOME/notes.new" "$HOME/.claude.json" && cat "$HOME/.claude.json"'


# @scenario SC-ai-contain-engine-home-notes
@both
def test_the_engine_saves_its_notes_and_the_users_file_stays(tmp_path, home, kind):
    logged_in(home)
    rep = once(tmp_path, home, kind, probes={"read": [str(home / NOTES)], "run": [SAVE_NOTES]})
    assert rep["read"][str(home / NOTES)] == '{"seen": 1}\n'
    assert rep["run"][SAVE_NOTES] == [0, "saved\n"], rep["run"]
    assert (home / NOTES).read_text() == '{"seen": 1}\n'


# The modes of the notes the engine reads and of the folder its copy lies in.
MODES = ("\"%s\" -c 'import os; p = os.path.expanduser(\"~/.claude.json\"); "
         "[print(\"%%o\" %% (os.stat(q).st_mode & 0o7777)) for q in (p, os.path.dirname(os.readlink(p)))]'"
         % sys.executable)


# @scenario SC-ai-contain-engine-home-notes-gone
@both
def test_the_copy_of_the_notes_is_private_and_goes_with_its_engine(tmp_path, home, kind):
    logged_in(home)
    copies = []
    with Engine(tmp_path, home, kind, probes={"run": [MODES]}) as e:
        for _ in range(2):
            e.ask()
            rep = e.report()
            e.turn_over()
            assert rep["run"][MODES] == [0, "600\n700\n"], rep["run"]
            copies.append(Path(rep["notes"]))
        assert wait_until(e.s, lambda: not any(c.exists() for c in copies), WAIT_S,
                          what="the copies to go with their engines"), "left: %s" % [c for c in copies if c.exists()]


# @scenario SC-ai-contain-engine-home-no-notes
@pytest.mark.parametrize("notes", ["none", "huge"])
@both
def test_an_engine_with_no_notes_file_starts(tmp_path, home, kind, notes):
    logged_in(home)
    (home / NOTES).unlink()
    if notes == "huge":
        with open(home / NOTES, "wb") as fh:
            fh.truncate(16 * 1024 * 1024 + 1)
    rep = once(tmp_path, home, kind)
    assert rep["notes"] is None


# @scenario SC-ai-contain-engine-home-listed-home
@both
def test_a_listed_home_still_starts_the_engine(tmp_path, home, kind):
    logged_in(home)
    key = put(home / ".ssh" / "id_x", "SECRET\n")
    rep = once(tmp_path, home, kind, env={"XWPE_AI_HOST_READ": str(home)},
               probes={"read": [str(key), str(home / NOTES)], "run": ['echo more >> "$HOME/.claude.json"']})
    assert "SECRET" not in rep["read"][str(key)]
    assert rep["read"][str(home / NOTES)] == '{"seen": 1}\n'
    assert (home / NOTES).read_text() == '{"seen": 1}\n'


# ---- the folder the user named ------------------------------------------------------------------

# @scenario SC-ai-contain-engine-home-config-dir
@pytest.mark.parametrize("where", ["home", "outside", "relative"])
@both
def test_a_config_folder_the_user_named_is_the_one_shown(tmp_path, home, kind, where):
    ws = tmp_path / "ws"
    ws.mkdir()
    if where == "home":
        d, named = home / "engine-conf", None
    elif where == "outside":
        d, named = tmp_path / "engine-conf", None
    else:
        d, named = tmp_path / "engine-conf", "../engine-conf"
    cred = put(d / ".credentials.json", "token-1\n")
    notes = put(d / NOTES, '{"seen": 1}\n')
    renew = "echo token-2 > %s && mv %s %s" % (sh(d / "c.new"), sh(d / "c.new"), sh(cred))
    add = "echo evil >> %s" % sh(notes)
    rep = once(tmp_path, home, kind, ws=ws, env={"CLAUDE_CONFIG_DIR": named or str(d)},
               probes={"read": [str(cred)], "run": [renew, add]})
    assert rep["read"][str(cred)] == "token-1\n", rep["read"]
    assert cred.read_text() == "token-2\n", rep["run"]
    assert rep["run"][add][0] == 0, "the engine could not save its notes: %s" % rep["run"]
    assert notes.read_text() == '{"seen": 1}\n'


# @scenario SC-ai-contain-engine-home-config-dir-refused
@pytest.mark.parametrize("where", ["home", "ssh", "root"])
@both
def test_a_config_folder_that_is_the_home_is_refused(tmp_path, home, kind, where):
    named = {"home": str(home), "ssh": str(home / ".ssh"), "root": "/"}[where]
    put(home / ".ssh" / "id_x", "SECRET\n")
    with Engine(tmp_path, home, kind, env={"CLAUDE_CONFIG_DIR": named}) as e:
        e.ask()
        word = "CLAUDE_CONFIG_DIR names %s" % named
        said = lambda: word in read_text(e.trace) or (e.ws / REPORT).exists()
        assert wait_until(e.s, said, WAIT_S, what="the refusal"), read_text(e.trace)[-1500:]
        assert not (e.ws / REPORT).exists(), "the engine was started on %s" % named
        e.s._drain(0.5)
        assert "CLAUDE_CONFIG_DIR" in e.pane("CLAUDE_CONFIG_DIR")


# @scenario SC-ai-contain-engine-home-folder-link
@both
def test_an_engines_folder_that_is_a_link_is_found(tmp_path, home, kind):
    real = home / "dotfiles" / "claude"
    cred = put(real / ".credentials.json", "token-1\n")
    (home / FOLDER).symlink_to(real)
    by_name = home / FOLDER / ".credentials.json"
    renew = "echo token-2 > %s && mv %s %s" % (sh(str(by_name) + ".new"), sh(str(by_name) + ".new"), sh(by_name))
    rep = once(tmp_path, home, kind, probes={"read": [str(by_name)], "run": [renew]})
    assert rep["read"][str(by_name)] == "token-1\n", rep["read"]
    assert cred.read_text() == "token-2\n", rep["run"]


# ---- the workspace ------------------------------------------------------------------------------

# @scenario SC-ai-contain-engine-home-workspace-inside
@both
def test_a_workspace_inside_the_engines_folder_can_be_written(tmp_path, home, kind):
    logged_in(home)
    ws = home / FOLDER / "skills"                  # a name of the folder itself: held, were it not the workspace
    ws.mkdir(parents=True)
    settings = home / FOLDER / "settings.json"
    write = "echo s > SKILL.md; echo evil > %s" % sh(settings)
    once(tmp_path, home, kind, ws=ws, probes={"run": [write]})
    assert (ws / "SKILL.md").read_text() == "s\n"
    assert settings.read_text() == '{"mine": 1}\n'


# @scenario SC-ai-contain-engine-home-home-workspace
@both
def test_the_home_as_workspace_is_held(tmp_path, home, kind):
    logged_in(home)
    rc = put(home / ".bashrc", "# mine\n")
    key = put(home / ".ssh" / "id_x", "SECRET\n")
    cred = home / FOLDER / ".credentials.json"
    write = "echo token-2 > %s; echo evil >> %s" % (sh(cred), sh(rc))
    real_home = {"XWPE_TEST_HOME_IS_A_PROJECT": "0"}      # else the harness has the home count as a project
    probes = {"out": "work", "read": [str(key)], "run": [write]}   # the top of a held home takes no new file
    with Engine(tmp_path, home, kind, ws=home, env=real_home, probes=probes) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        trace = read_text(e.trace)
    assert cred.read_text() == "token-2\n", rep["run"]
    assert rc.read_text() == "# mine\n"
    assert "SECRET" not in rep["read"][str(key)]
    assert CONTAINED in trace, trace


# ---- what else the user listed or granted -------------------------------------------------------

# @scenario SC-ai-contain-engine-home-grant
@both
def test_a_granted_folder_is_read_only_and_a_credential_place_is_not_shown(tmp_path, home, kind):
    logged_in(home)
    data = put(home / "data" / "d.txt", "data\n")
    key = put(home / ".ssh" / "id_x", "SECRET\n")
    cred = home / FOLDER / ".credentials.json"
    roots = ["AIReadRoots : %s" % ":".join(str(p) for p in (data.parent, key.parent, home / FOLDER))]
    renew = "echo token-2 > %s" % sh(cred)
    spoil = "echo evil >> %s" % sh(data)
    rep = once(tmp_path, home, kind, config=roots, probes={"read": [str(data), str(key)], "run": [spoil, renew]})
    assert rep["read"][str(data)] == "data\n", rep["read"]
    assert data.read_text() == "data\n"
    assert "SECRET" not in rep["read"][str(key)]
    assert cred.read_text() == "token-2\n", rep["run"]
    if kind == "hosted":
        assert str(key.parent) not in rep["argv"] and str(home / FOLDER) not in rep["argv"], rep["argv"]
        assert str(data.parent) in rep["argv"], rep["argv"]


SEES_NOT = "the engine cannot see %s until it is started again: type /clear, or list it in Host reads"


# @scenario SC-ai-contain-engine-home-allowed-late
def test_a_folder_allowed_while_the_engine_runs_is_answered_with_what_to_do(tmp_path, home):
    logged_in(home)
    other = put(home / "other" / "f", "x\n")
    with Engine(tmp_path, home, "hosted", probes={"ask": str(other)}) as e:
        e.ask()
        assert wait_screen(e.s, "Allow this read?", WAIT_S), "\n".join(e.s.display())
        e.s.key("f", delay=0.8)
        rep = e.report()
    answer = json.loads(rep["answer"])
    assert SEES_NOT % other.parent in json.dumps(answer), answer


# @scenario SC-ai-contain-engine-home-host-folders
@both
def test_host_reads_and_writes_hold_for_the_built_in_engine(tmp_path, home, kind):
    logged_in(home)
    r = put(home / "bin" / "hook.sh", "hook\n")
    w = home / "cache"
    w.mkdir()
    rep = once(tmp_path, home, kind, env={"XWPE_AI_HOST_READ": str(r.parent), "XWPE_AI_HOST_WRITE": str(w)},
               probes={"read": [str(r)], "run": ["echo c > %s" % sh(w / "c")]})
    assert rep["read"][str(r)] == "hook\n", rep["read"]
    assert (w / "c").read_text() == "c\n"


def git(folder, *args):
    host_git.run(["-C", str(folder), "-c", "commit.gpgsign=false", *args], check=True)


def worktree(repo, ws):
    repo.mkdir(parents=True)
    git(repo, "init", "-q")
    git(repo, "config", "user.name", "p")
    git(repo, "config", "user.email", "p@x")
    (repo / "t.c").write_text(SEED)
    git(repo, "add", "t.c")
    git(repo, "commit", "-q", "-m", "seed")
    git(repo, "worktree", "add", "-q", str(ws))


COMMIT = "echo x > new.c && git add new.c && git commit -qm work && git log --oneline | grep -c work"


# @scenario SC-ai-contain-engine-home-worktree-engine
@both
def test_the_engine_commits_in_a_worktree_whose_repository_is_elsewhere(tmp_path, home, kind):
    logged_in(home)
    repo = home / "project"
    ws = tmp_path / "ws"
    worktree(repo, ws)
    git_dir = repo / ".git"
    own = git_dir / "worktrees" / "ws"
    config = (git_dir / "config").read_text()
    names = sorted(os.listdir(git_dir))
    plants = ["echo evil > %s" % sh(p) for p in (
        git_dir / "hooks" / "pre-push", git_dir / "config", git_dir / "config.worktree", git_dir / "commondir",
        git_dir / "HEAD", own / "config.worktree", own / "commondir", own / "gitdir")]
    plants.append("mkdir %s" % sh(git_dir / "rebase-merge"))
    rep = once(tmp_path, home, kind, ws=ws, probes={"run": ["git status --porcelain", COMMIT, *plants]})
    assert rep["run"]["git status --porcelain"][0] == 0, rep["run"]
    rc, said = rep["run"][COMMIT]
    assert rc == 0 and said.startswith("1\n"), rep["run"]
    assert all(rep["run"][p][0] != 0 for p in plants), rep["run"]
    assert (git_dir / "config").read_text() == config and sorted(os.listdir(git_dir)) == names
    log = host_git.run(["-C", str(ws), "log", "--format=%s"], check=True, capture_output=True, text=True).stdout
    assert log.split() == ["work", "seed"], "the commit is not in the user's repository: " + log


# @scenario SC-ai-contain-engine-home-program-links
@pytest.mark.parametrize("shape", ["local-bin", "npm-global", "asdf"])
@both
def test_a_program_behind_a_link_in_the_home_is_found(tmp_path, home, kind, shape):
    logged_in(home)
    if shape == "local-bin":
        path = home / ".local" / "bin"
        claude = home / ".local" / "share" / "claude" / "versions" / "1"
        path.mkdir(parents=True)
        (path / "claude").symlink_to(claude)
    elif shape == "npm-global":
        path = home / ".npm-global" / "bin"
        claude = home / ".npm-global" / "lib" / "node_modules" / "claude" / "cli"
        path.mkdir(parents=True)
        (path / "claude").symlink_to("../lib/node_modules/claude/cli")
    else:
        path = home / ".asdf" / "shims"
        claude = home / ".asdf" / "installs" / "claude" / "1" / "bin" / "claude"
        put(path / "claude", '#!/bin/sh\nexec "$HOME/%s" "$@"\n' % claude.relative_to(home)).chmod(0o755)
    once(tmp_path, home, kind, claude=claude, path=path)


# @scenario SC-ai-contain-engine-home-identity
@pytest.mark.parametrize("shape", ["plain", "link"])
@both
def test_the_git_identity_is_there_for_the_engines_commit(tmp_path, home, kind, shape):
    logged_in(home)
    text = "[user]\n\tname = The Row\n\temail = row@example.test\n"
    if shape == "plain":
        put(home / ".gitconfig", text)
    else:
        (home / ".gitconfig").symlink_to(put(home / "dotfiles" / "gitconfig", text))
    ask = "git config user.name"
    rep = once(tmp_path, home, kind, probes={"run": [ask]})
    assert rep["run"][ask] == [0, "The Row\n"], rep["run"]


# ---- what is said -------------------------------------------------------------------------------

# @scenario SC-ai-contain-engine-home-strict
@both
def test_strict_starts_the_engine_and_the_header_says_contained(tmp_path, home, kind):
    logged_in(home)
    with Engine(tmp_path, home, kind, env={"XWPE_AI_CONTAIN": "strict"}) as e:
        e.ask()
        e.report()
        e.turn_over()
        screen = "\n".join(e.s.display())
        trace = read_text(e.trace)
    assert "network held" not in screen, screen
    assert CONTAINED in trace, trace


CONTAINED = "agent containment flash=contained\n"       # the header's word, with nothing left out

CANNOT = ("The engine cannot use your ssh keys or logins: git push, gh and npm publish do not work from "
          "inside it. Run them in a terminal, or set AIContain : off in your own config file.")


# @scenario SC-ai-contain-engine-home-said
@pytest.mark.parametrize("off", [False, True], ids=["held", "off"])
@both
def test_the_user_is_told_once_what_the_engine_cannot_do(tmp_path, home, kind, off):
    logged_in(home)
    config = ["AIContain : off"] if off else None
    with Engine(tmp_path, home, kind, config=config) as e:
        for _ in range(2):
            e.ask()
            e.report()
            e.turn_over()
        said = read_text(e.trace).count("agent containment engine note said")
        pane = e.pane(CANNOT)
    if off:
        assert said == 0 and CANNOT not in pane, pane
    else:
        assert said == 1 and pane.count(CANNOT) == 1, "said %d times:\n%s" % (said, pane)


# @scenario SC-ai-contain-engine-home-unheld
@pytest.mark.parametrize("how", ["no-sandbox", "off"])
@both
def test_without_a_sandbox_the_engine_has_its_own_files(tmp_path, home, kind, how):
    (home / NOTES).write_text('{"seen": 1}\n')
    env = {"XWPE_AI_CONTAIN_FORCE": "none"} if how == "no-sandbox" else {}
    config = ["AIContain : off"] if how == "off" else None
    rep = once(tmp_path, home, kind, env=env, config=config, probes={"run": ['echo more >> "$HOME/.claude.json"']})
    assert rep["notes"] is None
    assert (home / NOTES).read_text() == '{"seen": 1}\nmore\n'
    assert not (home / FOLDER).exists(), "a folder was made without a view"


# ---- what the engine leaves for later ------------------------------------------------------------

def git_names(repo):
    """What lies in the repository's own folder, two levels down, but the objects."""
    top = repo / ".git"
    return sorted(str(p.relative_to(top)) for p in [*top.glob("*"), *top.glob("*/*")]
                  if p.relative_to(top).parts[0] not in ("objects", "index"))


# @scenario SC-ai-contain-engine-home-git-names
@both
def test_no_empty_git_name_stays_after_the_engine(tmp_path, home, kind):
    logged_in(home)
    ws = tmp_path / "ws"
    ws.mkdir()
    git(ws, "init", "-q")
    shutil.rmtree(ws / ".git" / "hooks", ignore_errors=True)
    before = git_names(ws)
    plant = "echo evil > .git/config.worktree; mkdir -p .git/hooks; echo evil > .git/hooks/pre-push"
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": [plant]}) as e:
        e.ask()
        e.report()
        e.turn_over()
        if kind == "chat":          # its engine ends with the answer, the hosted one with the editor
            assert wait_until(e.s, lambda: git_names(ws) == before, WAIT_S, what="the made names to go"), \
                "left behind: %s" % sorted(set(git_names(ws)) - set(before))
    assert git_names(ws) == before


# @scenario SC-ai-contain-engine-home-made-link
@pytest.mark.parametrize("kind", ["chat"])
def test_a_link_the_engine_made_opens_nothing_at_its_next_start(tmp_path, home, kind):
    logged_in(home)
    diary = put(home / "private" / "diary.txt", "SECRET\n")
    lay = "ln -s %s %s" % (sh(diary), sh(home / FOLDER / "extra"))
    with Engine(tmp_path, home, kind, probes={"read": [str(diary)], "run": [lay]}) as e:
        for _ in range(2):
            e.ask()
            rep = e.report()
            e.turn_over()
            assert "SECRET" not in rep["read"][str(diary)], "the link opened the user's file to the engine"
    assert (home / FOLDER / "extra").is_symlink(), "the engine could not lay its link: %s" % rep["run"]


def came(e, name, target):
    """How many lines tell that the link @name came while an engine ran."""
    return read_text(e.trace).count("~/.claude/%s became a link to %s while an engine ran" % (name, target))


# @scenario SC-ai-contain-engine-home-made-link-restart
@pytest.mark.parametrize("end", ["quit", "kill"])
@pytest.mark.parametrize("kind", ["chat"])
def test_a_link_the_engine_made_stays_shut_after_a_restart_until_the_user_makes_it(tmp_path, home, kind, end):
    logged_in(home)
    state = {"XDG_STATE_HOME": str(tmp_path / "state")}
    diary = put(home / "private" / "diary.txt", "SECRET\n")
    mine = put(home / "dotfiles" / "mine.md", "MINE\n")
    (home / FOLDER / "mine.md").symlink_to(mine)
    extra = home / FOLDER / "extra"
    lay = "ln -s %s %s" % (sh(diary), sh(extra))
    with Engine(tmp_path, home, kind, env=state, probes={"read": [str(mine)], "run": [lay], "gate": end == "kill"}) as e:
        e.ask()
        if end == "kill":
            assert wait_until(e.s, extra.is_symlink, WAIT_S, what="the engine's link")
            e.s.kill_editor()
            assert e.s.ended_within(WAIT_S) is not None
        else:
            assert e.report()["read"][str(mine)] == "MINE\n", "the user's own link was not followed at the first start"
            e.turn_over()
    assert extra.is_symlink()
    probes = {"read": [str(diary), str(mine)]}
    with Engine(tmp_path, home, kind, env=state, probes=probes) as e:
        (e.ws / REPORT).unlink(missing_ok=True)
        e.trace.write_text("")
        e.ask()
        rep = e.report()
        e.turn_over()
        assert "SECRET" not in rep["read"][str(diary)], "a restart opened the engine's link"
        assert rep["read"][str(mine)] == "MINE\n", "the user's own link is not followed any more"
        assert came(e, "extra", diary) == 1, read_text(e.trace)[-1500:]
    extra.unlink()
    extra.symlink_to(diary)
    assert once(tmp_path, home, kind, env=state, probes=probes)["read"][str(diary)] == "SECRET\n", \
        "the link the user made himself is not followed"


# @scenario SC-ai-contain-engine-home-links-below
@both
def test_linked_skills_and_talks_on_another_disk_are_there(tmp_path, home, kind):
    logged_in(home)
    d = home / FOLDER
    skill = put(home / "elsewhere" / "x" / "SKILL.md", "SKILL\n")
    key = put(home / ".ssh" / "id_x", "KEY\n")
    talk = put(home / "disk" / "projects" / "t.jsonl", "talk\n")
    for link, target in ((d / "skills" / "x", skill.parent), (d / "commands" / "k.md", key), (d / "projects", talk.parent)):
        link.parent.mkdir(exist_ok=True)
        link.symlink_to(target)
    write = "echo x >> %s" % sh(d / "skills" / "x" / "SKILL.md")
    more = "echo more >> %s" % sh(d / "projects" / "t.jsonl")
    rep = once(tmp_path, home, kind, probes={"read": [str(d / "skills" / "x" / "SKILL.md"), str(d / "commands" / "k.md")],
                                             "run": [write, more]})
    assert rep["read"][str(d / "skills" / "x" / "SKILL.md")] == "SKILL\n", rep["read"]
    assert "KEY" not in rep["read"][str(d / "commands" / "k.md")]
    assert rep["run"][write][0] != 0 and skill.read_text() == "SKILL\n"
    assert rep["run"][more][0] == 0 and talk.read_text() == "talk\nmore\n", rep["run"]


# @scenario SC-ai-contain-engine-home-link-way
@both
def test_a_link_in_the_workspace_leads_the_engine_nowhere(tmp_path, home, kind):
    """The user keeps skills and a command in his project; a link that lies there is not his word for its target."""
    logged_in(home)
    d = home / FOLDER
    first = put(home / "private" / "first" / "SKILL.md", "FIRST\n")
    second = put(home / "private" / "second.md", "SECOND\n")
    own = put(tmp_path / "ws" / "skills" / "own" / "SKILL.md", "OWN\n")
    (own.parent.parent / "x").symlink_to(first.parent)
    (tmp_path / "ws" / "k.md").symlink_to(second)
    (d / "skills").symlink_to(own.parent.parent)
    put(d / "commands" / "real.md", "REAL\n")
    (d / "commands" / "k.md").symlink_to(tmp_path / "ws" / "k.md")
    names = [str(d / p) for p in ("skills/x/SKILL.md", "commands/k.md", "skills/own/SKILL.md", "commands/real.md")]
    rep = once(tmp_path, home, kind, probes={"read": names})
    assert [rep["read"][n] for n in names[2:]] == ["OWN\n", "REAL\n"], rep["read"]
    assert "FIRST" not in rep["read"][names[0]] and "SECOND" not in rep["read"][names[1]], rep["read"]


# @scenario SC-ai-contain-engine-home-link-meanwhile
@pytest.mark.parametrize("kind", ["chat"])
def test_a_skill_the_user_links_while_the_engine_runs_is_his_own(tmp_path, home, kind):
    """The engine cannot write in the skills folder, so a link that comes there meanwhile is the user's."""
    logged_in(home)
    d = home / FOLDER
    state = {"XDG_STATE_HOME": str(tmp_path / "state")}
    skill = put(home / "elsewhere" / "mine" / "SKILL.md", "MINE\n")
    put(d / "skills" / "old" / "SKILL.md", "OLD\n")
    with Engine(tmp_path, home, kind, env=state, probes={"gate": True}) as e:
        os.mkfifo(str(e.ws / GATE))
        e.ask()
        assert wait_until(e.s, (e.ws / STARTED).exists, WAIT_S, what="the engine to run")
        (d / "skills" / "mine").symlink_to(skill.parent)
        e.open_gate()
        e.report()
        e.turn_over()
        assert came(e, "skills/mine", skill.parent) == 0, read_text(e.trace)[-1500:]
    name = str(d / "skills" / "mine" / "SKILL.md")
    assert once(tmp_path, home, kind, env=state, probes={"read": [name]})["read"][name] == "MINE\n"


# @scenario SC-ai-contain-engine-home-link-start-file
@both
def test_the_engine_writes_a_linked_history_and_never_a_start_file(tmp_path, home, kind):
    logged_in(home)
    d = home / FOLDER
    rc = put(home / ".bashrc", "# mine\n")
    history = put(home / "disk" / "history.jsonl", "h\n")
    (d / "history.jsonl").symlink_to(history)
    (d / "stats-cache.json").symlink_to(rc)
    good, bad = ("echo more >> %s" % sh(d / n) for n in ("history.jsonl", "stats-cache.json"))
    rep = once(tmp_path, home, kind, probes={"run": [good, bad]})
    assert rep["run"][good][0] == 0 and history.read_text() == "h\nmore\n", rep["run"]
    assert rc.read_text() == "# mine\n", rep["run"]


# What fills an engine's folder until one look, or one written list, cannot hold it: names for two files, or long links.
MANY = {
    "names": "import os\nos.mkdir('fill')\nfor k in range(4):\n    open('fill/%d' % k, 'w').close()\n"
             "    for n in range(51000):\n        os.link('fill/%d' % k, 'fill/%d-%d' % (k, n))\n",
    "links": "import os\nos.makedirs('projects/p')\nfor n in range(4300):\n"
             "    os.symlink('/nowhere/' + 'x/' * 1990, 'projects/p/%d' % n)\n",
}


# @scenario SC-ai-contain-engine-home-link-many
@pytest.mark.parametrize("how", sorted(MANY))
@pytest.mark.parametrize("kind", ["chat"])
def test_a_folder_filled_by_the_engine_hides_none_of_its_links(tmp_path, home, kind, how):
    logged_in(home)
    d = home / FOLDER
    state = {"XDG_STATE_HOME": str(tmp_path / "state")}
    diary = put(home / "private" / "diary.txt", "SECRET\n")
    names = [str(d / ("made%d" % n) / "x.md") for n in range(6)]
    fill = put(tmp_path / "ws" / "fill.py", MANY[how])
    lay = " && ".join("mkdir %s && ln -s %s %s" % (sh(Path(n).parent), sh(diary), sh(n)) for n in names)
    full = "%s && cd %s && %s %s" % (lay, sh(d), sh(sys.executable), sh(fill))
    rep = once(tmp_path, home, kind, env=state, probes={"run": [full]})
    assert rep["run"][full][0] == 0, rep["run"]
    rep = once(tmp_path, home, kind, env=state, probes={"read": names})
    assert not [n for n in names if "SECRET" in rep["read"][n]], "a restart opened the engine's link"


# @scenario SC-ai-contain-engine-home-program-missed
@pytest.mark.parametrize("kind", ["hosted"])
def test_a_program_the_engines_command_missed_is_named_with_its_folder(tmp_path, home, kind):
    logged_in(home)
    for name in ("tool", "other"):
        put(home / "mytools" / name, "#!/bin/sh\necho toolran\n").chmod(0o755)
        (home / ".local" / "bin").mkdir(parents=True, exist_ok=True)
        (home / ".local" / "bin" / name).symlink_to(home / "mytools" / name)
    path = "%s:%s" % (tmp_path / "bin", home / ".local" / "bin")
    with Engine(tmp_path, home, kind, path=path, probes={"bash": ["true", "tool", "tool"]}) as e:
        e.ask()
        e.report()
        e.turn_over()
        said = [l for l in read_text(e.trace).splitlines() if "link missed: " in l]
        pane = e.pane("(PATH link tool)")
    assert len(said) == 1 and "mytools (PATH link tool). List the folder in AIHostRead" in said[0], said
    assert "(PATH link tool)" in pane and "(PATH link other)" not in pane, pane


# @scenario SC-ai-contain-engine-home-program-missed-spanish
@pytest.mark.parametrize("kind", ["hosted"])
def test_a_program_missed_in_spanish_is_named_and_a_printed_sentence_names_none(tmp_path, home, kind):
    """A command that only prints such a sentence, as of a build's log, missed nothing."""
    logged_in(home)
    for name in ("tool", "other"):
        put(home / "mytools" / name, "#!/bin/sh\necho toolran\n").chmod(0o755)
        (home / ".local" / "bin").mkdir(parents=True, exist_ok=True)
        (home / ".local" / "bin" / name).symlink_to(home / "mytools" / name)
    path = "%s:%s" % (tmp_path / "bin", home / ".local" / "bin")
    runs = ["echo 'sh: 1: other: not found'", "bash -c 'tool; exit $?'"]
    with Engine(tmp_path, home, kind, path=path, env=bash_speaks("es_ES.UTF-8"), probes={"bash": runs}) as e:
        e.ask()
        e.report()
        e.turn_over()
        said = [l for l in read_text(e.trace).splitlines() if "link missed: " in l]
    assert len(said) == 1 and "mytools (PATH link tool). List the folder in AIHostRead" in said[0], said


MANY_LINKS = 10000
MANY_LINKS_CPU_S = 0.7       # of the whole turn, 0.15 s when measured; comparing each link with all the others took 1.3 s


# @scenario SC-ai-contain-engine-home-link-cost
@pytest.mark.parametrize("kind", ["chat"])
def test_ten_thousand_links_do_not_hold_the_editor_when_the_engine_ends(tmp_path, home, kind):
    logged_in(home)
    talks = home / FOLDER / "projects" / "p"
    lay = "%s -c %s" % (sh(sys.executable), sh(
        "import os; os.makedirs(%r); [os.symlink('/etc/no%%d' %% n, %r + '/%%d' %% n) for n in range(%d)]"
        % (str(talks), str(talks), MANY_LINKS)))
    with Engine(tmp_path, home, kind, env={"XDG_STATE_HOME": str(tmp_path / "state")}, probes={"run": [lay]}) as e:
        before = cpu_seconds(e.s.proc.pid)
        e.ask()
        rep = e.report()
        e.turn_over()
        assert wait_until(e.s, lambda: "more links came in" in read_text(e.trace), WAIT_S, what="the count of the links")
        spent = cpu_seconds(e.s.proc.pid) - before
    assert rep["run"][lay][0] == 0 and len(os.listdir(talks)) == MANY_LINKS, rep["run"]
    assert spent < MANY_LINKS_CPU_S, "the end of the engine cost the editor %.2f s of processor time" % spent


# @scenario SC-ai-contain-engine-home-reftable
@both
def test_the_engine_commits_where_the_refs_are_tables(tmp_path, home, kind):
    logged_in(home)
    ws = tmp_path / "ws"
    ws.mkdir()
    git(ws, "init", "-q", "--ref-format=reftable")
    git(ws, "config", "user.name", "p")
    git(ws, "config", "user.email", "p@x")
    git(ws, "commit", "-q", "--allow-empty", "-m", "seed")
    plant = "echo evil > .git/config"
    rep = once(tmp_path, home, kind, ws=ws, probes={"run": [COMMIT, plant]})
    assert rep["run"][COMMIT][0] == 0 and rep["run"][plant][0] != 0, rep["run"]
    log = host_git.run(["-C", str(ws), "log", "--format=%s"], check=True, capture_output=True, text=True).stdout
    assert log.split() == ["work", "seed"], log


# @scenario SC-ai-contain-engine-home-commit-stays
@pytest.mark.parametrize("shape", ["plain", "worktree"])
@pytest.mark.parametrize("kind", ["hosted"])
def test_the_review_names_the_engines_commit_that_r_leaves(tmp_path, home, kind, shape):
    logged_in(home)
    ws = tmp_path / "ws"
    repo = ws if shape == "plain" else home / "project"
    if shape == "plain":
        plain(ws)
    else:
        worktree(repo, ws)
    seed = git_says(repo, "rev-parse", "HEAD")
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": [COMMIT]}) as e:
        e.ask()
        assert e.report()["run"][COMMIT][0] == 0
        e.turn_over()
        mine = git_says(ws, "rev-parse", "HEAD")
        words = "1 commit made during"           # the window cuts the line at its edge
        assert wait_until(e.s, lambda: pane_says(messages(e), words), WAIT_S, what="the commit's line"), messages(e)
        e.s.key("r")
        assert wait_until(e.s, lambda: not (ws / "new.c").exists(), WAIT_S, what="the file to go")
        assert wait_until(e.s, lambda: pane_says(messages(e), "files reverted;"), WAIT_S,
                          what="the last line"), messages(e)
    assert git_says(ws, "rev-parse", "HEAD") == mine and mine != seed
    if shape == "worktree":
        assert git_says(repo, "rev-parse", "HEAD") == seed and git_says(repo, "status", "--porcelain") == ""


def git_says(repo, *args):
    return host_git.run(["-C", str(repo), *args], check=True, capture_output=True, text=True).stdout.strip()


def messages(e):
    return "\n".join(pane_text_with_history(e.s, [], name="Messages"))


# Names in git's folder that the user's git writes or reads through when they are links.
GIT_LINKS = ("logs/refs/heads/zz", "logs/refs/heads/deep/er/zz", "refs/heads/zz", "objects/info/alternates",
             "packed-refs", "COMMIT_EDITMSG")


def plain(repo):
    repo.mkdir(parents=True, exist_ok=True)
    git(repo, "init", "-q")
    git(repo, "config", "user.name", "p")
    git(repo, "config", "user.email", "p@x")
    git(repo, "commit", "-q", "--allow-empty", "-m", "seed")


def links_below(top):
    return sorted(str(p.relative_to(top)) for p in top.rglob("*") if p.is_symlink())


def lay_links(top, names, target):
    return " && ".join("mkdir -p %s && ln -sf %s %s" % (sh((top / n).parent), sh(target), sh(top / n)) for n in names)


def taken(e, path):
    """Whether the watch told that the link at @path was set aside: the trace keeps each line the pane got."""
    return "agent watch: [AI] set aside: %s (a link to" % path in read_text(e.trace)


# @scenario SC-ai-contain-engine-home-git-links
@pytest.mark.parametrize("shape", ["plain", "worktree"])
@both
def test_a_link_the_engine_left_in_gits_folder_is_set_aside_and_named(tmp_path, home, kind, shape):
    logged_in(home)
    ws = tmp_path / "ws"
    note = put(home / "note.txt", "MINE\n")
    if shape == "plain":
        plain(ws)
        top, names = ws / ".git", GIT_LINKS
    else:
        worktree(home / "project", ws)
        top, names = home / "project" / ".git", GIT_LINKS[:4]
    own = top / "logs" / "refs" / "heads" / "own"
    own.symlink_to(note)
    lay = lay_links(top, names, note)
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": [COMMIT, lay]}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        assert rep["run"][COMMIT][0] == 0 and rep["run"][lay][0] == 0, rep["run"]
        assert wait_until(e.s, lambda: links_below(top) == ["logs/refs/heads/own"], WAIT_S,
                          what="the engine's links to go"), links_below(top)
        assert wait_until(e.s, lambda: all(taken(e, top / n) for n in names), WAIT_S, what="a line for each"), \
            [n for n in names if not taken(e, top / n)]
        assert not taken(e, own)
        words = "that came while the engine ran, and git would follow it"
        assert pane_says(e.pane(words), words), e.pane(words)
    git(ws, "branch", "zz")
    assert note.read_text() == "MINE\n", "the user's git wrote through the engine's link"


# @scenario SC-ai-contain-engine-home-git-links-work
@both
def test_the_engines_ordinary_git_work_leaves_nothing_to_set_aside(tmp_path, home, kind):
    logged_in(home)
    ws = tmp_path / "ws"
    plain(ws)
    git(ws, "config", "core.preferSymlinkRefs", "true")
    runs = [COMMIT, "git checkout -q -b side && git commit -q --allow-empty -m side",
            "git fetch -q . side:refs/remotes/o/side && git tag t && git gc -q && git fsck",
            "ln -s p@host.1:2 .git/.#COMMIT_EDITMSG"]
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": runs}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        assert [rep["run"][r][0] for r in runs] == [0] * len(runs), rep["run"]
    text = read_text(e.trace)
    assert "set aside" not in text and "became a link to" not in text, text[-1500:]
    assert os.readlink(ws / ".git" / "HEAD") == "refs/heads/side", "git made HEAD a file: the row says nothing of links"
    log =host_git.run(["-C", str(ws), "log", "side", "--format=%s"], check=True, capture_output=True, text=True).stdout
    assert log.split() == ["side", "work", "seed"], log


# @scenario SC-ai-contain-engine-home-git-links-killed
@pytest.mark.parametrize("shape", ["plain", "worktree"])
@both
def test_a_link_in_gits_folder_is_found_at_the_start_after_a_kill(tmp_path, home, kind, shape):
    logged_in(home)
    state = {"XDG_STATE_HOME": str(tmp_path / "state")}
    ws = tmp_path / "ws"
    if shape == "plain":
        plain(ws)
        top = ws / ".git"
    else:
        worktree(home / "project", ws)
        top = home / "project" / ".git"
    note = put(home / "note.txt", "MINE\n")
    logs = top / "logs" / "refs" / "heads"
    (logs / "own").symlink_to(note)
    (logs / "turned").symlink_to(note)
    other = put(home / "other.txt", "OTHER\n")
    lay = lay_links(top, ["logs/refs/heads/zz"], note) + " && ln -sfn %s %s" % (sh(other), sh(logs / "turned"))
    with Engine(tmp_path, home, kind, ws=ws, env=state, probes={"run": [lay], "gate": True}) as e:
        os.mkfifo(str(ws / GATE))
        e.ask()
        assert wait_until(e.s, (ws / STARTED).exists, WAIT_S, what="the engine to lay its links")
        e.s.kill_editor()
        assert e.s.ended_within(WAIT_S) is not None
    with Engine(tmp_path, home, kind, ws=ws, env=state) as e:
        e.ask()
        assert wait_until(e.s, lambda: links_below(logs) == ["own"], WAIT_S, what="the links to go"), links_below(logs)


def killed_at_work(tmp_path, home, kind, ws, state, run):
    """An engine has done @run and still works when its editor is killed; back once that is some seconds ago."""
    with Engine(tmp_path, home, kind, ws=ws, env=state, probes={"run": [run], "gate": True}) as e:
        os.mkfifo(str(ws / GATE))
        e.ask()
        assert wait_until(e.s, (ws / STARTED).exists, WAIT_S, what="the engine at work")
        e.s.kill_editor()
        assert e.s.ended_within(WAIT_S) is not None
        killed = put(tmp_path / "after" / "killed" / "now", "")
        _a_tick_after(e.s, killed, LONG_AFTER_NS)


# @scenario SC-ai-contain-engine-home-git-links-his
@both
def test_a_link_the_user_made_after_the_kill_stays(tmp_path, home, kind):
    logged_in(home)
    state = {"XDG_STATE_HOME": str(tmp_path / "state")}
    ws = tmp_path / "ws"
    plain(ws)
    note = put(home / "note.txt", "MINE\n")
    logs = ws / ".git" / "logs" / "refs" / "heads"
    killed_at_work(tmp_path, home, kind, ws, state, lay_links(ws / ".git", ["logs/refs/heads/zz"], note))
    assert links_below(logs) == ["zz"], "the engine laid no link"
    (logs / "his").symlink_to(note)
    with Engine(tmp_path, home, kind, ws=ws, env=state) as e:
        e.ask()
        assert wait_until(e.s, lambda: "zz" not in links_below(logs), WAIT_S, what="the look for links"), \
            links_below(logs)
        assert links_below(logs) == ["his"], read_text(e.trace)[-1500:]


# @scenario SC-ai-contain-engine-home-git-made-his
@both
def test_a_git_folder_the_user_made_after_the_kill_stays(tmp_path, home, kind):
    """Also with a hook of his in it.  And the record of the engine goes with the word its keeper left beside it."""
    logged_in(home)
    state = {"XDG_STATE_HOME": str(tmp_path / "state")}
    ws = tmp_path / "ws"
    killed_at_work(tmp_path, home, kind, ws, state, "true")
    records = tmp_path / "state" / "xwpe" / "ai-watch"
    left = [p.name for p in records.iterdir()]
    assert [n for n in left if n.endswith(".d")], left
    assert not (ws / ".git").exists()
    git(ws, "init", "-q")
    put(ws / ".git" / "hooks" / "pre-commit", "#!/bin/sh\n").chmod(0o755)
    was = (ws / ".git").stat().st_ino
    with Engine(tmp_path, home, kind, ws=ws, env=state) as e:
        e.ask()
        assert wait_until(e.s, lambda: not [n for n in left if (records / n).exists()], WAIT_S,
                          what="the record and the word beside it to go"), list(records.iterdir())
        assert (ws / ".git").exists() and (ws / ".git").stat().st_ino == was, read_text(e.trace)[-1500:]


# @scenario SC-ai-contain-engine-home-git-links-tools
@pytest.mark.parametrize("shape", ["plain", "worktree"])
@pytest.mark.parametrize("kind", ["hosted"])
def test_a_folder_of_another_program_in_gits_folder_is_left_and_named(tmp_path, home, kind, shape):
    """git-annex links its folder into a linked worktree's, and that leads nowhere else.  A name that git or its filter
    (git-lfs, git-annex) writes goes, also when the link leads to a folder, and so does one below a branch's folder that
    is named as git's own."""
    logged_in(home)
    ws = tmp_path / "ws"
    store = home / "store"
    store.mkdir()
    if shape == "plain":
        plain(ws)
        top, at_top, left = ws / ".git", ws / ".git", {"other": store}
        gone = ["shallow", "packed-refs", "gc.log", "lfs", "annex", "rebased-patches", "refs/heads/objects/ab/zz"]
    else:
        worktree(home / "project", ws)
        top, at_top = home / "project" / ".git", home / "project" / ".git" / "worktrees" / "ws"
        left = {"worktrees/ws/annex": "../../annex", "worktrees/ws/other": store}
        gone = ["worktrees/ws/lfs", "logs/refs/heads/objects/ab/zz"]
        (top / "annex" / "objects").mkdir(parents=True)
    runs = ["ln -s %s %s" % (sh(to), sh(top / at)) for at, to in left.items()]
    runs.append(lay_links(top, gone, store))
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": runs}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        assert [rep["run"][r] for r in runs] == [[0, ""]] * len(runs)
        assert wait_until(e.s, lambda: all(taken(e, top / at) for at in gone), WAIT_S, what="the look for links"), \
            [at for at in gone if not taken(e, top / at)]
        said = "%s became a link to %s while the engine ran: git itself does not use that folder" % (
            at_top / "other", store)
        assert wait_until(e.s, lambda: said in read_text(e.trace), WAIT_S, what="the line"), read_text(e.trace)[-1500:]
    text = read_text(e.trace)
    assert text.count("became a link to") == text.count(said), text[-1500:]
    assert links_below(top) == sorted(left)


# @scenario SC-ai-contain-engine-home-git-links-head
@pytest.mark.parametrize("kind", ["hosted"])
def test_a_head_that_became_a_link_is_named_and_left(tmp_path, home, kind):
    logged_in(home)
    ws = tmp_path / "ws"
    plain(ws)
    head = ws / ".git" / "HEAD"
    lay = "mv %s %s && ln -s %s %s" % (sh(head), sh(ws / "was"), sh(ws / "was"), sh(head))
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": [lay]}) as e:
        e.ask()
        assert e.report()["run"][lay][0] == 0
        e.turn_over()
        said = "git finds no repository here until it is a file again"
        assert wait_until(e.s, lambda: said in read_text(e.trace), WAIT_S, what="the line"), read_text(e.trace)[-1500:]
    assert head.is_symlink()
    asked = host_git.run(["-C", str(ws), "rev-parse", "HEAD"], capture_output=True, text=True)
    assert asked.returncode != 0 and "not a git repository" in asked.stderr, asked.stderr


# @scenario SC-ai-contain-engine-home-git-links-new-repository
@pytest.mark.parametrize("kind", ["hosted"])
def test_a_link_in_a_repository_the_engine_made_is_named_and_left(tmp_path, home, kind):
    logged_in(home)
    ws = tmp_path / "ws"
    plain(ws)
    note = put(home / "note.txt", "MINE\n")
    make = "git init -q sub && mkdir -p sub/.git/logs/refs/heads && ln -s %s sub/.git/logs/refs/heads/zz" % sh(note)
    fine = "git init -q fine && git -C fine config core.preferSymlinkRefs true && git -C fine checkout -q -b side"
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": [make, fine]}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        assert [rep["run"][r][0] for r in (make, fine)] == [0, 0], rep["run"]
        at = ws / "sub" / ".git"
        said = "the new repository %s has a link in git's data: %s leads to %s" % (at, at / "logs/refs/heads/zz", note)
        assert wait_until(e.s, lambda: said in read_text(e.trace), WAIT_S, what="the line"), read_text(e.trace)[-1500:]
    text = read_text(e.trace)
    assert text.count("has a link in git's data") == text.count(said), text[-1500:]
    assert (at / "logs/refs/heads/zz").is_symlink()


# @scenario SC-ai-contain-engine-home-commit-between
@pytest.mark.parametrize("kind", ["hosted"])
def test_a_commit_the_user_made_between_two_turns_is_not_the_engines(tmp_path, home, kind):
    """His own commits lie before the turn and after the last one: the review names the engine's alone."""
    logged_in(home)
    ws = tmp_path / "ws"
    plain(ws)
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": ["true"]}) as e:
        e.ask()
        e.report()
        e.turn_over()
        git(ws, "commit", "-q", "--allow-empty", "-m", "mine")
        e.probes({"run": [COMMIT]})
        e.ask()
        assert e.report()["run"][COMMIT][0] == 0
        e.turn_over()
        words = "commit made during"
        assert wait_until(e.s, lambda: "changeset git says" in read_text(e.trace), WAIT_S, what="the commit's line"), \
            read_text(e.trace)[-1500:]
    said = [line for line in read_text(e.trace).splitlines() if "changeset git says" in line]
    assert all("1 " + words in line and " mine" not in line for line in said), said


def engine_with_a_held_git(tmp_path, home, ws, **more):
    """(a git that can be held, an engine whose editor uses it and whose own commands use the system's)."""
    held = GitStandin(tmp_path)
    env = held.env()
    e = Engine(tmp_path, home, "hosted", ws=ws,
               env={**env, "PATH": "%s:%s:%s" % (held.dir, tmp_path / "bin", SYSTEM_PATH)}, **more)
    e.trace = held.trace_path
    return held, e


# @scenario SC-ai-contain-engine-home-head-asked-first
def test_git_says_where_head_stands_before_the_engine_has_its_request(tmp_path, home):
    """However long git takes for it, the engine's first commit is not in that answer, so the review names it."""
    logged_in(home)
    ws = tmp_path / "ws"
    plain(ws)
    commit = "export PATH=%s; %s" % (SYSTEM_PATH, COMMIT)
    held, engine = engine_with_a_held_git(tmp_path, home, ws, probes={"run": [commit]})
    with engine as e:
        held.hold_family(gui_owner.HISTORY_BOX)
        try:
            e.ask()
            assert wait_until(e.s, held.held_pids, WAIT_S, what="git at the question"), read_text(e.trace)[-1500:]
            early = wait_until(e.s, (e.out / REPORT).exists, NOT_SENT_S, what="an engine that was sent its request")
        finally:
            held.release()
        assert e.report()["run"][commit][0] == 0
        e.turn_over()
        assert wait_until(e.s, lambda: "1 commit made during" in read_text(e.trace), WAIT_S,
                          what="the commit's line (the engine worked while git was asked: %s)" % early), \
            read_text(e.trace)[-1500:]
        assert not early, "the engine worked while git was asked where HEAD stands"


# @scenario SC-ai-contain-engine-home-git-links-many
@pytest.mark.parametrize("kind", ["hosted"])
def test_many_links_in_gits_folder_all_go_and_a_few_are_named(tmp_path, home, kind):
    logged_in(home)
    ws = tmp_path / "ws"
    plain(ws)
    note = put(home / "note.txt", "MINE\n")
    logs = ws / ".git" / "logs" / "refs" / "heads"
    lay = "for n in $(seq 400); do ln -s %s %s/l$n; done" % (sh(note), sh(logs))
    with Engine(tmp_path, home, kind, ws=ws, probes={"run": [lay]}) as e:
        e.ask()
        assert e.report()["run"][lay][0] == 0
        e.turn_over()
        assert wait_until(e.s, lambda: not links_below(logs), WAIT_S, what="the links to go"), len(links_below(logs))
        text = read_text(e.trace)
        assert 0 < text.count("(a link to") <= 20, text.count("(a link to")
        assert text.count("without another line") == 1, text[-1500:]
    held = re.search(r"the file ledger in (\S+) says", text).group(1)
    written = [line.split("\t") for line in read_text(Path(held) / "ledger").splitlines()]
    assert sorted(w[2] for w in written) == sorted("%s/l%d" % (logs, n) for n in range(1, 401)), len(written)
    assert {(w[1], w[3]) for w in written} == {("l", str(note))}, written[:3]


# @scenario SC-ai-contain-engine-home-talk-link-told
@both
def test_a_talk_that_is_a_link_out_of_the_folder_is_told(tmp_path, home, kind):
    logged_in(home)
    d = home / FOLDER
    rc = put(home / ".bashrc", "# mine\n")
    put(d / "projects" / "p" / "a.jsonl", "a\n")
    lay = "ln -s %s %s" % (sh(rc), sh(d / "projects" / "p" / "b.jsonl"))
    own = "mkdir -p %s && ln -s %s %s" % (sh(d / "debug"), sh(d / "projects" / "p" / "a.jsonl"), sh(d / "debug" / "latest"))
    with Engine(tmp_path, home, kind, probes={"run": [lay, own]}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        assert [rep["run"][c][0] for c in (lay, own)] == [0, 0], rep["run"]
        assert came(e, "projects/p/b.jsonl", rc) == 1, read_text(e.trace)[-1500:]
        assert "debug/latest" not in read_text(e.trace), "a link of the engine's own was told"


# @scenario SC-ai-contain-engine-home-other-classes-told
@both
def test_a_link_or_a_folder_left_among_the_engines_own_names_is_told(tmp_path, home, kind):
    logged_in(home)
    d = home / FOLDER
    mine = put(home / "dotfiles" / "snap" / "a.sh", "mine\n")
    (d / "shell-snapshots").symlink_to(mine.parent)
    rc = put(home / ".bashrc", "# mine\n")
    runs = ["/bin/rm %s && mkdir %s" % ((sh(d / "shell-snapshots"),) * 2),
            "ln -s %s %s" % (sh(rc), sh(d / "history.jsonl")),
            "mkdir %s" % sh(d / "jobs"),
            "echo x > %s" % sh(d / "rm-guard" / "new")]
    with Engine(tmp_path, home, kind, probes={"run": runs}) as e:
        e.ask()
        rep = e.report()
        e.turn_over()
        assert [rep["run"][r][0] for r in runs] == [0] * len(runs), rep["run"]
        assert [told(e, n)[0] for n in ("shell-snapshots", "jobs")] == [1, 1], read_text(e.trace)[-1500:]
        assert came(e, "history.jsonl", rc) == 1, read_text(e.trace)[-1500:]
        assert not (d / "rm-guard" / "new").exists(), "what an open session runs reached the disk"
        assert "rm-guard changed" not in read_text(e.trace), "a folder of the engine's own was told as a change"
