"""The helper ends every process of its domain only when it can prove it is safe to.

At the end of a command in the step without namespaces the helper sends
SIGKILL to every process it may signal (kill(-1)), so that a command that
started its own session does not outlive it.  That is safe only while
Landlock's signal scope keeps the user's other programs out of its reach, and
only for a helper that still has its editor.  A helper whose parent is gone is
adopted by the first process, which is root's on a real machine: it must end
its command's group only, and leave every other process alone.  Only an editor
that is the first process itself, in a container, is a parent numbered 1 that
counts, and it says so.

Every row that can reach that call runs inside a fresh user and process
namespace (`unshare -Urp --fork --mount-proc`): there kill(-1) can reach only
the namespace.  The row's own process list is the namespace's, and a sibling
sleeper that the row starts, outside the helper's tree and of the same user, is
the thing that must still be alive at the end.  This file is its own inner
program too: the row runs `python3 test_ai_contain_end_all.py inner ...` in
the namespace and reads what it printed.  Nothing here ever starts the helper
on the host.
"""
import os
import shutil
import signal
import socket
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)              # the inner program runs under python -I, without the tests folder
import procinfo                       # noqa: E402
from host_tools import needs          # noqa: E402
ROOT = os.path.dirname(HERE)
# The sandboxed command's interpreter: one from the system view the helper
# grants (SYSTEM_VIEW), not a virtual environment under the user's home.
PYTHON = shutil.which("python3") or "/usr/bin/python3"
# The inner program's interpreter: this file imports pytest, which the suite's
# own interpreter has and a system python3 may not (a CI runner's has not).
INNER_PYTHON = sys.executable
SYSTEM_VIEW = ["/usr", "/etc", "/lib", "/lib64", "/bin", "/sbin"]
# The fresh user and process namespace.  A host that refuses a plain
# `unshare -Ur` (Ubuntu restricts unprivileged user namespaces to programs
# with a profile) cannot give it: the rows that need it declare the fact
# (NAMESPACE_FACT), so there they read as a declared absence, not a failure.
NAMESPACE = ["unshare", "-Urp", "--fork", "--mount-proc"]
NAMESPACE_FACT = "fact:plain-userns"
pytestmark = needs(NAMESPACE_FACT)
RUN_TIMEOUT_S = 90
LEFTOVER_S = 60                       # a leftover daemon ends by itself soon after the row
LANDLOCK_SCOPE_ABI = 6
NO_WITNESS_ENV = "XWPE_CONTAIN_TEST_NO_WITNESS"   # the helper's test seam: no witness is made
CHANNEL_WORD_BYTES = 4
CHANNEL_WAIT_S = 15                # the helper's word comes at once; no word means it went on
REFUSED_FLAG = 0x40000000          # we_contain_proto.h WPE_CONTAIN_REFUSED_FLAG
STARTED_FLAG = 0x10000000          # we_contain_proto.h WPE_CONTAIN_STARTED_FLAG
HOLD_SIGNAL = 1 << 4              # we_contain_proto.h WPE_HOLD_SIGNAL
PARENT_FIRST = "--parent-first"   # we_contain_proto.h WPE_CONTAIN_OPT_PARENT_FIRST

# What the sandboxed command does: wait for the inner program's go, leave a
# daemon of its own session that has written its number, and end.
COMMAND = (
    "import os, signal, sys\n"
    "work = sys.argv[1]\n"
    "open(work + '/go').read()\n"
    "r, w = os.pipe()\n"
    "if os.fork() == 0:\n"
    "    os.setsid()\n"
    "    with open(work + '/daemon.pid', 'w') as f:\n"
    "        f.write(str(os.getpid()))\n"
    "    os.write(w, b'1')\n"
    "    signal.alarm(%d)\n"
    "    signal.pause()\n"
    "else:\n"
    "    os.read(r, 1)\n" % LEFTOVER_S)


def helper_path():
    """The built helper, or None."""
    built = os.environ.get("XWPE_CONTAIN_BIN") or os.path.join(ROOT, "xwpe-contain")
    return built if os.access(built, os.X_OK) else None


def inner_options(work, told_first=False):
    """The helper's options: the system read-only, the work folder read-write, the floor of the step.

    @told_first adds the word an editor that is process 1 gives its helper.
    """
    options = ["--stage2", "--step", "no-bwrap", "--fs", "--net-off"]
    if told_first:
        options.append(PARENT_FIRST)
    for path in SYSTEM_VIEW:
        if os.path.exists(path):
            options += ["--ro", path]
    return options + ["--rw", work, "--", PYTHON, "-I", os.path.join(work, "cmd.py"), work]


def fork_helper(helper, work, theirs, told_first=False):
    """Start the helper as a child of this very process, its channel on descriptor 0; its pid."""
    pid = os.fork()
    if pid == 0:
        os.dup2(theirs.fileno(), 0)
        os.execv(helper, [helper] + inner_options(work, told_first))
    return pid


def start_sleeper():
    """A program of the same user beside the helper, outside its tree: it must live."""
    return subprocess.Popen(["sleep", "120"])


def start_helper(helper, work, orphan):
    """Start the helper through a middle process; return (helper pid, middle pid, channel, release).

    In the orphan mode the middle process ends when the caller writes to
    @release, which it does once the helper has said it started, so the
    helper's parent is gone before the command is allowed to go but not
    before the helper has begun and seen its own parent.
    """
    channel, theirs = socket.socketpair()
    reader, writer = os.pipe()
    release_read, release = os.pipe()
    middle = os.fork()
    if middle == 0:
        pid = fork_helper(helper, work, theirs)
        os.write(writer, str(pid).encode())
        if orphan:
            os.read(release_read, 1)
            os._exit(0)
        os.waitpid(pid, 0)
        os._exit(0)
    pid = int(os.read(reader, 32))
    theirs.close()
    return pid, middle, channel, release


def wait_started(channel):
    """Wait for the helper's word that its command is started (the command then waits for the go)."""
    channel.settimeout(CHANNEL_WAIT_S)
    word = int.from_bytes(channel.recv(CHANNEL_WORD_BYTES), "little")
    assert word & STARTED_FLAG, "the helper did not start its command: %#x" % word


def is_alive(pid):
    """Is @pid a process that has not ended (a zombie of a reaped-by-nobody child counts as ended)?"""
    return procinfo.run_state(pid) not in (procinfo.GONE, procinfo.ZOMBIE)


def inner_without_witness(helper, work, site):
    """In the namespace: start the helper with the witness of @site made to
    fail and print what it said on its channel and whether the sibling sleeper
    is alive.  The command is never let go: a helper that cannot show the
    signal hold must refuse to run it."""
    os.environ[NO_WITNESS_ENV] = site
    sleeper = start_sleeper()
    helper_pid, middle, channel, _release = start_helper(helper, work, False)
    channel.settimeout(CHANNEL_WAIT_S)
    try:
        word = int.from_bytes(channel.recv(CHANNEL_WORD_BYTES), "little")
    except socket.timeout:
        word = 0                                   # the helper went on to run the command: no refusal
    if not word & REFUSED_FLAG:
        os.kill(helper_pid, signal.SIGKILL)        # it did not refuse: end it, the row is red
    os.waitpid(middle, 0)
    print("refused=%s" % ("yes" if word & REFUSED_FLAG else "no"))
    print("signal_missing=%s" % ("yes" if word & HOLD_SIGNAL else "no"))
    print("sleeper=%s" % ("alive" if is_alive(sleeper.pid) else "dead"))
    print("daemon=never_started")
    sleeper.kill()
    sleeper.wait()
    channel.close()


def inner_under_subreaper(helper, work):
    """In the namespace: the orphan row, but the adopter is a user subreaper
    (a process that is not the first one), as under a desktop session.

    The subreaper is a child of this program that asks the kernel to adopt the
    orphans of its descendants; it then runs the orphan row, so the helper's
    new parent has a number above 1.
    """
    import ctypes

    pr_set_child_subreaper = 36
    subreaper = os.fork()
    if subreaper == 0:
        ctypes.CDLL(None, use_errno=True).prctl(pr_set_child_subreaper, 1, 0, 0, 0)
        inner(helper, "orphan", work)
        sys.stdout.flush()
        os._exit(0)
    os.waitpid(subreaper, 0)


def inner_as_first(helper, work, told):
    """In the namespace: this program is process 1 and the helper's own parent, as an editor that is
    the only program of a container is.  @told: it says so to the helper."""
    assert os.getpid() == 1, "the inner program is not the namespace's first process"
    channel, theirs = socket.socketpair()
    sleeper = start_sleeper()
    helper_pid = fork_helper(helper, work, theirs, told)
    theirs.close()
    wait_started(channel)
    with open(os.path.join(work, "go"), "w") as go:
        go.write("go")
    os.waitpid(helper_pid, 0)
    with open(os.path.join(work, "daemon.pid")) as f:
        daemon = int(f.read())
    print("sleeper=%s" % ("alive" if is_alive(sleeper.pid) else "dead"))
    print("daemon=%s" % ("alive" if is_alive(daemon) else "dead"))
    channel.close()                                # the end of process 1 ends the rest of the namespace


def inner(helper, mode, work):
    """In the namespace: run one start and print what is still alive."""
    if mode in ("first", "first-untold"):
        return inner_as_first(helper, work, mode == "first")
    if mode == "subreaper":
        return inner_under_subreaper(helper, work)
    if mode.startswith("nowitness-"):
        return inner_without_witness(helper, work, mode.split("-", 1)[1])
    orphan = mode == "orphan"
    sleeper = start_sleeper()
    helper_pid, middle, channel, release = start_helper(helper, work, orphan)
    if orphan:
        wait_started(channel)                      # the helper has seen the parent it starts with
        os.write(release, b"1")
        os.waitpid(middle, 0)                     # the helper's parent is gone now
    with open(os.path.join(work, "go"), "w") as go:
        go.write("go")
    if orphan:
        os.waitpid(helper_pid, 0)                  # the namespace's first process adopted it
    else:
        os.waitpid(middle, 0)
    with open(os.path.join(work, "daemon.pid")) as f:
        daemon = int(f.read())
    print("sleeper=%s" % ("alive" if is_alive(sleeper.pid) else "dead"))
    print("daemon=%s" % ("alive" if is_alive(daemon) else "dead"))
    for pid in (daemon, sleeper.pid):
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
    channel.close()
    sleeper.wait()


def namespaces_work():
    """Can this test make a user and process namespace?"""
    if shutil.which("unshare") is None:
        return False
    done = subprocess.run(NAMESPACE + ["true"], capture_output=True, timeout=30)
    return done.returncode == 0


def run_in_namespace(tmp_path, mode):
    """Run the inner program in a fresh namespace; return its two answers as a dict."""
    import pytest

    helper = helper_path()
    if helper is None:
        pytest.skip("xwpe-contain is not built (configure --enable-ai)")
    if sys.platform != "linux" or not namespaces_work():
        pytest.skip("a user and process namespace is needed: kill(-1) must never run on the host")
    probe = subprocess.run([helper, "--probe"], capture_output=True, text=True, timeout=30).stdout
    abi = [int(w.split("=")[1]) for w in probe.split() if w.startswith("landlock=")]
    if not abi or abi[0] < LANDLOCK_SCOPE_ABI:
        pytest.skip("Landlock ABI %d needed" % LANDLOCK_SCOPE_ABI)
    work = tmp_path / "work"
    work.mkdir()
    os.mkfifo(str(work / "go"))
    (work / "cmd.py").write_text(COMMAND)
    done = subprocess.run(NAMESPACE + [INNER_PYTHON, "-I", os.path.abspath(__file__), "inner", helper, mode, str(work)],
                          capture_output=True, text=True, timeout=RUN_TIMEOUT_S)
    answers = dict(l.split("=", 1) for l in done.stdout.split() if "=" in l)
    assert "daemon" in answers, "the inner program did not finish:\n%s\n%s" % (done.stdout, done.stderr)
    return answers


# @scenario SC-ai-contain-end-all-orphan
def test_a_helper_whose_parent_is_gone_ends_no_process_but_its_commands_group(tmp_path):
    """The helper is adopted by the first process before its command ends: no kill(-1).

    The sibling sleeper of the same user must be alive, and so is the command's
    leftover daemon, which only the end of everything would have ended.
    """
    answers = run_in_namespace(tmp_path, "orphan")
    assert answers["sleeper"] == "alive", answers
    assert answers["daemon"] == "alive", \
        "an orphaned helper still sent the end to every process it could reach: %s" % answers


# @scenario SC-ai-contain-end-all-subreaper
def test_a_helper_adopted_by_a_user_subreaper_ends_no_process_but_its_commands_group(tmp_path):
    """The helper's parent is gone and a subreaper above process 1 adopted it.

    Its parent number is above 1 but it is not the editor that started it, so
    there is no kill(-1): the sibling sleeper and the command's leftover daemon
    must both be alive.
    """
    answers = run_in_namespace(tmp_path, "subreaper")
    assert answers["sleeper"] == "alive", answers
    assert answers["daemon"] == "alive", \
        "a helper adopted by a subreaper still sent the end to every process it could reach: %s" % answers


# @scenario SC-ai-contain-end-all-parent
def test_a_helper_with_its_parent_ends_what_its_command_left(tmp_path):
    """The usual start: the leftover daemon ends with the command, the sibling sleeper does not."""
    answers = run_in_namespace(tmp_path, "parent")
    assert answers["sleeper"] == "alive", answers
    assert answers["daemon"] == "dead", answers


# @scenario SC-ai-contain-end-all-first
def test_an_editor_that_is_process_one_has_its_commands_leftovers_ended(tmp_path):
    """The editor is the only program of a container: its helper is told so and ends what the command left."""
    answers = run_in_namespace(tmp_path, "first")
    assert answers["sleeper"] == "alive", answers
    assert answers["daemon"] == "dead", answers


def test_a_helper_under_process_one_that_was_not_told_ends_no_process_but_its_commands_group(tmp_path):
    """Without the editor's word a parent numbered 1 may be the adopter of an orphan: no kill(-1)."""
    answers = run_in_namespace(tmp_path, "first-untold")
    assert answers["sleeper"] == "alive", answers
    assert answers["daemon"] == "alive", answers


@pytest.mark.parametrize("site", ["measure", "apply", "all"])
def test_a_helper_that_cannot_show_the_signal_hold_runs_no_command_and_ends_nothing(tmp_path, site):
    """A witness fails (the seam, per site): the signal hold is not shown, so
    the helper refuses the start, naming that hold, and sends no kill(-1): the
    sibling sleeper of the same user lives.  The "apply" site is the helper's
    own proof: red when lock_enforce_witnessed stops proving the scope, or
    wpe_lock_apply keeps a hold that was not shown on the helper itself."""
    answers = run_in_namespace(tmp_path, "nowitness-" + site)
    assert answers["refused"] == "yes", answers
    assert answers["signal_missing"] == "yes", answers
    assert answers["sleeper"] == "alive", answers


if __name__ == "__main__" and len(sys.argv) == 5 and sys.argv[1] == "inner":
    inner(sys.argv[2], sys.argv[3], sys.argv[4])
