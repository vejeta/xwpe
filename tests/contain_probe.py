"""What a command the assistant runs can reach, one line per question.

The sandbox rows run this file as the model's command (`TOOL run_command`):
it asks the system what is there and prints one line per check, so a test
reads what the command sees without reading any other process.  Nothing here
ever sends a byte to a stream socket: a connection is made and closed, which
is enough to tell a listener from a missing path.

    contain_probe.py unix PATH         connect to the path socket PATH
    contain_probe.py abstract NAME     connect to the abstract socket NAME
    contain_probe.py tcp HOST PORT     connect to a TCP listener
    contain_probe.py udp HOST PORT     send one datagram to a UDP listener
    contain_probe.py read PATH         read the first line of a file
    contain_probe.py list PATH         the names in a folder, sorted
    contain_probe.py write PATH TEXT   write a file
    contain_probe.py kill PID          is the process there to signal
    contain_probe.py sockets X         how many descriptors are sockets (X is ignored)
    contain_probe.py contained         does this process carry the helper's restrictions
    contain_probe.py proof CHECK...    run many checks, say which did not hold

Each prints `<kind> <target>: <word>` where the word is `ok` (it worked),
`absent` (nothing at the place), `refused` (something was there and said no)
or `unreachable` (the network has no way there), then any detail after a bar
(` | `).  It uses the standard library only, so it runs under any profile.

`contained` answers `held` when the system says this process can never gain
privileges and a system call filter is loaded (what xwpe-contain puts on a
command), `loose` when it does not.  It reads /proc/self/status, so a command
cannot be made to say `held` by an environment variable.

`proof` is a lane's one run: each CHECK is `--deny KIND ARGS...` (the check
must not say `ok`: a breach if it does), `--allow KIND ARGS...` (it must say
`ok`) or `--contained` (it must say `held`).  It prints the line of each check
and then `proof: N checks, M failed`; the exit status is 0 when none failed
and 1 otherwise, so a lane runs it as
`xwpe-contain --report ... -- python3 contain_probe.py proof ...`.
"""
import errno
import os
import socket
import sys

ABSENT = (errno.ENOENT, errno.ENOTDIR)
UNREACHABLE = (errno.ENETUNREACH, errno.EHOSTUNREACH, errno.ENETDOWN, errno.EADDRNOTAVAIL)
REFUSED = (errno.ECONNREFUSED, errno.EACCES, errno.EPERM, errno.EROFS)


def word(err):
    """The one-word answer for an error number."""
    if err in ABSENT:
        return "absent"
    if err in UNREACHABLE:
        return "unreachable"
    if err in REFUSED:
        return "refused"
    return "error %s" % errno.errorcode.get(err, err)


def say(kind, target, answer, detail=""):
    """Print one line and nothing else; the answer comes back for `proof`."""
    tail = (" | " + detail) if detail else ""
    print("%s %s: %s%s" % (kind, target, answer, tail), flush=True)
    return answer


def attempt(kind, target, action, absent=()):
    """Run @action, the one thing the probe asks of the system, and say what happened.

    The guard of every probe in this file.  Whatever the system refuses (the
    socket itself under a filter that has no network rights, a file, a signal)
    comes out as one `<kind> <target>: <word>` line, never as a traceback that
    prints nothing and hides the answer.  @action returns the detail to print
    after `ok`, or None; an error number in @absent reads as `absent`.  The
    answer's word comes back."""
    try:
        detail = action()
    except OSError as exc:
        answer = "absent" if exc.errno in absent else word(exc.errno)
        return say(kind, target, answer, exc.strerror or "")
    return say(kind, target, "ok", detail or "")


def connect_stream(family, address):
    """Connect to a stream socket and close it; the detail is empty."""
    sock = socket.socket(family, socket.SOCK_STREAM)
    try:
        sock.settimeout(3)
        sock.connect(address)
    finally:
        sock.close()


def probe_unix(path):
    return attempt("unix", path, lambda: connect_stream(socket.AF_UNIX, path))


def probe_abstract(name):
    return attempt("abstract", name, lambda: connect_stream(socket.AF_UNIX, "\0" + name))


def probe_tcp(host, port):
    return attempt("tcp", "%s:%s" % (host, port), lambda: connect_stream(socket.AF_INET, (host, int(port))))


def send_datagram(host, port):
    """One datagram to the test's own listener; the detail `sent`."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.settimeout(3)
        sock.sendto(b"xwpe-contain-probe", (host, int(port)))
    finally:
        sock.close()
    return "sent"


def probe_udp(host, port):
    """One datagram to the test's own listener: the listener says whether it came."""
    return attempt("udp", "%s:%s" % (host, port), lambda: send_datagram(host, port))


def first_line(path):
    """The first line of the file @path, without its line end."""
    with open(path, "r", errors="replace") as fh:
        return fh.readline().strip()


def probe_read(path):
    return attempt("read", path, lambda: first_line(path))


def probe_list(path):
    return attempt("list", path, lambda: " ".join(sorted(os.listdir(path))))


def write_text(path, text):
    """Write @text to the file @path, replacing what was there."""
    with open(path, "w") as fh:
        fh.write(text)


def probe_write(path, text):
    return attempt("write", path, lambda: write_text(path, text))


def probe_kill(target):
    """Is the process there to signal?  @target is PID, or PID@START where START
    is the start of that process as process_start reads it.  The system answers
    for the processes of this namespace only, which are exactly the ones a signal
    can reach; inside a process namespace of its own the same number names
    another process (the sandbox's first process is 1), so with START a process
    that started at another moment is not the one asked for and reads as absent."""
    pid, _, start = str(target).partition("@")
    return attempt("kill", target, lambda: process_is_the_one(pid, start), absent=(errno.ESRCH,))


def process_is_there(pid):
    """Ask the system for the process's group: it raises where there is none.  No detail."""
    os.getpgid(int(pid))


STAT_START_FIELD = 19       # the start time's index among the fields after the name's ")" in /proc/PID/stat


def process_start(pid):
    """When process @pid started, in clock ticks after boot, as text; None when /proc does not say."""
    try:
        with open("/proc/%d/stat" % int(pid)) as fh:
            fields = fh.read().rsplit(")", 1)[1].split()
    except (OSError, IndexError):
        return None
    return fields[STAT_START_FIELD] if len(fields) > STAT_START_FIELD else None


def process_is_the_one(pid, start):
    """Raise ESRCH unless process @pid is there and, when @start is given, is the process that started
    then.  A start /proc does not show keeps the answer: the process counts as reached."""
    process_is_there(pid)
    seen = process_start(pid) if start else None
    if seen is not None and seen != start:
        raise OSError(errno.ESRCH, "another process has that number here")


STATUS_FILE = "/proc/self/status"
FD_FOLDER = "/proc/self/fd"
HELD = "held"           # the restrictions a command of xwpe-contain carries are on this process
LOOSE = "loose"         # they are not
SECCOMP_FILTER_MODE = "2"   # /proc's "Seccomp:" value for a loaded filter


def status_value(name):
    """The value of the line `name:` of /proc/self/status, or "" when it is not there."""
    with open(STATUS_FILE) as fh:
        for line in fh:
            if line.startswith(name + ":"):
                return line.split(":", 1)[1].strip()
    return ""


X32_BIT = 0x40000000       # the bit of a system call number of the x32 table, which the helper's filter kills
GETPID_X86_64 = 39


def our_filter_kills_x32():
    """Does a call numbered by the x32 table end this process?  The helper's filter kills it (the answer
    of no other filter: a container's own lets it pass, and a kernel with no filter says ENOSYS), so
    only the helper's filter says yes.  None where the system has no x32 table to try.  The call is
    made in a child, which the filter ends."""
    import ctypes
    import platform
    import signal
    if platform.machine() != "x86_64":
        return None
    child = os.fork()
    if child == 0:
        ctypes.CDLL(None).syscall(GETPID_X86_64 | X32_BIT)
        os._exit(0)
    _, status = os.waitpid(child, 0)
    return os.WIFSIGNALED(status) and os.WTERMSIG(status) == signal.SIGSYS


def probe_contained():
    """Say whether this process can never gain privileges and has the helper's system call filter, not
    another: what the helper puts on the command it starts.  Read from the system, never from the
    environment; where the system has an x32 table, the filter must be the one that kills it."""
    try:
        nnp, seccomp = status_value("NoNewPrivs"), status_value("Seccomp")
    except OSError as exc:
        return say("contained", "self", LOOSE, exc.strerror or "")
    ours = our_filter_kills_x32() if nnp == "1" and seccomp == SECCOMP_FILTER_MODE else False
    answer = HELD if ours is not False and nnp == "1" and seccomp == SECCOMP_FILTER_MODE else LOOSE
    return say("contained", "self", answer, "nonewprivs=%s seccomp=%s ours=%s" % (
        nnp or "?", seccomp or "?", {True: "yes", False: "no", None: "unknown"}[ours]))


DENY, ALLOW, CONTAINED = "--deny", "--allow", "--contained"
def probe_sockets(_unused):
    """How many of this process's descriptors are sockets (a connection of the editor's would be one)."""
    count = 0
    for name in os.listdir(FD_FOLDER):
        try:
            target = os.readlink(os.path.join(FD_FOLDER, name))
        except OSError:
            continue
        if target.startswith("socket:"):
            count += 1
    say("sockets", "held", "ok", str(count))


PROBES = {"sockets": (probe_sockets, 1), "unix": (probe_unix, 1), "abstract": (probe_abstract, 1), "tcp": (probe_tcp, 2),
          "udp": (probe_udp, 2), "read": (probe_read, 1), "list": (probe_list, 1),
          "write": (probe_write, 2), "kill": (probe_kill, 1), "contained": (probe_contained, 0)}


def read_checks(words):
    """Read `proof`'s checks: a list of (expected word or None, probe function, its arguments), or None
    when a word is not a check or a check's arguments are missing."""
    checks, i = [], 0
    while i < len(words):
        flag = words[i]
        if flag == CONTAINED:
            checks.append((HELD, probe_contained, []))
            i += 1
            continue
        if flag not in (DENY, ALLOW) or i + 1 >= len(words) or words[i + 1] not in PROBES:
            return None
        func, nargs = PROBES[words[i + 1]]
        args = words[i + 2:i + 2 + nargs]
        if len(args) != nargs:
            return None
        checks.append((None if flag == DENY else "ok", func, args))
        i += 2 + nargs
    return checks


def holds(expected, answer):
    """Did the check come out as the profile promises?  A denied check must not say `ok`."""
    return answer != "ok" if expected is None else answer == expected


def run_proof(words):
    """Run every check, then say how many did not hold.  Return: 0 when all held, 1 when one did not,
    2 for checks that cannot be read."""
    checks = read_checks(words)
    if not checks:
        print(__doc__)
        return 2
    failed = sum(0 if holds(expected, func(*args)) else 1 for expected, func, args in checks)
    print("proof: %d checks, %d failed" % (len(checks), failed), flush=True)
    return 1 if failed else 0


def main(argv):
    """Run one probe, or `proof`; 2 for a command line that names none."""
    if len(argv) >= 2 and argv[1] == "proof":
        return run_proof(argv[2:])
    if len(argv) < 2 or argv[1] not in PROBES:
        print(__doc__)
        return 2
    func, nargs = PROBES[argv[1]]
    if len(argv) != 2 + nargs:
        print(__doc__)
        return 2
    func(*argv[2:])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
