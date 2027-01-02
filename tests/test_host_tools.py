"""The owner of the host tools a row needs (tests/host_tools.py).

A row declares needs("gdb"); the resolver in conftest.py is the only place
that skips for a tool, and the skip names the tool.  A job switches tools off
by name with XWPE_TEST_TOOLS_OFF, which replaces the -k expressions that
dropped rows by substring.  These rows run a small module under a child
pytest, with this tree's conftest as its plugin, so they test what a real row
gets, not the helper alone.
"""
import os
import re
import shlex
import subprocess
import sys
import types
import xml.etree.ElementTree as ET

import pytest

from host_tools import needs

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN_TIMEOUT_S = 120

CHILD_MODULE = '''
import pytest
from host_tools import needs, require

@needs("frobnicate")
def test_needs_a_tool_nobody_has():
    pass

@needs("cc")
def test_needs_the_compiler():
    pass

@needs("sh")
def test_needs_the_shell():
    pass

@needs("frobnicate|sh")
def test_one_of_two_is_enough():
    pass

@needs("frobnicate|quuxify")
def test_none_of_two():
    pass

def test_a_row_that_learns_its_tool_late():
    require("frobnicate")
'''


def run_child(tmp_path, off=None):
    """Run CHILD_MODULE under this tree's conftest; return (stdout, {id: outcome})."""
    module = tmp_path / "test_child_module.py"
    module.write_text(CHILD_MODULE)
    env = {k: v for k, v in os.environ.items() if k != "XWPE_TEST_TOOLS_OFF"}
    env["PYTHONPATH"] = HERE
    env["WPE_BIN"] = sys.executable      # never asked: the child's rows need no build facts
    if off is not None:
        env["XWPE_TEST_TOOLS_OFF"] = off
    junit = tmp_path / "child.xml"
    done = subprocess.run(
        [sys.executable, "-m", "pytest", "-p", "conftest", "-p", "no:cacheprovider",
         "--rootdir", str(tmp_path), "--junitxml", str(junit), str(module)],
        cwd=str(tmp_path), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        timeout=RUN_TIMEOUT_S)
    text = done.stdout.decode("utf-8", "replace")
    return text, outcomes_of(junit)


def outcomes_of(junit):
    """{test name: ("PASSED"|"SKIPPED"|"FAILED", skip reason)} from a junit file."""
    outcomes = {}
    for case in ET.parse(str(junit)).getroot().iter("testcase"):
        skipped = case.find("skipped")
        if skipped is not None:
            outcomes[case.get("name")] = ("SKIPPED", skipped.get("message") or "")
        elif case.find("failure") is not None or case.find("error") is not None:
            outcomes[case.get("name")] = ("FAILED", "")
        else:
            outcomes[case.get("name")] = ("PASSED", "")
    return outcomes


# @scenario SC-platform-host-tools-01
def test_a_row_needing_a_tool_nobody_has_skips_naming_it(tmp_path):
    text, outcomes = run_child(tmp_path)
    status, reason = outcomes["test_needs_a_tool_nobody_has"]
    assert status == "SKIPPED", text
    assert "no frobnicate on this host" in reason, text


def test_a_row_that_learns_its_tool_late_skips_the_same_way(tmp_path):
    text, outcomes = run_child(tmp_path)
    status, reason = outcomes["test_a_row_that_learns_its_tool_late"]
    assert status == "SKIPPED" and "no frobnicate on this host" in reason, text


def test_a_tool_that_is_there_lets_the_row_run(tmp_path):
    text, outcomes = run_child(tmp_path)
    assert outcomes["test_needs_the_shell"][0] == "PASSED", text


def test_one_usable_alternative_is_enough_and_none_names_both(tmp_path):
    text, outcomes = run_child(tmp_path)
    assert outcomes["test_one_of_two_is_enough"][0] == "PASSED", text
    status, reason = outcomes["test_none_of_two"]
    assert status == "SKIPPED", text
    assert "frobnicate|quuxify" in reason, text


# @scenario SC-platform-host-tools-02
def test_a_tool_the_job_switched_off_skips_as_not_exercised(tmp_path):
    text, outcomes = run_child(tmp_path, off="cc sh")
    for name in ("test_needs_the_compiler", "test_needs_the_shell"):
        status, reason = outcomes[name]
        assert status == "SKIPPED", text
        assert "not exercised by this job" in reason, text
    assert "no cc on this host" not in text, text


def test_the_job_prints_what_it_switched_off(tmp_path):
    text, _ = run_child(tmp_path, off="gdb metals")
    assert "host tools switched off by XWPE_TEST_TOOLS_OFF: gdb metals" in text, text


def test_a_job_that_switched_nothing_off_prints_nothing(tmp_path):
    text, _ = run_child(tmp_path)
    assert "XWPE_TEST_TOOLS_OFF" not in text, text


def test_a_shim_that_does_not_run_is_not_usable(tmp_path, monkeypatch):
    import host_tools
    # The probe runs only for a tool of the baseline (engine_guard.py): a
    # name outside it is checked for presence and never started.
    shim = tmp_path / "gdb"
    shim.write_text("#!/bin/sh\nexit 3\n")
    shim.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path) + os.pathsep + os.environ["PATH"])
    assert not host_tools.tool_usable("gdb")
    good = tmp_path / "lldb"
    good.write_text("#!/bin/sh\nexit 0\n")
    good.chmod(0o755)
    assert host_tools.tool_usable("lldb")


@pytest.mark.parametrize("told", ["by nothing", "by the home", "by the variable"])
def test_a_toolchain_of_the_account_is_found_under_a_scratch_home(tmp_path, monkeypatch, told):
    """The shim of rustup looks below HOME: under a scratch HOME it found no
    toolchain, and each row that needs rustc skipped on a machine that has it."""
    import engine_guard
    import host_tools
    account, home, bin_dir = (tmp_path / name for name in ("account", "home", "bin"))
    for folder in (account / ".rustup" / "toolchains", home / ".rustup", bin_dir):
        folder.mkdir(parents=True)
    shim = bin_dir / "rustc"
    shim.write_text("#!/bin/sh\ntest -d \"${RUSTUP_HOME:-$HOME/.rustup}/toolchains\"\n")
    shim.chmod(0o755)
    monkeypatch.setattr(engine_guard.pwd, "getpwuid", lambda _uid: types.SimpleNamespace(pw_dir=str(account)))
    monkeypatch.setenv("PATH", str(bin_dir) + os.pathsep + os.environ["PATH"])
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.delenv("RUSTUP_HOME", raising=False)
    want = account
    if told == "by the home":
        (home / ".rustup" / "toolchains").mkdir()
        want = home
    if told == "by the variable":
        want = tmp_path / "said"
        (want / ".rustup" / "toolchains").mkdir(parents=True)
        monkeypatch.setenv("RUSTUP_HOME", str(want / ".rustup"))
    assert host_tools.tool_usable("rustc") == (told != "by nothing")
    folders = engine_guard.rust_folders()
    assert folders["RUSTUP_HOME"] == str(want / ".rustup")
    monkeypatch.setenv("RUSTUP_HOME", folders["RUSTUP_HOME"])      # as the session does at its start
    assert host_tools.tool_usable("rustc")


# @scenario SC-platform-host-tools-03
def test_the_harness_does_not_read_a_switched_off_tool_as_blocked():
    sys.path.insert(0, os.path.join(HERE, "harness"))
    try:
        import harness
        import host_tools
    finally:
        sys.path.pop(0)
    assert harness.NOT_EXERCISED == host_tools.NOT_EXERCISED
    scenario = {"status": "covered", "layer": "ncurses", "needs": ["gdb"]}
    assert harness.verdict(scenario, "SKIP", ["gdb: not exercised by this job"]) == "NOT_EXERCISED"
    assert harness.verdict(scenario, "SKIP", ["no gdb on this host"]) == "BLOCKED"
    assert harness.verdict(scenario, "SKIP", ["something else"]) == "FAIL"


# @scenario SC-platform-host-tools-04
def test_the_macos_job_drops_no_row_by_substring():
    """macos.yml names no -k expression but the live word; its tools are
    switched off by name, and it prints them."""
    with open(os.path.join(ROOT, ".github", "workflows", "macos.yml"), encoding="utf-8") as fh:
        text = fh.read()
    # pytest's -k takes a quoted expression; make's own `-k` (keep going) does not.
    for expression in re.findall(r"""\s-k\s+["']([^"']*)["']""", text):
        assert expression == "not _live", "macos.yml drops rows with -k %r" % expression
    assert "XWPE_TEST_TOOLS_OFF" in text


def test_no_row_decides_on_its_own_whether_a_tool_is_usable():
    """No skipif guard asks a `.which(` of any receiver, tool_usable, usable
    or a local _have: a row says needs().

    A shutil.which that finds a binary to hand to a stand-in is not a guard
    and stays.  Only the skip decision belongs to the owner."""
    guard = re.compile(r"skipif\((?:[^()]|\([^()]*\))*?(\.which\(|usable\(|_have\()")
    offenders = []
    for folder, _dirs, files in os.walk(HERE):
        if ".venv" in folder or "__pycache__" in folder:
            continue
        for name in files:
            path = os.path.join(folder, name)
            if not name.endswith(".py") or name in ("host_tools.py", "test_host_tools.py"):
                continue
            with open(path, encoding="utf-8", errors="replace") as fh:
                if guard.search(fh.read()):
                    offenders.append(os.path.relpath(path, HERE))
    assert not offenders, "decide a skip with needs(): %s" % ", ".join(sorted(offenders))


LAYER_CONFTESTS = ("x11", "wayland", "console")


def which_calls_in(path):
    """The line numbers of every call of a function called `which`, on any
    receiver (shutil.which, a bare which), outside strings and comments."""
    import ast
    with open(path, encoding="utf-8") as fh:
        tree = ast.parse(fh.read(), filename=path)
    found = []
    for node in ast.walk(tree):
        if isinstance(node, ast.Call):
            func = node.func
            name = func.attr if isinstance(func, ast.Attribute) else getattr(func, "id", "")
            if name == "which":
                found.append(node.lineno)
    return sorted(found)


# @scenario SC-platform-host-tools-03
def test_no_layer_conftest_asks_shutil_which_it_asks_layer_unmet():
    """The three layer gates decide whether their tools are usable in one
    place (host_tools.layer_unmet, first_usable, layer_reason): a `which` of
    their own finds a program the tool farm denies, and the layer then runs
    and errors every row at setup."""
    offenders = []
    for layer in LAYER_CONFTESTS:
        path = os.path.join(HERE, layer, "conftest.py")
        for line in which_calls_in(path):
            offenders.append("tests/%s/conftest.py:%d" % (layer, line))
    assert not offenders, "ask host_tools.layer_unmet: %s" % ", ".join(offenders)


def test_the_scan_for_which_calls_sees_each_spelling(tmp_path):
    """A canary for the rule above: both spellings are found, a string and a
    comment are not."""
    source = tmp_path / "conftest.py"
    source.write_text("import shutil\nfrom shutil import which\n"
                      "a = shutil.which('x')\nb = which('y')\n"
                      "c = 'shutil.which(z)'  # which(w)\n")
    assert which_calls_in(str(source)) == [3, 4]


# ---------------------------------------------------------------------------
# The host facts: what a row may lean on beside the tools.  Each row plants
# the host it asks about (a fake resolv.conf, a stand-in program first on the
# PATH, a fake /proc file), so it holds on every machine.

FACT_NAMES = ["namespaces", "open-network", "landlock-abi", "landlock-6", "landlock-9", "landlock-10", "plain-userns",
              "bind-mount", "fuse-mount",
              "address-space-limit", "ld-preload", "glibc", "sanitizers", "sanitizer-leaks",
              "sanitizer-lines", "long-program-name", "one-name-disk", "stub-host",
              "port-rules", "make-names-its-line", "gdb-kill-is-the-end", "gdb-safe-path", "gdb-python",
              "gdb-gets-the-interrupt", "qsort-nests", "python-xlib", "file-holders",
              "read-count", "renamed-tool-runs", "resolver", "git-guessed-identity",
              "inherited-signals", "kernel", "tmp-filesystem", "compositor", "git", "git-named-hooks",
              "bubblewrap"]
MULTICALL_SLEEP = '#!/bin/sh\ncase "${0##*/}" in sleep) exit 0;; *) exit 1;; esac\n'
PLAIN_SLEEP = "#!/bin/sh\nexit 0\n"
PLANTED_NAME = "plantedperson"
PLANTED_HOST = "plantedmachine"
# The stand-in writes the words it was started with to the file named by
# WORDS_FILE_VARIABLE when the row sets it, and answers `--version` wherever
# it stands among the words (the owner puts its settings in front).
WORDS_FILE_VARIABLE = "PLANTED_GIT_WORDS_FILE"
GIT_STAND_IN = ('#!/bin/sh\n'
                'if [ -n "$PLANTED_GIT_WORDS_FILE" ]; then echo "$*" >> "$PLANTED_GIT_WORDS_FILE"; fi\n'
                'for word in "$@"; do case "$word" in --version) echo "git version 9.9.9"; exit 0;; esac; done\n'
                'echo "unable to auto-detect email address (got \'%s@%s.(none)\')" >&2\n'
                'echo "%s %s"\n'
                'exit %%d\n' % (PLANTED_NAME, PLANTED_HOST, PLANTED_NAME, PLANTED_HOST))


@pytest.fixture
def owner(monkeypatch):
    """host_tools with an empty answer cache, so each row asks afresh."""
    import host_tools
    monkeypatch.setattr(host_tools, "_fact_answers", {})
    return host_tools


def plant_program(folder, name, text):
    """An executable @name in @folder whose text is @text; the folder."""
    folder.mkdir(exist_ok=True)
    path = folder / name
    path.write_text(text)
    path.chmod(0o755)
    return folder


def only_on_path(monkeypatch, folder):
    """PATH holds @folder and nothing else."""
    monkeypatch.setenv("PATH", str(folder))


# @scenario SC-platform-host-tools-05
def test_the_facts_table_names_every_fact_in_order(owner):
    assert list(owner.FACTS) == FACT_NAMES


# Stand-ins for the stub host's programs: each writes its name to the log
# named by STARTED_LOG and does what the stub host needs of it to go on
# (unshare runs the program after its options; python3, the resolver, opens
# the ready fifo, its last argument).
STARTED_LOG = "started.log"
# The stand-in resolver writes its pid here: the stand-in unshare makes no pid
# namespace to end it with the stub host, so it outlives the setup script that
# started it in the background and comes back to pytest, which must collect it.
RESOLVER_PIDS = "resolver.pids"
STUB_STAND_INS = {
    "unshare": ('#!/bin/sh\necho unshare >> %(log)s\n'
                'while [ $# -gt 0 ]; do case "$1" in -*) shift;; *) break;; esac; done\n'
                'exec "$@"\n'),
    "ip": "#!/bin/sh\necho ip >> %(log)s\nexit 0\n",
    "mount": "#!/bin/sh\necho mount >> %(log)s\nexit 0\n",
    "readlink": "#!/bin/sh\necho readlink >> %(log)s\necho /etc/resolv.conf\n",
    "mkdir": "#!/bin/sh\necho mkdir >> %(log)s\nexit 0\n",
    "rm": "#!/bin/sh\necho rm >> %(log)s\nexit 0\n",
    "ln": "#!/bin/sh\necho ln >> %(log)s\nexit 0\n",
    "cp": "#!/bin/sh\necho cp >> %(log)s\nexit 0\n",
    "python3": ('#!/bin/sh\necho python3 >> %(log)s\necho $$ >> %(pids)s\n'
                'for last; do :; done\necho ready > "$last"\nexit 0\n'),
}


def collect_orphan(pid):
    """Wait for @pid, a process the row's stand-in left that came back to
    pytest when its parent ended; nothing when another process collected it."""
    try:
        os.waitpid(pid, 0)
    except ChildProcessError:
        pass


# @scenario SC-platform-host-tools-05
def test_every_program_the_facts_start_by_name_is_declared_to_the_tool_farm(owner, monkeypatch, tmp_path):
    """A CI shard asks the host facts under the tool farm and declares
    FACT_TOOLS to it.  A program a fact starts by its name that is not in
    that list reaches the farm's deny stand-in, and the row that ran the
    shard fails for it.  The stub-host fact is asked here with stand-ins
    that record their names, and every name it started is declared."""
    import procinfo
    log = tmp_path / STARTED_LOG
    pids = tmp_path / RESOLVER_PIDS
    folder = tmp_path / "bin"
    for name, text in STUB_STAND_INS.items():
        plant_program(folder, name, text % {"log": shlex.quote(str(log)),
                                            "pids": shlex.quote(str(pids))})
    with monkeypatch.context() as scoped:
        only_on_path(scoped, folder)
        assert owner.fact("stub-host") == owner.YES
    # The harness reads the process table with the system's own ps, which is
    # not one of the programs the fact starts and so is not on the stand-ins' PATH.
    for pid in [int(word) for word in pids.read_text().split()]:
        collect_orphan(pid)
        assert procinfo.run_state(pid) == procinfo.GONE, \
            "the stand-in resolver %d is left with pytest" % pid
    started = set(log.read_text().split())
    assert "ip" in started, "the stub host started no ip: %s" % sorted(started)
    undeclared = sorted(started - set(owner.FACT_TOOLS))
    assert not undeclared, "the facts start %s, which FACT_TOOLS %s does not declare" % (
        undeclared, owner.FACT_TOOLS)


# @scenario SC-platform-host-tools-05
def test_a_fact_is_asked_once_per_session(owner, monkeypatch):
    calls = []
    monkeypatch.setitem(owner.FACTS, "kernel",
                        owner.Fact(ask=lambda: calls.append(1) or "7.0", tells="x"))
    assert owner.fact("kernel") == owner.fact("kernel") == "7.0"
    assert calls == [1]


# @scenario SC-platform-host-tools-05
def test_a_probe_that_fails_answers_unknown_and_never_raises(owner, monkeypatch):
    def broken():
        raise RuntimeError("the message names " + PLANTED_NAME)
    monkeypatch.setitem(owner.FACTS, "kernel", owner.Fact(ask=broken, tells="x"))
    assert owner.fact("kernel") == "unknown (RuntimeError)"


# @scenario SC-platform-host-tools-05
@pytest.mark.parametrize("lines,shape", [
    ("nameserver 192.168.1.1\nnameserver 127.0.0.53\n", "direct"),
    ("# stub\nnameserver 127.0.0.53\noptions edns0\n", "loopback-only"),
    ("nameserver ::1\n", "loopback-only"),
    ("search example.org\n", "none"),
    ("nameserver 2001:4860:4860::8888\n", "direct"),
])
def test_the_resolver_fact_reads_the_shape_of_resolv_conf(owner, monkeypatch, tmp_path, lines, shape):
    path = tmp_path / "resolv.conf"
    path.write_text(lines)
    monkeypatch.setattr(owner, "RESOLV_CONF", str(path))
    assert owner.fact("resolver") == shape


# @scenario SC-platform-host-tools-05
def test_a_missing_resolv_conf_is_none(owner, monkeypatch, tmp_path):
    monkeypatch.setattr(owner, "RESOLV_CONF", str(tmp_path / "absent"))
    assert owner.fact("resolver") == "none"


# Two gdbs asked to run a file of commands: one takes them, one refuses the first and leaves the file there, as every
# gdb does.  Both end with status 0, as gdb 6.3 (OpenBSD's own) always does.
GDB_TAKES_ALL = '#!/bin/sh\nfor last in "$@"; do :; done\nwhile read -r word rest; do\n' \
                '  case $word in echo) echo "${rest%\\\\n}" ;; esac\ndone < "$last"\n'
GDB_REFUSES = '#!/bin/sh\necho "No symbol table is loaded." >&2\n'


# @scenario SC-platform-host-tools-05
@pytest.mark.parametrize("name", ["gdb-safe-path", "gdb-python"])
@pytest.mark.parametrize("text,taken", [(GDB_TAKES_ALL, True), (GDB_REFUSES, False)], ids=["takes-it", "refuses-it"])
def test_a_gdb_that_refuses_a_command_and_ends_well_is_told(owner, monkeypatch, tmp_path, name, text, taken):
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "gdb", text))
    assert (owner.fact(name) == "yes") == taken, owner.fact(name)


# @scenario SC-platform-host-tools-05
@pytest.mark.parametrize("text,said", [
    ("exec %s -S \"$@\"", "no: No module named 'Xlib'"),     # no site folders: only the standard library
    ("exec %s -c 'print(\"yes\")'", "yes"),
    (": %s; exit 1", "no: %s does not run"),
], ids=["has-none", "has-it", "does-not-run"])
def test_a_system_python_without_python_xlib_is_told_with_its_own_words(owner, monkeypatch, tmp_path, text, said):
    planted = plant_program(tmp_path / "bin", "python3", "#!/bin/sh\n%s\n" % (text % sys.executable))
    monkeypatch.setattr(owner, "SYSTEM_PYTHON", os.path.join(str(planted), "python3"))
    assert owner.fact("python-xlib") == said.replace("%s", owner.SYSTEM_PYTHON)


# @scenario SC-platform-host-tools-05
def test_the_kill_fact_asks_the_gdb_the_editor_starts(owner, monkeypatch, tmp_path):
    """On OpenBSD the editor starts egdb where it is installed, so the base gdb's answer is not the one that counts."""
    bin_dir = plant_program(tmp_path / "bin", "gdb", GDB_REFUSES)
    plant_program(bin_dir, "egdb", '#!/bin/sh\necho "%s, Killed."\n' % owner.GDB_KILL_IS_THE_END)
    plant_program(bin_dir, "cc", "#!/bin/sh\nexit 0\n")
    only_on_path(monkeypatch, bin_dir)
    monkeypatch.setattr(owner.sys, "platform", "openbsd8")
    assert owner.fact("gdb-kill-is-the-end") == "yes"


# @scenario SC-platform-host-tools-05
def test_a_copied_system_tool_that_only_works_under_its_own_name_is_told(owner, monkeypatch, tmp_path):
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "sleep", MULTICALL_SLEEP))
    assert owner.fact("renamed-tool-runs") == "no"


# @scenario SC-platform-host-tools-05
def test_a_copied_system_tool_that_runs_anywhere_is_told(owner, monkeypatch, tmp_path):
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "sleep", PLAIN_SLEEP))
    assert owner.fact("renamed-tool-runs") == "yes"


# @scenario SC-platform-host-tools-05
def test_the_renamed_tool_probe_leaves_nothing_behind(owner, monkeypatch, tmp_path):
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "sleep", PLAIN_SLEEP))
    scratch = tmp_path / "scratch"
    scratch.mkdir()
    monkeypatch.setenv("TMPDIR", str(scratch))
    monkeypatch.setattr(owner.tempfile, "tempdir", None)
    owner.fact("renamed-tool-runs")
    assert list(scratch.iterdir()) == []


# @scenario SC-platform-host-tools-05
@pytest.mark.parametrize("status,word", [(0, "guessed"), (128, "refused")])
def test_the_identity_fact_says_guessed_or_refused(owner, monkeypatch, tmp_path, status, word):
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "git", GIT_STAND_IN % status))
    assert owner.fact("git-guessed-identity") == word


# @scenario SC-platform-host-tools-05
def test_the_git_fact_is_its_version_line(owner, monkeypatch, tmp_path):
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "git", GIT_STAND_IN % 0))
    assert owner.fact("git") == "git version 9.9.9"


# @scenario SC-platform-host-tools-05
def test_the_git_facts_are_asked_through_the_owner(owner, monkeypatch, tmp_path):
    words = tmp_path / "words"
    monkeypatch.setenv(WORDS_FILE_VARIABLE, str(words))
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "git", GIT_STAND_IN % 0))
    assert owner.fact("git") == "git version 9.9.9"
    owner.fact("git-guessed-identity")
    started = words.read_text().splitlines()
    assert len(started) == 2, started
    assert all(line.startswith("-c maintenance.autoDetach=false -c gc.autoDetach=false ")
               for line in started), started


# @scenario SC-platform-host-tools-05
def test_no_git_is_a_fact_not_an_error(owner, monkeypatch, tmp_path):
    only_on_path(monkeypatch, tmp_path)
    assert owner.fact("git").startswith("no git")
    assert owner.fact("git-guessed-identity").startswith("no git")


# @scenario SC-platform-host-tools-05
def test_the_signal_fact_reads_the_ignored_and_blocked_sets_of_the_parent(owner, monkeypatch, tmp_path):
    folder = tmp_path / str(os.getppid())
    folder.mkdir()
    (folder / "status").write_text(
        "Name:\tx\nSigBlk:\t0000000000000000\nSigIgn:\t0000000000001000\nSigCgt:\t1\n")
    monkeypatch.setattr(owner, "PROC_ROOT", str(tmp_path))
    assert owner.fact("inherited-signals") == "SigIgn=0000000000001000 SigBlk=0000000000000000"


# @scenario SC-platform-host-tools-05
def test_the_signal_fact_is_what_the_launching_shell_ignores_not_the_interpreters():
    """The interpreter ignores SIGPIPE and SIGXFSZ for itself, so its own status
    always shows them.  The step's shell is the one whose answer matters: a shell
    that reset both must be reported as ignoring neither."""
    script = ("trap - PIPE XFSZ; %s %s --facts; status=$?; exit $status"
              % (sys.executable, os.path.join(HERE, "host_tools.py")))
    done = subprocess.run(["/bin/sh", "-c", script], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=RUN_TIMEOUT_S)
    assert done.returncode == 0, done.stderr.decode("utf-8", "replace")
    line = [l for l in done.stdout.decode("utf-8", "replace").splitlines()
            if l.startswith("inherited-signals: ")][0]
    import host_tools
    if line.endswith(host_tools.INHERITED_SIGNALS_UNKNOWN):
        # The fact says it cannot read the sets here (no /proc status); the
        # row names that answer instead of reading bits that are not there.
        assert not sys.platform.startswith("linux"), line
        pytest.skip("the inherited-signals fact answers: "
                    + host_tools.INHERITED_SIGNALS_UNKNOWN)
    ignored = int(re.search(r"SigIgn=([0-9a-fA-F]+)", line).group(1), 16)
    assert not ignored & (1 << 12), line   # SIGPIPE
    assert not ignored & (1 << 24), line   # SIGXFSZ


# @scenario SC-platform-host-tools-05
def test_the_identity_fact_does_not_see_the_email_variable(owner, monkeypatch, tmp_path):
    """git takes an address from EMAIL, and the sandbox does not pass it on: a
    host whose user has EMAIL set must not read `guessed` where the sandboxed
    commit is refused."""
    stand_in = ('#!/bin/sh\n'
                'case "$1" in --version) echo "git version 9.9.9"; exit 0;; esac\n'
                '[ -n "${EMAIL+set}" ] && exit 0\n'
                'exit 128\n')
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "git", stand_in))
    monkeypatch.setenv("EMAIL", "someone@example.invalid")
    assert owner.fact("git-guessed-identity") == "refused"


# @scenario SC-platform-host-tools-05
def test_the_temporary_folder_fact_is_the_filesystem_of_the_longest_mount(owner, monkeypatch, tmp_path):
    deep = tmp_path / "deep"
    (deep / "x").mkdir(parents=True)
    top = os.path.realpath(str(tmp_path))
    mounts = tmp_path / "mounts"
    mounts.write_text("rootdev / ext4 rw 0 0\nsomething %s btrfs rw 0 0\n"
                      "tmpdev %s/deep tmpfs rw 0 0\n" % (top, top))
    monkeypatch.setattr(owner, "MOUNTS_FILE", str(mounts))
    monkeypatch.setattr(owner.tempfile, "tempdir", str(deep / "x"))
    assert owner.fact("tmp-filesystem") == "tmpfs"


# @scenario SC-platform-host-tools-05
def test_the_sandbox_facts_say_no_where_the_programs_are_absent(owner, monkeypatch, tmp_path):
    monkeypatch.setattr(owner, "WRAPPER_DIRS", (str(tmp_path),))
    monkeypatch.setattr(owner, "PRIVILEGED_IP", str(tmp_path / "ip"))
    assert owner.fact("namespaces") == "no: bubblewrap is not installed"
    assert owner.fact("open-network") == "no: pasta is not installed (passt)"
    assert owner.fact_reason("namespaces") == \
        "this host gives no namespaces: bubblewrap is not installed"
    assert owner.fact_reason("open-network") == \
        "this host gives no open network: pasta is not installed (passt)"


# A compiler that makes the file after -o, and a program that says the word
# only where the loader honours LD_PRELOAD (@honours) or never.
PLANTED_CC = '#!/bin/sh\nwhile [ $# -gt 0 ]; do if [ "$1" = -o ]; then shift; : > "$1"; fi; shift; done\n'
PLANTED_TRUE = '#!/bin/sh\n[ -n "$LD_PRELOAD" ] && [ %s ] && printf preloaded\nexit 0\n'


def plant_preload_host(owner, monkeypatch, tmp_path, honours, with_cc=True):
    """A host whose `cc` makes the library and whose `true` says the word when
    @honours; the facts see no other PATH."""
    folder = tmp_path / "bin"
    if with_cc:
        plant_program(folder, "cc", PLANTED_CC)
    else:
        folder.mkdir()
    plant_program(folder, "true", PLANTED_TRUE % ("1 = 1" if honours else "1 = 0"))
    monkeypatch.setattr(owner, "TRUE_PROGRAM", str(folder / "true"))
    only_on_path(monkeypatch, folder)


# @scenario SC-platform-host-tools-05
def test_the_preload_fact_is_yes_where_the_loader_honours_ld_preload(owner, monkeypatch, tmp_path):
    plant_preload_host(owner, monkeypatch, tmp_path, honours=True)
    assert owner.fact("ld-preload") == owner.YES
    assert owner.fact_reason("ld-preload") is None


# @scenario SC-platform-host-tools-05
def test_the_preload_fact_says_no_where_the_loader_ignores_it(owner, monkeypatch, tmp_path):
    plant_preload_host(owner, monkeypatch, tmp_path, honours=False)
    assert owner.fact_reason("ld-preload") == (
        "this host's loader does not honour LD_PRELOAD (a row that interposes a library cannot run): "
        "a program started with LD_PRELOAD did not load the library")


# @scenario SC-platform-host-tools-05
def test_the_preload_fact_says_no_where_there_is_no_compiler(owner, monkeypatch, tmp_path):
    plant_preload_host(owner, monkeypatch, tmp_path, honours=True, with_cc=False)
    assert owner.fact("ld-preload") == "no: no C compiler on this host"


# @scenario SC-platform-host-tools-05
def test_the_preload_library_speaks_when_it_is_loaded(owner):
    assert owner.PRELOAD_WORD in owner.PRELOAD_SOURCE
    assert "constructor" in owner.PRELOAD_SOURCE


# @scenario SC-platform-host-tools-05
def test_a_refused_namespace_names_the_switch_that_explains_it(owner, monkeypatch, tmp_path):
    plant_program(tmp_path / "bin", "bwrap", "#!/bin/sh\necho 'setting up uid map: Permission denied' >&2\nexit 1\n")
    sysctl = tmp_path / "sys" / "kernel"
    sysctl.mkdir(parents=True)
    (sysctl / "apparmor_restrict_unprivileged_userns").write_text("1\n")
    monkeypatch.setattr(owner, "WRAPPER_DIRS", (str(tmp_path / "bin"),))
    monkeypatch.setattr(owner, "PROC_SYS", str(tmp_path / "sys"))
    assert owner.fact_reason("namespaces") == (
        "this host gives no namespaces: bwrap refused a user namespace "
        "(kernel.apparmor_restrict_unprivileged_userns = 1): setting up uid map: Permission denied")


# @scenario SC-platform-host-tools-05
def test_a_fact_that_is_only_reported_cannot_be_declared(owner):
    with pytest.raises(ValueError):
        owner.fact_reason("renamed-tool-runs")


# @scenario SC-platform-host-tools-05
def test_a_fact_that_holds_has_no_reason(owner, monkeypatch):
    monkeypatch.setitem(owner.FACTS, "namespaces", owner.Fact(ask=lambda: "yes", tells="x"))
    assert owner.fact_reason("namespaces") is None


# @scenario SC-platform-host-tools-06
def test_a_declared_fact_that_does_not_hold_skips_with_the_facts_sentence(owner, monkeypatch, tmp_path):
    monkeypatch.setattr(owner, "WRAPPER_DIRS", (str(tmp_path),))
    assert owner.unmet(("fact:namespaces",)) == \
        "fact:namespaces: this host gives no namespaces: bubblewrap is not installed"
    assert owner.unmet(("git", "fact:namespaces")) == \
        "fact:namespaces: this host gives no namespaces: bubblewrap is not installed"


# @scenario SC-platform-host-tools-06
def test_a_declared_fact_that_holds_does_not_skip(owner, monkeypatch):
    monkeypatch.setitem(owner.FACTS, "open-network", owner.Fact(ask=lambda: "yes", tells="x"))
    assert owner.unmet(("fact:open-network",)) is None
    assert owner.fact_holds("open-network") is True


# @scenario SC-platform-host-tools-06
def test_a_declared_fact_that_does_not_hold_is_not_a_held_fact(owner, monkeypatch):
    monkeypatch.setitem(owner.FACTS, "stub-host", owner.Fact(ask=lambda: "no: nothing", tells="x"))
    assert owner.fact_holds("stub-host") is False


# @scenario SC-platform-host-tools-06
def test_the_job_switches_a_fact_off_by_its_spec(owner, monkeypatch):
    monkeypatch.setenv(owner.TOOLS_OFF_VARIABLE, "fact:namespaces")
    assert owner.unmet(("fact:namespaces",)) == "fact:namespaces: " + owner.NOT_EXERCISED


# @scenario SC-platform-host-tools-06
@pytest.mark.parametrize("name", ["renamed-tool-runs", "kernel", "git", "no-such-fact"])
def test_a_row_cannot_declare_a_fact_the_harness_supplies_or_only_reports(owner, name):
    with pytest.raises(ValueError):
        owner.needs("fact:" + name)
    with pytest.raises(ValueError):
        owner.require("fact:" + name)


# @scenario SC-platform-host-tools-06
def test_a_misspelt_fact_name_says_there_is_no_such_fact(owner):
    with pytest.raises(ValueError, match="no such fact: namespace$"):
        owner.needs("fact:namespace")
    with pytest.raises(ValueError, match="only reported"):
        owner.needs("fact:kernel")


# @scenario SC-platform-host-tools-06
def test_a_row_can_declare_each_declarable_fact(owner):
    for name in owner.DECLARABLE:
        assert owner.needs("fact:" + name).name == "wpe_needs"


# @scenario SC-platform-host-tools-05
def test_the_landlock_fact_is_the_helpers_number_or_says_none_is_built(owner, monkeypatch, tmp_path):
    helper = tmp_path / "xwpe-contain"
    helper.write_text("#!/bin/sh\necho 'landlock=7 seccomp=libseccomp held=outside net=off'\n")
    helper.chmod(0o755)
    monkeypatch.setattr(owner, "CONTAIN_HELPER", str(helper))
    assert owner.fact("landlock-abi") == "landlock=7"
    monkeypatch.setattr(owner, "_fact_answers", {})
    monkeypatch.setattr(owner, "CONTAIN_HELPER", str(tmp_path / "absent"))
    assert owner.fact("landlock-abi") == "no helper built"


# @scenario SC-platform-host-tools-05
def test_the_report_is_one_line_per_fact_in_table_order(owner):
    lines = owner.facts_report()
    assert [line.split(": ", 1)[0] for line in lines] == FACT_NAMES
    assert all(": " in line and line.strip() == line for line in lines)


# @scenario SC-platform-host-tools-05
def test_the_report_prints_no_name_host_or_address_a_probe_said(owner, monkeypatch, tmp_path):
    """A stand-in git whose every stream names a person and a machine: neither
    reaches the report, nor does the real account or host name."""
    import getpass
    import socket
    only_on_path(monkeypatch, plant_program(tmp_path / "bin", "git", GIT_STAND_IN % 128))
    text = "\n".join(owner.facts_report())
    assert PLANTED_NAME not in text and PLANTED_HOST not in text, text
    for private in (getpass.getuser(), socket.gethostname().split(".")[0]):
        assert not re.search(r"(?<![\w-])%s(?![\w-])" % re.escape(private), text), text
    assert not re.search(r"\b\d{1,3}(\.\d{1,3}){3}\b", text.replace(os.uname().release, "")), text


# @scenario SC-platform-host-tools-05
def test_a_probe_error_message_never_reaches_the_report(owner, monkeypatch):
    def broken():
        raise OSError(PLANTED_NAME + "@" + PLANTED_HOST)
    monkeypatch.setitem(owner.FACTS, "resolver", owner.Fact(ask=broken, tells="x"))
    assert PLANTED_NAME not in "\n".join(owner.facts_report())


# @scenario SC-platform-host-tools-05
def test_the_facts_entry_imports_without_pytest_or_the_driver():
    code = ("import sys; sys.path.insert(0, %r)\n"
            "import host_tools\n"
            "assert host_tools.main(['host_tools.py', '--facts']) == 0\n"
            "bad = [m for m in ('pytest', 'contain_support', 'wpe_driver') if m in sys.modules]\n"
            "assert not bad, bad\n" % HERE)
    done = subprocess.run([sys.executable, "-c", code], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=RUN_TIMEOUT_S)
    assert done.returncode == 0, done.stderr.decode("utf-8", "replace")
    lines = done.stdout.decode("utf-8", "replace").splitlines()
    assert [line.split(": ", 1)[0] for line in lines] == FACT_NAMES


# @scenario SC-platform-host-tools-05
def test_the_script_prints_the_facts_and_exits_zero():
    done = subprocess.run([sys.executable, os.path.join(HERE, "host_tools.py"), "--facts"],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=RUN_TIMEOUT_S)
    assert done.returncode == 0, done.stderr.decode("utf-8", "replace")
    assert done.stdout.decode("utf-8", "replace").startswith("namespaces: ")


# @scenario SC-platform-host-tools-05
def test_every_session_log_starts_with_the_facts_of_its_machine(tmp_path):
    text, _ = run_child(tmp_path)
    for name in FACT_NAMES:
        assert "\n  %s: " % name in text, text


NAMED_PROCESS = "zzowner34"
NO_PRIVATE_TMP = 97
SIGNAL_NUMBERS_IGNORED = {"HUP": 1, "INT": 2, "TERM": 15}


def named_process_room_script(name):
    """A shell script that makes a private /tmp, ignores TERM HUP INT, starts
    the process named_process_lines makes, and reports its pid once `pgrep -x`
    finds it.  It then waits for a line on its input, says whether the process
    is still alive, and ends it by its exact pid and waits for it, so the
    process does not come back to pytest when the room ends."""
    import host_tools
    head = ("mount -t tmpfs tmpfs /tmp || exit %d\n"
            "trap '' TERM HUP INT\n" % NO_PRIVATE_TMP)
    tail = ("/tmp/%s 60 </dev/null &\n"
            "pid=$!\n"
            "until pgrep -x %s >/dev/null; do kill -0 $pid || exit 98; done\n"
            "echo $pid\n"
            "read go\n"
            "if kill -0 $pid; then echo alive; else echo gone; fi\n"
            "kill -KILL $pid\n"
            "wait $pid\n") % (name, name)
    return head + host_tools.named_process_lines(name) + tail


def ignored_signal_names(pid):
    """The names among HUP, INT and TERM that process @pid ignores, read from
    its /proc status."""
    with open("/proc/%d/status" % pid) as fh:
        mask = [int(l.split()[1], 16) for l in fh if l.startswith("SigIgn:")][0]
    return sorted(n for n, number in SIGNAL_NUMBERS_IGNORED.items() if mask & (1 << (number - 1)))


# @scenario SC-platform-host-tools-05
def test_a_host_that_refuses_a_plain_user_namespace_gives_a_reason(owner, monkeypatch):
    monkeypatch.setitem(owner.FACTS, "plain-userns", owner.Fact(ask=lambda: "no", tells="x"))
    assert owner.fact_reason("plain-userns") == \
        "this host refuses a plain user namespace (unshare -Ur): no"
    monkeypatch.setitem(owner.FACTS, "plain-userns", owner.Fact(ask=lambda: "yes", tells="x"))
    monkeypatch.setattr(owner, "_fact_answers", {})
    assert owner.fact_reason("plain-userns") is None


# @scenario SC-platform-host-tools-05
@pytest.mark.parametrize("measured,fact,answer", [
    ("landlock=8", "landlock-6", "yes"),                  # the hosted runner holds the step without bubblewrap
    ("landlock=5", "landlock-6", "no: landlock=5"),
    ("landlock=0", "landlock-6", "no: landlock=0"),       # a kernel without Landlock
    ("no helper built", "landlock-6", "no helper built"),
    ("landlock=8", "landlock-9", "no: landlock=8"),       # the hosted runner's kernel
    ("landlock=8", "landlock-10", "no: landlock=8"),
    ("landlock=9", "landlock-9", "yes"),
    ("landlock=9", "landlock-10", "no: landlock=9"),
    ("landlock=10", "landlock-10", "yes"),
    ("landlock=11", "landlock-9", "yes"),
    ("no helper built", "landlock-9", "no helper built"),  # no measure: said as it is, never a yes
])
def test_a_landlock_level_fact_reads_the_level_the_helper_measures(owner, monkeypatch, measured, fact, answer):
    """A row that needs a newer kernel's Landlock right declares the level: a
    kernel below it is a declared absence with the measured level in the
    reason, and a helper that measured nothing never reads as yes."""
    monkeypatch.setattr(owner, "_ask_landlock_abi", lambda: measured)
    assert owner.FACTS[fact].ask() == answer
    if answer == owner.YES:
        assert owner.fact_reason(fact) is None
    else:
        assert answer.split(": ", 1)[-1] in owner.fact_reason(fact)   # the reason names what was measured


# @scenario SC-platform-host-tools-05
def test_the_named_process_row_skips_by_the_plain_userns_fact(monkeypatch):
    """The row asks the owner before `unshare -Ur...`: with the fact faked as
    refused, its run skips with the owner's reason instead of failing."""
    import host_tools
    monkeypatch.setattr(host_tools, "_fact_answers", {"plain-userns": "no"})
    with pytest.raises(pytest.skip.Exception, match="refuses a plain user namespace"):
        test_the_named_process_is_found_by_its_name_and_outlives_ignored_signals()


# @scenario SC-platform-host-tools-05
@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="private /tmp: the namespaces are Linux's")
def test_the_named_process_is_found_by_its_name_and_outlives_ignored_signals():
    """The process of named_process_lines is found by `pgrep -x NAME`, and the
    TERM, HUP and INT the shell ignored before the start do not end it."""
    import signal
    import host_tools
    import procinfo
    why = host_tools.fact_reason("plain-userns")    # also says "no unshare on this host"
    if why:
        pytest.skip(why)
    script = named_process_room_script(NAMED_PROCESS)
    room = subprocess.Popen(["unshare", "-Urm", "/bin/sh", "-c", script], stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        first = room.stdout.readline().strip()
        if not first:
            code = room.wait(timeout=RUN_TIMEOUT_S)
            if code == NO_PRIVATE_TMP:
                pytest.skip("a private /tmp cannot be made here: unshare -Urm refused the mount")
            pytest.fail("the room ended (%s) before the process was found: %s" % (code, room.stderr.read()))
        pid = int(first)
        found = subprocess.run(["pgrep", "-x", NAMED_PROCESS], capture_output=True, text=True,
                               timeout=RUN_TIMEOUT_S).stdout.split()
        assert str(pid) in found, (pid, found)
        assert ignored_signal_names(pid) == ["HUP", "INT", "TERM"], ignored_signal_names(pid)
        for sig in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT):
            procinfo.end_pid(pid, why="the named process room", sig=sig)
        room.stdin.write("go\n")
        room.stdin.flush()
        assert room.stdout.readline().strip() == "alive", "the named process ended on an ignored signal"
        room.wait(timeout=RUN_TIMEOUT_S)
        assert procinfo.run_state(pid) == procinfo.GONE, \
            "the room ended without collecting the named process %d" % pid
    finally:
        room.kill()
        room.wait()


# What the loopback-only host is asked from inside: its interfaces, every
# local socket a name service daemon of the machine could be reached by
# (systemd-resolved, nscd, avahi, the system bus), and a connect to an
# address of the documentation range, which must fail at once: with no route
# the kernel answers "network unreachable" without sending a packet.
LOOPBACK_PROBE = r'''
exec %s -I -c '
import os, socket, stat
for _index, name in socket.if_nameindex():
    print("link", name)
for top in ("/run", "/var/run"):
    for folder, _dirs, files in os.walk(top):
        for name in files:
            path = os.path.join(folder, name)
            try:
                if stat.S_ISSOCK(os.lstat(path).st_mode):
                    print("socket", path)
            except OSError:
                pass
for family, address in ((socket.AF_INET, "192.0.2.1"), (socket.AF_INET6, "2001:db8::1")):
    s = socket.socket(family)
    s.setblocking(False)
    print("connect", address, s.connect_ex((address, 80)))
'
'''


# @scenario SC-platform-host-tools-06
def test_the_loopback_only_host_has_no_way_out(tmp_path):
    """A row that runs the editor on the loopback-only host sends nothing off
    the machine: only `lo` is up, a connect to any other address fails at
    once, and no socket of the machine's name daemons is reachable, since
    such a daemon would look a name up on the real network for the row."""
    import host_tools
    why = host_tools.fact_reason("stub-host")
    if why:
        pytest.skip(why)
    editor = host_tools.loopback_only_editor(tmp_path, "/bin/sh")
    import gui_owner
    import errno
    done = gui_owner.run_tool([editor, "-c", LOOPBACK_PROBE % shlex.quote(sys.executable)],
                              RUN_TIMEOUT_S)
    lines = done.stdout.decode("utf-8", "replace").split("\n")
    links = [l.split()[1] for l in lines if l.startswith("link ")]
    sockets = [l.split(None, 1)[1] for l in lines if l.startswith("socket ")]
    connect = {l.split()[1]: int(l.split()[2]) for l in lines if l.startswith("connect ")}
    assert done.returncode == 0, (done.returncode, done.stderr.decode("utf-8", "replace"))
    assert links == ["lo"], "the host has more than the loopback: %r" % links
    assert sockets == [], "a daemon of the machine is reachable from the host: %r" % sockets
    assert len(connect) == 2 and set(connect.values()) == {errno.ENETUNREACH}, \
        "a connect to a public address did not fail at once as unreachable: %r" % connect


# What a host shows of its /run, one path a line, and where its resolver file ends.
RUN_FOLDER_PROBE = '''
import os
print("resolver", os.path.realpath("/etc/resolv.conf"))
print("text", open("/etc/resolv.conf").read().strip())
for folder, folders, files in os.walk("/run"):
    for name in folders + files:
        print("run", os.path.join(folder, name))
'''
RESOLVED_FILE = "/run/systemd/resolve/stub-resolv.conf"     # where Ubuntu's /etc/resolv.conf ends


def _stub_host_on(machine, tmp_path, real):
    """The script that starts @real in a stub host, on this machine as it is, or on a stub host whose
    /etc/resolv.conf is a link into /run, as systemd-resolved lays it."""
    import host_tools
    inner, outer = tmp_path / "inner", tmp_path / "outer"
    inner.mkdir()
    editor = host_tools.stub_host(inner, real).editor
    if machine == "as it is":
        return editor
    outer.mkdir()
    return host_tools.stub_host(outer, editor, resolv_link=RESOLVED_FILE, run_file=RESOLVED_FILE).editor


# @scenario SC-platform-host-tools-06
@pytest.mark.parametrize("machine", ["as it is", "resolver file in /run"])
def test_the_stub_host_hides_the_run_folder_of_the_machine(tmp_path, monkeypatch, machine):
    """The stub host shows a /run of its own, in which only what its setup
    made lives: a socket of a daemon of the machine (docker, tailscaled,
    D-Bus, resolved) is not reachable from it, and its resolver file is
    still the one the stand-in server answers for.  Where the machine's
    resolver file lies in /run, that one file and the folders above it are
    made again, and nothing beside them."""
    import host_tools
    import gui_owner
    why = host_tools.fact_reason("stub-host")
    if why:
        pytest.skip(why)
    # The row asks nothing of the network, and two hosts, one in the other, would lay an overlay on an overlay.
    monkeypatch.setattr(host_tools, "pasta_refuses_a_namespace_root", lambda: False)
    editor = _stub_host_on(machine, tmp_path, sys.executable)
    done = gui_owner.run_tool([editor, "-c", RUN_FOLDER_PROBE], RUN_TIMEOUT_S)
    assert done.returncode == 0, (done.returncode, done.stderr.decode("utf-8", "replace"))
    said = [line.split(" ", 1) for line in done.stdout.decode("utf-8", "replace").splitlines()]
    resolver = [path for word, path in said if word == "resolver"][0]
    # mount(8) keeps its own table in /run/mount, in the host's /run as in this one.
    others = [path for word, path in said if word == "run"
              and path.split("/")[2] != "mount" and not (resolver + "/").startswith(path + "/")]
    assert machine == "as it is" or resolver == RESOLVED_FILE, resolver
    assert others == [], "the stub host shows the /run of the machine: %r" % others
    assert ["text", "nameserver %s" % host_tools.STUB_ADDRESS] in said, said
    closed = [folder for folder, _below, _files in os.walk(tmp_path) if not os.access(folder, os.R_OK | os.X_OK)]
    assert closed == [], "folders nobody can remove are left: %r" % closed


# @scenario SC-platform-host-tools-06
@needs("pasta", "fact:open-network", "fact:stub-host")
@pytest.mark.parametrize("kind", ["stub", "network"])
def test_the_network_wrapper_makes_a_network_on_a_host_the_rows_make(tmp_path, kind):
    """Where a user of the machine gets a network from pasta, the made hosts give one too, also where the
    package's AppArmor profile refuses it to the root of a namespace (Ubuntu 26.04).  The assertion carries
    pasta's own words, so a machine that refuses it for another reason says which."""
    import host_tools
    import stub_net
    import gui_owner
    make = host_tools.stub_host if kind == "stub" else stub_net.net_host
    program = tmp_path / "make-one.sh"
    program.write_text("#!/bin/sh\nexec /usr/bin/pasta --config-net --quiet -- /bin/echo made\n")
    program.chmod(0o755)
    done = gui_owner.run_tool([make(tmp_path, str(program)).editor], RUN_TIMEOUT_S)
    assert (done.returncode, done.stdout) == (0, b"made\n"), \
        "pasta made no network: %s" % done.stderr.decode("utf-8", "replace")


def _children_of_pytest():
    """The pids of every direct child of this process, in any state."""
    import gui_owner
    assert gui_owner.subreaper_set(), "pytest is not the child subreaper"
    return {pid for pid, _fields in gui_owner._direct_children_linux(os.getpid())}


# @scenario SC-platform-host-tools-05
@needs("fact:namespaces")
def test_the_namespaces_probe_asked_once_leaves_no_child_of_pytest(owner):
    """bubblewrap's first process in the new pid namespace outlives the program the probe started and
    ends as a child of the subreaper: the probe collects it, so the worker holds one ended process less."""
    before = _children_of_pytest()
    owner._ask_namespaces()
    left = _children_of_pytest() - before
    assert not left, "the probe left children of pytest: %s" % sorted(left)


# A bubblewrap that makes its sandbox, says so on its info descriptor and then
# hangs.  The sandbox's first process (a background reader of a pipe only the
# stand-in holds open) ends when the stand-in is killed, as a real one dies
# with its bubblewrap.  The stand-in itself blocks opening a FIFO nobody writes.
HANGING_BWRAP = r'''#!/bin/bash
for arg; do
    if [ "$take" = 1 ]; then fd=$arg; take=; fi
    if [ "$arg" = --info-fd ]; then take=1; fi
done
mkfifo "$0.pipe" "$0.hang"
read line < "$0.pipe" &
exec 5> "$0.pipe"
echo "{\"child-pid\": $!}" >&$fd
exec {fd}>&-
read line < "$0.hang"
'''
# The deadline (before the scale) the probe gets in the row with the hanging
# stand-in: long enough for the stand-in to have written its status first.
SHORT_FACT_TIMEOUT_S = 2


# @scenario SC-platform-host-tools-05
@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="the row reads the kernel's children lists of pytest")
def test_a_namespaces_probe_past_its_deadline_collects_the_sandbox_it_made(owner, monkeypatch, tmp_path):
    """A bubblewrap killed at the probe's deadline had already made its sandbox; the probe still reads
    the sandbox's pid and collects its first process, which died with it, so a hung probe leaves no
    ended child of pytest either."""
    import gui_owner
    plant_program(tmp_path / "bin", "bwrap", HANGING_BWRAP)
    monkeypatch.setattr(owner, "WRAPPER_DIRS", (str(tmp_path / "bin"),))
    monkeypatch.setattr(owner, "FACT_TIMEOUT_S", gui_owner.scaled(SHORT_FACT_TIMEOUT_S))
    before = _children_of_pytest()
    assert owner._ask_namespaces() == "no: bwrap did not run"
    left = _children_of_pytest() - before
    assert not left, "the probe past its deadline left children of pytest: %s" % sorted(left)


# @scenario SC-platform-host-tools-05
@needs("fact:namespaces")
def test_the_namespaces_probe_of_a_process_with_no_owner_leaves_no_child_of_pytest():
    """A CI shard asks the facts from a plain python (host_tools.py --facts), which no owner made a
    subreaper.  The probe adopts the orphans of its own bubblewrap meanwhile, so the sandbox's first
    process comes back to that python and is collected there, not by the subreaper above it; the
    python is no subreaper afterwards."""
    code = ("import sys; sys.path.insert(0, %r)\n"
            "import host_tools\n"
            "assert host_tools._ask_namespaces() == host_tools.YES\n"
            "assert not host_tools._is_subreaper(host_tools._libc_prctl()), 'still a subreaper'\n"
            % HERE)
    before = _children_of_pytest()
    done = subprocess.run([sys.executable, "-c", code], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=RUN_TIMEOUT_S)
    assert done.returncode == 0, done.stderr.decode("utf-8", "replace")
    left = _children_of_pytest() - before
    assert not left, "the probe of a plain python left children of pytest: %s" % sorted(left)
