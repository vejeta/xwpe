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


def connect_stream(family, address):
    """Connect to a stream socket and close it; the word it earned."""
    sock = socket.socket(family, socket.SOCK_STREAM)
    sock.settimeout(3)
    try:
        sock.connect(address)
        return "ok", ""
    except OSError as exc:
        return word(exc.errno), exc.strerror or ""
    finally:
        sock.close()


def probe_unix(path):
    say("unix", path, *connect_stream(socket.AF_UNIX, path))


def probe_abstract(name):
    say("abstract", name, *connect_stream(socket.AF_UNIX, "\0" + name))


def probe_tcp(host, port):
    say("tcp", "%s:%s" % (host, port), *connect_stream(socket.AF_INET, (host, int(port))))


def probe_udp(host, port):
    """One datagram to the test's own listener: the listener says whether it came."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(3)
    try:
        sock.sendto(b"xwpe-contain-probe", (host, int(port)))
        say("udp", "%s:%s" % (host, port), "ok", "sent")
    except OSError as exc:
        say("udp", "%s:%s" % (host, port), word(exc.errno), exc.strerror or "")
    finally:
        sock.close()


def probe_read(path):
    try:
        with open(path, "r", errors="replace") as fh:
            say("read", path, "ok", fh.readline().strip())
    except OSError as exc:
        say("read", path, word(exc.errno), exc.strerror or "")


def probe_list(path):
    try:
        say("list", path, "ok", " ".join(sorted(os.listdir(path))))
    except OSError as exc:
        say("list", path, word(exc.errno), exc.strerror or "")


def probe_write(path, text):
    try:
        with open(path, "w") as fh:
            fh.write(text)
        say("write", path, "ok")
    except OSError as exc:
        say("write", path, word(exc.errno), exc.strerror or "")


def probe_kill(pid):
    """Is the process there to signal?  The system answers for the processes of
    this namespace only, which are exactly the ones a signal can reach."""
    try:
        os.getpgid(int(pid))
        say("kill", pid, "ok")
    except OSError as exc:
        say("kill", pid, "absent" if exc.errno == errno.ESRCH else word(exc.errno),
            exc.strerror or "")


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
