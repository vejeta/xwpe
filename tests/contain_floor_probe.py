"""What a held command can still reach past the holds of the step without bubblewrap.

Run as the command of an assistant start (or of `xwpe-contain --stage2`), it
tries one thing the floor of that step is there to refuse and prints one line:
`<name>: <word>` where the word is `ok` (it worked) or the error's name.

    contain_floor_probe.py devpts N        open /dev/pts/N for writing
    contain_floor_probe.py devshm          make a file in /dev/shm
    contain_floor_probe.py shmget          get a System V shared memory segment by key
    contain_floor_probe.py create P        make the file P (it must not exist)
    contain_floor_probe.py write P         append a byte to the file P
    contain_floor_probe.py truncate P      cut the file P to nothing
    contain_floor_probe.py rename A B      rename A to B
    contain_floor_probe.py link A B        make B a hard link to A
    contain_floor_probe.py symlink A B     make B a link to A
    contain_floor_probe.py mkdir P         make the folder P
    contain_floor_probe.py family N        socket(2) of the family number N, a stream
    contain_floor_probe.py inet KIND       socket(2) on the internet: seqpacket, sctp, ping, raw
    contain_floor_probe.py bind KIND       a TCP or UDP socket, bound to every address
    contain_floor_probe.py daemon F        start a process in a session of its own, its number in F
    contain_floor_probe.py tmpdir          where TMPDIR points, and whether a file can be made there and in /tmp
    contain_floor_probe.py signal PID      send SIGCONT to PID, a process that is running

Standard library only.
"""
import ctypes
import errno
import os
import signal
import socket
import sys

IPC_CREAT = 0x200            # sys/ipc.h: create the segment when it is not there
IPC_RMID = 0
SHM_KEY = 0x78770abc
PING_PROTOCOL = 1
SCTP_PROTOCOL = 132
FILE_MODE = 0x180            # read and write for the user: the mode every file the probe makes is given


def word(err):
    """The error's name, as the rows read it."""
    return errno.errorcode.get(err, "E%d" % err)


def say(name, result):
    """One line and nothing else."""
    print("%s: %s" % (name, result), flush=True)


def attempt(name, action):
    """Run @action and say `ok`, or the name of the OSError it raised."""
    try:
        action()
    except OSError as exc:
        say(name, word(exc.errno))
        return
    say(name, "ok")


def devpts(number):
    def action():
        os.close(os.open("/dev/pts/%s" % number, os.O_WRONLY | os.O_NOCTTY))
    attempt("devpts", action)


def devshm():
    path = "/dev/shm/xwpe-floor-%d" % os.getpid()

    def action():
        os.close(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, FILE_MODE))
        os.unlink(path)
    attempt("devshm", action)


def shmget():
    libc = ctypes.CDLL(None, use_errno=True)
    seg = libc.shmget(SHM_KEY, 1, IPC_CREAT | FILE_MODE)
    if seg < 0:
        say("shmget", word(ctypes.get_errno()))
        return
    libc.shmctl(seg, IPC_RMID, None)
    say("shmget", "ok")


def create(path):
    def action():
        os.close(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, FILE_MODE))
    attempt("create", action)


def write(path):
    def action():
        with open(path, "ab") as fh:
            fh.write(b"x")
    attempt("write", action)


def truncate(path):
    attempt("truncate", lambda: os.truncate(path, 0))   # gnu-ok: Python's os.truncate, no command runs


def rename(src, dst):
    attempt("rename", lambda: os.rename(src, dst))


def link(src, dst):
    attempt("link", lambda: os.link(src, dst))


def symlink(src, dst):
    attempt("symlink", lambda: os.symlink(src, dst))


def mkdir(path):
    attempt("mkdir", lambda: os.mkdir(path))


def family(number):
    def action():
        socket.socket(int(number), socket.SOCK_STREAM, 0).close()
    attempt("family", action)


def inet(kind):
    kinds = {
        "seqpacket": (socket.SOCK_SEQPACKET, 0),
        "sctp": (socket.SOCK_STREAM, SCTP_PROTOCOL),
        "ping": (socket.SOCK_DGRAM, PING_PROTOCOL),
        "raw": (socket.SOCK_RAW, PING_PROTOCOL),
    }
    sock_type, proto = kinds[kind]
    attempt("inet " + kind, lambda: socket.socket(socket.AF_INET, sock_type, proto).close())


def bind(kind):
    """Make a TCP or UDP socket and bind it to every address: Landlock refuses the bind, not the socket."""
    sock_type = socket.SOCK_STREAM if kind == "tcp" else socket.SOCK_DGRAM

    def action():
        sock = socket.socket(socket.AF_INET, sock_type, 0)
        try:
            sock.bind(("0.0.0.0", 0))
        finally:
            sock.close()
    attempt("bind " + kind, action)


def daemon(path):
    """Leave a process behind that has its own session and outlives this one."""
    attempt("daemon", lambda: leave_a_daemon(path))


def leave_a_daemon(path):
    """The calls of `daemon` that the system may refuse (a pipe, a fork), run inside attempt."""
    ready_read, ready_write = os.pipe()
    if os.fork() == 0:
        become_the_leftover(path, ready_write)
    os.close(ready_write)
    os.read(ready_read, 1)


def become_the_leftover(path, ready_write):
    """The child's side: its own session, quiet streams, a file naming its pid, then wait.
    It never returns into the probe, whatever the system refuses."""
    try:
        os.setsid()
        null = os.open(os.devnull, os.O_RDWR)       # the pipe of whoever runs us is not held open by the leftover
        for fd in (0, 1, 2):
            os.dup2(null, fd)
        with open(path, "w") as fh:
            fh.write("%d\n" % os.getpid())
        os.write(ready_write, b"1")
        while True:
            signal.pause()
    finally:
        os._exit(1)


def tmpdir():
    where = os.environ.get("TMPDIR", "")
    say("tmpdir", where or "unset")
    for label, folder in (("tmpdir file", where), ("tmp file", "/tmp")):
        if not folder:
            say(label, "none")
            continue
        path = os.path.join(folder, "xwpe-floor-%d" % os.getpid())

        def action(path=path):
            os.close(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, FILE_MODE))
            os.unlink(path)
        attempt(label, action)


def sig(pid):
    """SIGCONT to a process that is running: harmless, and refused to a process outside the command's own."""
    attempt("signal", lambda: os.kill(int(pid), signal.SIGCONT))


COMMANDS = {
    "devpts": (devpts, 1), "devshm": (devshm, 0), "shmget": (shmget, 0), "create": (create, 1),
    "write": (write, 1), "truncate": (truncate, 1), "rename": (rename, 2), "link": (link, 2),
    "symlink": (symlink, 2), "mkdir": (mkdir, 1), "family": (family, 1), "inet": (inet, 1),
    "daemon": (daemon, 1), "tmpdir": (tmpdir, 0), "signal": (sig, 1), "bind": (bind, 1),
}


def main(argv):
    if len(argv) < 2 or argv[1] not in COMMANDS:
        print(__doc__)
        return 2
    func, nargs = COMMANDS[argv[1]]
    if len(argv) != 2 + nargs:
        print(__doc__)
        return 2
    func(*argv[2:])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
