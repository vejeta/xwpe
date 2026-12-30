"""What a sandboxed command can do with the caches of the build tools under the user's home.

Gradle, npm, coursier, sbt and Ivy take a lock or write an index in their cache while they build, so a folder
that is only read stops some of them.  The command writes to a private layer over the user's folder; the folder
itself keeps its files and their times, and the login files beside it are not shown.
"""
import pathlib

from build_config import requires
from contain_support import home_outside_emptied
from host_tools import needs
from wpe_driver import ALT, WpeSession, pane_says, pane_text_with_history, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

SEED = "int a;\n"
RUN_POLL_S = 60
CACHES = (".gradle/caches", ".gradle/wrapper", ".npm/_cacache", ".cache/coursier", ".sbt/boot", ".ivy2/cache",
          ".ivy2/local")
LOGINS = (".gradle/gradle.properties", ".npmrc", ".npm/_logs/debug.log", ".config/coursier/credentials.properties",
          ".sbt/1.0/credentials.sbt", ".sbt/.credentials", ".ivy2/.credentials")
SECRET = "PASSWORD-OF-THE-USER"
NOTE_SAID = "agent containment caches note said"
# A build tool as its cache sees it: it takes its lock there, reads what it downloaded, and keeps an index.
TOOL = """#!/bin/sh
for d in %s; do
  if echo lock > "$HOME/$d/.lock" && cat "$HOME/$d/a.jar" && echo index > "$HOME/$d/index"; then
    echo "BUILT $d"
  else
    echo "FAILED $d"
  fi
done
""" % " ".join(CACHES)


def _put(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def _home(tmp_path):
    """A home with one download in each cache and a login file beside each."""
    home = tmp_path / "home"
    for name in CACHES:
        _put(home / name / "a.jar", "JAR %s\n" % name)
    for name in LOGINS:
        _put(home / name, SECRET + "\n")
    return home


def _tree(folder):
    """Every name below @folder with its time, size and mode."""
    seen = [folder] + sorted(folder.rglob("*"))
    return [(str(p.relative_to(folder)), p.lstat().st_mtime_ns, p.lstat().st_size, p.lstat().st_mode) for p in seen]


def _run(tmp_path, home, commands, work=None, env_more=None, look=None):
    """Run @commands one after the other as the assistant does; return what they left in got.txt."""
    work = work or tmp_path / "work"
    work.mkdir(exist_ok=True)
    _put(work / "tool.sh", TOOL)
    turns = ["TOOL run_command %s" % c for c in commands[:-1]]
    turns.append("TOOL run_command %s; echo END >> got.txt" % commands[-1])
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "HOME": str(home),
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns + ["DONE ok"]), "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    env.update(env_more or {})
    got = work / "got.txt"
    with WpeSession(str(work), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("build\r", delay=1.0)
        assert wait_until(s, lambda: got.exists() and "END" in got.read_text(), RUN_POLL_S,
                          what="the command's answer"), "\n".join(s.display())
        if look:
            look(s)
    return got.read_text()


# @scenario SC-ai-contain-tool-caches-build
def test_every_tool_works_with_its_cache_and_the_users_own_stays_as_it_was(tmp_path):
    home = _home(tmp_path)
    before = _tree(home)
    got = _run(tmp_path, home, ["sh ./tool.sh > got.txt 2>&1"])
    for name in CACHES:
        assert "JAR %s" % name in got and "BUILT %s" % name in got, got
    kept = [e for e in _tree(home) if e[0].startswith(CACHES)]
    assert kept == [e for e in before if e[0].startswith(CACHES)], "a command changed the user's own cache"


# @scenario SC-ai-contain-tool-caches-coursier
def test_coursier_is_told_where_the_shown_cache_is(tmp_path):
    home = _home(tmp_path)
    _put(home / ".cache/coursier/v1/b.jar", "JAR-OF-V1\n")
    _put(home / ".cache/coursier/arc/c.zip", "ZIP-OF-ARC\n")
    got = _run(tmp_path, home, ['cat "$COURSIER_CACHE/b.jar" "$COURSIER_ARCHIVE_CACHE/c.zip" > got.txt 2>&1'])
    assert "JAR-OF-V1" in got and "ZIP-OF-ARC" in got, got


READ_LOGINS = "cat %s > got.txt 2>&1; ls -aR ~/.gradle ~/.npm ~/.sbt ~/.ivy2 >> got.txt 2>&1; ls ~/.ivy2/cache >> got.txt" % (
    " ".join("~/" + name for name in LOGINS))


# @scenario SC-ai-contain-tool-caches-logins
def test_no_login_file_beside_a_cache_can_be_read(tmp_path):
    got = _run(tmp_path, _home(tmp_path), [READ_LOGINS])
    assert "a.jar" in got, "the caches are not there, so the row shows nothing:\n" + got
    assert SECRET not in got, got


# @scenario SC-ai-contain-tool-caches-home-workspace
def test_with_the_home_as_the_workspace_the_logins_stay_hidden_and_the_caches_stay_his(tmp_path):
    home = _home(tmp_path)
    before = [e for e in _tree(home) if e[0].startswith(CACHES)]
    got = _run(tmp_path, home, ["sh ./tool.sh > got.txt 2>&1; cat %s >> got.txt 2>&1" %
                                " ".join("~/" + n for n in LOGINS if "_logs" not in n)], work=home)
    assert "BUILT .ivy2/cache" in got, got
    assert SECRET not in got, got
    assert [e for e in _tree(home) if e[0].startswith(CACHES)] == before, "a command changed the user's own cache"


# @scenario SC-ai-contain-tool-caches-read-only
def test_where_no_layer_can_be_made_the_caches_are_read_only_and_the_pane_says_it_once(tmp_path):
    home = _home(tmp_path)
    trace_file = tmp_path / "ai.trace"

    def look(s):
        assert wait_until(s, lambda: NOTE_SAID in trace_file.read_text(errors="replace"), RUN_POLL_S,
                          what="the note"), "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, ["read-only here: Gradle, npm, coursier, sbt, Ivy"]))
        assert pane_says(pane, "read-only here: Gradle, npm, coursier, sbt, Ivy"), pane

    got = _run(tmp_path, home, ["true", "sh ./tool.sh > got.txt 2>&1; cat ~/.npm/_cacache/a.jar >> got.txt"],
               env_more={"XWPE_AI_CONTAIN_FORCE": "no-layers"}, look=look)
    assert "JAR .npm/_cacache" in got and "BUILT" not in got, got
    assert trace_file.read_text(errors="replace").count(NOTE_SAID) == 1, "the note was not said exactly once"


# @scenario SC-ai-contain-tool-caches-link
def test_a_cache_kept_on_another_disk_behind_a_link_works_too(tmp_path, request):
    home = _home(pathlib.Path(home_outside_emptied(request)))
    big = pathlib.Path(home_outside_emptied(request)) / "big" / "npm"      # the sandbox empties /tmp, where tmp_path is
    _put(big / "a.jar", "JAR-ON-THE-BIG-DISK\n")
    cache = home / ".npm" / "_cacache"
    (cache / "a.jar").unlink()
    cache.rmdir()
    cache.symlink_to(big)
    before = _tree(big)
    got = _run(tmp_path, home, ["sh ./tool.sh > got.txt 2>&1"])
    assert "JAR-ON-THE-BIG-DISK" in got and "BUILT .npm/_cacache" in got, got
    assert _tree(big) == before


# @scenario SC-ai-contain-tool-caches-planted-link
def test_a_link_a_command_could_have_made_in_the_home_shows_nothing_new(tmp_path):
    home = _home(tmp_path)
    other = tmp_path / "other" / "folder"
    _put(other / "a.jar", "PRIVATE-FOLDER\n")
    boot = home / ".sbt" / "boot"
    (boot / "a.jar").unlink()
    boot.rmdir()
    boot.symlink_to(other)
    got = _run(tmp_path, home, ["cat ~/.sbt/boot/a.jar ~/.ivy2/cache/a.jar > got.txt 2>&1"], work=home)
    assert "JAR .ivy2/cache" in got, got
    assert "PRIVATE-FOLDER" not in got, got
