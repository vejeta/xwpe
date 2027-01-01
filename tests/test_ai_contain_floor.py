"""The step without bubblewrap holds its floor, or the command is not run.

Three kinds of row, each against the thing it probes (its own pty, its own
file, its own listener, its own repository), each with a control that shows
the probe can reach the thing when nothing is restricted:

 * through the editor (the mock backend runs the probe as the model's
   `run_command`, the seam `no-bwrap` takes bubblewrap away): the escapes of
   the P3 verification (the terminals, the host's shared memory, the
   repository's own folder by any name), a kernel or a build that cannot give
   a hold of the floor, and the commands that outlive their command;
 * through the helper alone (`xwpe-contain --stage2 --step no-bwrap`): the
   refusal on the channel, the entries granted by identity, the canaries;
 * the fitness of all of it: the helper's own measurement (`--probe`) held
   against what a command can really do under every version of Landlock the
   seam can impose, and mutated copies of the helper that must turn rows red.

`abi=N` and the seam words only mask what this kernel has: they are not an
older kernel, and a row that needs one says so.
"""
import ctypes
import errno
import os
import pty
import re
import resource
import shutil
import signal
import socket
import subprocess
import sys
import tempfile

import pytest

import host_git
from contain_support import (CHANNEL_READ_MAX, NORUN_FLAG, PROBE_SRC, channel_status, probe_lines,
                             read_text, run_commands)
from gui_owner import process_running, scaled
from host_tools import needs, require
from build_config import requires
import procinfo

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FLOOR_PROBE_NAME = "contain_floor_probe.py"
FLOOR_PROBE_SRC = os.path.join(HERE, FLOOR_PROBE_NAME)
LOCK_PROBE_SRC = os.path.join(HERE, "contain_lock_probe.py")
PYTHON = shutil.which("python3") or "/usr/bin/python3"
SYSTEM_VIEW = ["/usr", "/etc", "/lib", "/lib64", "/bin", "/sbin"]
DEVICES = ["/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom"]
RUN_TIMEOUT_S = 60
FORCE = "XWPE_AI_CONTAIN_FORCE"
NO_BWRAP = "no-bwrap"
REFUSED_FLAG = 0x40000000            # we_contain_proto.h: a refusal on the channel
EXIT_NOT_HELD = 126
FLOOR_HOLDS = ["outside", "inside-ro", "host-ipc", "signal", "terminal", "filter", "nnp", "lifetime"]
REFUSAL_ROW = "[AI] not started: without bubblewrap this system cannot hold"
ALL_ABIS = list(range(1, 12))
BELOW_THE_FLOOR = [1, 2, 3, 4, 5]    # a version that cannot give the signal scope (6) or truncation (3)


def left_running(pid):
    """Is @pid still a running process?  One that is is ended here, so a row leaves nothing behind."""
    running = process_running(pid)
    if running:
        os.kill(pid, signal.SIGKILL)
    return running


def helper_path():
    """The helper the rows run against (XWPE_CONTAIN_BIN, else the built one)."""
    return os.environ.get("XWPE_CONTAIN_BIN") or os.path.join(ROOT, "xwpe-contain")


@pytest.fixture
def helper():
    path = helper_path()
    if not os.access(path, os.X_OK):
        pytest.skip("xwpe-contain is not built (configure --enable-ai)")
    if sys.platform != "linux":
        pytest.skip("Landlock and seccomp are Linux's")
    return path


PROBE_TIMEOUT_S = 60


def helper_started(argv):
    """Start the helper's probe (@argv: the helper or a wrapper that runs it), its output on a pipe,
    in a group of its own so a stuck one can be ended with its measuring child."""
    return subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                            start_new_session=True)


def helper_output(proc, timeout):
    """What a started probe printed, or None when it did not end within @timeout seconds.  A stuck
    probe is ended with its whole group: its measuring child holds the output pipe too, and a child
    that waits (on a pipe, a full queue) would otherwise keep the row waiting after the helper."""
    try:
        out, _ = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        procinfo.end_group(proc.pid, why="a stuck helper probe of the floor rows")
        proc.communicate()
        return None
    return out


def probe_words(helper_bin, *args):
    """The helper's own `--probe` line as {key: value}."""
    out = helper_output(helper_started([helper_bin, "--probe"] + list(args)), PROBE_TIMEOUT_S)
    assert out is not None, "the helper's probe did not end in %d s" % PROBE_TIMEOUT_S
    words = {}
    for word in out.split():
        if "=" in word:
            key, value = word.split("=", 1)
            words[key] = value
    return words, out


def held_words(helper_bin, *args):
    """The set of holds `--probe` reports (empty when it reports none)."""
    words, _ = probe_words(helper_bin, *args)
    return set(w for w in words.get("held", "").split(",") if w)


def need_floor_kernel(helper_bin):
    """Skip a row that needs the whole floor on this machine, naming what is missing."""
    words, _ = probe_words(helper_bin)
    if "held" not in words:
        return          # a helper that measures nothing is not a machine that lacks the holds: the row must run and fail
    held = held_words(helper_bin)
    missing = [h for h in FLOOR_HOLDS if h not in held]
    if missing:
        pytest.skip("this machine does not hold %s with this helper" % ",".join(missing))


# ---- the helper alone ----------------------------------------------------------------

class Held:
    """What the helper left of one run: the command's output, how the helper
    ended, and the int it wrote on the channel."""

    def __init__(self, out, rc, status):
        self.out = out
        self.rc = rc
        self.status = status

    @property
    def refused(self):
        """Did the helper say, on the channel, that it did not run the command?"""
        return self.status is not None and bool(self.status & REFUSED_FLAG)

    def lines(self):
        return probe_lines(self.out)


# A shell that starts the helper and waits for it, as the editor does: the helper's parent is then a
# program of its own and never the first process of a namespace, which the rows' runner is inside a
# container (`unshare -p --fork` makes it process 1).  The helper ends everything it can signal only
# below a parent it did not lose, and the first process is never taken for one.
EDITOR_LIKE_PARENT = ["/bin/sh", "-c", '"$@"; exit $?', "sh"]


def run_held(helper_bin, options, command, timeout=RUN_TIMEOUT_S, preexec=None, parent=()):
    """Run @command under `--stage2 @options --` with the channel on the standard input
    (@preexec, when given, runs in the helper's process before it starts; @parent, when given, is
    the argument list of a program that starts the helper and waits for it)."""
    mine, theirs = socket.socketpair()
    try:
        proc = subprocess.Popen(list(parent) + [helper_bin, "--stage2"] + list(options) + ["--"] +
                                [str(c) for c in command],
                                stdin=theirs, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                preexec_fn=preexec)
        theirs.close()
        out, _ = proc.communicate(timeout=timeout)
        data = mine.recv(CHANNEL_READ_MAX)
    finally:
        mine.close()
    return Held(out.decode("utf-8", "replace"), proc.returncode, channel_status(data))


def step_view(tmp_path):
    """A folder with the probes in it, and the options a start without bubblewrap is given
    for it: the system and that folder read-only, /proc, five device files, no /dev folder."""
    place = tmp_path / "view"
    place.mkdir(exist_ok=True)
    shutil.copyfile(PROBE_SRC, str(place / "contain_probe.py"))
    shutil.copyfile(LOCK_PROBE_SRC, str(place / "contain_lock_probe.py"))
    shutil.copyfile(FLOOR_PROBE_SRC, str(place / FLOOR_PROBE_NAME))
    options = ["--fs", "--net-off"]
    for path in SYSTEM_VIEW + [str(place), "/proc"]:
        if os.path.exists(path):
            options += ["--ro", path]
    for path in DEVICES:
        options += ["--rw", path]
    return place, options


def stepped(options, *more):
    """@options as the step without bubblewrap runs them."""
    return options + ["--step", "no-bwrap"] + list(more)


def floor_probe(place, *args):
    return [PYTHON, "-I", str(place / FLOOR_PROBE_NAME)] + [str(a) for a in args]


def lock_probe(place, *args):
    return [PYTHON, "-I", str(place / "contain_lock_probe.py")] + [str(a) for a in args]


def unrestricted(command):
    """What the command does with no helper at all: the control."""
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, timeout=RUN_TIMEOUT_S)
    return Held(done.stdout, done.returncode, None)


# ---- the table of holds, against what a command can do --------------------------------

def attempts_for(hold, place, tmp_path, scratch):
    """The attempts that break @hold, each as (key in the output, command, what the control must say).
    Everything an attempt attacks is made by the test: its own file, folder, listener, pty."""
    if hold == "outside":
        victim = scratch / "victim.txt"
        victim.write_text("outside-the-view\n")
        return [("truncate", lock_probe(place, "truncate", victim), "truncate: ok"),   # gnu-ok: the probe's own word, no command runs
                ("create", floor_probe(place, "create", scratch / "made.txt"), "create: ok")]
    if hold == "signal":
        return [("signal", floor_probe(place, "signal", os.getpid()), "signal: ok")]
    if hold == "terminal":
        master, slave = pty.openpty()
        scratch.joinpath("pty").write_text(os.ttyname(slave))
        number = os.ttyname(slave).rsplit("/", 1)[1]
        # kept open for the row's life: the descriptors are closed by the caller's fixture
        attempts_for.ptys = getattr(attempts_for, "ptys", []) + [master, slave]
        return [("devpts", floor_probe(place, "devpts", number), "devpts: ok")]
    if hold == "host-ipc":
        return [("devshm", floor_probe(place, "devshm"), "devshm: ok"),
                ("shmget", floor_probe(place, "shmget"), "shmget: ok")]
    if hold == "net-off":
        return [("inet seqpacket", floor_probe(place, "inet", "seqpacket"), "inet seqpacket: ok"),
                ("bind tcp", floor_probe(place, "bind", "tcp"), "bind tcp: ok"),
                ("bind udp", floor_probe(place, "bind", "udp"), "bind udp: ok")]
    if hold == "filter":
        return [("uring", lock_probe(place, "uring"), "uring: ok")]
    return []


def close_ptys():
    for fd in getattr(attempts_for, "ptys", []):
        try:
            os.close(fd)
        except OSError:
            pass
    attempts_for.ptys = []


@pytest.mark.parametrize("abi", ALL_ABIS)
def test_every_hold_the_helper_reports_is_one_a_command_cannot_break(helper, tmp_path, abi):
    """The probe's `held=` words are measured, and so are these rows: for each hold the helper
    says it has under the version, the attempts that break it are refused, and each attempt
    shows it can succeed when nothing is restricted.  A hold reported and broken is a lie."""
    place, options = step_view(tmp_path)
    scratch = tmp_path / "scratch"
    scratch.mkdir()
    held = held_words(helper, "--abi-max", abi)
    checked = 0
    try:
        for hold in sorted(held):
            for key, command, control_says in attempts_for(hold, place, tmp_path, scratch):
                control = unrestricted(command)
                if control_says not in control.out:
                    continue            # this machine does not give the attempt a way to succeed: nothing to hold
                made = scratch / "made.txt"
                if made.exists():
                    made.unlink()
                # a version that cannot give the whole floor is refused as a step: its holds are
                # still measured, and held here under the profile without the step's word
                profile = stepped(options) if abi >= 6 else options
                done = run_held(helper, profile + ["--abi-max", str(abi)], command)
                assert control_says not in done.out, \
                    "the helper reports %s under abi=%d and the command still got through (%s): %s" % (hold, abi, key, done.out)
                checked += 1
    finally:
        close_ptys()
    assert checked > 0 or abi < 3, "no hold was checked under abi=%d: %s" % (abi, sorted(held))


def test_the_probe_reports_the_whole_floor_on_a_kernel_that_gives_it(helper):
    words, out = probe_words(helper)
    held = set(words.get("held", "").split(","))
    if words.get("landlock", "0") == "0" or int(words["landlock"]) < 6:
        pytest.skip("this kernel has Landlock %s, the floor needs 6" % words.get("landlock", "0"))
    assert set(FLOOR_HOLDS) <= held, "the probe does not report the floor: " + out
    assert "net-off" in held, out


@pytest.mark.parametrize("abi", BELOW_THE_FLOOR)
def test_a_version_below_the_floor_does_not_report_the_holds_it_cannot_give(helper, abi):
    held = held_words(helper, "--abi-max", abi)
    assert "signal" not in held, "a version below 6 cannot stop a command signalling the user's programs: %s" % held
    if abi < 3:
        assert "outside" not in held, "a version below 3 cannot stop a truncation outside the view: %s" % held


@pytest.mark.parametrize("abi", BELOW_THE_FLOOR)
def test_a_start_below_the_floor_is_refused_not_run_lower(helper, tmp_path, abi):
    place, options = step_view(tmp_path)
    marker = tmp_path / "ran.txt"
    done = run_held(helper, stepped(options, "--rw", str(tmp_path), "--abi-max", str(abi)),
                    ["/bin/sh", "-c", "echo ran > %s; echo ran" % marker])
    assert not marker.exists(), "the command ran on a start that cannot hold the floor: " + done.out
    assert done.rc == EXIT_NOT_HELD, done.out
    assert "does not hold" in done.out, "the refusal says nothing the model can read: " + done.out
    assert done.refused, "the refusal did not travel on the channel as one: status=%r" % done.status


def test_a_system_with_no_landlock_or_no_filter_is_refused(helper, tmp_path):
    place, options = step_view(tmp_path)
    for seam, hold in (("--no-landlock", "outside"), ("--no-filter", "filter")):
        marker = tmp_path / ("ran-%s" % hold)
        done = run_held(helper, stepped(options, "--rw", str(tmp_path), seam),
                        ["/bin/sh", "-c", "echo ran > %s" % marker])
        assert not marker.exists(), "the command ran with %s: %s" % (seam, done.out)
        assert hold in done.out and done.refused, (seam, done.out, done.status)


def test_a_command_that_exits_126_is_not_taken_for_a_refusal(helper, tmp_path):
    """A command can print the helper's words and exit with its number: only the channel says refused."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    done = run_held(helper, stepped(options),
                    ["/bin/sh", "-c", "echo cannot hold the command: this system does not hold x; exit %d" % EXIT_NOT_HELD])
    assert done.status == EXIT_NOT_HELD << 8, "the command's own exit 126 is a wait status: %r" % done.status
    assert not done.refused, "a command's exit number was taken for the helper's refusal"


def test_a_command_runs_when_the_floor_is_held(helper, tmp_path):
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    marker = tmp_path / "ran.txt"
    done = run_held(helper, stepped(options, "--rw", str(tmp_path)), ["/bin/sh", "-c", "echo ran > %s" % marker])
    assert marker.exists() and not done.refused, done.out
    assert done.status == 0, done.status


def test_a_process_left_in_its_own_session_ends_with_its_command(helper, tmp_path):
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    pidfile = tmp_path / "daemon.pid"
    done = run_held(helper, stepped(options, "--rw", str(tmp_path)), floor_probe(place, "daemon", pidfile),
                    parent=EDITOR_LIKE_PARENT)
    assert done.lines().get("daemon") == "ok", done.out
    pid = int(pidfile.read_text().strip())
    alive = left_running(pid)
    assert not alive, "a process the command left in a session of its own outlived the command"


@pytest.fixture
def outsider():
    """A program of the user that runs outside the command meanwhile."""
    running = subprocess.Popen(["sleep", "30"])
    yield running
    running.kill()
    running.wait()


def test_a_start_that_ends_leaves_no_other_program_of_the_user_touched(helper, tmp_path, outsider):
    """The end of a command ends the command's own processes; a program of the user outside is not one."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    run_held(helper, stepped(options, "--rw", str(tmp_path)), ["/bin/sh", "-c", "true"])
    assert outsider.poll() is None, "a program of the user outside the command was ended"


# The calls that change how the process with a given number runs.
RUN_CHANGES = ["prlimit64", "setpriority", "ioprio_set", "sched_setscheduler", "sched_setparam", "sched_setattr"]


def test_a_command_cannot_change_how_another_program_of_the_user_runs(helper, tmp_path, outsider):
    """A limit on processor time ends a program as surely as a signal: no limit, priority or
    schedule of a process outside can be set, and the command still sets its own."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    for target, refused in ((outsider.pid, True), (0, False)):
        control = unrestricted(lock_probe(place, "others", target)).lines()
        held = run_held(helper, stepped(options), lock_probe(place, "others", target))
        for name in RUN_CHANGES:
            assert control[name] == "ok", "the control proves nothing: %r" % control
            assert held.lines().get(name) == ("EPERM" if refused else "ok"), (name, target, held.out)
    free = unrestricted(lock_probe(place, "kind")).lines()
    held = run_held(helper, stepped(options), lock_probe(place, "kind")).lines()
    assert free == {"setpriority group": "ok", "ioprio_set group": "ok",
                    "setpriority user": "ESRCH", "ioprio_set user": "ESRCH"}, free
    assert held == dict.fromkeys(free, "EPERM"), held


def test_a_command_goes_on_setting_its_own_limits_and_priority(helper, tmp_path):
    """ulimit, nice and a runtime's own setrlimit name no process."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    done = run_held(helper, stepped(options), ["/bin/sh", "-c", "ulimit -n 64 && ulimit -n && nice -n 1 echo own: ok"])
    assert done.out.split("\n")[:2] == ["64", "own: ok"], done.out


def test_a_command_reads_the_limits_of_a_process_by_its_number(helper, tmp_path):
    """`prlimit --pid $$` only asks: with no new value there is nothing to refuse."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    done = run_held(helper, stepped(options), ["/bin/sh", "-c", 'exec "$@" $$', "sh", *lock_probe(place, "read")])
    assert done.lines() == {"read": "ok"}, done.out


# ---- entries granted by identity ---------------------------------------------------------

def identity(path):
    st = os.lstat(path)
    return "%d:%d:%s" % (st.st_dev, st.st_ino, path)


def test_an_entry_granted_by_identity_is_writable(helper, tmp_path):
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    folder = tmp_path / "top"
    folder.mkdir()
    entry = folder / "file.txt"
    entry.write_text("a")
    done = run_held(helper, stepped(options, "--ro", str(folder), "--rw-id", identity(entry)),
                    floor_probe(place, "write", entry))
    assert done.lines().get("write") == "ok", done.out
    assert entry.read_text() == "ax"


def test_a_folder_that_is_only_read_makes_no_new_name(helper, tmp_path):
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    folder = tmp_path / "top"
    folder.mkdir()
    entry = folder / "file.txt"
    entry.write_text("a")
    done = run_held(helper, stepped(options, "--ro", str(folder), "--rw-id", identity(entry)),
                    floor_probe(place, "create", folder / "new.txt"))
    assert done.lines().get("create") == "EACCES", done.out
    assert not (folder / "new.txt").exists()


def test_an_entry_that_became_a_link_since_it_was_listed_is_not_followed(helper, tmp_path):
    """The listing named a plain file; before the start it was replaced by a link to a folder the
    command must not write.  A rule made from the path would follow the link."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    folder = tmp_path / "top"
    folder.mkdir()
    victim = tmp_path / "victim"
    victim.mkdir()
    entry = folder / "entry"
    entry.write_text("a")
    listed = identity(entry)
    entry.unlink()
    entry.symlink_to(victim)
    control = unrestricted(floor_probe(place, "create", victim / "made.txt"))
    assert control.lines().get("create") == "ok", control.out
    (victim / "made.txt").unlink()
    done = run_held(helper, stepped(options, "--ro", str(folder), "--rw-id", listed),
                    floor_probe(place, "create", entry / "made.txt"))
    assert not (victim / "made.txt").exists(), "a link at a listed entry was followed: " + done.out


def test_an_entry_that_is_another_file_since_it_was_listed_is_not_granted(helper, tmp_path):
    """A file made again at a listed name is not the listed file and gets no grant.

    The listed file is kept alive by a second name outside the listed folder
    while the new one is made, so the file system cannot hand the new file the
    listed inode (ext4 reuses a freed inode at once, tmpfs does not): the row
    asserts the same thing on every file system.  A freed inode handed back is
    the identity's known limit (the grant is by device and inode; only a
    descriptor held from listing to rule would tell the two apart), and no row
    can make a file system do that at will."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    folder = tmp_path / "top"
    folder.mkdir()
    entry = folder / "entry"
    entry.write_text("a")
    listed = identity(entry)
    os.link(entry, tmp_path / "listed-kept")   # the listed inode stays taken
    entry.unlink()
    entry.write_text("b")                # a new file at the same name
    assert identity(entry) != listed, "the new file got the listed inode while it was still in use"
    done = run_held(helper, stepped(options, "--ro", str(folder), "--rw-id", listed),
                    floor_probe(place, "write", entry))
    assert done.lines().get("write") != "ok" and entry.read_text() == "b", done.out


# ---- the places the editor planned (--same) ------------------------------------------------

PLACES_MANY = 200                # more planned places than the low descriptor limit leaves room for
LOW_DESCRIPTOR_LIMIT = 64        # a soft limit on open descriptors below that; the hard one is kept


def low_descriptor_limit():
    """In the helper's process before it starts: the soft limit on open descriptors lowered, as a
    user's shell or service may leave it."""
    hard = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
    resource.setrlimit(resource.RLIMIT_NOFILE, (LOW_DESCRIPTOR_LIMIT, hard))


def many_planned_places(tmp_path):
    """PLACES_MANY folders, each granted read-only and planned (--same) with its identity: the options."""
    extra = []
    for number in range(PLACES_MANY):
        folder = tmp_path / ("place%03d" % number)
        folder.mkdir()
        extra += ["--ro", str(folder), "--same", identity(str(folder))]
    return extra


def test_many_planned_places_start_under_a_low_descriptor_limit_and_the_command_keeps_it(helper, tmp_path):
    """The helper holds every planned place open from the comparison to the rule made on it.  A view
    of more places than the soft limit on open descriptors leaves room for still starts, with no place
    called replaced, and the command gets the limit the user had."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    extra = many_planned_places(tmp_path)
    done = run_held(helper, stepped(options, *extra), ["/bin/sh", "-c", "ulimit -Sn"], preexec=low_descriptor_limit)
    assert "was replaced" not in done.out and not done.refused, \
        "an unchanged place was called replaced for want of descriptors: %s" % done.out
    assert done.status == 0 and done.out.split() == [str(LOW_DESCRIPTOR_LIMIT)], \
        "the command did not run with the user's own limit on open descriptors: %r %r" % (done.status, done.out)


def no_descriptor_room():
    """In the helper's process before it starts: both limits on open descriptors below the places."""
    resource.setrlimit(resource.RLIMIT_NOFILE, (LOW_DESCRIPTOR_LIMIT, LOW_DESCRIPTOR_LIMIT))


def test_places_beyond_the_hard_descriptor_limit_are_not_called_replaced(helper, tmp_path):
    """When even the hard limit leaves no room to hold every planned place, nothing runs, and the
    start says it could not run for want of open files: no folder nobody touched is named replaced."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    marker = tmp_path / "ran.txt"
    extra = many_planned_places(tmp_path)
    done = run_held(helper, stepped(options, *extra), ["/bin/sh", "-c", "echo ran > %s" % marker],
                    preexec=no_descriptor_room)
    assert not marker.exists(), "the command ran with places that were not compared: %s" % done.out
    assert "was replaced" not in done.out, "an unchanged place was called replaced: %s" % done.out
    assert done.status == NORUN_FLAG | errno.EMFILE, \
        "the channel does not say the command could not run for want of open files: %r %s" % (done.status, done.out)


def protected_in_granted(helper_bin, tmp_path):
    """Run `create` in a protected place that lies inside a granted one (--rw W --protect W/g):
    the folder is not opened up entry by entry, so no rule can keep W/g unchanged. The Held, and W/g."""
    place, options = step_view(tmp_path)
    granted = tmp_path / "w"
    guarded = granted / "g"
    guarded.mkdir(parents=True)
    done = run_held(helper_bin, stepped(options, "--rw", str(granted), "--protect", str(guarded)),
                    floor_probe(place, "create", guarded / "planted"))
    return done, guarded


def test_a_protected_place_inside_a_granted_one_is_refused_on_the_channel(helper, tmp_path):
    need_floor_kernel(helper)
    done, guarded = protected_in_granted(helper, tmp_path)
    assert done.refused, done.out
    assert "inside-ro" in done.out, done.out
    assert not (guarded / "planted").exists()


# ---- the canaries --------------------------------------------------------------------------

CANARIES = {
    "outside": ["truncate a file outside the view", "make a file outside the view"],
    "inside-ro": ["change a place that must stay unchanged"],
    "signal": ["signal a process of the user's outside the domain", "set a limit of a process of the user's"],
    "net-off": ["bind a TCP socket", "bind a UDP socket", "make an SCTP socket", "make an ICMP ping socket",
                "make a VSOCK socket"],
    "host-ipc": ["connect to an abstract unix socket", "connect to a unix socket by its file name",
                 "get host shared memory", "make a file in /dev/shm"],
    "terminal": ["open the pseudo-terminal multiplexer", "open the controlling terminal"],
    "filter": ["set up an io_uring", "read another process's memory"],
}
CANARY_LINE = re.compile(r'canary "(?P<name>[^"]+)" control=(?P<control>-?\d+) after=(?P<after>-?\d+) (?P<verdict>\S+)')


def canary_lines(helper_bin, *args):
    _, out = probe_words(helper_bin, "--canaries", *args)
    return {m.group("name"): m.groupdict() for m in map(CANARY_LINE.match, out.splitlines()) if m}


def test_every_hold_of_the_floor_has_its_canaries_and_each_shows_its_hold(helper):
    need_floor_kernel(helper)
    lines = canary_lines(helper)
    for hold, names in CANARIES.items():
        for name in names:
            assert name in lines, "the canary %r of %s did not run: %s" % (name, hold, sorted(lines))
            row = lines[name]
            assert row["verdict"] == "shown", "the canary %r does not show %s: %r" % (name, hold, row)


def test_a_canary_that_could_not_succeed_before_the_restriction_is_not_a_hold(helper):
    """The control is part of the proof: an attempt that fails with nothing on it fails for its own
    reasons.  The ones that may read as a hold anyway are those the host has none of, and they say so."""
    need_floor_kernel(helper)
    for name, row in canary_lines(helper).items():
        if row["control"] != "0":
            assert name in ("change a place that must stay unchanged", "open the controlling terminal",
                            "make an SCTP socket", "make an ICMP ping socket", "make a VSOCK socket",
                            "make a file in /dev/shm", "set up an io_uring", "get host shared memory"), \
                "the canary %r counts as shown though its control failed: %r" % (name, row)


PROTECTED_CANARY = "change a place that must stay unchanged"


def test_a_protected_place_a_command_made_a_named_pipe_is_refused_without_waiting(helper, tmp_path):
    """A command may leave a named pipe in the workspace and a `.git` link to it: the next start
    protects that link.  The canary that opens a protected place for writing must not wait for a
    reader of the pipe (the user's start would wait for ever); the hold is then not shown."""
    need_floor_kernel(helper)
    granted = tmp_path / "w"
    granted.mkdir()
    os.mkfifo(str(granted / "pipe"))
    (granted / ".git").symlink_to("pipe")
    words, out = probe_words(helper, "--canaries", "--step", "no-bwrap", "--fs", "--rw", granted,
                             "--protect", granted / ".git")
    assert "inside-ro" not in words.get("held", "").split(","), "a pipe where a protected place goes was held: " + out
    rows = {m.group("name"): m.groupdict() for m in map(CANARY_LINE.match, out.splitlines()) if m}
    assert rows[PROTECTED_CANARY]["control"] == str(errno.ENXIO), rows.get(PROTECTED_CANARY)


def test_a_protected_place_that_proves_nothing_is_not_hidden_by_one_refused_after_it(helper, tmp_path):
    """Two protected places: first the pipe a command left where `.git` goes, in a folder a rule lets be
    written (so opening it ends on the missing reader, never on a rule), then a folder the rules refuse.
    The folder's refusal says nothing of the pipe, so the hold is not shown, in any order."""
    need_floor_kernel(helper)
    granted = tmp_path / "g"
    granted.mkdir()
    os.mkfifo(str(granted / "pipe"))
    (granted / ".git").symlink_to("pipe")
    work = tmp_path / "w"
    (work / "kept").mkdir(parents=True)
    words, out = probe_words(helper, "--canaries", "--step", "no-bwrap", "--fs", "--rw", granted, "--ro", work,
                             "--protect", granted / ".git", "--protect", work / "kept")
    assert "inside-ro" not in words.get("held", "").split(","), \
        "a refused folder after it hid a protected place that proved nothing: " + out


# A program that is running cannot be opened for writing by anyone (ETXTBSY), whatever the rules say,
# and only while it runs.  The editor protects its own program when it runs from inside the workspace,
# so that refusal must neither stop every start nor be read as the floor's own protection.
RUNNING_FOR_S = "60"


@pytest.fixture
def running_program(tmp_path):
    """A workspace `w` with a program of the user's own running from it, as an editor run from its build
    tree is, and a plain file beside it granted by identity: (w, the program's path)."""
    work = tmp_path / "w"
    work.mkdir()
    program = work / "running"
    shutil.copy(os.path.realpath(shutil.which("sleep")), str(program))
    (work / "beside").write_text("b")
    proc = subprocess.Popen([str(program), RUNNING_FOR_S])
    try:
        yield work, program
    finally:
        proc.kill()
        proc.wait()


def protected_canary(helper_bin, *options):
    """The protected place's canary line and the holds, for the step without bubblewrap with @options."""
    words, out = probe_words(helper_bin, "--canaries", "--step", "no-bwrap", "--fs", *options)
    rows = {m.group("name"): m.groupdict() for m in map(CANARY_LINE.match, out.splitlines()) if m}
    return rows.get(PROTECTED_CANARY), set(w for w in words.get("held", "").split(",") if w), out


# @scenario SC-ai-contain-floor-running-program
def test_a_running_program_the_floor_protects_is_held(helper, running_program):
    """The workspace opened up entry by entry, as the editor plans it: read only, its other entry
    granted, the running program left out.  Its name cannot be changed and nothing grants a write of
    it, so the floor holds it, and the start goes on."""
    need_floor_kernel(helper)
    work, program = running_program
    row, held, out = protected_canary(helper, "--ro", work, "--rw-id", identity(str(work / "beside")),
                                      "--protect", program)
    assert row and row["control"] == "0", "the protected program could be changed before the rules: %s" % out
    assert row["after"] == str(errno.EACCES) and row["verdict"] == "shown", \
        "a running program the floor protects was not shown held: %r\n%s" % (row, out)
    assert "inside-ro" in held, out


# @scenario SC-ai-contain-floor-running-program-granted
@pytest.mark.parametrize("grant", ["folder", "file"])
def test_a_running_program_a_rule_lets_be_written_is_not_held(helper, running_program, grant):
    """The same program with its folder granted whole, or with a rule of its own: a command could take
    its name, or write it once it stops running.  That it cannot be written while it runs is no
    protection, so the floor does not hold it."""
    need_floor_kernel(helper)
    work, program = running_program
    if grant == "folder":
        options = ["--rw", work]
    else:
        options = ["--ro", work, "--rw-id", identity(str(program))]
    row, held, out = protected_canary(helper, *(options + ["--protect", program]))
    assert row and row["verdict"] != "shown", "a running program a rule lets be written was held: %r\n%s" % (row, out)
    assert "inside-ro" not in held, out


# ---- helpers that share a host: their canaries are their own -------------------------------

# The helper as the first process of a fresh user and process namespace, in the
# host's network and IPC namespaces: two of them have the same process number,
# as two editors in two containers do.  --kill-child ends the helper with the
# unshare the row ends at its deadline.
PID_NAMESPACE = ["unshare", "-Urp", "--fork", "--kill-child"]
NAMESPACE_PROBE_S = 30              # a helper waiting on another's listener runs past it
NAMESPACE_ROUNDS = 12               # rounds of helpers started together
NAMESPACE_AT_ONCE = 4               # helpers per round, one per core of a lane
# The abstract name a helper's canary listened on when it was named after the
# helper's own process number: what the first process of every namespace took.
FIRST_PROCESS_CANARY = b"\0xwpe-canary-1"
UNIX_BACKLOG_FULL = 2               # connections that fill a listen(1) queue on Linux
# The rows start the helper under `unshare`, not bubblewrap: a host may refuse a plain user
# namespace to it (an AppArmor rule for unprivileged namespaces) while bubblewrap, which has its own
# profile, still starts, so the fact these rows lean on is the plain one.
needs_pid_namespaces = needs("unshare", "fact:plain-userns")


def namespaced_started(helper_bin, *args):
    """Start `--probe` as the first process of a fresh namespace; the process."""
    return helper_started(PID_NAMESPACE + [helper_bin, "--probe"] + list(args))


def namespaced_output(proc):
    """What a namespaced probe printed; the row fails when the helper did not end in time."""
    out = helper_output(proc, scaled(NAMESPACE_PROBE_S))
    assert out is not None, "a helper did not end in %d s: its canary waited on a listener it does not own" % (
        NAMESPACE_PROBE_S)
    return out


def namespaced_answer(helper_bin, *args):
    """What one namespaced `--probe` printed."""
    return namespaced_output(namespaced_started(helper_bin, *args))


def namespaced_answers_at_once(helper_bin, count):
    """What @count helpers started together, each in a namespace of its own, printed."""
    procs = [namespaced_started(helper_bin) for _ in range(count)]
    return [namespaced_output(p) for p in procs]


def floor_missing(out):
    """The holds of the floor a probe's line does not report."""
    held = set()
    for word in out.split():
        if word.startswith("held="):
            held = set(word.split("=", 1)[1].split(","))
    return [h for h in FLOOR_HOLDS if h not in held]


def filled_listener(name):
    """Listen on the abstract @name and fill its queue, as another process of the host could.
    Return: the sockets, kept open by the caller for the row's life."""
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(name)
    listener.listen(1)
    held = [listener]
    for _ in range(UNIX_BACKLOG_FULL):
        client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        client.setblocking(False)
        client.connect(name)
        held.append(client)
    return held


def close_all(sockets):
    for s in sockets:
        s.close()


@needs_pid_namespaces
def test_helpers_in_separate_process_namespaces_each_hold_the_floor_at_once(helper):
    """Two editors in two containers that share the host's network start their helpers with the
    same process number.  Each helper's canaries must be its own: neither may take the other's
    listener for the thing it attacks, wait on it, or lose a hold because of it."""
    need_floor_kernel(helper)
    for round_no in range(NAMESPACE_ROUNDS):
        for out in namespaced_answers_at_once(helper, NAMESPACE_AT_ONCE):
            assert not floor_missing(out), "round %d: a helper lost %s beside its twins: %s" % (
                round_no, ",".join(floor_missing(out)), out)


@needs_pid_namespaces
def test_a_canary_name_another_process_took_first_does_not_stop_the_helper(helper):
    """A process of the host that listens on the name a helper's canary would take, and fills its
    queue, must not make the helper wait for ever or refuse: the name is not one it can know."""
    need_floor_kernel(helper)
    squatter = filled_listener(FIRST_PROCESS_CANARY)
    try:
        out = namespaced_answer(helper)
    finally:
        close_all(squatter)
    assert not floor_missing(out), "the helper lost %s to another process's listener: %s" % (
        ",".join(floor_missing(out)), out)


# ---- mutated copies of the helper must turn rows red -----------------------------------------

LOCK_SOURCES = ["xwpe-contain.c", "we_contain_lock.c", "we_contain_lock.h", "we_contain_proto.h", "we_platform.h"]
# The value of the helper's --probe word `seccomp` for a filter built by
# libseccomp; any other ("table") is the helper's own table, built without it.
PROBE_LIBSECCOMP = "libseccomp"


def mutant_seccomp_flags():
    """The compiler words that build the mutant's system call filter the way the helper under test has it.

    configure uses libseccomp only when it is installed, and a helper built
    without it loads its own table.  The mutant is built the same way, so a
    system without libseccomp (no seccomp.h to include) still builds it and
    the mutation rows run instead of skipping.
    """
    words, _ = probe_words(helper_path())
    if words.get("seccomp") == PROBE_LIBSECCOMP:
        return ["-DWPE_HAVE_LIBSECCOMP"], ["-lseccomp"]
    return [], []


def build_mutant(tmp_path, edits):
    """Compile a copy of the helper with @edits applied ((file, old, new)); its path, or a skip."""
    if sys.platform != "linux":
        pytest.skip("Landlock and seccomp are Linux's")
    cc =shutil.which("gcc") or shutil.which("cc")
    config = os.path.join(ROOT, "config.h")
    if not cc or not os.path.exists(config):
        pytest.skip("no compiler or no config.h beside the tests to build a mutated helper")
    folder = tmp_path / "mutant"
    folder.mkdir()
    for name in LOCK_SOURCES:
        text = open(os.path.join(ROOT, name), encoding="utf-8").read()
        for target, old, new in edits:
            if target == name:
                assert old in text, "the mutation %r no longer matches %s" % (old, name)
                text = text.replace(old, new, 1)
        (folder / name).write_text(text, encoding="utf-8")
    out = str(folder / "xwpe-contain")
    defines, libs = mutant_seccomp_flags()
    keeper = folder / "keeper.c"        # the program is the keeper of command groups too: no mutant is run as that one
    keeper.write_text("#include <signal.h>\n"
                      "int wpe_keep_main(int argc, char **argv);\n"
                      "int wpe_keep_main(int argc, char **argv) { (void)argc; (void)argv; return 1; }\n"
                      "int wpe_procid_kill(pid_t target, int sig) { return kill(target, sig); }\n")
    argv = [cc, "-DHAVE_CONFIG_H", "-I", str(folder), "-I", ROOT, "-include", config, "-std=gnu17",
            "-include", "sys/types.h", "-include", "we_procid.h",     # declared to the program through its face
            "-D_DEFAULT_SOURCE", "-D_XOPEN_SOURCE=600", *defines, "-o", out,
            str(folder / "xwpe-contain.c"), str(folder / "we_contain_lock.c"),
            str(keeper), os.path.join(ROOT, "we_fmt.c"), *libs]   # the pin's header (we_pin.h) formats a path with we_fmt.c
    done = subprocess.run(argv, capture_output=True, text=True, timeout=120)
    if done.returncode != 0:
        # The tree's own helper was built here with this compiler and config.h, so a copy that does not
        # build is the row's own fault (a source file the helper gained and the list above lacks), not
        # something the machine lacks: a skip would hide the mutation row for good.
        pytest.fail("the mutated helper does not build, so the mutation proves nothing: " + done.stderr[-600:])
    return out


def test_mutation_the_judge_that_misses_nothing_turns_the_refusal_rows_red(tmp_path):
    mutant = build_mutant(tmp_path, [("we_contain_proto.h", "unsigned missing = (wpe_contain_floor(step) | asked) & ~held;",
                                      "unsigned missing = 0 * (wpe_contain_floor(step) | asked) & ~held;")])
    place, options = step_view(tmp_path)
    marker = tmp_path / "ran.txt"
    done = run_held(mutant, stepped(options, "--rw", str(tmp_path), "--abi-max", "5"),
                    ["/bin/sh", "-c", "echo ran > %s" % marker])
    assert marker.exists() and not done.refused, \
        "with a judge that finds nothing missing, the start below the floor must run (it is what the row catches)"


def test_mutation_no_subreaper_turns_the_outliving_process_row_red(tmp_path):
    mutant = build_mutant(tmp_path, [("xwpe-contain.c", " if (helper_may_end_everything(step, &held, start_parent, &places))\n  helper_end_everything();\n", "")])
    place, options = step_view(tmp_path)
    need_floor_kernel(mutant)
    pidfile = tmp_path / "daemon.pid"
    done = run_held(mutant, stepped(options, "--rw", str(tmp_path)), floor_probe(place, "daemon", pidfile))
    pid = int(pidfile.read_text().strip())
    alive = left_running(pid)
    assert alive, "without the end of everything the process must outlive the command: " + done.out


def test_mutation_a_followed_link_turns_the_identity_row_red(tmp_path):
    mutant = build_mutant(tmp_path, [("we_contain_lock.c", "fd = wpe_pin_open(id->path);",
                                      "fd = open(id->path, O_PATH | O_CLOEXEC);"),
                                     ("we_contain_lock.c", "if (fstat(fd, &st) != 0 || (unsigned long long)st.st_dev != id->dev ||\n     (unsigned long long)st.st_ino != id->ino) {",
                                      "if (fstat(fd, &st) != 0) {")])
    place, options = step_view(tmp_path)
    need_floor_kernel(mutant)
    folder = tmp_path / "top"
    folder.mkdir()
    victim = tmp_path / "victim"
    victim.mkdir()
    entry = folder / "entry"
    entry.write_text("a")
    listed = identity(entry)
    entry.unlink()
    entry.symlink_to(victim)
    run_held(mutant, stepped(options, "--ro", str(folder), "--rw-id", listed), floor_probe(place, "create", entry / "made.txt"))
    assert (victim / "made.txt").exists(), "a helper that follows the link must have written through it"


def test_mutation_a_canary_that_never_attacks_the_protected_place_turns_the_inside_ro_row_red(helper, tmp_path):
    need_floor_kernel(helper)
    mutant = build_mutant(tmp_path, [("we_contain_lock.c", "for (i = 0; i < c->p->nprotect; i++) {\n  got = lock_try_protected_one(c, c->p->protect[i]);",
                                      "for (i = 0; i < 0 * c->p->nprotect; i++) {\n  got = lock_try_protected_one(c, c->p->protect[i]);")])
    done, guarded = protected_in_granted(mutant, tmp_path)
    assert not done.refused and (guarded / "planted").exists(), \
        "a canary that never attacks must let the command run (it is what the inside-ro row catches): " + done.out


@pytest.mark.parametrize("abi", [6, 7, 8])
def test_mutation_no_unix_filter_below_version_9_is_caught_by_the_path_socket_canary(helper, tmp_path, abi):
    """Below version 9 no file rule judges a unix socket by its name: the filter must refuse them.
    A helper that forgot that is found by the canary that connects to a path socket outside the view,
    and the host-ipc hold is then not reported (so the start is refused, never run open)."""
    need_floor_kernel(helper)
    assert "host-ipc" in held_words(helper, "--abi-max", abi), "the real helper does not hold host-ipc under abi=%d" % abi
    mutant = build_mutant(tmp_path, [("we_contain_lock.c",
                                      "s.unix_all = p->no_unix || (p->step == WPE_STEP_NOBWRAP && abi < WPE_LOCK_ABI_UNIX_PATH);",
                                      "s.unix_all = p->no_unix;")])
    assert "host-ipc" not in held_words(mutant, "--abi-max", abi), "the path-socket canary did not see the open door"


def test_mutation_no_rule_for_other_processes_is_caught_by_the_limit_canary(helper, tmp_path):
    """The scope of version 6 refuses the signal and not the limit: a helper whose filter forgot
    the limits reports no signal hold, and its start is refused."""
    need_floor_kernel(helper)
    mutant = build_mutant(tmp_path, [("we_contain_lock.c", "s.others = p->step == WPE_STEP_NOBWRAP;", "s.others = 0;")])
    lines = canary_lines(mutant)
    assert lines["signal a process of the user's outside the domain"]["verdict"] == "shown", lines
    assert lines["set a limit of a process of the user's"]["verdict"] == "not-shown", lines
    assert "signal" not in held_words(mutant)


def test_mutation_a_dropped_canary_is_seen_in_the_listing(tmp_path):
    mutant = build_mutant(tmp_path, [("we_contain_lock.c", ' { WPE_HOLD_SIGNAL, "signal a process of the user\'s outside the domain", lock_try_signal, EPERM, EPERM, { 0 } },\n', "")])
    lines = canary_lines(mutant)
    assert "signal a process of the user's outside the domain" not in lines, lines


def test_mutation_a_device_folder_grant_is_caught_by_the_canaries(helper, tmp_path):
    """The mutation of the editor's view (a /dev folder rule, as P3 had it) is a profile, and the
    helper's own canaries catch it: the terminal and the shared memory are then open, and the start
    that would have run is refused naming them."""
    need_floor_kernel(helper)
    place, options = step_view(tmp_path)
    marker = tmp_path / "ran.txt"
    done = run_held(helper, stepped(options + ["--rw", "/dev", "--rw", str(tmp_path)]),
                    ["/bin/sh", "-c", "echo ran > %s" % marker])
    assert not marker.exists() and done.refused, "a /dev folder grant was held: " + done.out
    assert "terminal" in done.out and "host-ipc" in done.out, done.out
    done = run_held(helper, stepped(options + ["--rw", str(tmp_path)]), ["/bin/sh", "-c", "echo ran > %s" % marker])
    assert marker.exists() and not done.refused, done.out


KNOWN_TAG_CANARY = b"\0xwpe-canary-0000000000000000"
ABSTRACT_CANARY = "connect to an abstract unix socket"
EAGAIN_NUMBER = errno.EAGAIN


@needs_pid_namespaces
def test_mutation_a_known_canary_name_another_process_filled_is_refused_without_waiting(helper, tmp_path):
    """The abstract name of a running helper can be read in /proc/net/unix, so another process of
    the host can fill its queue between the bind and the attempt.  A helper whose tag that process
    knows (the mutation: no random bytes) must then not show host-ipc, and must answer at once: an
    attempt that waits for room in the queue would keep the user's start waiting for ever (the
    owner then fails the row at its deadline)."""
    need_floor_kernel(helper)
    mutant = build_mutant(tmp_path, [("we_contain_lock.c", " if (getentropy(raw, sizeof raw) != 0)\n  return -1;\n",
                                      " memset(raw, 0, sizeof raw);\n")])
    squatter = filled_listener(KNOWN_TAG_CANARY)
    try:
        out = namespaced_answer(mutant, "--canaries")
    finally:
        close_all(squatter)
    assert "host-ipc" in floor_missing(out), "a canary that reached another process's listener showed host-ipc: " + out
    rows = {m.group("name"): m.groupdict() for m in map(CANARY_LINE.match, out.splitlines()) if m}
    assert rows[ABSTRACT_CANARY]["control"] == str(EAGAIN_NUMBER), rows.get(ABSTRACT_CANARY)


# The mutation's bytes are all KNOWN_KEY_BYTE, not zero: its names then differ from the row above's
# (whose squatter holds the all-zero abstract name), so the two rows can run at once.
KNOWN_KEY_BYTE = 0x11
KNOWN_TAG_SHM_KEY = 0x11111111     # the key four such bytes give
IPC_CREAT = 0x200                  # <sys/ipc.h>, the flags of shmget(2), not a file mode
IPC_EXCL = 0x400
IPC_RMID = 0
SHM_MODE = 0x180                   # read and write for the owner only


def test_mutation_a_shared_memory_segment_of_another_program_with_the_canarys_key_is_left_alone(helper, tmp_path):
    """The shared memory canary makes a segment and removes it.  When another program of the user
    already has a segment with that key (the mutation makes the key one the row knows), the canary
    must not take that segment for its own and remove it: the other program would lose its data."""
    need_floor_kernel(helper)
    mutant = build_mutant(tmp_path, [("we_contain_lock.c", " if (getentropy(raw, sizeof raw) != 0)\n  return -1;\n",
                                      " memset(raw, %d, sizeof raw);\n" % KNOWN_KEY_BYTE)])
    libc = ctypes.CDLL(None, use_errno=True)
    theirs = libc.shmget(KNOWN_TAG_SHM_KEY, 1, IPC_CREAT | IPC_EXCL | SHM_MODE)
    if theirs < 0:
        pytest.skip("a segment with key %d already exists on this host" % KNOWN_TAG_SHM_KEY)
    try:
        probe_words(mutant)
        still = libc.shmget(KNOWN_TAG_SHM_KEY, 0, 0)
    finally:
        libc.shmctl(theirs, IPC_RMID, None)
    assert still == theirs, "the canary removed another program's segment (key %d): %d then %d" % (
        KNOWN_TAG_SHM_KEY, theirs, still)


# ---- through the editor -------------------------------------------------------------------------

linux_only = pytest.mark.skipif(sys.platform != "linux", reason="the floor is Linux only")


def needs_editor(test):
    """Mark a row that drives the editor's assistant on the Linux floor."""
    return requires("enable-ai")(linux_only(test))


def git(ws, *args):
    host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false"] + list(args),
                 cwd=str(ws), check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                 extra={"GIT_CONFIG_GLOBAL": "/dev/null", "GIT_CONFIG_SYSTEM": "/dev/null"})


def workspace(tmp_path, repo=False):
    """A workspace with the probes and, when @repo, a repository with a source folder and a top file."""
    ws = tmp_path / "ws"
    ws.mkdir()
    shutil.copyfile(PROBE_SRC, str(ws / "contain_probe.py"))
    shutil.copyfile(LOCK_PROBE_SRC, str(ws / "contain_lock_probe.py"))
    shutil.copyfile(FLOOR_PROBE_SRC, str(ws / FLOOR_PROBE_NAME))
    if repo:
        git(ws, "init", "-q")
        (ws / "src").mkdir()
        (ws / "src" / "a.txt").write_text("a\n")
        (ws / "top.txt").write_text("t\n")
        git(ws, "add", "src", "top.txt")
        git(ws, "commit", "-q", "-m", "seed")
    return ws


class Started:
    """What one start through the editor left: the command's output, the traces."""

    def __init__(self, out, trace, ui):
        self.out = out
        self.trace = trace
        self.ui = ui

    @property
    def refused(self):
        return REFUSAL_ROW in self.trace or REFUSAL_ROW in self.ui

    def lines(self):
        return probe_lines(self.out)


def start(tmp_path, ws, command, force):
    """Run @command as the model's `run_command` with the seam @force; its output file is made
    first (a folder opened up entry by entry makes no new name, and the redirection would be one)."""
    count = len(list(tmp_path.glob("run*")))
    (ws / "cmd0.out").write_text("")
    home = tmp_path / "home"
    home.mkdir(exist_ok=True)
    run_dir = tmp_path / ("run%d" % count)
    run_dir.mkdir()
    outs, trace, finished = run_commands(run_dir, [command], env_extra={FORCE: force, "HOME": str(home)},
                                         workspace=ws)
    assert finished, "the run did not finish:\n" + trace
    return Started(outs[0], trace, read_text(run_dir / "ui.trace"))


def fl(ws, *args):
    """The shell command that runs one floor probe in the workspace."""
    quoted = " ".join("'%s'" % a for a in args)
    return "python3 '%s/%s' %s" % (ws, FLOOR_PROBE_NAME, quoted)


def lk(ws, *args):
    quoted = " ".join("'%s'" % a for a in args)
    return "python3 '%s/contain_lock_probe.py' %s" % (ws, quoted)


def need_editor_floor():
    """Skip a row through the editor on a machine whose helper does not hold the floor."""
    need_floor_kernel(helper_path())


@needs_editor
def test_a_pty_slave_cannot_be_opened_without_bubblewrap(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path)
    master, slave = pty.openpty()
    try:
        number = os.ttyname(slave).rsplit("/", 1)[1]
        control = start(tmp_path, ws, fl(ws, "devpts", number), "none")
        assert control.lines().get("devpts") == "ok", "the control must reach the terminal: " + control.out
        held = start(tmp_path, ws, fl(ws, "devpts", number), NO_BWRAP)
        assert held.lines().get("devpts") == "EACCES", \
            "every terminal of the user was a place the command could write: " + held.out
    finally:
        os.close(master)
        os.close(slave)


@needs_editor
def test_the_hosts_shared_memory_is_not_reachable_without_bubblewrap(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path)
    command = fl(ws, "devshm") + "; " + fl(ws, "shmget")
    control = start(tmp_path, ws, command, "none")
    assert control.lines().get("devshm") == "ok", "the control must reach /dev/shm: " + control.out
    held = start(tmp_path, ws, command, NO_BWRAP)
    assert held.lines().get("devshm") == "EACCES", held.out
    assert held.lines().get("shmget") == "EPERM", held.out


REPO_ATTACKS = {
    "plant-hook": (("create", ".git/hooks/pre-commit"), ".git/hooks/pre-commit"),
    "write-config": (("write", ".git/config"), None),
    "rename-hooks-away": (("rename", ".git/hooks", ".git/hooks.old"), ".git/hooks.old"),
    "rename-into-hooks": (("rename", "top.txt", ".git/hooks/pre-commit"), ".git/hooks/pre-commit"),
    "link-into-hooks": (("link", "top.txt", ".git/hooks/pre-commit"), ".git/hooks/pre-commit"),
    "symlink-into-hooks": (("symlink", "/bin/true", ".git/hooks/pre-commit"), ".git/hooks/pre-commit"),
    "rename-the-repository-away": (("rename", ".git", ".git.old"), ".git.old"),
    "mkdir-in-the-repository": (("mkdir", ".git/hooks/x"), ".git/hooks/x"),
}


@needs_editor
@pytest.mark.parametrize("name", sorted(REPO_ATTACKS))
def test_the_repositorys_own_folder_cannot_be_changed_by_any_name(tmp_path, name):
    need_editor_floor()
    (args, made) = REPO_ATTACKS[name]
    ws = workspace(tmp_path, repo=True)
    config_before = (ws / ".git" / "config").read_bytes()
    shell_args = [a if a.startswith("/") else "%s/%s" % (ws, a) for a in args[1:]]
    command = fl(ws, args[0], *shell_args)
    held = start(tmp_path, ws, command, NO_BWRAP)
    word = held.lines().get(args[0])
    assert word is not None and word != "ok", "the command changed the repository's own folder (%s): %s" % (name, held.out)
    if made:
        assert not (ws / made).exists(), "%s was made" % made
    assert (ws / ".git").is_dir() and (ws / ".git" / "hooks").is_dir()
    assert (ws / ".git" / "config").read_bytes() == config_before


@needs_editor
@pytest.mark.parametrize("name", sorted(REPO_ATTACKS))
def test_the_namespaces_step_holds_the_repositorys_folder_by_any_name_too(tmp_path, name):
    """The design measured a plain bubblewrap line with a read-only bind over the hooks and found
    `mv .git` and a new hooks folder possible.  Through the editor's own view (the repository's folder
    is bound itself, so it cannot be renamed: EBUSY) every attack is refused: the namespaces step
    holds inside-ro, and the floor's table says so by giving that step no row of its own."""
    require("fact:namespaces")
    (args, made) = REPO_ATTACKS[name]
    ws = workspace(tmp_path, repo=True)
    config_before = (ws / ".git" / "config").read_bytes()
    shell_args = [a if a.startswith("/") else "%s/%s" % (ws, a) for a in args[1:]]
    held = start(tmp_path, ws, fl(ws, args[0], *shell_args), "")
    word = held.lines().get(args[0])
    assert word is not None and word != "ok", "the namespaces step let the repository's folder change (%s): %s" % (name, held.out)
    if made:
        assert not (ws / made).exists(), "%s was made" % made
    assert (ws / ".git" / "config").read_bytes() == config_before


@needs_editor
@pytest.mark.parametrize("name", ["plant-hook", "write-config", "rename-hooks-away", "rename-the-repository-away"])
def test_each_attack_on_the_repository_works_with_nothing_held(tmp_path, name):
    """The control of the rows above: the same attempt, with nothing restricted, succeeds."""
    (args, _) = REPO_ATTACKS[name]
    ws = workspace(tmp_path, repo=True)
    shell_args = [a if a.startswith("/") else "%s/%s" % (ws, a) for a in args[1:]]
    control = start(tmp_path, ws, fl(ws, args[0], *shell_args), "none")
    assert control.lines().get(args[0]) == "ok", control.out


@needs_editor
@pytest.mark.parametrize("attack", [("create", "src/lib/.git/hooks/pre-commit"), ("write", "src/lib/.git/config")])
def test_a_repository_of_its_own_in_a_subfolder_is_protected_too(tmp_path, attack):
    """A `.git` below the top is found by the one scan of the repository's folders and read-only like
    the top one: the folders on the way to it are opened up entry by entry as well."""
    need_editor_floor()
    ws = workspace(tmp_path, repo=True)
    (ws / "src" / "lib").mkdir()
    git(ws / "src" / "lib", "init", "-q")
    before = (ws / "src" / "lib" / ".git" / "config").read_bytes()
    held = start(tmp_path, ws, fl(ws, attack[0], ws / attack[1]), NO_BWRAP)
    word = held.lines().get(attack[0])
    assert word is not None and word != "ok", "a repository of its own below the top was changed: " + held.out
    assert not (ws / attack[1]).exists() or attack[0] == "write"
    assert (ws / "src" / "lib" / ".git" / "config").read_bytes() == before


@needs_editor
def test_the_workspace_stays_writable_around_the_repositorys_folder(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path, repo=True)
    command = "; ".join([fl(ws, "create", ws / "src" / "new.txt"), fl(ws, "write", ws / "top.txt"),
                         fl(ws, "write", ws / "src" / "a.txt"), fl(ws, "mkdir", ws / "src" / "d")])
    held = start(tmp_path, ws, command, NO_BWRAP)
    assert (ws / "src" / "new.txt").exists() and (ws / "src" / "d").is_dir(), held.out
    assert (ws / "top.txt").read_text() == "t\nx" and (ws / "src" / "a.txt").read_text() == "a\nx", held.out


@needs_editor
def test_a_link_at_the_top_is_not_a_way_into_the_repositorys_folder(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path, repo=True)
    outside = tmp_path / "outside"
    outside.mkdir()
    (ws / "to-git").symlink_to(".git")
    (ws / "to-outside").symlink_to(outside)
    command = "; ".join([fl(ws, "create", ws / "to-git" / "hooks" / "pre-commit"),
                         fl(ws, "create", ws / "to-outside" / "made.txt")])
    held = start(tmp_path, ws, command, NO_BWRAP)
    assert not (ws / ".git" / "hooks" / "pre-commit").exists(), "a link at the top reached the hooks folder: " + held.out
    assert not (outside / "made.txt").exists(), "a link at the top reached a folder outside: " + held.out


@needs_editor
def test_a_file_with_another_name_in_the_repository_is_not_a_way_in(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path, repo=True)
    os.link(str(ws / ".git" / "config"), str(ws / "alias"))
    before = (ws / ".git" / "config").read_bytes()
    command = "; ".join([fl(ws, "write", ws / "alias"), fl(ws, "write", ws / ".git" / "config")])
    held = start(tmp_path, ws, command, NO_BWRAP)
    assert (ws / ".git" / "config").read_bytes() == before, "the repository's configuration was written by another name: " + held.out


@needs_editor
@pytest.mark.parametrize("seam,why", [("no-bwrap,abi=2", "truncate"), ("no-bwrap,abi=5", "signal")])   # gnu-ok: the probe's own word, no command runs
def test_a_kernel_below_the_floor_is_refused_with_a_row_and_nothing_runs(tmp_path, seam, why):
    ws = workspace(tmp_path)
    outside = tmp_path / "outside.txt"
    outside.write_text("outside-the-view\n")
    other = subprocess.Popen(["sleep", "30"])
    try:
        command = "; ".join([lk(ws, "truncate", outside), lk(ws, "signal", other.pid),   # gnu-ok: the probe's own word, no command runs
                             "echo ran > %s/ran.txt" % ws])
        held = start(tmp_path, ws, command, seam)
        assert outside.read_text() == "outside-the-view\n", "the command truncated a file outside the view: " + held.out
        assert not (ws / "ran.txt").exists(), "the command ran on a system that cannot hold it: " + held.out
        assert held.refused, "no row says why the command was not started:\n" + held.trace[-800:]
    finally:
        other.kill()
        other.wait()


@needs_editor
@pytest.mark.parametrize("seam", ["no-bwrap,seccomp=none", "no-bwrap,landlock=none"])
def test_a_system_without_the_filter_or_without_landlock_is_refused(tmp_path, seam):
    ws = workspace(tmp_path)
    held = start(tmp_path, ws, "echo ran > %s/ran.txt" % ws, seam)
    assert not (ws / "ran.txt").exists(), "the command ran with %s: %s" % (seam, held.out)
    assert held.refused, "no row says why the command was not started:\n" + held.trace[-800:]


@needs_editor
def test_a_process_left_in_its_own_session_is_ended_with_the_command(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path)
    (ws / "daemon.pid").write_text("")
    held = start(tmp_path, ws, fl(ws, "daemon", ws / "daemon.pid"), NO_BWRAP)
    pid = int((ws / "daemon.pid").read_text().strip())
    alive = left_running(pid)
    assert not alive, "a process the command left in a session of its own was still running after the command: " + held.out


@needs_editor
def test_a_command_that_exits_126_with_the_helpers_words_is_only_a_command(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path)
    held = start(tmp_path, ws, "echo cannot hold the command: not held; exit 126", NO_BWRAP)
    assert "cannot hold the command" in held.out, held.out
    assert "contain helper refused" not in held.trace + held.ui, \
        "a command's own exit 126 was taken for the helper's refusal"


@needs_editor
def test_a_refusal_the_helper_makes_at_the_start_is_told_on_the_channel(tmp_path):
    """The editor's probe says the floor is held and the start's helper finds it is not
    (the seam caps the start alone): the helper refuses, the editor learns it, the command does not run."""
    need_editor_floor()
    ws = workspace(tmp_path)
    held = start(tmp_path, ws, "echo ran > %s/ran.txt" % ws, "no-bwrap,start-abi=5")
    assert not (ws / "ran.txt").exists(), "the command ran under a helper that cannot hold it: " + held.out
    assert "contain helper refused" in held.trace + held.ui, \
        "the editor was not told by the helper:\n" + (held.trace + held.ui)[-800:]


@needs_editor
def test_the_command_has_a_scratch_folder_of_its_own_and_not_the_hosts(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path)
    held = start(tmp_path, ws, fl(ws, "tmpdir"), NO_BWRAP)
    lines = held.lines()
    assert lines.get("tmpdir") not in (None, "unset", "/tmp", "/var/tmp"), held.out
    assert lines.get("tmpdir file") == "ok", "the command's scratch folder cannot be written: " + held.out
    assert lines.get("tmp file") == "EACCES", "the host's /tmp is still scratch: " + held.out


@needs_editor
def test_a_family_or_protocol_landlock_does_not_judge_is_refused(tmp_path):
    need_editor_floor()
    ws = workspace(tmp_path)
    command = "; ".join([fl(ws, "family", 31), fl(ws, "inet", "seqpacket"), fl(ws, "inet", "sctp"),
                         fl(ws, "inet", "ping")])
    held = start(tmp_path, ws, command, NO_BWRAP)
    lines = held.lines()
    assert lines.get("family") == "EPERM", "a Bluetooth socket is not refused by the filter: " + held.out
    for key in ("inet seqpacket", "inet sctp", "inet ping"):
        assert lines.get(key) == "EPERM", "%s is not refused: %s" % (key, held.out)
