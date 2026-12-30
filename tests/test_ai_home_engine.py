"""The editor started in the home folder: which engine installed below it starts.

An engine never runs a program from a PATH folder inside the workspace, because a project could plant one there.  A
home is not a project: ~/.local/bin is where the user's own installer puts the engine, and no command of the assistant
can write there.  So it starts from there with no setting, and only from a place like that: a program a command could
have put or changed, in this session or in a project's, is still refused with its reason in the pane.
"""
import os
import textwrap

import pytest

from build_config import requires
from host_tools import needs
from wpe_driver import ALT, WpeSession, pane_says, pane_text_with_history, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

SYSTEM = "/usr/bin:/bin"
WAY_OUT = "Name the folder in AIContainPathAllow"
STANDIN = textwrap.dedent('''\
    #!/bin/sh
    echo "$0" >> "%(ran)s"
    case " $* " in
     *" stream-json "*|"  ") read -r line
      echo '{"type":"system","subtype":"init","session_id":"m","tools":[],"mcp_servers":[]}'
      echo '{"type":"assistant","message":{"content":[{"type":"text","text":"ENGINERAN"}]}}' ;;
    esac
    echo '{"type":"result","subtype":"success","is_error":false,"result":"ENGINERAN"}'
''')

# The three ways an engine starts: the chat's own backend, the hosted login engine, a hosted command by a bare name.
CHAT = ("claude", "a", {"XWPE_AI_BACKEND": "claudecli", "XWPE_AI_MODEL": "default"})
AGENT = ("claude", "g", {"XWPE_AI_AGENT_ENGINE": "claude-code"})
OWN = ("myengine", "g", {"XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_HOST_CMD": "myengine"})
hosted = requires("enable-ai-agent-host")
FACES = [pytest.param(CHAT, id="chat"), pytest.param(AGENT, id="agent", marks=hosted),
         pytest.param(OWN, id="own", marks=hosted)]


class Home:
    """A made-up home, opened as the workspace, with a stand-in engine somewhere in it."""

    def __init__(self, tmp_path, face):
        self.name, self.key, self.settings = face
        self.tmp = tmp_path
        self.dir = tmp_path / "u" / "home"
        (self.dir / "docs").mkdir(parents=True)
        self.ran = self.dir / "docs" / "ran"

    def program(self, rel):
        path = self.dir / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(STANDIN % {"ran": self.ran})
        path.chmod(0o755)
        return path

    def link(self, rel, to):
        path = self.dir / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to(to)
        return path

    def ask(self, folder, start=None, until="", reason="", **more):
        """One request with @folder of the home first in the PATH; returns the programs that ran and the pane."""
        entry = folder if folder == "." or os.path.isabs(folder) else str(self.dir / folder)
        nothing = self.tmp / "nothing"        # a row that waits for a refusal has no second engine in the PATH
        nothing.mkdir()
        env = {"XWPE_AI_ENABLE": "1", "HOME": str(self.dir), "PATH": "%s:%s" % (entry, nothing if until else SYSTEM),
               "XWPE_TEST_HOME_IS_A_PROJECT": "0", "XWPE_AI_TRACE": str(self.tmp / "ai.trace")}
        env.update(self.settings)
        env.update(more)
        where = start or self.dir
        with WpeSession(str(where), "x\n", env_extra=env, filename="notes.txt", cols=120, rows=50) as s:
            s.key(ALT.AI, delay=0.6)
            s.key(self.key, delay=0.6)
            s.key("hello\r", delay=0.6)
            needle = until or "ENGINERAN"
            assert wait_until(s, lambda: self.ran.exists() or
                              pane_says("\n".join(pane_text_with_history(s, [needle])), needle), 40), s.display()
            s._drain(1.0)
            pane = "\n".join(pane_text_with_history(s, [needle, reason] if reason else [needle]))
        return self.ran.read_text().split("\n")[:-1] if self.ran.exists() else [], pane


# @scenario SC-ai-contain-home-engine
@pytest.mark.parametrize("face", FACES)
@pytest.mark.parametrize("way", ["file", "link", "bin"])
def test_an_engine_the_user_installed_in_his_home_starts_there_with_no_setting(tmp_path, face, way):
    home = Home(tmp_path, face)
    folder = "bin" if way == "bin" else ".local/bin"
    if way == "link":
        home.program(".local/share/%s/versions/1" % home.name)
        home.link("%s/%s" % (folder, home.name), "../share/%s/versions/1" % home.name)
    else:
        home.program("%s/%s" % (folder, home.name))
    ran, pane = home.ask(folder)
    assert ran and ran[0] == str(home.dir / folder / home.name), pane


def _in_a_project(home):
    home.program("project/bin/" + home.name)
    return "project/bin", {}


def _link_into_a_project(home):
    home.program("project/" + home.name)
    home.link(".local/bin/" + home.name, "../../project/" + home.name)
    return ".local/bin", {}


def _way_through_a_project(home):
    """The program is his, but a link that a command can replace says which one it is."""
    home.program(".local/share/x/" + home.name)
    (home.dir / "project").mkdir()
    home.link("project/now", "../.local/share/x")
    home.link(".local/bin/" + home.name, "../../project/now/" + home.name)
    return ".local/bin", {}


def _repository_below_a_dot_folder(home):
    home.program(".local/src/x/bin/" + home.name)
    (home.dir / ".local/src/x/.git").mkdir()
    home.link(".local/bin/" + home.name, "../src/x/bin/" + home.name)
    return ".local/bin", {}


def _way_through_a_repository(home):
    """The same with the link in a repository below a dot folder, a project like any other."""
    home.program(".local/share/x/" + home.name)
    (home.dir / ".local/src/r/.git").mkdir(parents=True)
    home.link(".local/src/r/now", "../../share/x")
    home.link(".local/bin/" + home.name, "../src/r/now/" + home.name)
    return ".local/bin", {}


def _way_back_out_of_a_project(home):
    """"project/sub/../.." is the home only as long as nobody puts a link in the place of sub."""
    home.program(".local/share/x/" + home.name)
    (home.dir / "project/sub").mkdir(parents=True)
    home.link(".local/bin/" + home.name, "../../project/sub/../../.local/share/x/" + home.name)
    return ".local/bin", {}


def _second_name(home):
    (home.dir / "project").mkdir()
    os.link(home.program(".local/bin/" + home.name), home.dir / "project" / "same")
    return ".local/bin", {}


def _folder_is_a_link(home):
    """~/.local/bin itself leads to a folder with an ordinary name."""
    home.program("tools/" + home.name)
    home.link(".local/bin", "../tools")
    return ".local/bin", {}


def _sandbox_off(home):
    home.program(".local/bin/" + home.name)
    return ".local/bin", {"XWPE_AI_CONTAIN": "off"}


def _no_sandbox_here(home):
    home.program(".local/bin/" + home.name)
    return ".local/bin", {"XWPE_AI_CONTAIN_FORCE": "none"}


def _no_bubblewrap_here(home):
    home.program(".local/bin/" + home.name)
    return ".local/bin", {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}


def _folder_he_lets_a_command_write(home):
    home.program(".local/bin/" + home.name)
    return ".local/bin", {"XWPE_AI_HOST_WRITE": str(home.dir / ".local")}


REFUSED = {
    "in-a-project": (_in_a_project, "is inside the workspace"),
    "link-into-a-project": (_link_into_a_project, "which a command can write"),
    "way-through-a-project": (_way_through_a_project, "through a folder a command can write"),
    "way-through-a-repository": (_way_through_a_repository, "through a folder a command can write"),
    "way-back-out-of-a-project": (_way_back_out_of_a_project, "through a folder a command can write"),
    "repository-below-a-dot-folder": (_repository_below_a_dot_folder, "which a command can write"),
    "second-name": (_second_name, "a file with a second name"),
    "folder-is-a-link": (_folder_is_a_link, "is inside the workspace"),
    "sandbox-off": (_sandbox_off, "while AIContain is off"),
    "no-sandbox-here": (_no_sandbox_here, "where no sandbox keeps commands from changing them"),
    "no-bubblewrap-here": (_no_bubblewrap_here, "where no sandbox keeps commands from changing them"),
    "listed-to-write": (_folder_he_lets_a_command_write, "is inside the workspace"),
}


# @scenario SC-ai-contain-home-engine-refused
@pytest.mark.parametrize("face", FACES)
@pytest.mark.parametrize("case", sorted(REFUSED))
def test_a_program_a_command_can_have_put_in_the_home_is_no_engine(tmp_path, face, case):
    lay, reason = REFUSED[case]
    home = Home(tmp_path, face)
    folder, more = lay(home)
    ran, pane = home.ask(folder, until=WAY_OUT, reason=reason, **more)
    assert ran == [], pane
    assert pane_says(pane, reason) and pane_says(pane, WAY_OUT), pane


# @scenario SC-ai-contain-home-engine-refused
@pytest.mark.parametrize("face", FACES)
def test_the_folder_he_works_in_is_never_a_path_folder_of_an_engine(tmp_path, face):
    home = Home(tmp_path, face)
    home.program(home.name)
    ran, pane = home.ask(".", until="[agent]" if home.key == "g" else "[AI]")
    assert ran == [], pane


# @scenario SC-ai-contain-home-engine-refused
@pytest.mark.parametrize("face", FACES)
def test_a_project_below_the_home_keeps_the_rule_of_a_project(tmp_path, face):
    """His ~/.local/bin is outside a project, and the project's own folder is not his."""
    home = Home(tmp_path, face)
    home.program("project/.local/bin/" + home.name)
    ran, pane = home.ask("project/.local/bin", start=home.dir / "project", until=WAY_OUT)
    assert ran == [] and pane_says(pane, WAY_OUT), pane


# @scenario SC-ai-contain-home-engine-refused
def test_a_command_cannot_make_the_path_folder_that_is_not_there_yet(tmp_path):
    """His PATH names ~/bin and ~/.local/bin before they exist, and the tools' own caches are writable to a command:
    what it makes there is not what starts as the engine afterwards."""
    home = Home(tmp_path, OWN)
    places = ["bin", ".local/bin", ".npm/_cacache/bin", ".cache/coursier/bin", ".m2/repository/bin", ".new/bin"]
    for made in (".npm/_cacache", ".cache/coursier", ".m2/repository"):
        (home.dir / made).mkdir(parents=True)
    plant = "mkdir -p %s; cp docs/planted %s/myengine; ln -s ../docs %s"
    (home.dir / "docs" / "planted").write_text(STANDIN % {"ran": home.ran})
    (home.dir / "docs" / "planted").chmod(0o755)
    (home.dir / "docs" / "run.sh").write_text(
        "\n".join(plant % (p, p, p.split("/")[0]) for p in places) + "\necho RAN > docs/done\n")
    path = ":".join(str(home.dir / p) for p in places) + ":" + SYSTEM
    env = {"XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "TOOL run_command sh docs/run.sh@@TURN@@DONE ok",
           "XWPE_AI_ENABLE": "1", "XWPE_AI_POLICY": "ask", "HOME": str(home.dir), "PATH": path,
           "XWPE_TEST_HOME_IS_A_PROJECT": "0", "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    done = home.dir / "docs" / "done"
    with WpeSession(str(home.dir), "x\n", env_extra=env, filename="notes.txt", cols=120, rows=50) as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("go\r", delay=0.6)
        assert wait_until(s, lambda: "run.sh" in "\n".join(s.display()), 40), "\n".join(s.display())
        s.key("y", delay=0.6)
        assert wait_until(s, done.exists, 40), "the command did not run:\n" + "\n".join(s.display())
    assert [p for p in places if os.path.lexists(home.dir / p / "myengine")] == []
    ran, pane = home.ask(path, until="[agent]")
    assert ran == [], pane


# @scenario SC-ai-contain-home-engine
def test_what_an_engine_may_start_from_is_what_no_command_can_write(tmp_path):
    """The rule stands on this: a command he said yes to leaves the program and its folder as they are."""
    home = Home(tmp_path, ("myengine", "g", {"XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask"}))
    mine = home.program(".local/share/myengine/versions/1")
    home.link(".local/bin/myengine", "../share/myengine/versions/1")
    before = mine.read_text()
    (home.dir / "docs" / "run.sh").write_text(textwrap.dedent('''\
        echo PLANTED >> .local/bin/myengine
        rm -f .local/bin/myengine
        echo PLANTED > .local/bin/other
        echo PLANTED >> .local/share/myengine/versions/1
        mv .local/share docs/share
        mv .local docs/local
        echo RAN > docs/done
    '''))
    env = {"XWPE_AI_MOCK_REPLY": "TOOL run_command sh docs/run.sh@@TURN@@DONE ok", "XWPE_AI_ENABLE": "1",
           "HOME": str(home.dir), "XWPE_TEST_HOME_IS_A_PROJECT": "0", "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(home.settings)
    done = home.dir / "docs" / "done"
    with WpeSession(str(home.dir), "x\n", env_extra=env, filename="notes.txt", cols=120, rows=50) as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("go\r", delay=0.6)
        assert wait_until(s, lambda: "run.sh" in "\n".join(s.display()), 40), "\n".join(s.display())
        s.key("y", delay=0.6)
        assert wait_until(s, done.exists, 40), "the command did not run:\n" + "\n".join(s.display())
    assert os.readlink(home.dir / ".local/bin/myengine") == "../share/myengine/versions/1"
    assert mine.read_text() == before and os.listdir(home.dir / ".local/bin") == ["myengine"]
