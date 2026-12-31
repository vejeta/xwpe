#!/usr/bin/env python3
"""job_cut.py -- run a command and cut it after its minutes, keeping what it did.

  python3 tests/harness/job_cut.py --after 100m [--grace 120] [--signal INT|KILL]
          [--report OUT.json] -- COMMAND...

The one owner of "a job that ran out of minutes".  A job that is cut has to
end, keep what it finished (pytest writes its junit when it is interrupted, never
when it is killed) and say how it ended.  The program that does this was the
`timeout` of the image, whose grace differs from system to system: on the
runner it ended its grace at once, so the interrupted run never got its
seconds and left no junit.  This tool does the same job the same way on every
system, with the standard library only, so the build job can run it before any
virtual environment exists.

What a run gets:

- J1  COMMAND starts with SIGINT, SIGTERM and SIGHUP at their defaults and an
  empty signal mask, in a process group of its own, whatever this tool
  inherited.  A parent that ignored an interrupt (a command started with `&`
  does) cannot take the cut away from it.
- J2  The cut is sent to COMMAND's pid only.  Under pytest-xdist that is the
  controller; it leaves its loop, writes the junit and ends its workers
  itself, so no row in flight is written as crashed and no worker is cloned.
- J3  COMMAND has `--grace` seconds after the cut.  If it has not ended, the
  report names what did not (J5), and then every descendant of this tool is
  killed.
- J4  The exit status is the same on every system: COMMAND's own when it ended
  before the deadline (128 plus the signal when a signal ended it), 124 for a
  cut that ended inside the grace, 137 for a cut that was killed, 125 when this
  tool failed, 126 and 127 as `env` has them.
- J5  A killed run is named: the pid, name, state and the ignored, blocked and
  caught signal sets of every process of the run are written to the report,
  and SIGUSR1 goes to the run so a process that registered a stack dump
  (tests/conftest.py) writes every thread's stack to its log.  Where /proc
  is missing the sets are reported as not readable.
- J6  SIGTERM, SIGINT or SIGHUP sent to this tool (a cancelled job, a step
  limit) is a cut with the same grace.  Best effort: the runner escalates a
  cancel within seconds.
- J7  No sleep and no poll: one `select` on the wakeup pipe of the signals and
  on the FIFO named by XWPE_JOB_CUT_NOW, with the time left as its timeout.
  A byte written to that FIFO is the deadline arriving now (the rows' event;
  a job never writes it).  COMMAND does not inherit the variable.
- J8  A failure of this tool kills the run before it exits 125, and a tool that
  is itself killed does not leave a run with no deadline.  On Linux COMMAND
  has PR_SET_PDEATHSIG(SIGKILL).  Elsewhere a guard, a second process of this
  tool in a session of its own, waits on a pipe only the tool holds open: when
  the pipe ends without the tool's word that the run is over, the guard ends
  the run.  The limit on Linux: the death signal covers COMMAND only.  When
  this tool is killed with SIGKILL, COMMAND dies, but a process COMMAND
  started in its own group, and one that left it with setsid, are not ended;
  they are reparented to the user's subreaper or to init and run on.  The tool
  is killed only by the runner's own cancel, which sends SIGTERM first (J6),
  so the limit is a SIGKILL of the tool itself.

Descendants: on Linux this tool is a child subreaper, so a descendant that
left COMMAND's process group (the editors and display servers of a test are
each in a group of their own) and was orphaned comes back to it.  Elsewhere
(macOS, the BSDs) an orphan goes to the system's first process and the walk
from this tool no longer meets it.  So the kill first stops the run, parents
and children, until a walk finds nothing that is not stopped: a stopped
process neither forks nor ends, so no child loses its parent before it is
known.  Then all of it is killed, the children before their parents, and the
kill is repeated until none is left.  What was there when the cut was sent
(told from a later process with the same number by when it started), what the
report named, and what is still in COMMAND's own group, counts as the run also
when its parent has ended.  The limit without a subreaper: a process that left the group and whose parent
ended before the cut is not found.

The report (--report, written on every end) is JSON: cut, killed, cut_by,
deadline_s, elapsed_s, exit, command_exit, command, and, when the run was
killed, "stuck": one entry per process, and, when a process was still there
after the kill's bound (KILL_BOUND_S), "unkilled": its pids.

Exit 2 with the usage for a duration that is not `<n>s`, `<n>m` or a bare
number of seconds, or is zero for --after: a run is never started with no
deadline.
"""
import argparse
import ctypes
import json
import os
import re
import select
import signal
import subprocess
import sys
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
try:
    import procinfo  # stdlib only; the one reader of the process table
finally:
    sys.path.pop(0)

CUT_EXIT = 124
KILL_EXIT = 137
TOOL_FAILED_EXIT = 125
CANNOT_RUN_EXIT = 126
NOT_FOUND_EXIT = 127
USAGE_EXIT = 2
SIGNAL_EXIT_BASE = 128

DEFAULT_GRACE_S = 120
# The wait for a run to answer the stack-dump signal before it is killed.
STACK_DUMP_WAIT_S = 2
# The most seconds the kill takes: rounds of "find every descendant, kill it,
# reap" repeat until none is left or this passes, and what is left is named in
# the report.  A run that keeps forking while it is killed ends well inside it
# (each round ends a generation); nothing in the kill waits without a bound.
KILL_BOUND_S = 30
# The most the kill waits for a SIGCHLD between two rounds.
KILL_ROUND_WAIT_S = 1
# The most walks one round makes to stop the run: each finds only what was
# forked since the last one, and what still forks after them waits for the next
# round of the kill.
STOP_WALKS = 20
NOW_FIFO_VARIABLE = "XWPE_JOB_CUT_NOW"
PR_SET_PDEATHSIG = 1
PR_SET_CHILD_SUBREAPER = 36
DURATION_PATTERN = re.compile(r"^([0-9]+)([sm]?)$")
SECONDS_PER_MINUTE = 60
READ_CHUNK = 256

# What ended a wait.
ENDED, DEADLINE, NOW, SIGNALLED = "ended", "deadline", "now", "signalled"
# The signals that mean "cut now" when they reach this tool (J6).
CUT_SIGNALS = (signal.SIGTERM, signal.SIGINT, signal.SIGHUP)
# What COMMAND gets back at its default, whatever this tool inherited (J1).
DEFAULT_SIGNALS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP,
                   signal.SIGQUIT, signal.SIGCHLD, signal.SIGPIPE)
SIGNAL_SETS = ("SigBlk", "SigIgn", "SigCgt")
# What the tool writes to its guard once nothing of the run is left (J8).
RUN_IS_OVER = b"over\n"
PROC_STATUS = "/proc/%d/status"
SETS_UNREADABLE = "signal sets: not readable here"


class Job:
    """What one run of a command is: the process, the pipe its signals come
    through, the FIFO of the rows and when it started."""

    def __init__(self, argv, cut_signal):
        self.argv = argv
        self.cut_signal = cut_signal
        self.proc = None
        self.wake_read = -1
        self.fifo = -1
        self.started = time.monotonic()
        self.cut_by = None
        self.stuck = None
        self.unkilled = []
        # The processes known to be of the run, whoever their parent is now;
        # a pid leaves the set at the first walk that finds it ended.
        self.known = set()
        # Whether orphans of the run come back to this tool, and, where they
        # do not, {pid: when it started} of the run as the cut found it.
        self.gets_orphans = False
        self.seen_at_cut = {}
        self.session = os.getsid(0)
        self.guard = None
        self.guard_pipe = -1


def parse_duration(text, allow_zero=False):
    """Seconds of a duration written `<n>s`, `<n>m` or `<n>`; ValueError for
    anything else (a unit of hours, a fraction, a sign, nothing at all).

    A job that is given no usable deadline is refused instead of run with
    none, so a mistyped limit never turns into a run that is never cut."""
    found = DURATION_PATTERN.match(text or "")
    if not found:
        raise ValueError("%r is not a duration: write <n>s, <n>m or <n>" % text)
    seconds = int(found.group(1))
    if found.group(2) == "m":
        seconds *= SECONDS_PER_MINUTE
    if seconds == 0 and not allow_zero:
        raise ValueError("a duration of zero is no deadline")
    return seconds


def has_death_signal():
    """Whether COMMAND can ask to be killed when this tool ends (Linux);
    where it cannot, a guard ends it (J8)."""
    return sys.platform.startswith("linux")


def set_death_signal():
    """Ask the kernel to kill this process when its parent ends (Linux).

    Used by COMMAND, so a tool that was itself killed leaves no run with no
    deadline.  False where the call does not exist."""
    if not has_death_signal():
        return False
    libc = ctypes.CDLL(None, use_errno=True)
    return libc.prctl(PR_SET_PDEATHSIG, signal.SIGKILL, 0, 0, 0) == 0


def become_subreaper():
    """Make this tool the one an orphaned descendant of the run comes back
    to (Linux), so the kill finds it and reaps it.  False elsewhere."""
    if not sys.platform.startswith("linux"):
        return False
    libc = ctypes.CDLL(None, use_errno=True)
    return libc.prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0


def start_the_guard(job):
    """Start the process that ends the run when this tool is killed, where the
    kernel does not do it (J8).

    It is forked before COMMAND, which tells it its own pid before it becomes
    the command: there is no moment at which a run is there and unguarded."""
    if has_death_signal():
        return
    told, job.guard_pipe = os.pipe()
    pid = os.fork()
    if pid == 0:
        guard_the_run(told, job.guard_pipe, job.session)
    os.close(told)
    job.guard = pid


def guard_the_run(told, tools_end, session):
    """The guard's whole life: wait until the tool ends, and end the run it
    left behind.  Never returns.

    The end of the pipe is the event, so nothing is polled; the signals that
    cut the tool, and the interrupt of the terminal, do not reach the guard."""
    try:
        os.close(tools_end)
        os.setsid()
        for number in CUT_SIGNALS:
            signal.signal(number, signal.SIG_IGN)
        words = read_to_the_end(told).split()
        if words and RUN_IS_OVER.strip() not in words:
            end_the_run_left_behind(int(words[0]), session)
    except BaseException as err:
        sys.stderr.write("job_cut: the guard failed: %r\n" % (err,))
        sys.stderr.flush()
    finally:
        os._exit(0)


def read_to_the_end(fd):
    """Everything written to a pipe until its last writer has gone."""
    data = b""
    while True:
        chunk = os.read(fd, READ_CHUNK)
        if not chunk:
            return data
        data += chunk


def end_the_run_left_behind(command, session):
    """The guard's kill of the run whose tool is gone: COMMAND is no child of
    the guard, so it is named as known, with the session its group is in."""
    job = Job([], signal.SIGKILL)
    job.proc = types.SimpleNamespace(pid=command)
    job.session = session
    job.known = {command}
    job.wake_read, _never_written = os.pipe()
    kill_the_group(job)


def release_the_guard(job):
    """Tell the guard that nothing of the run is left, and collect it."""
    if job.guard is None:
        return
    try:
        os.write(job.guard_pipe, RUN_IS_OVER)
    except BrokenPipeError:
        pass                         # the guard was ended by somebody else
    os.close(job.guard_pipe)
    try:
        os.waitpid(job.guard, 0)
    except ChildProcessError:
        pass
    job.guard = None


def prepare_the_run(tool_pid, guard_pipe):
    """The step COMMAND takes between fork and exec: the default signals, an
    empty mask (J1), and the death signal or its pid to the guard (J8).
    Returns the function Popen runs there."""
    def setup():
        for number in DEFAULT_SIGNALS:
            signal.signal(number, signal.SIG_DFL)
        signal.pthread_sigmask(signal.SIG_SETMASK, [])
        set_death_signal()
        if guard_pipe >= 0:
            os.write(guard_pipe, b"%d\n" % os.getpid())
        if os.getppid() != tool_pid:
            os._exit(KILL_EXIT)
    return setup


def environment_of_the_run():
    """This tool's environment less the variable of the rows' FIFO, so a
    nested run does not take the deadline of an outer one."""
    env = dict(os.environ)
    env.pop(NOW_FIFO_VARIABLE, None)
    return env


def noop(_number, _frame):
    """The handler that makes Python write a signal to the wakeup pipe."""


def watch_signals(job):
    """Open the pipe the signals arrive through, and the FIFO of the rows."""
    job.wake_read, wake_write = os.pipe()
    os.set_blocking(job.wake_read, False)
    os.set_blocking(wake_write, False)
    signal.set_wakeup_fd(wake_write, warn_on_full_buffer=False)
    for number in CUT_SIGNALS + (signal.SIGCHLD,):
        signal.signal(number, noop)
    named = os.environ.get(NOW_FIFO_VARIABLE)
    if named:
        job.fifo = os.open(named, os.O_RDWR | os.O_NONBLOCK)


def start_run(job):
    """Start COMMAND in a process group of its own (J1, J8).

    Returns an exit status when it cannot be started (126 or 127), else None."""
    start_the_guard(job)
    watch_signals(job)
    job.gets_orphans = become_subreaper()
    try:
        job.proc = subprocess.Popen(
            job.argv, env=environment_of_the_run(), process_group=0,
            preexec_fn=prepare_the_run(os.getpid(), job.guard_pipe))
    except FileNotFoundError as err:
        sys.stderr.write("job_cut: %s: %s\n" % (job.argv[0], err.strerror))
        return NOT_FOUND_EXIT
    except PermissionError as err:
        sys.stderr.write("job_cut: %s: %s\n" % (job.argv[0], err.strerror))
        return CANNOT_RUN_EXIT
    return None


def drain(fd):
    """The bytes waiting on a non-blocking descriptor."""
    data = b""
    while True:
        try:
            chunk = os.read(fd, READ_CHUNK)
        except BlockingIOError:
            return data
        if not chunk:
            return data
        data += chunk


def wait_for_end_or_deadline(job, seconds, watch_cut=True):
    """Wait up to @seconds for the run to end; returns ENDED, DEADLINE, NOW
    (a byte on the rows' FIFO) or SIGNALLED (a termination signal to this
    tool).  With watch_cut false, only the end and the deadline count: the
    grace is waited out once the cut has been made.

    One select on the wakeup pipe and the FIFO with the time left as its
    timeout (J7): the end of COMMAND is a SIGCHLD, so nothing is polled."""
    end = deadline_in(seconds)
    while True:
        if job.proc.poll() is not None:
            return ENDED
        left = seconds_until(end)
        if left <= 0:
            return DEADLINE
        now_asked, numbers = wait_on_the_pipes(job, left)
        if now_asked and watch_cut:
            return NOW
        if watch_cut and any(number in CUT_SIGNALS for number in numbers):
            return SIGNALLED


def deadline_in(seconds):
    """The time, on the monotonic clock, @seconds from now."""
    return time.monotonic() + seconds


def seconds_until(end):
    """The seconds left until @end on the monotonic clock (negative when it
    has passed)."""
    return end - time.monotonic()


def wait_on_the_pipes(job, seconds):
    """The one wait of this tool (J7): at most @seconds on the wakeup pipe and
    the rows' FIFO.  Returns (a byte came on the FIFO, the signal numbers that
    came on the wakeup pipe); both are drained."""
    watched = [job.wake_read] + ([job.fifo] if job.fifo >= 0 else [])
    ready, _w, _x = select.select(watched, [], [], seconds)
    now_asked = job.fifo in ready
    if now_asked:
        drain(job.fifo)
    numbers = drain(job.wake_read) if job.wake_read in ready else b""
    return now_asked, numbers


def remember_the_run(job):
    """Note every process of the run, and when each started, before the cut.

    COMMAND may end inside its grace and leave a child in a group of its own;
    where that child goes to another parent, only this note leads to it.  A
    process table that cannot be read costs the note and never the cut."""
    try:
        job.seen_at_cut = {pid: procinfo.started_at(pid) for pid in run_pids(job)}
    except (OSError, subprocess.SubprocessError) as err:
        sys.stderr.write("job_cut: the run could not be listed before the cut: %s\n" % err)


def recall_the_run(job):
    """Count what remember_the_run noted as the run, less a number that is
    another process now: that one is somebody else's and is left alone."""
    job.known.update(pid for pid, start in job.seen_at_cut.items()
                     if start is not None and procinfo.started_at(pid) == start)


def cut_the_run(job, how):
    """Send the cut to COMMAND's pid and to nothing else (J2).

    @how says what ended the wait, kept for the report."""
    job.cut_by = how
    try:
        os.kill(job.proc.pid, job.cut_signal)
    except ProcessLookupError:
        pass


def read_signal_sets(pid):
    """{"name", "state", "SigBlk", "SigIgn", "SigCgt"} of one process from
    /proc, or None where /proc is missing or the process is gone (SP5: the
    process table module reads no signal sets, so they are read here)."""
    try:
        with open(PROC_STATUS % pid, encoding="utf-8", errors="replace") as fh:
            lines = fh.read().splitlines()
    except OSError:
        return None
    found = {}
    for line in lines:
        key, _sep, value = line.partition(":")
        if key in SIGNAL_SETS or key in ("Name", "State"):
            found[key] = value.strip()
    return {"name": found.get("Name"), "state": found.get("State"),
            **{key: found.get(key) for key in SIGNAL_SETS}}


def run_pids(job):
    """Every process of the run that has not ended, a parent before its
    children: the descendants of this tool less its guard, then what is known
    to be of the run or is still in COMMAND's group although its parent has
    ended, with the descendants of each."""
    found = [pid for pid in procinfo.descendants(os.getpid()) if pid != job.guard]
    known = job.known | {job.proc.pid} | set(
        procinfo.group_members_in_session(job.proc.pid, job.session))
    for pid in sorted(known.difference(found)):
        if pid in found:
            continue
        if procinfo.run_state(pid) in (procinfo.GONE, procinfo.ZOMBIE):
            job.known.discard(pid)
            continue
        found.append(pid)
        found += [below for below in procinfo.descendants(pid) if below not in found]
    return found


def report_the_stuck_run(job):
    """Name what did not end, before it is killed (J5).

    Every process of the run gets an entry with its signal sets; SIGUSR1 then
    goes to each, and the run has STACK_DUMP_WAIT_S seconds to write the
    stacks its processes registered a dump of.  The entries go to the report
    and a line each to the log."""
    entries = []
    for pid in run_pids(job):
        sets = read_signal_sets(pid)
        entry = {"pid": pid}
        entry.update(sets if sets else {"note": SETS_UNREADABLE})
        entries.append(entry)
        sys.stderr.write("job_cut: still running: %s\n" % json.dumps(entry))
    # A process with no answer to the signal ends on it and leaves its children
    # with another parent: they stay known.
    job.known.update(entry["pid"] for entry in entries)
    for entry in entries:
        try:
            os.kill(entry["pid"], signal.SIGUSR1)
        except OSError:
            pass
    wait_for_end_or_deadline(job, STACK_DUMP_WAIT_S, watch_cut=False)
    job.stuck = entries


def reap_children():
    """Reap every child of this tool that has ended; the orphans a subreaper
    was given are among them."""
    while True:
        try:
            pid, _status = os.waitpid(-1, os.WNOHANG)
        except ChildProcessError:
            return
        if pid == 0:
            return


def report_refused_end(job, refusal, left):
    """The owner refused to end a process of the job: keep what was still there
    as unkilled and say why, so the run's report shows a leak and the tool
    ends normally instead of crashing."""
    job.unkilled = left
    sys.stderr.write("job_cut: refused to end a process: %s; still there: %s\n"
                     % (refusal, left))


def signal_of_the_run(job, pids, number):
    """Send @number to each of @pids, processes of the run, through the owner.

    One that belongs to another user (a command run by sudo) takes no signal
    of ours: it stays among what is left and the report names it."""
    for pid in pids:
        try:
            procinfo.end_pid(pid, why="a process of the cut job",
                             vouched=job.known, sig=number)
        except PermissionError:
            continue


def stop_the_run(job):
    """Stop every process of the run, again until a walk finds none that was
    not stopped, at most STOP_WALKS times; returns them, a parent before its
    children.

    Without this a process that is killed leaves the children it had just
    started with another parent, and where there is no subreaper nothing
    leads to them any more: they would outlive the job."""
    stopped = []
    for _walk in range(STOP_WALKS):
        new = [pid for pid in run_pids(job) if pid not in stopped]
        if not new:
            break
        job.known.update(new)
        signal_of_the_run(job, new, signal.SIGSTOP)
        stopped += new
    return stopped


def kill_the_group(job):
    """End the whole run: stop all of it, kill every process of it, the
    children before their parents, and its group, again and again until none
    is left, and reap them (SP4).

    A group kill alone does not reach what an owner started in a group of its
    own, and a grandchild of those has no death signal.  The whole kill ends
    after KILL_BOUND_S at most, so the tool never waits for a process that
    cannot be ended, and the pids that were still there are kept for the
    report (job.unkilled)."""
    end = deadline_in(KILL_BOUND_S)
    left = []
    while True:
        try:
            left = stop_the_run(job)
            signal_of_the_run(job, reversed(left), signal.SIGKILL)
            procinfo.end_group(
                job.proc.pid, why="the cut job's group",
                vouched=procinfo.group_members_in_session(job.proc.pid, job.session))
        except procinfo.RefusedEnd as refusal:
            report_refused_end(job, refusal, left)
            return
        reap_children()
        if not left:
            return
        remaining = seconds_until(end)
        if remaining <= 0:
            job.unkilled = left
            sys.stderr.write("job_cut: still there after the kill: %s\n" % left)
            return
        wait_on_the_pipes(job, min(remaining, KILL_ROUND_WAIT_S))


def exit_status_of(returncode):
    """COMMAND's status as a shell exit code: its own, or 128 plus the signal
    that ended it."""
    if returncode < 0:
        return SIGNAL_EXIT_BASE - returncode
    return returncode


def write_report(path, job, deadline_s, status):
    """Write how the run ended (SP3): what the gate reads to tell a cut from
    a command that died of a signal of its own."""
    if not path:
        return
    killed = job.stuck is not None
    report = {"cut": job.cut_by is not None, "killed": killed,
              "cut_by": job.cut_by, "deadline_s": deadline_s,
              "elapsed_s": round(time.monotonic() - job.started, 2),
              "exit": status,
              "command_exit": job.proc.returncode if job.proc else None,
              "command": job.argv}
    if killed:
        report["stuck"] = job.stuck
    if job.unkilled:
        report["unkilled"] = job.unkilled
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(report, fh, indent=1, sort_keys=True)
        fh.write("\n")


def run_and_cut(job, deadline_s, grace_s):
    """Run COMMAND until it ends or is cut; returns the exit status (J4)."""
    failed = start_run(job)
    if failed is not None:
        return failed
    first = wait_for_end_or_deadline(job, deadline_s)
    if first == ENDED:
        return exit_status_of(job.proc.returncode)
    if not job.gets_orphans:
        remember_the_run(job)
    cut_the_run(job, first)
    last = wait_for_end_or_deadline(job, grace_s, watch_cut=False)
    recall_the_run(job)
    if last == ENDED:
        return CUT_EXIT
    report_the_stuck_run(job)
    return KILL_EXIT


def cut_signal_of(name):
    """The signal a cut sends: INT (pytest writes its junit) or KILL."""
    return signal.SIGKILL if name == "KILL" else signal.SIGINT


def run_the_job(options, argv):
    """The whole of one run: start, wait, cut, kill what is left, report.

    A failure of this tool ends the run before it exits 125 (J8)."""
    job = Job(argv, cut_signal_of(options.signal))
    status = TOOL_FAILED_EXIT
    try:
        status = run_and_cut(job, options.after, options.grace)
    except BaseException as err:
        sys.stderr.write("job_cut: failed: %r\n" % (err,))
        status = TOOL_FAILED_EXIT
    finally:
        if job.proc is not None:
            kill_the_group(job)
        release_the_guard(job)
    try:
        write_report(options.report, job, options.after, status)
    except OSError as err:
        sys.stderr.write("job_cut: cannot write the report: %s\n" % err)
        status = TOOL_FAILED_EXIT
    return status


def duration_argument(text):
    """argparse type of --after (a positive duration)."""
    try:
        return parse_duration(text)
    except ValueError as err:
        raise argparse.ArgumentTypeError(str(err))


def grace_argument(text):
    """argparse type of --grace (a duration, zero allowed)."""
    try:
        return parse_duration(text, allow_zero=True)
    except ValueError as err:
        raise argparse.ArgumentTypeError(str(err))


def split_command(argv):
    """(the tool's own words, COMMAND) around the first `--`."""
    if "--" not in argv:
        return argv, []
    index = argv.index("--")
    return argv[:index], argv[index + 1:]


def main(argv):
    """The command line of the tool; see the header."""
    parser = argparse.ArgumentParser(
        prog="job_cut.py", usage="job_cut.py --after DURATION [--grace S] "
        "[--signal INT|KILL] [--report FILE] -- COMMAND...")
    parser.add_argument("--after", type=duration_argument, required=True)
    parser.add_argument("--grace", type=grace_argument, default=DEFAULT_GRACE_S)
    parser.add_argument("--signal", choices=("INT", "KILL"), default="INT")
    parser.add_argument("--report")
    own, command = split_command(argv)
    options = parser.parse_args(own)
    if not command:
        parser.error("no COMMAND after --")
    return run_the_job(options, command)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
