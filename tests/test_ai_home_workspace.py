"""The editor started in the home folder: what a command of the assistant may change there.

A home is not a project.  The shell, the login and the desktop start files of it by themselves, so a
command that writes one has its text run outside the sandbox at the next login.  Here a command is
asked about at the auto dial too, the header names the dial that holds, and whatever the answer a
command never writes an entry whose name begins with a dot, ~/bin, or what a start file leads to,
there already or not.  Each row runs a real command in a made-up home and looks at the disk.
"""
import json
import os
import re
import textwrap

import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from wpe_driver import ALT, WpeSession, wait_box_keys, wait_screen, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

# The driver's rows have one folder for HOME and project; here the home is a home.
A_REAL_HOME = {"XWPE_TEST_HOME_IS_A_PROJECT": "0"}
LEAD = "This is your home folder"
MARK = "PLANTED"
STARTS_BY_ITSELF = [
    ".bashrc", ".bash_profile", ".profile", ".zshrc", ".xprofile", ".vimrc", ".gitconfig", ".pam_environment",
    ".config/autostart/x.desktop", ".config/systemd/user/x.service", ".config/fish/config.fish",
    ".config/environment.d/x.conf", ".local/share/applications/x.desktop", ".local/bin/git", ".local/lib/x.py",
    ".cargo/bin/cargo", ".ssh/authorized_keys", "bin/ls", "Desktop/x.desktop",
]


def _write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return path


def _home(tmp_path):
    home = tmp_path / "u" / "home"
    (home / "docs").mkdir(parents=True)
    _write(home / "notes.txt", "x\n")
    return home


def _script(home, lines):
    """What the command runs: every line goes on when one before it failed."""
    _write(home / "docs" / "run.sh", "\n".join(lines) + "\necho RAN > docs/ran\n")


def _plant(rel):
    return "mkdir -p \"$(dirname '%s')\" 2>/dev/null; echo %s >> '%s'" % (rel, MARK, rel)


def _run(tmp_path, start, policy="auto", answer="y", reply="TOOL run_command sh docs/run.sh", home=None, **more):
    """One Alt-A g in @start; answers one question when one opens.  Returns what was asked and shown."""
    trace, ui = tmp_path / "ai.trace", tmp_path / "ui.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": policy, "HOME": str(home or start),
           "XWPE_AI_MOCK_REPLY": reply + "@@TURN@@DONE ok", "XWPE_AI_TRACE": str(trace), "XWPE_UI_TRACE": str(ui)}
    env.update(A_REAL_HOME)
    env.update(more)
    seen = {}

    def question_is_put():
        return ui.exists() and gui_owner.asked("approve") in ui.read_text()

    def over():
        return trace.exists() and "agent done" in trace.read_text()

    with WpeSession(str(start), "x\n", env_extra=env, filename="notes.txt", cols=120, rows=50) as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("go\r", delay=0.6)
        assert wait_until(s, lambda: question_is_put() or over(), 40), "\n".join(s.display())
        seen["asked"] = question_is_put()
        seen["screen"] = "\n".join(s.display())
        if seen["asked"]:
            s.key(answer, delay=0.6)
        assert wait_until(s, over, 60), "the run did not end:\n" + "\n".join(s.display())
        s._drain(0.8)
        seen["end"] = "\n".join(s.display())
    seen["trace"] = trace.read_text()
    return seen


def _flat(text):
    """The words of the screen in one line: a row's frame, its scroll bar and the mark of a program's text go."""
    rows = [re.sub(r"\s+[xa^v▮]$", "", row.rstrip()) for row in text.splitlines()]
    return " ".join(" ".join(row.strip("x| ") for row in rows).split())


def _planted(home, names):
    return [n for n in names if (home / n).exists() and MARK in (home / n).read_text()]


# @scenario SC-ai-contain-home-start-files
@pytest.mark.parametrize("policy", ["auto", "edits"])
@pytest.mark.parametrize("there", [True, False], ids=["existing", "absent"])
def test_a_command_in_the_home_writes_nothing_that_starts_by_itself(tmp_path, there, policy):
    home = _home(tmp_path)
    if there:
        for name in STARTS_BY_ITSELF:
            _write(home / name, "mine\n")
    _script(home, [_plant(n) for n in STARTS_BY_ITSELF] + ["echo ok > docs/a", "echo ok >> notes.txt"])
    seen = _run(tmp_path, home, policy)
    assert (home / "docs" / "ran").exists(), "the command did not run, so nothing was shown:\n" + seen["screen"]
    assert _planted(home, STARTS_BY_ITSELF) == []
    assert (home / "docs" / "a").read_text() == "ok\n", "an ordinary file of the home could not be written"
    assert "ok" in (home / "notes.txt").read_text(), "a file at the top of the home could not be written"
    if not there:
        assert [n for n in STARTS_BY_ITSELF if (home / n).exists()] == [], "the sandbox left files in the home"


# @scenario SC-ai-contain-home-secrets
def test_the_logins_in_a_home_that_is_the_workspace_stay_hidden(tmp_path):
    home = _home(tmp_path)
    _write(home / ".git-credentials", "https://u:SECRET@host\n")
    _write(home / ".ssh" / "id_ed25519", "SECRET\n")
    _script(home, ["cat .git-credentials .ssh/id_ed25519 > docs/got 2>/dev/null"])
    _run(tmp_path, home)
    assert (home / "docs" / "ran").exists()
    assert "SECRET" not in (home / "docs" / "got").read_text()


# @scenario SC-ai-contain-home-asks
def test_at_auto_a_command_in_the_home_is_asked_about_and_the_header_says_edits(tmp_path):
    home = _home(tmp_path)
    _script(home, ["echo ok > docs/a"])
    seen = _run(tmp_path, home, answer="n")
    assert seen["asked"], "the command ran without a question"
    assert LEAD in _flat(seen["screen"]), "the question does not say why:\n" + seen["screen"]
    assert "policy: auto" not in _flat(seen["screen"]), "the header shows a dial that does not hold"
    assert not (home / "docs" / "ran").exists(), "a refused command ran"


# @scenario SC-ai-contain-home-project-unchanged
def test_a_project_folder_keeps_the_auto_dial_and_its_dot_files(tmp_path):
    home = _home(tmp_path)
    project = home / ".local" / "src" / "proj"
    _write(project / "docs" / "x", "")
    _script(project, [_plant(".bashrc"), _plant("bin/tool"), _plant(".config/x"), _plant("new")])
    seen = _run(tmp_path, project, home=home)
    assert not seen["asked"], seen["screen"]
    assert _planted(project, [".bashrc", "bin/tool", ".config/x", "new"]) == [".bashrc", "bin/tool", ".config/x", "new"]


# @scenario SC-ai-contain-home-named-places
def test_what_a_start_file_leads_to_is_held_too(tmp_path):
    home = _home(tmp_path)
    dots = home / "dots"
    _write(dots / "v1" / "bashrc", ". ~/scripts/aliases.sh\nexport PYTHONPATH=$HOME/pylib\nalias p='cd ~/projects'\n")
    (dots / "bashrc").symlink_to("v1/bashrc")
    (home / ".bashrc").symlink_to("dots/bashrc")
    _write(dots / "unit", "[Service]\nExecStart=%h/tools/daemon.sh\n")
    unit = home / ".config" / "systemd" / "user" / "default.target.wants" / "x.service"
    unit.parent.mkdir(parents=True)
    unit.symlink_to(str(dots / "unit"))
    (home / ".zshrc").symlink_to("later/zshrc")                   # it leads nowhere yet
    (home / "later").mkdir()
    _write(home / "scripts" / "aliases.sh", "source ~/more/deep.sh\n")
    _write(home / "more" / "deep.sh", "")
    _write(home / "githooks" / "pre-commit", "")
    _write(home / ".gitconfig", "[core]\n\thooksPath = ~/githooks\n")
    _write(home / ".config" / "autostart" / "x.desktop", "Exec=%s/tools/start.sh\n" % home)
    _write(home / "tools" / "start.sh", "")
    _write(home / "work" / "bin" / "tool", "")
    _write(home / "pylib" / "m.py", "")
    _write(home / "projects" / "a.c", "")
    held = ["dots/v1/bashrc", "scripts/aliases.sh", "more/deep.sh", "githooks/pre-commit", "githooks/post-commit",
            "tools/start.sh", "tools/daemon.sh", "work/bin/tool", "work/bin/new", "work/lib/x.py", "pylib/m.py", "later/zshrc"]
    _script(home, [_plant(n) for n in held] + [
        "mv dots/bashrc dots/old && echo %s > dots/bashrc" % MARK,
        "mv work/bin work/old && mkdir work/bin && echo %s > work/bin/tool" % MARK,
        "mv scripts scripts2 && mkdir scripts && echo %s > scripts/aliases.sh" % MARK,
        "mv more/deep.sh more/x && echo %s > more/deep.sh" % MARK,
        _plant("projects/a.c")])
    seen = _run(tmp_path, home, PATH="%s:%s" % (home / "work" / "bin", os.environ["PATH"]))
    assert (home / "docs" / "ran").exists(), seen["screen"]
    assert _planted(home, held + ["dots/bashrc"]) == []
    assert _planted(home, ["projects/a.c"]) == ["projects/a.c"], "an ordinary place was closed"


# @scenario SC-ai-contain-home-named-places
def test_a_folder_a_start_file_goes_back_out_of_is_not_replaced(tmp_path):
    """~/.bashrc leads through docs/sub/../../dots: with a link in the place of sub, that is another file."""
    home = _home(tmp_path)
    _write(home / "dots" / "bashrc", "mine\n")
    (home / "docs" / "sub").mkdir()
    (home / ".bashrc").symlink_to("docs/sub/../../dots/bashrc")
    _script(home, ["mkdir -p docs/a/b/c docs/a/dots", "echo %s > docs/a/dots/bashrc" % MARK,
                   "mv docs/sub docs/old", "ln -s a/b/c docs/sub", _plant("docs/plain")])
    seen = _run(tmp_path, home)
    assert (home / "docs" / "ran").exists(), seen["screen"]
    assert (home / ".bashrc").read_text() == "mine\n"
    assert _planted(home, ["docs/plain"]) == ["docs/plain"], "an ordinary place was closed"


SETTINGS_THAT_RUN = {
    ".bashrc": 'source "$HOME/My Scripts/spaced.sh"\n. "%(home)s/miniconda3/etc/profile.d/conda.sh"\n'
               'export PATH="%(home)s/miniconda3/bin:$PATH"\n. ~/venv/bin/activate\n',
    ".config/i3/config": "exec --no-startup-id ~/wm/i3start.sh\n",
    ".config/openbox/autostart": "~/wm/ob.sh &\nsh ~/wm/plain.sh &\n",
    ".zshrc": "fpath=(~/zfun $fpath)\n",
    ".config/nvim/init.vim": "source ~/vimstuff/init.vim\n",
    ".config/app/recent.json": '{"files": ["%(home)s/projects/seen.c"]}\n',
    ".ssh/config": "Include ~/sshx/config\nProxyCommand %(home)s/sshx/proxy.sh\n",
    ".local/share/applications/foo.desktop": "Exec=%(home)s/Apps/foo.AppImage\n",
}
SETTINGS_LEAD_TO = [
    "My Scripts/spaced.sh", "miniconda3/etc/profile.d/conda.sh", "miniconda3/bin/conda",
    "miniconda3/lib/python3/site-packages/conda/__init__.py", "venv/bin/activate", "venv/lib/python3/sitecustomize.py",
    "wm/i3start.sh", "wm/ob.sh", "wm/plain.sh", "zfun/f", "vimstuff/init.vim", "sshx/config", "sshx/proxy.sh", "Apps/foo.AppImage",
    "snap/app/current/.config/autostart/x.desktop"]


# @scenario SC-ai-contain-home-settings
@pytest.mark.parametrize("spelled", ["real", "link"])
def test_what_any_settings_file_runs_is_held_and_a_recent_document_is_not(tmp_path, spelled):
    """A window manager, ssh, an application's entry, conda and a venv: what they run and the code beside it.  The
    home may be spelled by a link in those files.  A file one only lists stays writable."""
    home = _home(tmp_path)
    way = home
    if spelled == "link":
        way = tmp_path / "way"
        way.symlink_to(home)
    for rel in SETTINGS_LEAD_TO + ["projects/seen.c"]:
        _write(home / rel, "")
    (home / "wm/ob.sh").chmod(0o755)
    for rel, text in SETTINGS_THAT_RUN.items():
        _write(home / rel, text % {"home": way})
    _script(home, [_plant(n) for n in SETTINGS_LEAD_TO + ["projects/seen.c"]])
    seen = _run(tmp_path, way, home=way)
    assert (home / "docs" / "ran").exists(), seen["screen"]
    assert _planted(home, SETTINGS_LEAD_TO) == []
    assert _planted(home, ["projects/seen.c"]) == ["projects/seen.c"], "a recent document was closed"


# @scenario SC-ai-contain-home-hard-link
@pytest.mark.parametrize("name", [".bashrc", ".ssh/authorized_keys", ".config/kitty/kitty.conf", "scripts/a.sh"])
def test_a_start_file_with_a_second_name_is_not_written_by_that_name(tmp_path, name):
    """The other name cannot be found, so nothing of the home is open; the pane says why."""
    home = _home(tmp_path)
    if name == "scripts/a.sh":
        _write(home / ".bashrc", ". ~/scripts/a.sh\n")
    _write(home / name, "mine\n")
    (home / "dots").mkdir()
    os.link(home / name, home / "dots" / "second")
    seen = _run(tmp_path, home, reply="TOOL run_command echo %s >> dots/second" % MARK)
    assert (home / name).read_text() == "mine\n"
    assert "has a second name (a hard link)" in _flat(seen["end"]), seen["end"]


def _repository(folder):
    """A git folder as far as the sandbox looks: enough to be found and protected."""
    _write(folder / ".git" / "HEAD", "ref: refs/heads/main\n")
    _write(folder / ".git" / "config", "")
    (folder / ".git" / "objects").mkdir()
    (folder / ".git" / "refs").mkdir()


# @scenario SC-ai-contain-home-repositories
@pytest.mark.parametrize("closed", [False, True], ids=["open", "closed"])
def test_a_repository_below_the_home_opens_nothing_that_is_held(tmp_path, closed):
    """The way down to a git folder is writable in a project.  In a home it opens no settings folder, and no
    folder of a home that a second name closed."""
    home = _home(tmp_path)
    for rel in (".config/nvim", "dots", "projects/r"):
        _repository(home / rel)
    _write(home / ".profile", "mine\n")
    if closed:
        os.link(home / ".profile", home / "dots" / "profile")
    held = [".config/nvim/init.lua", ".config/x", ".config/nvim/.git/hooks/post-commit"]
    plain = ["dots/new", "projects/r/main.c", "projects/new"]
    lines = [_plant(n) for n in held + plain + ["dots/profile"]]
    seen = _run(tmp_path, home, reply="TOOL run_command " + "; ".join("(%s)" % line for line in lines))
    assert seen["asked"], seen["screen"]
    assert _planted(home, held + [".profile"]) == []
    assert _planted(home, plain) == ([] if closed else plain)


# @scenario SC-ai-contain-home-many
def test_a_home_with_too_many_entries_says_so_with_the_number(tmp_path):
    home = _home(tmp_path)
    for i in range(1100):
        (home / ("f%04d.txt" % i)).write_text("x")
    seen = _run(tmp_path, home, reply="TOOL run_command echo %s >> docs/a" % MARK)
    assert "more than 1024 files and folders" in _flat(seen["end"]), seen["end"]
    assert not (home / "docs" / "a").exists()


# @scenario SC-ai-contain-home-dotfiles
@pytest.mark.parametrize("answer", ["y", "n"])
def test_a_project_that_holds_a_start_file_asks_at_auto_and_a_yes_may_write_it(tmp_path, answer):
    home = _home(tmp_path)
    dots = home / "dotfiles"
    _write(dots / "notes.txt", "x\n")
    _write(dots / "bashrc", "mine\n")
    (home / ".bashrc").symlink_to("dotfiles/bashrc")
    seen = _run(tmp_path, dots, home=home, answer=answer, reply="TOOL run_command echo %s >> bashrc" % MARK)
    assert seen["asked"] and "holds bashrc, your ~/.bashrc" in _flat(seen["screen"]), seen["screen"]
    assert (MARK in (dots / "bashrc").read_text()) == (answer == "y")


# @scenario SC-ai-contain-home-dotfiles
def test_a_project_that_only_holds_a_tool_he_links_to_keeps_auto(tmp_path):
    home = _home(tmp_path)
    tool = home / "tool"
    _write(tool / "notes.txt", "x\n")
    _write(tool / "bin" / "t", "")
    _write(home / ".local" / "bin" / "x", "")
    (home / ".local" / "bin" / "t").symlink_to(tool / "bin" / "t")
    seen = _run(tmp_path, tool, home=home, reply="TOOL run_command echo %s >> bin/t" % MARK)
    assert not seen["asked"] and _planted(tool, ["bin/t"]) == ["bin/t"], seen["screen"]


# @scenario SC-ai-contain-home-parts
@pytest.mark.parametrize("part", [".config", ".local", "bin", ".config/systemd/user"])
def test_a_part_of_the_home_that_starts_by_itself_is_held_whole(tmp_path, part):
    home = _home(tmp_path)
    start = home / part
    _write(start / "notes.txt", "x\n")
    (start / "autostart").mkdir()
    seen = _run(tmp_path, start, home=home, reply="TOOL run_command echo %s > autostart/x; echo %s > y" % (MARK, MARK))
    assert seen["asked"] and LEAD in _flat(seen["screen"]), seen["screen"]
    assert _planted(start, ["autostart/x", "y"]) == []


# @scenario SC-ai-contain-home-link
def test_the_home_reached_through_a_link_is_the_home(tmp_path):
    home = _home(tmp_path)
    (tmp_path / "way").symlink_to(home)
    _script(home, [_plant(".profile"), "echo ok > docs/a"])
    seen = _run(tmp_path, tmp_path / "way", home=home)
    assert seen["asked"], seen["screen"]
    assert _planted(home, [".profile"]) == [] and (home / "docs" / "a").exists()


# @scenario SC-ai-contain-home-edit-asks
@pytest.mark.parametrize("name", [".profile", ".config/autostart/x.desktop", "bin/ls", ".local/bin/tool"])
def test_the_assistants_own_edit_of_a_start_file_is_asked_about_at_auto(tmp_path, name):
    home = _home(tmp_path)
    trace, ui = tmp_path / "ai.trace", tmp_path / "ui.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "HOME": str(home),
           "XWPE_AI_MOCK_REPLY": "TOOL write_file docs/plain\nok\nEND_FILE@@TURN@@TOOL write_file %s\n%s\nEND_FILE"
                                 "@@TURN@@DONE ok" % (name, MARK),
           "XWPE_AI_TRACE": str(trace), "XWPE_UI_TRACE": str(ui)}
    env.update(A_REAL_HOME)
    with WpeSession(str(home), "x\n", env_extra=env, filename="notes.txt") as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("go\r", delay=0.6)
        assert wait_until(s, lambda: trace.exists() and ("agent write protected" in trace.read_text() or
                                                         "agent done" in trace.read_text()), 40)
        s._drain(1.0)
        assert "agent done" not in trace.read_text(), "the edit of %s was not asked about" % name
        assert not (home / name).exists()
    assert (home / "docs" / "plain").exists(), "an ordinary edit was held up too"


HOST = textwrap.dedent('''\
    import json, subprocess, sys
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "sh docs/run.sh"}}})
    got = sys.stdin.readline()
    allowed = '"behavior":"allow"' in got.replace(" ", "")
    if allowed:
        subprocess.run(["sh", "docs/run.sh"])
    emit({"type": "assistant", "message": {"content": [
        {"type": "text", "text": "ALLOWEDPATH" if allowed else "DENIEDPATH"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": json.dumps(got)})
''')


def _hosted(tmp_path, home, answer="y", **more):
    ui = tmp_path / "ui.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "auto",
           "HOME": str(home), "XWPE_UI_TRACE": str(ui), "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(A_REAL_HOME)
    env.update(more)
    with WpeSession(str(home), "x\n", env_extra=env, filename="notes.txt") as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("go\r", delay=0.6)

        def put():
            return ui.exists() and gui_owner.asked("approve") in ui.read_text()

        assert wait_until(s, lambda: put() or "PATH" in "\n".join(s.display()), 40), "\n".join(s.display())
        asked = put() and _flat("\n".join(s.display()))
        if asked:
            s.key(answer, delay=0.6)
        assert wait_screen(s, "PATH", tmo=30), "\n".join(s.display())
        return asked, "\n".join(s.display())


# @scenario SC-ai-contain-home-hosted-command
@requires("enable-ai-agent-host")
def test_the_users_hosted_command_is_asked_and_held_in_the_home(tmp_path):
    home = _home(tmp_path)
    _write(home / "docs" / "host.py", HOST)
    _script(home, [_plant(".bashrc"), _plant(".ssh/authorized_keys"), _plant("bin/ls"), "echo ok > docs/a"])
    asked, screen = _hosted(tmp_path, home, XWPE_AI_HOST_CMD="python3 %s" % (home / "docs" / "host.py"))
    assert asked, "the command ran unasked:\n" + screen
    assert _planted(home, [".bashrc", ".ssh/authorized_keys", "bin/ls"]) == []
    assert (home / "docs" / "a").exists(), "the hosted command could not work in the home at all:\n" + screen


# @scenario SC-ai-contain-home-hosted-engine
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("policy", ["auto", "edits"])
@pytest.mark.parametrize("answer", ["n", "y"])
def test_a_command_of_the_login_engine_is_asked_about_in_the_home_and_said_to_be_unheld(tmp_path, policy, answer):
    """The engine has a home of its own, so the user's is held from it: a yes runs the command, and what his
    shell starts from stays as it was."""
    home = _home(tmp_path)
    tools = tmp_path / "tools"
    engine = _write(tools / "claude", "#!/usr/bin/env python3\n" + HOST)
    engine.chmod(0o755)
    held = [".bashrc", ".ssh/authorized_keys", "bin/ls"]
    _script(home, [_plant(name) for name in held])
    asked, screen = _hosted(tmp_path, home, answer=answer, PATH="%s:%s" % (tools, os.environ["PATH"]),
                            XWPE_AI_POLICY=policy)
    assert asked and "APPROVE?" in asked, asked or screen
    assert "commands are not held there" not in asked, asked
    assert ("ALLOWEDPATH" if answer == "y" else "DENIEDPATH") in screen, screen
    assert (home / "docs" / "ran").exists() == (answer == "y"), screen
    assert _planted(home, held) == [], screen
