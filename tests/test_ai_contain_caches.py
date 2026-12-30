"""What a sandboxed command sees of the user's build caches.

A command has an empty home and, most of the time, no network, so a build has to find what it needs under the
home: Maven's local repository (with a private layer over it) and the modules of the tools in ~/.local/bin
(read-only) are shown.  What stands beside them and holds passwords (Maven's settings.xml) is not.
"""
import pytest

from build_config import requires
from host_tools import needs
from wpe_driver import ALT, WpeSession, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

SEED = "int a;\n"
RUN_POLL_S = 60


def _command_sees(tmp_path, command):
    """Run @command as the agent does, with a home beside the workspace; return what it wrote to got.txt."""
    home, work = tmp_path / "home", tmp_path / "work"
    for d in (home / ".m2" / "repository", home / ".local" / "lib" / "python3", work):
        d.mkdir(parents=True)
    (home / ".m2" / "repository" / "a.jar").write_text("JAR-IN-CACHE\n")
    (home / ".m2" / "settings.xml").write_text("PASSWORD-IN-SETTINGS\n")
    (home / ".local" / "lib" / "python3" / "m.py").write_text("MODULE-IN-LIB\n")
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "HOME": str(home),
           "XWPE_AI_MOCK_REPLY": "TOOL run_command %s@@TURN@@DONE ok" % command, "XWPE_AI_TRACE": str(trace)}
    with WpeSession(str(work), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("build\r", delay=1.0)
        assert wait_until(s, lambda: (work / "got.txt").exists() and "END" in (work / "got.txt").read_text(),
                          RUN_POLL_S, what="the command's answer"), "\n".join(s.display())
    return (work / "got.txt").read_text()


# @scenario SC-ai-contain-caches
@pytest.mark.parametrize("name, holds", [(".m2/repository/a.jar", "JAR-IN-CACHE"),
                                         (".local/lib/python3/m.py", "MODULE-IN-LIB")], ids=["maven", "pip-user"])
def test_a_command_reads_the_cache_and_cannot_change_it(tmp_path, name, holds):
    got = _command_sees(tmp_path, "cat ~/%s > got.txt 2>&1; echo x >> ~/%s && echo WROTE >> got.txt; "
                                  "echo END >> got.txt" % (name, name))
    assert holds in got, got
    assert (tmp_path / "home" / name).read_text() == holds + "\n", "a command changed the user's cache"
    if name.startswith(".local"):
        assert "WROTE" not in got, "the modules are read-only, a write must fail:\n" + got


# @scenario SC-ai-contain-caches-maven-install
def test_a_command_can_install_into_the_maven_cache_and_the_users_own_stays_as_it_was(tmp_path):
    """`mvn install` puts what it built in the repository, and a later step of the same command reads it there."""
    got = _command_sees(tmp_path, "mkdir -p ~/.m2/repository/org/x && echo BUILT-JAR > ~/.m2/repository/org/x/x.jar; "
                                  "cat ~/.m2/repository/org/x/x.jar ~/.m2/repository/a.jar > got.txt 2>&1; echo END >> got.txt")
    assert "BUILT-JAR" in got and "JAR-IN-CACHE" in got, got
    kept = [p.name for p in (tmp_path / "home" / ".m2" / "repository").iterdir()]
    assert kept == ["a.jar"], "a command changed the user's own cache"


# @scenario SC-ai-contain-caches
def test_the_settings_beside_the_maven_cache_stay_hidden(tmp_path):
    got = _command_sees(tmp_path, "cat ~/.m2/settings.xml > got.txt 2>&1; ls -a ~/.m2 >> got.txt; echo END >> got.txt")
    assert "PASSWORD-IN-SETTINGS" not in got and "settings.xml" not in got.split("\n", 1)[1], got
