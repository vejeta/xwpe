"""The edges of the build tools' caches in a sandbox: logins under every name, links, two commands at once.

test_ai_contain_tool_caches.py shows that a build works with its cache.  These rows try to get more out of it
than that: a password, a folder the user never named, a file that stays for the next command.
"""
import pathlib

import pytest

from build_config import requires
from contain_support import home_outside_emptied
from host_tools import needs
from test_ai_contain_host_home import Run
from test_ai_contain_tool_caches import CACHES, RUN_POLL_S, SECRET, _home, _put, _run, _tree
from wpe_driver import ALT, WpeSession, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

KEY_FILES = (".gradle/caches/8.5/cc-keystore/gradle.keystore", ".gradle/caches/cc-keystore/gradle.keystore")
MORE_LOGINS = (".gradle/init.gradle", ".gradle/init.gradle.kts", ".gradle/init.d/corp.gradle", ".m2/settings.xml",
               ".m2/settings-security.xml", ".ivy2/ivysettings.xml", ".sbt/credentials", ".sbt/sonatype_credentials",
               ".sbt/1.0/plugins/credentials.sbt", ".sbt/1.0/sonatype.sbt", ".sbt/2/credentials.sbt",
               ".npm/_logs/debug.log", ".local/share/scalacli/secrets/config.json")
PRIVATE = "PRIVATE-FOLDER"


def _cat(names):
    return "cat %s > got.txt 2>&1; true" % " ".join("~/" + n for n in names)


def _relink(link, target):
    """Make @link, a folder with at most one file, a link to @target."""
    if link.is_dir():
        for one in link.iterdir():
            one.unlink()
        link.rmdir()
    link.parent.mkdir(parents=True, exist_ok=True)
    link.symlink_to(target)


# @scenario SC-ai-contain-tool-caches-keys
@pytest.mark.parametrize("in_home", [False, True], ids=["project", "home"])
def test_no_login_or_key_of_a_build_tool_can_be_read_wherever_the_workspace_is(tmp_path, in_home):
    home = _home(tmp_path)
    for name in KEY_FILES + MORE_LOGINS:
        _put(home / name, SECRET + "\n")
    got = _run(tmp_path, home, [_cat((".ivy2/cache/a.jar",) + KEY_FILES + MORE_LOGINS)], work=home if in_home else None)
    assert "JAR .ivy2/cache" in got, got
    assert SECRET not in got, got


# @scenario SC-ai-contain-tool-caches-planted-middle
@pytest.mark.parametrize("folder", [".npm/_cacache", ".m2/repository"], ids=["cache", "toolchain"])
def test_a_link_planted_behind_the_users_own_link_into_the_workspace_shows_nothing_new(tmp_path, folder):
    home, work = _home(tmp_path), tmp_path / "work"
    _put(home / "own" / "deep" / "a.jar", PRIVATE + "\n")
    top, leaf = folder.split("/")
    for one in sorted((home / top).rglob("*"), reverse=True):
        one.unlink() if one.is_file() else one.rmdir()
    if (home / top).is_dir():
        (home / top).rmdir()
    (work / "moved").mkdir(parents=True)
    (home / top).symlink_to(work / "moved")
    (work / "moved" / leaf).symlink_to(home / "own" / "deep")
    got = _run(tmp_path, home, [_cat((".ivy2/cache/a.jar", folder + "/a.jar", "own/deep/a.jar"))])
    assert "JAR .ivy2/cache" in got, got
    assert PRIVATE not in got, got


# @scenario SC-ai-contain-toolchain-link-place
@pytest.mark.parametrize("target", [".ssh", "papers"], ids=["keys", "folder-of-the-home"])
def test_a_toolchain_link_shows_no_keys_and_no_folder_of_the_home(tmp_path, target):
    home = _home(tmp_path)
    _put(home / target / "a.jar", PRIVATE + "\n")
    _relink(home / ".m2" / "repository", home / target)
    got = _run(tmp_path, home, [_cat((".ivy2/cache/a.jar", ".m2/repository/a.jar", target + "/a.jar"))])
    assert "JAR .ivy2/cache" in got, got
    assert PRIVATE not in got, got


# @scenario SC-ai-contain-toolchain-link-moved
def test_toolchains_moved_to_another_disk_are_found_by_name_and_their_login_stays_hidden(tmp_path, request):
    home = _home(pathlib.Path(home_outside_emptied(request)))
    disk = pathlib.Path(home_outside_emptied(request)) / "disk"      # the sandbox empties /tmp, where tmp_path is
    _put(disk / "m2" / "a.jar", "JAR-ON-THE-DISK\n")
    _put(disk / "cargo" / "registry" / "a.crate", "CRATE-ON-THE-DISK\n")
    _put(disk / "cargo" / "credentials.toml", SECRET + "\n")
    _relink(home / ".m2" / "repository", disk / "m2")
    _relink(home / ".cargo", disk / "cargo")
    got = _run(tmp_path, home, [_cat((".m2/repository/a.jar", ".cargo/registry/a.crate", ".cargo/credentials.toml")) +
                                "; cat %s/cargo/credentials.toml >> got.txt 2>&1" % disk])
    assert "JAR-ON-THE-DISK" in got and "CRATE-ON-THE-DISK" in got, got
    assert SECRET not in got, got


# @scenario SC-ai-contain-tool-caches-is-workspace
def test_a_cache_that_is_the_workspace_keeps_what_a_command_writes(tmp_path):
    home = _home(tmp_path)
    cache = home / ".ivy2" / "local"
    got = _run(tmp_path, home, ["echo mine > new.jar; cat a.jar > got.txt"], work=cache)
    assert "JAR .ivy2/local" in got, got
    assert (cache / "new.jar").read_text() == "mine\n", "the workspace lay under a layer that was dropped"


# @scenario SC-ai-contain-tool-caches-dropped
def test_what_one_command_leaves_in_a_cache_never_reaches_the_users_own(tmp_path):
    home = _home(tmp_path)
    before = _tree(home / ".npm" / "_cacache")
    spoil = ("cd ~/.npm/_cacache; ln a.jar b.jar; mv a.jar c.jar; echo POISON > a.jar; exec 3< c.jar; "
             "echo POISON > /dev/fd/3;chmod 777 c.jar; touch -d 2001-01-01 b.jar; rm c.jar; "
             "cat a.jar b.jar > $OLDPWD/first.txt")
    got = _run(tmp_path, home, [spoil, "ls ~/.npm/_cacache > got.txt; cat ~/.npm/_cacache/* >> got.txt 2>&1"])
    assert "POISON" in (tmp_path / "work" / "first.txt").read_text(), "the first command could not write"
    assert "POISON" in got and "b.jar" in got, "the next command did not get the session's layer:\n" + got
    assert _tree(home / ".npm" / "_cacache") == before, "a command changed the user's own cache"


# @scenario SC-ai-contain-tool-caches-two
def test_two_commands_at_once_do_not_see_each_others_cache(tmp_path):
    home, one = _home(tmp_path), tmp_path / "one"
    one.mkdir()
    hold = ("echo OF-ONE > ~/.npm/_cacache/index; mkfifo go; echo up > up.txt; "
            "read word < go; cat ~/.npm/_cacache/index > got.txt")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "HOME": str(home),
           "XWPE_AI_MOCK_REPLY": "TOOL run_command %s@@TURN@@DONE ok" % hold}
    with WpeSession(str(one), "int a;\n", env_extra=env, filename="t.c") as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("build\r", delay=1.0)
        assert wait_until(s, (one / "up.txt").exists, RUN_POLL_S, what="the first command"), "\n".join(s.display())
        got = _run(tmp_path, home, ["cat ~/.npm/_cacache/index > got.txt 2>&1; echo OF-TWO > ~/.npm/_cacache/index; "
                                    "cat ~/.npm/_cacache/index >> got.txt"])
        (one / "go").write_text("go\n")         # the first command waits in this pipe
        assert wait_until(s, lambda: "OF-" in _text(one / "got.txt"), RUN_POLL_S, what="the first command's end")
    assert "OF-TWO" in got and "OF-ONE" not in got, got
    assert _text(one / "got.txt") == "OF-ONE\n"


def _text(path):
    return path.read_text() if path.exists() else ""


# @scenario SC-ai-contain-tool-caches-hosted
def test_a_hosted_command_reads_the_caches_changes_none_and_sees_no_login(tmp_path, request):
    home = _home(pathlib.Path(home_outside_emptied(request)))
    _put(home / KEY_FILES[0], SECRET + "\n")
    _put(home / "papers" / "a.jar", PRIVATE + "\n")
    _relink(home / ".m2" / "repository", home / "papers")
    before = [e for e in _tree(home) if e[0].startswith(CACHES)]
    jars = [str(home / name / "a.jar") for name in CACHES]
    closed = [str(home / n) for n in (KEY_FILES[0], ".gradle/gradle.properties", ".ivy2/.credentials", ".m2/repository/a.jar")]
    run = Run(tmp_path, home=home, probes={"read": jars + closed, "write": [str(home / name) for name in CACHES]})
    assert run.report, "the hosted command never ran:\n" + run.pane
    assert [run.report["read"][j] for j in jars] == ["JAR %s\n" % name for name in CACHES], run.report["read"]
    for name in closed:
        assert SECRET not in run.report["read"][name] and PRIVATE not in run.report["read"][name], name
    assert set(run.report["write"].values()) == {"ERR:EROFS"}, run.report["write"]
    assert [e for e in _tree(home) if e[0].startswith(CACHES)] == before


# @scenario SC-ai-contain-tool-caches-listed
def test_a_link_into_the_home_is_found_by_name_once_the_user_lists_where_it_leads(tmp_path):
    home = _home(tmp_path)
    for link, target in ((".m2/repository", "jars"), (".npm/_cacache", "modules")):
        _put(home / target / "a.jar", "LISTED-%s\n" % target)
        _relink(home / link, home / target)
    listed = "%s:%s" % (home / "jars", home / "modules")
    got = _run(tmp_path, home, [_cat((".m2/repository/a.jar", ".npm/_cacache/a.jar"))],
               env_more={"XWPE_AI_CONTAIN_READ": listed})
    assert "LISTED-jars" in got and "LISTED-modules" in got, got
