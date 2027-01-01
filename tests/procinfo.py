"""What the process table says about the editor's children, on any Unix.

The debugger tests ask the same few questions of the process table: which
of the editor's direct children is the debugger it started, how much CPU a
process has used, whether a process is running, a zombie or gone, and what
its command line is.  Linux answers them from /proc; systems without /proc
(macOS, the BSDs) answer them from ps(1).

The same on both: the set of direct children, the run state letter (R, S,
Z, ...; GONE once reaped), CPU time in clock ticks, and that an ended or
zombie child is never reported as running.  Different: ps(1) prints a
command line with its words joined by blanks, so without /proc a word that
holds a blank is taken as two words.

Whether a child is "the program P" is decided in one place, Program.runs,
by the file P is (see program()), never by a name a test computed.
command_run keeps the name a child runs under for reports only.
"""
import ctypes
import os
import re
import select
import shlex
import shutil
import signal
import stat
import subprocess
import sys

PROC_ROOT = "/proc"

# The system the tests run on: the one place a platform name is read.
# IS_LINUX and IS_MACOS are the real system.  MACOS also answers true on any
# system when XWPE_TEST_OS=macos, so a row that depends on macOS (the name of
# a locale, say) can be exercised on Linux; no key and no process is ever
# treated differently because of it.
IS_LINUX = sys.platform.startswith("linux")
IS_MACOS = sys.platform == "darwin"
MACOS = IS_MACOS or os.environ.get("XWPE_TEST_OS") == "macos"

GONE = "gone"           # run state of a process no longer in the table
ZOMBIE = "Z"             # run state of a child that ended but is not reaped
RUNNING = "R"            # run state of a process on a CPU or ready for one

# The interpreter path a "#!" line names is at most this many words before
# the script's own path on the command line: the interpreter and one option.
SHEBANG_MAX_WORDS = 2
FALLBACK_EXECVP_PATH = "/usr/bin:/bin"


def _system_default_path():
    """What execvp searches when the environment has no PATH at all: the
    system's default path where it says (confstr CS_PATH), else the usual
    one."""
    try:
        found = os.confstr("CS_PATH")
    except (AttributeError, ValueError, OSError):
        found = None
    return found or FALLBACK_EXECVP_PATH


EXECVP_DEFAULT_PATH = _system_default_path()
SECONDS_PER_MINUTE = 60
SECONDS_PER_HOUR = 3600
HOURS_PER_DAY = 24


def _build_config_h():
    """The config.h of the build the tests run: the one beside the editor
    binary (WPE_BIN, or ../wpe).  None for an installed binary (autopkgtest),
    which has no build folder."""
    binary = os.environ.get("WPE_BIN") or os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "wpe")
    path = os.path.join(os.path.dirname(os.path.abspath(binary)), "config.h")
    return path if os.path.isfile(path) else None


def build_has(name):
    """Whether the build has the system fact @name (a WPE_HAS_* or
    WPE_REGEX_* line of config.h, the words configure's summary prints).

    True when the fact is on, False when configure found it missing, None
    when there is no config.h beside the binary: the caller then runs the
    row instead of skipping it.  A name config.h does not define is a
    misspelling and raises, never a silent False."""
    path = _build_config_h()
    if path is None:
        return None
    with open(path) as fh:
        for line in fh:
            words = line.split(None, 2)
            if len(words) >= 2 and words[0] == "#define" and words[1] == name:
                value = words[2].strip() if len(words) > 2 else "1"
                return value not in ("0", "")
    raise KeyError("config.h defines no %s" % name)


def parent_death_signal():
    """Whether the system ends a child when its parent dies (prctl on Linux,
    procctl on FreeBSD): the fact the editor was built with, or, with no
    build folder, what those two systems are known to have."""
    built = build_has("WPE_HAS_PARENT_DEATH_SIGNAL")
    if built is not None:
        return built
    return sys.platform.startswith(("linux", "freebsd"))


def path_as_seen_by(pid, path):
    """A name of @path in the mounts of the process @pid, that this process
    can open.  Linux only: a row that has mounts of its own is there."""
    return "%s/%d/root%s" % (PROC_ROOT, pid, path)


def has_procfs():
    """True where /proc describes processes the Linux way, i.e. on Linux;
    elsewhere the answers come from ps(1).  NetBSD mounts a /proc with a
    Linux-like stat file, but its command name for a "#!" script is the
    interpreter's and its status file has no signal masks."""
    return (sys.platform.startswith("linux")
            and os.path.exists(os.path.join(PROC_ROOT, "self", "stat")))


def seen_by(pid, path):
    """The name under which the absolute @path as process @pid sees it is opened from here: a mount of a
    namespace of its own is visible no other way.  Linux only."""
    return os.path.join(PROC_ROOT, str(pid), "root") + path


def _proc_stat_fields(pid):
    """The fields of /proc/<pid>/stat after the command name, starting with
    the run state, or None once the process is gone.  The name is skipped
    by its closing parenthesis, so a name with blanks does not shift them."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "stat")) as f:
            stat = f.read()
    except OSError:
        return None
    return stat[stat.rfind(")") + 2:].split()


def _proc_comm(pid):
    """The command name the kernel keeps for pid in /proc (what Linux ps
    prints as comm), or None once the process is gone."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "stat")) as f:
            stat = f.read()
    except OSError:
        return None
    return stat[stat.find("(") + 1:stat.rfind(")")]


def _ps_run(argv):
    """Run one ps(1) command line and return the finished process, with the pid
    it had: the one place this file starts ps."""
    with subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True) as asked:
        try:
            out, err = asked.communicate(timeout=TOOL_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            asked.kill()
            raise
    result = subprocess.CompletedProcess(argv, asked.returncode, out, err)
    result.pid = asked.pid
    return result


def _ps_field(pid, field, *options):
    """One ps(1) column for pid, stripped, or None once pid is gone."""
    argv = ["ps"] + list(options) + ["-p", str(pid), "-o", field + "="]
    result = _ps_run(argv)
    if result.returncode != 0:
        return None
    return result.stdout.strip()


def run_state(pid):
    """The single-letter run state of pid (R, S, D, T, I, Z, ...), or GONE.

    A test needs it to tell a process that still runs from one that ended:
    a zombie (ZOMBIE) has ended although it is still listed."""
    if has_procfs():
        fields = _proc_stat_fields(pid)
        if fields is None:
            return GONE
        return fields[0]
    state = _ps_field(pid, "state")
    if not state:
        return GONE
    return state[:1]


def has_library_mapped(pid, name):
    """True when a file whose path holds @name is in the address space of pid,
    False when none is, None where the system does not say (only /proc does)
    or pid is gone.

    A test that preloads a library needs it: a loader that does not find the
    library only says so and runs the program without it."""
    if not has_procfs():
        return None
    try:
        with open("%s/%d/maps" % (PROC_ROOT, pid)) as maps:
            return name in maps.read()
    except OSError:
        return None


def resident_kb(pid):
    """The resident memory of pid in kB, or None once pid is gone.

    A test needs it to say how much memory the editor holds after a big
    change: ps(1) gives the same figure the kernel keeps for it."""
    text = _ps_field(pid, "rss")
    if not text:
        return None
    return int(text)


class MacUsage(ctypes.Structure):
    """struct rusage_info_v0 of macOS's <sys/resource.h>, sizes in bytes."""
    _fields_ = [("uuid", ctypes.c_uint8 * 16)] + [
        (name, ctypes.c_uint64) for name in (
            "user_time", "system_time", "package_idle_wakeups", "interrupt_wakeups", "pageins",
            "wired_size", "resident_size", "phys_footprint", "start_abstime", "exit_abstime")]


MAC_USAGE_V0 = 0            # RUSAGE_INFO_V0: the flavor that fills a MacUsage


def _mac_footprint_kb(pid):
    """The physical footprint of @pid in kB as macOS keeps it, or None once it is gone."""
    usage = MacUsage()
    if ctypes.CDLL(None).proc_pid_rusage(ctypes.c_int(pid), ctypes.c_int(MAC_USAGE_V0), ctypes.byref(usage)) != 0:
        return None
    return usage.phys_footprint // 1024


# FreeBSD's allocator keeps freed pages for some ten seconds, and their
# addresses for good, and OpenBSD's keeps some large blocks for the next ones.
# A program that is weighed with held_kb is started with this, so what it frees
# goes back at once; other allocators do not read the variables.
GIVES_BACK_AT_ONCE = {"MALLOC_CONF": "dirty_decay_ms:0,muzzy_decay_ms:0,retain:false", "MALLOC_OPTIONS": "<<<<<<<"}


def held_kb(pid):
    """The memory pid holds for itself in kB, or None once pid is gone.

    A test needs it to say what the editor still holds after it gave memory
    back.  The resident size says that on Linux and the BSDs, for a program
    started with GIVES_BACK_AT_ONCE in its environment.  macOS leaves the
    pages of a freed block resident until something else wants them, so there
    the footprint is asked, the figure its Activity Monitor calls Memory."""
    if IS_MACOS:
        return _mac_footprint_kb(pid)
    return resident_kb(pid)


def peak_resident_kb(pid):
    """The most resident memory pid ever had, in kB, or None where the system does not say (only /proc does) or pid is
    gone.

    A test needs it to say what a command took for a moment and gave back: resident_kb no longer shows it."""
    if not has_procfs():
        return None
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "status")) as f:
            return next((int(line.split()[1]) for line in f if line.startswith("VmHWM:")), None)
    except OSError:
        return None


def reads_of(pid):
    """How many times pid has asked the system to read, or None where the system does not say (only /proc does) or pid
    is gone.  A test counts them to say how a long input was taken in."""
    if not has_procfs():
        return None
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "io")) as f:
            return next((int(line.split()[1]) for line in f if line.startswith("syscr:")), None)
    except OSError:
        return None


START_FIELD = 19       # the start time's index among the fields _proc_stat_fields returns


def start_ticks(pid):
    """When pid started, in clock ticks after boot, as text, or None where /proc does not say (not
    Linux, or the process is gone).

    It tells one process from another that has the same number, as a process inside a process
    namespace of its own sees one: a sandbox's first process is 1 there."""
    if not has_procfs():
        return None
    fields = _proc_stat_fields(pid)
    if fields is None or len(fields) <= START_FIELD:
        return None
    return fields[START_FIELD]


def started_at(pid):
    """When pid started, as text to compare with a later answer for the same number: the kernel's
    ticks, or the second ps(1) prints where there is no /proc.  None or empty when it is gone."""
    return start_ticks(pid) or _ps_field(pid, "lstart")


TIMER_TICKS = re.compile(r"^ticks:\s*(\d+)$", re.M)   # a timerfd's fdinfo line


def timer_expirations(pid, descriptor):
    """How many times the timer @descriptor of pid expired since its owner
    last read it, from the kernel's own record (a Linux timerfd), or None
    where the system keeps no such record or the descriptor is not a timer.

    A row that stopped the editor waits on it for the editor's timer to
    have expired, an event and not a time."""
    if not has_procfs():
        return None
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "fdinfo", str(descriptor))) as f:
            found = TIMER_TICKS.search(f.read())
    except OSError:
        return None
    if found is None:
        return None
    return int(found.group(1))


PROC_STAT_PGRP = 2      # index of the process group in _proc_stat_fields


def _group_states_from_proc(pgid):
    """The run state letters of the members of group pgid, read from /proc."""
    states = []
    for entry in os.listdir(PROC_ROOT):
        if not entry.isdigit():
            continue
        fields = _proc_stat_fields(int(entry))
        if fields is not None and int(fields[PROC_STAT_PGRP]) == pgid:
            states.append(fields[0])
    return states


def _group_states_from_ps(pgid):
    """The run state letters of the members of group pgid, read from ps(1):
    one row of "pgid state" per process of the system."""
    argv = ["ps", "-A", "-o", "pgid=", "-o", "state="]
    result = _ps_run(argv)
    if result.returncode != 0:
        # An empty list would say "the group has no member", which a row reads
        # as "it ended": a ps that failed must stop the row, not pass it.
        raise RuntimeError("%s failed with status %d: %s"
                           % (" ".join(argv), result.returncode, result.stderr.strip()))
    states = []
    for line in result.stdout.splitlines():
        words = line.split()
        if len(words) >= 2 and words[0].isdigit() and int(words[0]) == pgid:
            states.append(words[1][:1])
    return states


def group_member_states(pgid):
    """The run state letter (R, S, Z, ...) of every process in group pgid; an
    empty list once the group has no member.

    A test needs the states, not only whether the group exists: a member that
    ended and waits to be collected (a zombie) is still in the group, and
    killpg(pgid, 0) finds it, so it cannot tell a running group from an ended
    one.  /proc where it describes processes the Linux way, ps(1) elsewhere."""
    if has_procfs():
        return _group_states_from_proc(pgid)
    return _group_states_from_ps(pgid)


def _ticks_from_ps_time(text):
    """Clock ticks in a ps(1) cumulative CPU time: [[dd-]hh:]mm:ss[.cc]."""
    days = 0
    if "-" in text:
        day_text, text = text.split("-", 1)
        days = int(day_text)
    parts = text.split(":")
    hours = days * HOURS_PER_DAY
    if len(parts) == 3:
        hours += int(parts[0])
        parts = parts[1:]
    seconds = (hours * SECONDS_PER_HOUR + int(parts[0]) * SECONDS_PER_MINUTE
               + float(parts[1]))
    return int(seconds * os.sysconf("SC_CLK_TCK"))


def cpu_ticks(pid):
    """User plus system CPU time of pid in clock ticks, or None once it is
    gone.

    A test samples it twice around a wait to show the editor sat idle
    instead of spinning in a busy loop."""
    if has_procfs():
        fields = _proc_stat_fields(pid)
        if fields is None:
            return None
        return int(fields[11]) + int(fields[12])
    text = _ps_field(pid, "time")
    if not text:
        return None
    try:
        return _ticks_from_ps_time(text)
    except ValueError:
        return None


def reads_made(pid):
    """How many read calls pid has made since it began, or None once it is
    gone or where the system keeps no such count (only Linux does).

    A test samples it twice around a wait to show the editor does not read
    one descriptor in a loop, also on a loaded machine, where such a loop
    gets little CPU time."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "io")) as f:
            for line in f:
                name, _, value = line.partition(":")
                if name == "syscr":
                    return int(value)
    except OSError:
        return None
    return None


def sleeps_begun(pid):
    """How often pid has gone to sleep since it began, or None once it is gone or where there is no /proc.

    A test samples it twice to show that a process at rest stays asleep: one that looks again and again wakes too
    shortly to show in its processor time."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "status")) as f:
            for line in f:
                name, _, value = line.partition(":")
                if name == "voluntary_ctxt_switches":
                    return int(value)
    except OSError:
        return None
    return None


def choose_next_pid(number):
    """Make @number the number the next process of this process namespace gets (Linux, as the root of a namespace of its
    own: a row that needs a number used again, with no waiting for the system to wrap around).  Return True when it was set."""
    try:
        with open(os.path.join(PROC_ROOT, "sys", "kernel", "ns_last_pid"), "w") as f:
            f.write(str(number - 1))
    except OSError:
        return False
    return True


PROC_STAT_FLAGS = 6     # index of the kernel's flags word in _proc_stat_fields
PF_EXITING = 0x4        # include/linux/sched.h: the process is inside its exit
PENDING_LINES = ("SigPnd:", "ShdPnd:")   # signals sent and not taken yet: the thread's, the process's


def death_under_way(pid):
    """True when pid has been killed and the kernel is still taking it down.

    Its SIGKILL waits for a system call that cannot be broken off, or it is
    already inside its exit (the first process of a sandbox whose file system
    is written out to a busy disk).  Nothing can be asked of it any more and
    it will be gone.  False where the system does not show it (Linux only)."""
    fields = _proc_stat_fields(pid)
    if fields is None or fields[0] == ZOMBIE:
        return False
    if int(fields[PROC_STAT_FLAGS]) & PF_EXITING:
        return True
    kill_bit = 1 << (signal.SIGKILL - 1)
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "status")) as f:
            return any(int(line.split()[1], 16) & kill_bit
                       for line in f if line.startswith(PENDING_LINES))
    except OSError:
        return False


def thread_blocked_mask(pid, name):
    """The signals blocked in the thread of pid called @name, as the number
    whose bit n - 1 is signal n, or None when the process has no such thread
    (or the system shows no thread masks: Linux only)."""
    if not has_procfs():
        return None
    base = os.path.join(PROC_ROOT, str(pid), "task")
    try:
        tids = os.listdir(base)
    except OSError:
        return None
    for tid in tids:
        try:
            with open(os.path.join(base, tid, "comm")) as f:
                if f.read().strip() != name:
                    continue
            with open(os.path.join(base, tid, "status")) as f:
                for line in f:
                    if line.startswith("SigBlk:"):
                        return int(line.split(":", 1)[1].strip(), 16)
        except OSError:
            continue
    return None


def carries_word(pid, word):
    """Does pid, a process the row started, have the whole entry @word
    ("NAME=value") in its environment?  Only yes or no is given back, never
    what else is there.  False once it is gone, and on a system without
    /proc, where no such row runs."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "environ"), "rb") as f:
            return word.encode() in f.read().split(b"\0")
    except OSError:
        return False


def command_line(pid):
    """The command line of pid, its words joined by blanks, or None once it
    is gone.

    A test needs it to know a PID it recorded still belongs to the process
    it started (its command line names the test's own directory) and was
    not reused by another."""
    if has_procfs():
        try:
            with open(os.path.join(PROC_ROOT, str(pid), "cmdline"), "rb") as f:
                raw = f.read()
        except OSError:
            return None
        return raw.replace(b"\0", b" ").decode("utf-8", "surrogateescape")
    return _ps_field(pid, "args", "-ww")


def _shebang_words(path):
    """The interpreter and option a "#!" file names, as words; [] for a
    file that is not a script or cannot be read."""
    try:
        with open(path, "rb") as f:
            first = f.readline()
    except OSError:
        return []
    if not first.startswith(b"#!"):
        return []
    return first[2:].decode("utf-8", "replace").strip().split(None, 1)


def command_run(pid):
    """The name pid runs under, or None once it is gone; for a report of
    what a process is, never for deciding that it is a program (Program.runs
    decides that).

    On Linux it is the kernel's command name, cut to its first 15
    characters.  Without /proc it is the base name of argv[0], not cut."""
    if has_procfs():
        return _proc_comm(pid)
    words = (command_line(pid) or "").split()
    return os.path.basename(words[0]) if words else None


def descendants(ppid):
    """PIDs of every child of ppid, of its children, and so on, that have
    not ended.

    A test needs it to see a debugger's whole tree (the debugger, the
    program it launched, what that started) and to check, once a session is
    over, that none of it is left behind.

    On Linux the walk reads only the kernel's children lists of the
    processes of the tree (and the stat of each child), so its cost follows
    the size of the tree and not the number of processes of the host: a call
    of the test door's owner went from 70 ms to a few.  The kernel says the
    list may lack a child that is being forked or ended at that instant; a
    caller that must see every child asks again until the answer is empty
    (the owner's sweep does).  Where the lists are not there the process
    table is read once for the whole walk."""
    if has_procfs():
        try:
            return _proc_descendants(ppid)
        except OSError:
            pass
    children = _children_by_parent(process_table())
    found = []
    pending = [ppid]
    while pending:
        for pid, state in children.get(pending.pop(), []):
            if state in (GONE, ZOMBIE):
                continue
            found.append(pid)
            pending.append(pid)
    return found


def _proc_children_of(pid):
    """The pids in the children list of every thread of @pid (the kernel's
    own record of what it forked); a thread that ended meanwhile is skipped.
    Raises OSError when the kernel keeps no such lists."""
    task_dir = os.path.join(PROC_ROOT, str(pid), "task")
    children = []
    try:
        threads = os.listdir(task_dir)
    except FileNotFoundError:
        return children              # @pid ended
    for tid in threads:
        try:
            with open(os.path.join(task_dir, tid, "children")) as fh:
                children.extend(int(word) for word in fh.read().split())
        except FileNotFoundError:
            if os.path.exists(os.path.join(task_dir, tid, "stat")):
                raise                # the thread is there and has no list: the kernel keeps none
    return children


def _proc_descendants(ppid):
    """descendants() from the kernel's children lists (Linux)."""
    found = []
    pending = [ppid]
    while pending:
        for pid in _proc_children_of(pending.pop()):
            fields = _proc_stat_fields(pid)
            if fields is None or fields[0] in (GONE, ZOMBIE):
                continue
            found.append(pid)
            pending.append(pid)
    return found


def process_table():
    """{pid: (ppid, run state)} of every process, read once.

    A caller that has to look at many processes (the walk of a tree, the
    kill of a run) reads it once instead of asking per process."""
    if has_procfs():
        return _proc_process_table()
    return {pid: (ppid, state[:1])
            for pid, ppid, state, _comm in _ps_table_rows()}


def _proc_process_table():
    """The process table, read from /proc: one stat file per process."""
    table = {}
    for entry in os.listdir(PROC_ROOT):
        if not entry.isdigit():
            continue
        fields = _proc_stat_fields(int(entry))
        if fields is not None:
            table[int(entry)] = (int(fields[1]), fields[0])
    return table


def _children_by_parent(table):
    """{ppid: [(pid, state), ...]} from a process table."""
    children = {}
    for pid, (parent, state) in table.items():
        children.setdefault(parent, []).append((pid, state))
    return children


def _ps_table_rows():
    """Every row of the process table as ps(1) prints it: a list of
    (pid, ppid, state, comm) with the pids as integers; [] when ps fails.

    The ps that is asked is a child of this process and lists itself; it has
    ended when its answer is read, so it is left out.  With it in the table a
    caller that waits until it has no descendant left waits for ever."""
    # One -o a column: FreeBSD's ps takes everything after "pid=" up to the end of
    # the word as that column's heading, so a comma list gives it one column only.
    asked = _ps_run(["ps", "-A", "-o", "pid=", "-o", "ppid=", "-o", "state=",
                     "-o", "comm="])
    rows = []
    for line in asked.stdout.splitlines():
        parts = line.split(None, 3)
        if len(parts) == 4 and parts[0].isdigit() and parts[1].isdigit() \
                and int(parts[0]) != asked.pid:
            rows.append((int(parts[0]), int(parts[1]), parts[2], parts[3]))
    return rows


def _first_word(text):
    """The first blank-separated word of text, or '' for None or blank."""
    words = (text or "").split(None, 1)
    return words[0] if words else ""


# ------------------------------------------------------ program identity

# What a test asks of the process table is "is this child the program P the
# editor would have started", and P is a file: the one the editor's execvp
# reaches on the PATH the editor was started with.  Program holds that file;
# ChildFacts holds what the process table says about one child.  The two
# meet in Program.verdict, the only place the question is decided, so the
# program asked for and the process reported cannot be named two ways.

SCRIPT = "script"
EXECUTABLE = "executable"
MISSING = "missing"
VERDICT_YES = "yes"
VERDICT_ENDED = "no: ended"
VERDICT_NOT_ON_PATH = "no: asked program not on PATH"
VERDICT_NO_SCRIPT = "no: script path not in argv"
VERDICT_NO_EXE = "no: exe not in the asked set"
VERDICT_NO_EITHER = "no: script path not in argv and exe not in the asked set"
NOT_ASKED = "n/a (nothing asked)"

# The options no ps(1) read of this module may carry: -E prints the
# environment of the process, which a listing must never show.
PS_FORBIDDEN_OPTIONS = ("-E",)

# A framework Python's python3 is a launcher that re-executes Python.app
# beside it, so a process running it has the app as its executable.
FRAMEWORK_PYTHON = re.compile(
    r"^(.*/Python\.framework/Versions/[^/]+)/bin/[^/]+$")
FRAMEWORK_APP_TAIL = "/Resources/Python.app/Contents/MacOS/Python"
# A shell wrapper that execs the real program (pkgsrc's python3): the word
# after "exec" names the program a process running it ends up as.
WRAPPER_SHELLS = ("sh", "bash", "dash", "ksh")
WRAPPER_EXEC = re.compile(r'^\s*exec\s+"?([^\s"$`]+)"?(?:\s|$)', re.MULTILINE)
DELETED_SUFFIX = " (deleted)"
TESTS_DIR = os.path.dirname(os.path.abspath(__file__))


def _is_script(path):
    """True when the file at @path starts with "#!"."""
    try:
        with open(path, "rb") as f:
            return f.read(2) == b"#!"
    except OSError:
        return False


def _which_real(word, path):
    """The real path of what execvp reaches for @word on @path, or None."""
    found = shutil.which(word, path=path)
    return os.path.realpath(found) if found else None


def _require_absolute_path(path):
    """Refuse a PATH with a relative or empty entry: such an entry means a
    different folder for every process, so the file the editor would have
    run cannot be named from outside it."""
    for entry in path.split(os.pathsep):
        if not os.path.isabs(entry):
            raise ValueError(
                "PATH entry %r is not absolute; a program asked for on it "
                "cannot be told from another of the same name" % entry)


def _framework_executables(real):
    """The paths a process running the framework Python at @real may have as
    its executable: the launcher itself and the Python.app it re-executes."""
    match = FRAMEWORK_PYTHON.match(real)
    if match is None:
        return set()
    return {match.group(1) + FRAMEWORK_APP_TAIL}


def _wrapper_targets(file, path):
    """The real paths a shell wrapper at @file execs, or an empty set when
    @file is not a wrapper of the system (a script under tests/ is a stub,
    known by its own path) or the word after exec is not a plain path."""
    words = _shebang_words(file)
    if not words or os.path.basename(words[0]) not in WRAPPER_SHELLS:
        return set()
    real = os.path.realpath(file)
    if real.startswith(TESTS_DIR + os.sep):
        return set()
    try:
        with open(file, "r", errors="replace") as f:
            text = f.read()
    except OSError:
        return set()
    targets = set()
    for word in WRAPPER_EXEC.findall(text):
        found = _wrapper_word_path(word, file, path)
        if found is not None:
            targets.add(found)
    return targets


def _wrapper_word_path(word, file, path):
    """The real path an exec @word of the wrapper @file names, or None."""
    if "/" in word:
        candidate = os.path.join(os.path.dirname(os.path.realpath(file)), word)
        return os.path.realpath(candidate) if os.path.exists(candidate) else None
    return _which_real(word, path)


class Program:
    """The program P the editor would exec for the word @name, found on
    @path (the PATH the editor was started with) the way execvp finds it.

    A test asks `runs(facts)` of a child and nothing else.  The identity is
    a file, never a name string: a script is known by its own path (the
    interpreter that runs it does not matter), a binary by the executable
    its process has."""

    def __init__(self, name, path, file):
        self.name = name
        self.path = path
        self.file = file
        self.script = None
        self.executables = set()
        if file is None:
            self.kind = MISSING
        elif _is_script(file):
            self.kind = SCRIPT
            self.script = os.path.realpath(file)
            self.executables = _wrapper_targets(file, path)
        else:
            self.kind = EXECUTABLE
            real = os.path.realpath(file)
            self.executables = {real} | _framework_executables(real)

    def _exe_of(self, facts):
        """The real path of the executable of the child @facts describes:
        what the system says it is, else the path its argv[0] names (a bare
        word is looked up on this program's PATH as execvp did; a word with
        a slash that could not be resolved against the child's folder is
        unknown, never looked up against this process's folder)."""
        if facts.exe is not None:
            return facts.exe
        if facts.argv0_file is not None:
            return facts.argv0_file
        if facts.argv0_word and "/" not in facts.argv0_word:
            return _which_real(facts.argv0_word, self.path)
        return None

    def verdict(self, facts):
        """VERDICT_YES when the child @facts describes runs this program,
        else the reason it does not.  A child that ended (gone, or a zombie
        the editor has not reaped) runs nothing."""
        if facts is None or facts.state in (GONE, ZOMBIE):
            return VERDICT_ENDED
        if self.kind == MISSING:
            return VERDICT_NOT_ON_PATH
        if self.script is not None and self.script in facts.argv_files:
            return VERDICT_YES
        if self.executables and self._exe_of(facts) in self.executables:
            return VERDICT_YES
        if self.kind == SCRIPT and self.executables:
            return VERDICT_NO_EITHER
        if self.kind == SCRIPT:
            return VERDICT_NO_SCRIPT
        return VERDICT_NO_EXE

    def runs(self, facts):
        """True when the child @facts describes is this program and has not
        ended: the one way a row decides a debugger it asked for is there."""
        return self.verdict(facts) == VERDICT_YES

    def describe(self):
        """One line saying what was asked for and the file it came to, for
        the message of a row that found no such child."""
        if self.kind == MISSING:
            return "%s -> not on the editor's PATH" % self.name
        if self.kind == SCRIPT:
            return "%s -> script %s" % (self.name, self.script)
        return "%s -> exe %s" % (self.name, os.path.realpath(self.file))

    def other_executables(self):
        """The paths besides its own file a process running this program may
        have as its executable, sorted."""
        own = os.path.realpath(self.file) if self.file else None
        return sorted(self.executables - {own})


def program(name, path=None):
    """The Program the editor would exec for @name on @path (default: this
    process's PATH, which a session passes on to the editor unchanged).

    The one constructor: the lookup on PATH is made here and nowhere else.
    Raises ValueError for a PATH with a relative entry."""
    if path is None:
        path = os.environ.get("PATH", "")
    _require_absolute_path(path)
    return Program(name, path, shutil.which(name, path=path))


def program_beside(name, beside, path=None):
    """The Program @name found in the folder of the real file the editor
    finds for @beside on @path.

    The editor starts some programs not off its PATH but from the folder of
    another it found there: jdb's VM is the java beside the jdb the user has,
    so a machine with two JDKs runs the one that made the class.  When
    @beside is not on @path nothing can be told and that Program (missing)
    is returned, which says so."""
    anchor = program(beside, path)
    if anchor.file is None:
        return anchor
    return program(name, os.path.dirname(os.path.realpath(anchor.file)))


def program_from_trace(trace_path, key, path=None):
    """The Program the editor said it chose, read from its trace: the last
    line "<key> <java>" of the file @trace_path, or None when there is none.

    A value with a slash is the file the editor chose; a bare word is looked
    up on @path as execvp does.  The choice is the editor's own (which JDK
    the Scala tools run on, for one), so no test repeats the rule that made
    it."""
    try:
        with open(trace_path, errors="replace") as fh:
            lines = fh.read().splitlines()
    except (OSError, TypeError):
        return None
    prefix = key + " "
    chosen = [line[len(prefix):] for line in lines if line.startswith(prefix)]
    if not chosen:
        return None
    value = chosen[-1].strip()
    if "/" in value:
        return program(os.path.basename(value), os.path.dirname(value))
    return program(value, path)


class ChildFacts:
    """What the process table says about one child, read once: its run
    state, the real path of its executable (None when this system cannot
    say), its argument words, and the real paths of the first few that name
    an existing file (the script path of a "#!" child is among them)."""

    def __init__(self, pid, state, exe, argv, argv_files, argv0_file,
                 cwd=None):
        self.pid = pid
        self.cwd = cwd
        self.state = state
        self.exe = exe
        self.argv = argv
        self.argv_files = argv_files
        self.argv0_file = argv0_file
        self.argv0_word = argv[0] if argv else ""

    @property
    def argv0(self):
        """The base name of argv[0], for reports only."""
        return os.path.basename(self.argv0_word)

    @property
    def script(self):
        """The first of argv_files that is a "#!" file, or None: the script
        a report shows beside the executable."""
        for path in self.argv_files:
            if _is_script(path):
                return path
        return None


def _proc_argv(pid):
    """The argument words of pid from /proc, or [] when not readable."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "cmdline"), "rb") as f:
            raw = f.read()
    except OSError:
        return []
    words = raw.split(b"\0")
    if words and words[-1] == b"":
        words.pop()
    return [w.decode("utf-8", "surrogateescape") for w in words]


# What the kernels of the BSDs say of one process, as the numbers of sysctl(3): the words it was started with,
# its executable and its folder.  ps(1) gives a bare name there, and lsof(8) is not there.  The kernel hands out the
# environment by the same call; nothing here asks for it.
PID = "pid"                       # stands for the process in the numbers
KERNEL_QUESTIONS = {
    "freebsd": {"argv": (1, 14, 7, PID), "exe": (1, 14, 12, PID)},                            # CTL_KERN KERN_PROC
    "netbsd": {"argv": (1, 48, PID, 1), "exe": (1, 48, PID, 5), "cwd": (1, 48, PID, 6)},      # CTL_KERN KERN_PROC_ARGS
    "openbsd": {"cwd": (1, 78, PID)},              # CTL_KERN KERN_PROC_CWD; no path of the executable is kept
}
KERNEL_ANSWER_ROOM = 1 << 19      # the longest argument list there is (FreeBSD's ARG_MAX)


def _kernel_question(pid, what):
    """The sysctl's numbers that ask this system's kernel for @what ("argv", "exe", "cwd") of pid, or None."""
    for system, questions in KERNEL_QUESTIONS.items():
        if sys.platform.startswith(system) and what in questions:
            return tuple(pid if number == PID else number for number in questions[what])
    return None


def _sysctl(name):
    """The bytes the kernel answers for the sysctl @name (its numbers), or None when it refuses or pid is gone."""
    numbers = (ctypes.c_int * len(name))(*name)
    answer = ctypes.create_string_buffer(KERNEL_ANSWER_ROOM)
    length = ctypes.c_size_t(KERNEL_ANSWER_ROOM)
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.sysctl(numbers, ctypes.c_uint(len(name)), answer, ctypes.byref(length), None, ctypes.c_size_t(0)) != 0:
        return None
    return answer.raw[:length.value]


def _kernel_words(pid, what):
    """The words the kernel keeps of pid for @what; [] where it is not asked, or pid is gone."""
    question = _kernel_question(pid, what)
    raw = _sysctl(question) if question else None
    if not raw:
        return []
    if raw.endswith(b"\0"):
        raw = raw[:-1]
    return [word.decode("utf-8", "surrogateescape") for word in raw.split(b"\0")]


def _kernel_path(pid, what):
    """The one path the kernel keeps of pid for @what, or None when it says none."""
    words = _kernel_words(pid, what)
    return words[0] if words and os.path.isabs(words[0]) else None


def _pwdx_folder(pid):
    """The folder pwdx(1) of FreeBSD gives for pid ("<pid>:  <folder>"), or None where there is no pwdx."""
    _pid, _colon, folder = (_tool_output(["pwdx", str(pid)]) or "").rstrip("\n").partition(":")
    folder = folder.lstrip()
    return folder if os.path.isabs(folder) else None


def _argv_of(pid):
    """The argument words of pid: exact from /proc or the kernel, else ps(1)'s
    line split on blanks (a word with a blank is then two words)."""
    if has_procfs():
        return _proc_argv(pid)
    return _kernel_words(pid, "argv") or (command_line(pid) or "").split()


def _lsof_name(pid, descriptor):
    """The path lsof(8) gives for the @descriptor ("txt" the program, "cwd"
    the working folder) of pid, or None when lsof is not installed or says
    nothing absolute."""
    out = _tool_output(["lsof", "-p", str(pid), "-a", "-d", descriptor, "-Fn"])
    for line in (out or "").splitlines():
        if line.startswith("n") and os.path.isabs(line[1:]):
            return line[1:]
    return None


def _uncut_comm(pid, comm):
    """The path ps(1)'s command column @comm began, whole: NetBSD cuts the
    column at 80 characters, and the first word of the command line goes on
    with the rest of the same path."""
    first = (_argv_of(pid) or [""])[0]
    return first if first.startswith(comm) else comm


FSTAT_TEXT = "text"               # the row of fstat(1) for the file a process runs


def _text_identity(listing):
    """(mount point, inode) of the program file in @listing, what OpenBSD's fstat(1) writes of one process
    (USER CMD PID FD MOUNT INUM ...), or None.  A name with a blank shifts the row, so it is read from the word
    "text" on."""
    for line in (listing or "").splitlines():
        words = line.split()
        if FSTAT_TEXT in words[3:]:
            mount, inode = (words[words.index(FSTAT_TEXT, 3) + 1:] + ["", ""])[:2]
            if os.path.isabs(mount) and inode.isdigit():
                return mount, int(inode)
    return None


def _is_file_of(path, identity):
    """True when @path is the file @identity (mount point, inode) names."""
    try:
        st = os.stat(path)
        return (st.st_dev, st.st_ino) == (os.stat(identity[0]).st_dev, identity[1])
    except OSError:
        return False


def _confirmed_exe(argv0, cwd, identity):
    """The real path of the program started as @argv0 in the folder @cwd, when that file, or one of its name on
    the PATH, is the file @identity names; else None."""
    if not argv0 or identity is None:
        return None
    if "/" in argv0:
        folders = [cwd or ""]
    else:
        folders = os.environ.get("PATH", "").split(os.pathsep)
    for folder in folders:
        path = os.path.join(folder, argv0)
        if os.path.isabs(path) and _is_file_of(path, identity):
            return os.path.realpath(path)
    return None


def _openbsd_exe(pid):
    """The executable of pid on OpenBSD, whose kernel keeps no path of it: fstat(1) names the file by its inode,
    and the word it was started with says where to look for it."""
    if not sys.platform.startswith("openbsd"):
        return None
    identity = _text_identity(_tool_output(["fstat", "-p", str(pid)]))
    return _confirmed_exe((_argv_of(pid) or [""])[0], _cwd_of_pid(pid), identity)


def _exe_of_pid(pid):
    """The real path of the executable of pid, or None when this system
    cannot say.  Linux reads it from /proc, FreeBSD and NetBSD from their
    kernel; elsewhere ps(1)'s command column when it is an absolute path (macOS
    prints the executable there), else the program file lsof(8) lists, on
    OpenBSD the one fstat(1) confirms.  Never the environment."""
    if has_procfs():
        try:
            link = os.readlink(os.path.join(PROC_ROOT, str(pid), "exe"))
        except OSError:
            return None
        if link.endswith(DELETED_SUFFIX):
            link = link[:-len(DELETED_SUFFIX)]
        return os.path.realpath(link)
    said = _kernel_path(pid, "exe")
    if said:
        return os.path.realpath(said)
    comm = _ps_field(pid, "comm")
    if comm and os.path.isabs(comm):
        return os.path.realpath(_uncut_comm(pid, comm))
    found = _openbsd_exe(pid) or _lsof_name(pid, "txt")
    return os.path.realpath(found) if found else None


def _cwd_of_pid(pid):
    """The working folder of pid: /proc, the kernel of NetBSD and OpenBSD, FreeBSD's pwdx(1), else lsof(8);
    None when unknown."""
    if has_procfs():
        return _proc_cwd(pid)
    if sys.platform.startswith("freebsd"):
        return _pwdx_folder(pid)
    return _kernel_path(pid, "cwd") or _lsof_name(pid, "cwd")


def _resolved_file(word, cwd):
    """The real path of the argument @word when it names an existing file,
    a relative word being taken relative to the child's folder @cwd (the
    process's own, not this one's); else None."""
    if os.path.isabs(word):
        candidate = word
    elif cwd is not None:
        candidate = os.path.join(cwd, word)
    else:
        return None
    return os.path.realpath(candidate) if os.path.exists(candidate) else None


def child_facts(pid):
    """What the process table says about pid, or None once it is gone.

    A test reads it once per child and hands it to Program.runs, so the
    decision and the report that explains it are made from the same
    facts."""
    state = run_state(pid)
    if state == GONE:
        return None
    argv = _argv_of(pid)
    cwd = _cwd_of_pid(pid)
    words = argv[:SHEBANG_MAX_WORDS + 1]
    files = [f for f in (_resolved_file(w, cwd) for w in words) if f]
    first = None
    if argv and "/" in argv[0]:
        first = _resolved_file(argv[0], cwd)
    return ChildFacts(pid, state, _exe_of_pid(pid), argv, files, first, cwd)


def _runs_in(prog, pid, cwd):
    """True when pid runs the Program @prog, and, when @cwd is given, has
    that folder as its working folder."""
    facts = child_facts(pid)
    if not prog.runs(facts):
        return False
    if cwd is None:
        return True
    return facts.cwd is not None and (
        os.path.realpath(facts.cwd) == os.path.realpath(cwd))


def children_running(ppid, prog, cwd=None):
    """PIDs of ppid's direct children that run the Program @prog and have
    not ended; with @cwd, only those working in that folder.

    A test needs it to find the debugger the editor started (and only that
    child: not another child, not a grandchild), or to see it has ended."""
    return [pid for pid in _live_child_pids(ppid) if _runs_in(prog, pid, cwd)]


def _live_child_pids(ppid):
    """PIDs of ppid's direct children that have not ended, from one read of
    the process table.

    An ended child (a zombie not reaped yet) runs no program, so it is never
    asked about one: a parent that holds many of them, as a long test worker
    may, costs one table read and not a round of ps(1) and lsof(8) calls per
    ended child where there is no /proc."""
    return [pid for pid, state in _children_by_parent(process_table()).get(ppid, [])
            if state not in (GONE, ZOMBIE)]


def descendants_running(ppid, prog, cwd=None):
    """PIDs of every live process below ppid that runs the Program @prog;
    with @cwd, only those working in that folder.

    A test needs it to find a debugger that is not a direct child (the
    editor started a shell that started it) or to see none is left."""
    return [pid for pid in descendants(ppid) if _runs_in(prog, pid, cwd)]


def processes_running(prog, cwd=None):
    """PIDs of every live process of the system that runs the Program @prog;
    with @cwd, only those working in that folder.

    A test needs it for a program a shared server started for the session,
    which is not below the editor: a Scala program runs as a child of the
    Bloop build server, in the folder of the source."""
    return [pid for pid in _all_pids() if _runs_in(prog, pid, cwd)]


def processes_in_folder(cwd):
    """PIDs of every live process of the system, this one aside, whose
    working folder is @cwd, whatever program it runs.

    A row ends what a session left in its own folder with it: a Scala Run is
    a JVM of scala-cli's own, not the one the build server was told to use,
    so the program the editor named does not find it, and the folder, which
    the row alone owns, does."""
    mine = os.getpid()
    want = os.path.realpath(cwd)
    found = []
    for pid in _all_pids():
        if pid == mine:
            continue
        where = _cwd_of_pid(pid)
        if where is not None and os.path.realpath(where) == want:
            found.append(pid)
    return found


class ChildAsker:
    """What a session of the editor does to ask "is that child the program
    P": it remembers the Program it asked for, so a row that found nothing
    says which file it looked for.

    A session class takes this as a base and has `proc` (the editor's
    Popen) and, once started, `exec_path`: the PATH the editor was started
    with, None when the row removed it (execvp then searches
    EXECVP_DEFAULT_PATH).  Not to be confused with OwnedProcess.running(),
    which answers a bool, whether the process is still alive: running(name)
    here answers a list of pids."""

    exec_path = None
    asked = None

    def _ask(self, name):
        """The Program for @name on the editor's PATH, remembered as the
        last one asked for."""
        path = self.exec_path
        if path is None:
            path = EXECVP_DEFAULT_PATH
        self.asked = program(name, path)
        return self.asked

    def running(self, name):
        """PIDs of the editor's live direct children that run the program
        the editor's execvp finds for @name (a list, empty when none)."""
        return children_running(self.proc.pid, self._ask(name))

    def running_beside(self, name, beside):
        """PIDs of the editor's live direct children that run @name as the
        editor finds it beside @beside (jdb's VM is the java next to jdb,
        not the first java on the PATH)."""
        path = self.exec_path
        if path is None:
            path = EXECVP_DEFAULT_PATH
        self.asked = program_beside(name, beside, path)
        return children_running(self.proc.pid, self.asked)

    def running_below(self, name, cwd=None):
        """PIDs of every live process below the editor that runs the
        program the editor's execvp finds for @name; with @cwd, only those
        working in that folder."""
        return descendants_running(self.proc.pid, self._ask(name), cwd)


def _asked_lines(asked):
    """The lines that say which program the report was asked about."""
    if asked is None:
        return ["asked: nothing yet"]
    lines = ["asked: " + asked.describe()]
    for other in asked.other_executables():
        lines.append("       also runs as " + other)
    return lines


def _child_line(pid, parent, asked):
    """The report line for one child: its state, executable, script, the
    base name of argv[0], and whether it is the program asked for."""
    facts = child_facts(pid)
    if facts is None:
        return "pid=%d ppid=%d state=%s" % (pid, parent, GONE)
    answer = NOT_ASKED if asked is None else asked.verdict(facts)
    return ("pid=%d ppid=%d state=%s exe=%r script=%r argv0=%r runs_asked=%s"
            % (pid, parent, facts.state, facts.exe, facts.script,
               facts.argv0, answer))


def describe_children(ppid, asked=None):
    """A listing of the processes below ppid, for the message of a check
    that found none of the child it was looking for.

    When a debugger row fails on a system that prints its process table
    differently, the question is whether the child never ran, ran as
    another file, or ran and was not recognised.  The first lines say which
    Program @asked was looked for (its file); then one line per live
    descendant with its state, executable, script and whether it is that
    program, and why not.  Only the program's own path is shown, never the
    rest of its command line and never its environment."""
    below = descendants(ppid)
    lines = _asked_lines(asked)
    lines.append("descendants of %d: %d" % (ppid, len(below)))
    for pid, parent, state, comm in _ps_table_rows():
        if pid in below:
            lines.append(_child_line(pid, parent, asked))
    kernel = ["%d %d %s %s" % row for row in _ps_table_rows()
              if row[1] == ppid or row[0] in below]
    lines.append("ps rows in the tree (pid ppid state comm): "
                 + ("; ".join(kernel) if kernel else "none"))
    return "\n".join(lines)


def all_ended(pids):
    """True when none of pids is still alive: each is gone or a zombie."""
    return all(run_state(pid) in (GONE, ZOMBIE) for pid in pids)


def parent_of(pid):
    """The parent PID of pid, or None once it is gone.  Linux answers from
    /proc; elsewhere ps(1) does."""
    if not has_procfs():
        parent = _ps_field(pid, "ppid")
        return int(parent) if parent and parent.isdigit() else None
    fields = _proc_stat_fields(pid)
    if fields is None:
        return None
    return int(fields[1])


# ---------------------------------------------- ending a process or group

FIRST_USER_PID = 2      # pid 0 is the caller's group, 1 init (or a namespace's)


class RefusedEnd(RuntimeError):
    """end_group or end_pid refused: the target is not provably a process this
    run started.  Nothing was sent."""


def _group_pids(pgid):
    """The pids of every process in group pgid, zombies included."""
    if has_procfs():
        found = []
        for entry in os.listdir(PROC_ROOT):
            if not entry.isdigit():
                continue
            fields = _proc_stat_fields(int(entry))
            if fields is not None and int(fields[PROC_STAT_PGRP]) == pgid:
                found.append(int(entry))
        return found
    result = _ps_run(["ps", "-A", "-o", "pid=", "-o", "pgid="])
    if result.returncode != 0:
        raise RuntimeError("ps failed with status %d: %s"
                           % (result.returncode, result.stderr.strip()))
    found = []
    for line in result.stdout.splitlines():
        words = line.split()
        if len(words) >= 2 and words[0].isdigit() and words[1].isdigit() \
                and int(words[1]) == pgid:
            found.append(int(words[0]))
    return found


def _is_below(pid, root, table):
    """True when root is an ancestor of pid in the process table @table
    ({pid: (ppid, state)}); the walk stops at pid 1, at a loop and at a pid
    the table does not hold."""
    seen = set()
    while pid in table and pid not in seen and pid >= FIRST_USER_PID:
        seen.add(pid)
        pid = table[pid][0]
        if pid == root:
            return True
    return False


def own_session():
    """The session id of this very process, or None when the system says it has
    none.  OpenBSD answers getsid(0) with ESRCH once the session leader of the
    caller has exited, as in a run left in the background after its ssh session
    ended; then there is no session of pytest's to keep out of a sweep."""
    try:
        return os.getsid(0)
    except OSError:
        return None


def in_session(pid, session):
    """(pid,) when the process @pid belongs to @session, else (): what a row
    vouches for of a process it knows by a number only.

    A process whose parent ended is given to the system's first process where
    nobody adopts orphans (macOS), and the walk from this process no longer
    meets it.  Its session does not change, so a row that read the session of
    a process of its own while that one was in its tree knows its orphan by it;
    a stranger that got the number later is in another session."""
    try:
        return (pid,) if os.getsid(pid) == session else ()
    except OSError:
        return ()                    # it ended, or the system does not say


def leads_a_group(pid):
    """Is the process @pid the leader of its process group?  A row asks it on
    OpenBSD, which names no session but the asker's own."""
    return pid in _group_pids(pid)


def group_members_in_session(pgid, session):
    """The pids of the processes in group @pgid that belong to @session,
    zombies included; [] once the group has none.

    A tool that made the group finds a member there whose parent ended, where
    the system gives such an orphan to its first process and the walk from the
    tool no longer meets it.  The session tells the tool's own group from one
    another program made later under the same number."""
    return [pid for pid in _group_pids(pgid) if in_session(pid, session)]


def _refuse(why, what):
    """Raise RefusedEnd naming the row (@why) and the target (@what)."""
    raise RefusedEnd("%s: refused to end %s" % (why, what))


def end_group(pgid, *, why, below=None, vouched=(), sig=signal.SIGKILL):
    """Send @sig to the process group @pgid, only when it is provably one
    this run started; True when it was signalled, False when it has no member.

    The one place the tests signal a group.  A pgid read from a file, a pane
    or a record is a number a process wrote, and one written from inside a
    PID namespace is the namespace's (1 there): killpg(1, ...) is
    kill(-1, ...) and ends every process of the user, the desktop included.
    So it raises RefusedEnd, naming @why (the row), and sends nothing for:
    a pgid below FIRST_USER_PID, the caller's own group or session, and a
    group none of whose members is a descendant of @below (this pytest
    process by default; pass the row's editor to be narrower) or one of the
    @vouched pids (pids the caller took from a process-table snapshot below
    @below, for a system without a subreaper where orphans leave the tree)."""
    if not isinstance(pgid, int) or pgid < FIRST_USER_PID:
        _refuse(why, "process group %r: not a group this run started" % (pgid,))
    if pgid in (os.getpgid(0), own_session()):
        _refuse(why, "process group %d: the caller's own group or session" % pgid)
    members = _group_pids(pgid)
    if not members:
        return False
    root = os.getpid() if below is None else below
    table = process_table()
    if not any(m in vouched or _is_below(m, root, table) for m in members):
        _refuse(why, "process group %d: no member descends from pid %d"
                % (pgid, root))
    try:
        os.killpg(pgid, sig)
    except ProcessLookupError:
        return False
    except PermissionError:
        # macOS answers so for a group that holds only zombies.
        if any(state != ZOMBIE for state in group_member_states(pgid)):
            raise
        return False
    return True


def end_pid(pid, *, why, below=None, vouched=(), sig=signal.SIGKILL):
    """Send @sig to the single process @pid, under the rules of end_group:
    RefusedEnd for a pid below FIRST_USER_PID, this process, or one that
    descends from neither @below (this pytest process by default) nor the
    @vouched list.  True when signalled, False when it is already gone."""
    if not isinstance(pid, int) or pid < FIRST_USER_PID:
        _refuse(why, "process %r: not a process this run started" % (pid,))
    if pid == os.getpid():
        _refuse(why, "process %d: the caller itself" % pid)
    table = process_table()
    if pid not in table:
        return False
    root = os.getpid() if below is None else below
    if pid not in vouched and not _is_below(pid, root, table):
        _refuse(why, "process %d: it does not descend from pid %d" % (pid, root))
    try:
        os.kill(pid, sig)
    except ProcessLookupError:
        return False
    return True


def _proc_cwd(pid):
    """The working directory of pid (from /proc), or None when it is gone
    or not readable."""
    try:
        return os.readlink(os.path.join(PROC_ROOT, str(pid), "cwd"))
    except OSError:
        return None


def _all_pids():
    """PIDs of every process in the table, whatever it runs."""
    if has_procfs():
        return [int(e) for e in os.listdir(PROC_ROOT) if e.isdigit()]
    return [pid for pid, _parent, _state, _comm in _ps_table_rows()]


def wait_for_the_end(words):
    """Wait, by pidfd, for the end of every process whose command line holds all of @words (Linux).

    It returns when they have ended; the row's own limit bounds a process that does not.  Nothing is
    printed of any other process.
    """
    wanted = {os.fsencode(str(w)) for w in words}
    for pid in _all_pids():
        try:
            fd = os.pidfd_open(pid)
        except OSError:
            continue
        try:
            with open(os.path.join(PROC_ROOT, str(pid), "cmdline"), "rb") as line:
                held = wanted <= set(line.read().split(b"\0"))
            if held:
                select.select([fd], [], [])
        except OSError:
            pass                        # it ended while it was looked at
        finally:
            os.close(fd)


# ---------------------------------------------------------------- path limit

# What the smallest system (macOS and the BSDs) holds, used when the system
# will not say.
PATH_MAX_FALLBACK = 1024


def _existing_ancestor(path):
    """The deepest folder of @path that exists, so pathconf has something to
    ask about when the row has not made its folder yet."""
    path = os.path.abspath(str(path))
    while not os.path.exists(path) and path != os.path.dirname(path):
        path = os.path.dirname(path)
    return path


def path_max(path):
    """The longest path, in bytes with its end mark, that the system holds
    under @path: 4096 on Linux, 1024 on macOS and the BSDs.

    A row that builds a deep folder asks it, so the folder is as deep as
    this system can make it instead of as deep as Linux can, and a row about
    the editor's own old cut at N bytes knows it cannot exist where N is
    over the limit."""
    try:
        limit = os.pathconf(_existing_ancestor(path), "PC_PATH_MAX")
    except (OSError, ValueError):
        return PATH_MAX_FALLBACK
    return limit if limit > 0 else PATH_MAX_FALLBACK


# ------------------------------------------------------- open descriptors

TOOL_TIMEOUT_S = 30
LSOF_NUMBER_FIELD = "f"     # lsof -F f: one "f<fd>" line per descriptor
LSOF_PROCESS_FIELD = "p"    # lsof -F f: one "p<pid>" line per process


def _tool_output(argv):
    """What the tool printed, or None when it is not installed or hung."""
    try:
        result = subprocess.run(argv, capture_output=True, text=True,
                                timeout=TOOL_TIMEOUT_S)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return result.stdout


def _proc_descriptors(pid):
    """The descriptor numbers of pid from /proc, or None once it is gone."""
    try:
        names = os.listdir(os.path.join(PROC_ROOT, str(pid), "fd"))
    except OSError:
        return None
    return sorted(int(name) for name in names if name.isdigit())


def _lsof_descriptors(pid):
    """The descriptor numbers of pid from lsof(8), or None when lsof is not
    installed or knows no such process.  The current directory, the program
    and the mapped files lsof also lists have no number and are left out."""
    out = _tool_output(["lsof", "-p", str(pid), "-F", LSOF_NUMBER_FIELD])
    if not out:
        return None
    lines = out.splitlines()
    if not any(line.startswith(LSOF_PROCESS_FIELD) for line in lines):
        return None
    return sorted(int(line[1:]) for line in lines
                  if line.startswith(LSOF_NUMBER_FIELD) and line[1:].isdigit())


def _fstat_descriptors(pid):
    """The descriptor numbers of pid from fstat(1), the tool the BSDs ship
    in their base system (lsof is not there), or None when fstat is not
    installed or knows no such process.  A row reads
    "USER CMD PID FD MOUNT INUM MODE ..."; the working folder and the
    program have a word in the FD column, not a number."""
    out = _tool_output(["fstat", "-p", str(pid)])
    if not out:
        return None
    row = re.compile(r"^\S+\s+.*?\s%d\s+(\S+?)\*?\s" % pid)
    found = [row.match(line) for line in out.splitlines()]
    found = [match.group(1) for match in found if match]
    if not found:
        return None
    return sorted(int(fd) for fd in found if fd.isdigit())


def open_descriptors(pid):
    """The numbers of the descriptors pid holds open, sorted, or None when
    this system cannot say.

    A test that shows an error path leaves no descriptor behind lists them
    before and after.  Linux answers from /proc; elsewhere lsof(8), then the
    BSDs' own fstat(1).  None (no tool answers, or the process is gone) is
    for the row to skip by name: "needs a descriptor table: /proc, lsof or
    fstat"."""
    if has_procfs():
        return _proc_descriptors(pid)
    for ask in (_lsof_descriptors, _fstat_descriptors):
        found = ask(pid)
        if found is not None:
            return found
    return None


class Unanswerable(RuntimeError):
    """This system has no tool that answers a question about another
    process.  A row that does not catch it fails with the system's name in
    the message: a host that cannot say is a defect of its setup, and a skip
    would hide it."""


class ToolSilent(Unanswerable):
    """The tool is there and said nothing about a living process this time.
    That is no answer, and not the answer "it holds nothing": who waits for a
    file to be let go of asks again."""


LSOF_NAME_FIELD = "n"       # lsof -F n: the file's name, or "local->remote"
LSOF_PROTOCOL_FIELD = "P"   # lsof -F P: TCP or UDP
FSTAT_ROW = re.compile(r"\S+\s+.*?\s(?P<pid>\d+)\s+\S+\s+/")     # user, program, pid, descriptor, mount


def _lsof_lines(pid, *options):
    """The field lines of `lsof -nP -p pid options`, [] when pid holds
    nothing of the kind.  Raises Unanswerable where lsof is not installed,
    and ToolSilent when it is and hung: no answer this time."""
    argv = ["lsof", "-nP", "-p", str(pid)] + list(options)
    out = _tool_output(argv)
    if out is None and shutil.which("lsof"):
        raise ToolSilent("%s gave no answer in %d s" % (" ".join(argv), TOOL_TIMEOUT_S))
    if out is None:
        raise Unanswerable("%s: this system (%s) has no lsof to ask which "
                           "files and sockets pid %d holds"
                           % (" ".join(argv), sys.platform, pid))
    return out.splitlines()


def _proc_descriptor_targets(pid):
    """What each descriptor of pid points at, read from /proc, or None once
    the process is gone."""
    folder = os.path.join(PROC_ROOT, str(pid), "fd")
    try:
        names = os.listdir(folder)
    except OSError:
        return None
    targets = []
    for name in names:
        try:
            targets.append(os.readlink(os.path.join(folder, name)))
        except OSError:
            continue                  # a descriptor that closed while listing
    return targets


def _lsof_descriptor_targets(pid):
    """The names of the files behind the numbered descriptors of pid, from
    lsof(8): an "f" line starts a descriptor, the "n" line after it names it.
    The working folder, the program and the mapped files have no number and
    are left out.  None once the process is gone; ToolSilent when it lives and
    lsof printed no line for it (every process it finds has a "p" line)."""
    targets = []
    numbered = False
    lines = _lsof_lines(pid, "-F", LSOF_NUMBER_FIELD + LSOF_NAME_FIELD)
    if not any(line.startswith(LSOF_PROCESS_FIELD) for line in lines):
        if run_state(pid) in (GONE, ZOMBIE):
            return None
        raise ToolSilent("lsof printed nothing about pid %d, which is alive: %r" % (pid, lines))
    for line in lines:
        if line.startswith(LSOF_NUMBER_FIELD):
            numbered = line[1:].isdigit()
        elif line.startswith(LSOF_NAME_FIELD) and numbered:
            targets.append(line[1:])
    return targets


def flock_holders(path):
    """The PIDs /proc/locks names for an flock on the file at path (Linux).

    A test about a lock shared between processes needs to know which of them
    hold it: the lock itself only says that somebody does."""
    at = os.stat(path)
    want = "%02x:%02x:%d" % (os.major(at.st_dev), os.minor(at.st_dev), at.st_ino)
    with open("/proc/locks", encoding="ascii") as locks:
        return [int(f[4]) for f in (line.split() for line in locks) if f[1] == "FLOCK" and f[5] == want]


def descriptor_targets(pid):
    """What the descriptors pid holds open point at (a path, "pipe:[N]",
    "socket:[N]"), or None once pid is gone.

    A test that shows the editor keeps a folder open (so nobody can remove it
    and make it again with the same inode number) looks for the folder's path
    among them.  Linux answers from /proc; elsewhere lsof(8), which names a
    descriptor of a folder by its path."""
    if has_procfs():
        return _proc_descriptor_targets(pid)
    return _lsof_descriptor_targets(pid)


def _proc_holders_of(want):
    """The pids that hold the file whose stat is @want open, found by the
    inode of what each descriptor points at, from /proc."""
    found = []
    for entry in os.listdir(PROC_ROOT):
        if not entry.isdigit():
            continue
        folder = os.path.join(PROC_ROOT, entry, "fd")
        try:
            names = os.listdir(folder)
        except OSError:
            continue
        for name in names:
            try:
                got = os.stat(os.path.join(folder, name))
            except OSError:
                continue
            if (got.st_dev, got.st_ino) == (want.st_dev, want.st_ino):
                found.append(int(entry))
                break
    return found


def _fstat_holders_of(path):
    """The pids the BSDs' fstat(1) lists for @path, as text like the other
    tools', or None where it is not installed: a heading, then user, program,
    pid and more.  A program's name may hold blanks, so the pid is the last
    number before the descriptor's own word."""
    out = _tool_output(["fstat", str(path)])
    if out is None:
        return None
    rows = (FSTAT_ROW.match(line) for line in out.splitlines())
    return " ".join(row.group("pid") for row in rows if row)


def holders_of(path):
    """The pids of the processes that hold the file at @path open, this one
    excluded (no command line or environment is read).

    A row that waits for a program to block on a fifo finds it by what it
    holds.  Linux answers from /proc by inode; elsewhere lsof(8) names the
    holders of the path, else fuser(1), which FreeBSD and OpenBSD have in their
    base system: it prints the pids alone on its output and the rest beside it.
    NetBSD has fstat(1).  Unanswerable says so where none is installed."""
    if has_procfs():
        found = _proc_holders_of(os.stat(path))
    else:
        out = _tool_output(["lsof", "-t", "--", str(path)])
        if out is None:
            out = _tool_output(["fuser", str(path)])
        if out is None:
            out = _fstat_holders_of(path)
        if out is None:
            raise Unanswerable("this system (%s) has no lsof, no fuser and no fstat to ask "
                               "which processes hold %s" % (sys.platform, path))
        found = [int(word) for word in out.split() if word.isdigit()]
    return sorted(set(found) - {os.getpid()})


def _proc_inet_sockets(pid):
    """(table, local, remote) of the TCP and UDP sockets pid holds, read from
    /proc: its socket descriptors matched by inode against the net tables.
    None once pid is gone."""
    targets = _proc_descriptor_targets(pid)
    if targets is None:
        return None
    inodes = {t[len("socket:["):-1] for t in targets if t.startswith("socket:[")}
    found = []
    for table in ("tcp", "tcp6", "udp", "udp6"):
        with open(os.path.join(PROC_ROOT, str(pid), "net", table)) as fh:
            for line in fh.readlines()[1:]:
                fields = line.split()
                if fields[9] in inodes:
                    found.append((table, fields[1], fields[2]))
    return found


def _lsof_inet_sockets(pid):
    """(protocol, local, remote) of the TCP and UDP sockets pid holds, from
    `lsof -i`: a "P" line names the protocol, the "n" line after it
    "local->remote" (or only "local" for a listener).  Unix sockets are not
    selected by -i."""
    found = []
    protocol = ""
    for line in _lsof_lines(pid, "-a", "-i", "-F",
                            LSOF_PROTOCOL_FIELD + LSOF_NAME_FIELD):
        if line.startswith(LSOF_PROTOCOL_FIELD):
            protocol = line[1:]
        elif line.startswith(LSOF_NAME_FIELD):
            local, _, remote = line[1:].partition("->")
            found.append((protocol, local, remote))
    return found


def inet_sockets(pid):
    """The TCP and UDP sockets pid holds, as a list (empty when it holds
    none; unix sockets do not count), or None once pid is gone.

    A test that shows the editor opened no network socket while the
    assistant is off, or that a request in flight holds one, asks it.  Linux
    answers from /proc; elsewhere lsof -i."""
    if has_procfs():
        return _proc_inet_sockets(pid)
    return _lsof_inet_sockets(pid)


def cpu_seconds(pid):
    """User plus system CPU time of pid in seconds, or None once it is gone
    or this system cannot say.

    A test samples it twice around a wait to show the editor did not spin
    while it copied a file."""
    ticks = cpu_ticks(pid)
    if ticks is None:
        return None
    return ticks / os.sysconf("SC_CLK_TCK")


def waits_in(pid):
    """What pid waits in, in the kernel's own word: the function of
    /proc/<pid>/wchan, elsewhere the wait channel of ps(1); None when it waits
    in none or the system does not say.

    For the message of a wait that ran out: a process that sleeps on the disk
    and one that waits for a key look the same from outside."""
    if not has_procfs():
        word = _ps_field(pid, "wchan")
    else:
        try:
            with open(os.path.join(PROC_ROOT, str(pid), "wchan")) as f:
                word = f.read().strip()
        except OSError:
            return None
    return word if word and word not in ("0", "-") else None


SAMPLE_S = 1             # seconds sample(1) of macOS looks at a process
SAMPLE_LINES = 60        # of its answer: the call graph comes first


def _sampled_calls(pid):
    """The calls the threads of pid stand in, from sample(1) of macOS; empty
    where there is none or it cannot look (a process in the kernel's part of
    its end has no calls left)."""
    sample = shutil.which("sample") if IS_MACOS else None
    if not sample:
        return ""
    said = _tool_output([sample, str(pid), str(SAMPLE_S), "-file", "/dev/stdout"])
    if not said:
        return ", sample(1) says nothing"
    graph = said.find("Call graph")
    return "\n" + "\n".join(said[max(graph, 0):].splitlines()[:SAMPLE_LINES])


def where_it_stands(pid):
    """Where pid stands, for the message of a row whose program did not end:
    its state, what it waits in, and on macOS the calls of its threads.

    The state is the whole word of ps(1) where there is no /proc: an E in it
    is a process the kernel is already ending, which no signal reaches."""
    state = run_state(pid) if has_procfs() else _ps_field(pid, "stat")
    return "state %s, waits in %s%s" % (state or GONE, waits_in(pid) or "nothing named", _sampled_calls(pid))


def machine_load():
    """The machine in one line for the message of a wait that ran out: its load
    and, where /proc says them, the memory and swap that are free and how long
    processes stood still for want of memory, disk or processor."""
    said = ["load %.1f %.1f %.1f" % os.getloadavg()]
    if not has_procfs():
        return said[0]
    kept = {}
    with open(os.path.join(PROC_ROOT, "meminfo")) as f:
        for line in f:
            name, value = line.split(":", 1)
            kept[name] = int(value.split()[0]) // 1024
    said.append("memory %d of %d MB available" % (kept.get("MemAvailable", -1), kept.get("MemTotal", -1)))
    said.append("swap %d of %d MB free" % (kept.get("SwapFree", -1), kept.get("SwapTotal", -1)))
    for what in ("memory", "io", "cpu"):
        try:
            with open(os.path.join(PROC_ROOT, "pressure", what)) as f:
                said.append("%s stalls %s" % (what, " ".join(f.readline().split()[1:3])))
        except OSError:
            pass                # a kernel without pressure figures
    return ", ".join(said)


# --------------------------------------------------------- signal states

SIGSTATE_IGNORED = "IGNORED"
SIGSTATE_BLOCKED = "BLOCKED"
SIGSTATE_SOURCE = "sigstate.c"
STATUS_MASK_LINES = {"SigIgn": SIGSTATE_IGNORED, "SigBlk": SIGSTATE_BLOCKED}
SIGNAL_NUMBERS = range(1, 65)


def sigstate_program(tmp_path):
    """The path of tests/sigstate, which prints "IGNORED: INT PIPE ..." and
    "BLOCKED: CHLD ..." for the signals the process it is started as ignores
    and blocks.

    A test that asks whether a program the editor started inherited an
    ignored or blocked signal runs this as that program, on any system, by
    names instead of the mask bits a /proc status shows (only Linux has them,
    and bit numbers differ).  The path is always inside @tmp_path, because a
    command the assistant runs is contained and sees the row's own folders,
    not the build tree.  `make check` builds a copy beside the sources and
    that copy is taken into @tmp_path; when it is missing the program is
    compiled into @tmp_path with the build's config.h, and the row skips by
    name when there is no C compiler."""
    import pytest
    tests = os.path.dirname(os.path.abspath(__file__))
    top = os.path.join(tests, "..")
    built = os.path.join(top, "sigstate")
    source = os.path.join(tests, SIGSTATE_SOURCE)
    out = str(tmp_path / "sigstate")
    if os.path.exists(built) and os.path.getmtime(built) >= os.path.getmtime(source):
        shutil.copyfile(built, out)
        os.chmod(out, 0o755)
        return out
    cmd = shlex.split(os.environ.get("CC") or "cc") + ["-o", out]
    config_h = os.path.join(top, "config.h")
    if os.path.exists(config_h):
        cmd += ["-include", config_h]
    cmd.append(source)
    try:
        built_ok = subprocess.run(cmd, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL,
                                  timeout=TOOL_TIMEOUT_S).returncode == 0
    except OSError:
        built_ok = False
    if not built_ok:
        pytest.skip("tests/sigstate.c does not build here: no C compiler")
    return out


def signal_names(text, which):
    """The signal names on the @which line (SIGSTATE_IGNORED or
    SIGSTATE_BLOCKED) of what sigstate printed.  A text with no such line is
    a defect of the row, not an empty set, so it asserts."""
    for line in text.splitlines():
        head, _, names = line.partition(":")
        if head == which:
            return names.split()
    raise AssertionError("no %s line in the signal state:\n%s" % (which, text))


def _names_in_mask(mask):
    """The names (without SIG) of the signals whose bit is set in a /proc
    status mask."""
    names = []
    for number in SIGNAL_NUMBERS:
        if mask >> (number - 1) & 1:
            try:
                names.append(signal.Signals(number).name[len("SIG"):])
            except ValueError:
                continue
    return names


def signal_state_of(pid):
    """The signal state of a running pid, in the text sigstate prints, or
    None once it is gone or when this system has no /proc to read it from.

    Only a process that is already running needs it (gdb, jdb and the VM
    under it); a program the editor starts is asked with sigstate_program,
    which answers on every system."""
    if not has_procfs():
        return None
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "status")) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return None
    out = []
    for line in lines:
        key, _, value = line.partition(":")
        if key in STATUS_MASK_LINES:
            names = _names_in_mask(int(value.strip(), 16))
            out.append("%s: %s" % (STATUS_MASK_LINES[key], " ".join(names)))
    return "\n".join(out) + "\n"


def self_memory_file():
    """The path of a file whose read fails with an input/output error (the
    process's own memory at its start), or None where this system has none.

    A copy of it shows the file manager ends a failed read with a box
    instead of spinning."""
    path = os.path.join(PROC_ROOT, "self", "mem")
    return path if has_procfs() and os.path.exists(path) else None


# What a stub says about its own descriptors.  A stand-in program the row
# wrote asks itself, with POSIX calls, so the same words come out on every
# system and nothing reads /proc: "pipe:[N]", "socket:[N]", the path of
# /dev/null or of a terminal, "file:[N]", or "ERR ..." for a closed one.  The
# text defines kind(fd) after `import os, stat, sys`, holds no single quote
# and no percent sign, so it goes between single quotes of a shell script
# (python3 -c '...') and through a %-format of the script around it.
DESCRIPTOR_KIND_PY = (
    'import os, stat, sys\n'
    'def kind(fd):\n'
    '    try: st = os.fstat(fd)\n'
    '    except OSError as e: return "ERR " + str(e)\n'
    '    if stat.S_ISFIFO(st.st_mode): return "pipe:[" + str(st.st_ino) + "]"\n'
    '    if stat.S_ISSOCK(st.st_mode): return "socket:[" + str(st.st_ino) + "]"\n'
    '    if stat.S_ISCHR(st.st_mode):\n'
    '        if st.st_rdev == os.stat(os.devnull).st_rdev: return os.devnull\n'
    '        try: return os.ttyname(fd)\n'
    '        except OSError: return "chr:" + str(st.st_rdev)\n'
    '    return "file:[" + str(st.st_ino) + "]"\n'
)


# ------------------------------------------------------------ the pty name

# The names a pty's slave has: /dev/pts/N (Linux, FreeBSD), /dev/ttysNNN
# (macOS), /dev/tty[p-z]N and /dev/tty[P-T]N (NetBSD, OpenBSD).  Not
# /dev/ttyS0, a serial line.  The letters are the ones OpenBSD and NetBSD give
# their ptys; on FreeBSD /dev/ttyu0 and /dev/ttyv0 are serial lines and the
# console, but FreeBSD's ptys are /dev/pts/N, so those two are never passed as
# a pty's name there.
PTY_NAME_PREFIXES = ("/dev/pts/",) + tuple("/dev/tty" + letter
                                           for letter in "pqrstuvwxyzPQRT")


def says_in_the_output_of_who_started_it(line):
    """The sh words with which a program writes @line into every pipe a shell above it holds (a system with /proc
    only), as a filter may that wants its words read as the answer of the line it runs in.  The shell's standard
    output alone is not enough: while git stages, it is a file, and the answer's pipe waits under another number."""
    return ("P=$$; while [ $P -gt 1 ]; do P=$(cut -d' ' -f4 /proc/$P/stat); "
            "[ \"$(cat /proc/$P/comm)\" = sh ] || continue; "
            "for F in /proc/$P/fd/*; do [ -p $F ] && echo %s > $F; done; done 2> /dev/null" % shlex.quote(line))


def is_pty_path(path):
    """True when @path names a pty's slave on some system.

    A test that shows a program was given a terminal of its own asks it of
    the name the editor passed, instead of expecting Linux's /dev/pts/N.  A
    name that exists must also be a character device, so an ordinary file
    called like one is not taken for it."""
    if not path.startswith(PTY_NAME_PREFIXES):
        return False
    if not os.path.exists(path):
        return True
    return stat.S_ISCHR(os.stat(path).st_mode)
