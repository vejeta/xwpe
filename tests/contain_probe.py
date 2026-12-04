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

Each prints `<kind> <target>: <word>` where the word is `ok` (it worked),
`absent` (nothing at the place), `refused` (something was there and said no)
or `unreachable` (the network has no way there), then any detail after a bar
(` | `).  It uses the standard library only, so it runs under any profile.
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
    """Print one line and nothing else."""
    tail = (" | " + detail) if detail else ""
    print("%s %s: %s%s" % (kind, target, answer, tail), flush=True)


def attempt(kind, target, action, absent=()):
    """Run @action, the one thing the probe asks of the system, and say what happened.

    The guard of every probe in this file.  Whatever the system refuses (the
    socket itself under a filter that has no network rights, a file, a signal)
    comes out as one `<kind> <target>: <word>` line, never as a traceback that
    prints nothing and hides the answer.  @action returns the detail to print
    after `ok`, or None; an error number in @absent reads as `absent`."""
    try:
        detail = action()
    except OSError as exc:
        answer = "absent" if exc.errno in absent else word(exc.errno)
        say(kind, target, answer, exc.strerror or "")
        return
    say(kind, target, "ok", detail or "")


def connect_stream(family, address):
    """Connect to a stream socket and close it; the detail is empty."""
    sock = socket.socket(family, socket.SOCK_STREAM)
    try:
        sock.settimeout(3)
        sock.connect(address)
    finally:
        sock.close()


def probe_unix(path):
    attempt("unix", path, lambda: connect_stream(socket.AF_UNIX, path))


def probe_abstract(name):
    attempt("abstract", name, lambda: connect_stream(socket.AF_UNIX, "\0" + name))


def probe_tcp(host, port):
    attempt("tcp", "%s:%s" % (host, port), lambda: connect_stream(socket.AF_INET, (host, int(port))))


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
    attempt("udp", "%s:%s" % (host, port), lambda: send_datagram(host, port))


def first_line(path):
    """The first line of the file @path, without its line end."""
    with open(path, "r", errors="replace") as fh:
        return fh.readline().strip()


def probe_read(path):
    attempt("read", path, lambda: first_line(path))


def probe_list(path):
    attempt("list", path, lambda: " ".join(sorted(os.listdir(path))))


def write_text(path, text):
    """Write @text to the file @path, replacing what was there."""
    with open(path, "w") as fh:
        fh.write(text)


def probe_write(path, text):
    attempt("write", path, lambda: write_text(path, text))


def probe_kill(pid):
    """Is the process there to signal?  The system answers for the processes of
    this namespace only, which are exactly the ones a signal can reach."""
    attempt("kill", pid, lambda: process_is_there(pid), absent=(errno.ESRCH,))


def process_is_there(pid):
    """Ask the system for the process's group: it raises where there is none.  No detail."""
    os.getpgid(int(pid))


PROBES = {"unix": (probe_unix, 1), "abstract": (probe_abstract, 1), "tcp": (probe_tcp, 2),
          "udp": (probe_udp, 2), "read": (probe_read, 1), "list": (probe_list, 1),
          "write": (probe_write, 2), "kill": (probe_kill, 1)}


def main(argv):
    """Run one probe; 2 for a command line that names none."""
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
