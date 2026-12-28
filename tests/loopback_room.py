"""A room whose only network is its own loopback, with the stand-in servers still in the row's hands.

A row that looks for model servers must never reach one that runs on this machine, also when the editor under
test is broken and asks an address the row did not mean.  The editor therefore runs in a network namespace of
its own.  The stand-ins stay threads of the test, so a row reads what they were asked: their listening sockets
are made by a holder inside the room and handed out over a socket pair, and a socket keeps the network it was
made in.  In the room every port is free, the usual ones of a model server included.

Run as a program this file is the holder: ``loopback_room.py FD`` answers each "PORT HOST" on FD with a
listening socket, until the other end is closed.
"""
import os
import shlex
import shutil
import socket
import subprocess
import sys

# What a row declares to get a room: a host that gives namespaces of its own (nsenter, the way into them,
# ships with the unshare that makes them).
ROOM_NEEDS = ("fact:stub-host",)
ROOM_START_S = 20.0
ROOM_END_S = 10.0
ROOM_BACKLOG = 16
ASK_BYTES = 256
UP = b"up"
SET_UP = '"$1" link set lo up && shift && exec "$@"'


class Room:
    """The room and its holder.  close() ends both."""

    def __init__(self):
        self.control, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.control.settimeout(ROOM_START_S)
        try:
            self.holder = subprocess.Popen(
                [shutil.which("unshare"), "-U", "--map-current-user", "--keep-caps", "-n", "sh", "-c", SET_UP, "sh",
                 shutil.which("ip"), sys.executable, os.path.abspath(__file__), str(theirs.fileno())],
                pass_fds=(theirs.fileno(),))
        finally:
            theirs.close()
        if self.control.recv(ASK_BYTES) != UP:
            self.close()
            raise RuntimeError("the loopback room did not start")

    def listen(self, host="127.0.0.1", port=0):
        """A socket that listens in the room at @host, on @port or on any free one."""
        self.control.send(("%d %s" % (port, host)).encode())
        said, fds, _flags, _addr = socket.recv_fds(self.control, ASK_BYTES, 1)
        if not fds:
            raise OSError("no socket at %s port %d in the room: %s" % (host, port, said.decode()))
        return socket.socket(fileno=fds[0])

    def program(self, folder, real):
        """Return a script in @folder, of @real's name, that runs @real inside the room."""
        folder.mkdir(exist_ok=True)
        path = folder / os.path.basename(real)
        path.write_text("#!/bin/sh\nexec %s -t %d -U -n --preserve-credentials -- %s \"$@\"\n"
                        % (shlex.quote(shutil.which("nsenter")), self.holder.pid,
                           shlex.quote(os.path.abspath(real))))
        path.chmod(0o755)
        return str(path)

    def close(self):
        self.control.close()                  # the holder ends when it reads the end
        self.holder.wait(ROOM_END_S)


def _listening(host, port):
    family = socket.AF_INET6 if ":" in host else socket.AF_INET
    made = socket.socket(family, socket.SOCK_STREAM)
    made.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    made.bind((host, port))
    made.listen(ROOM_BACKLOG)
    return made


def main(argv):
    """Hand out a listening socket for each "PORT HOST" read from the descriptor @argv[0]."""
    control = socket.socket(fileno=int(argv[0]))
    control.send(UP)
    for asked in iter(lambda: control.recv(ASK_BYTES), b""):
        _hand_out(control, asked)


def _hand_out(control, asked):
    """Answer one "PORT HOST": the listening socket on @control, or why there is none."""
    port, host = asked.decode().split(" ", 1)
    try:
        made = _listening(host, int(port))
    except OSError as exc:
        control.send(str(exc).encode())
        return
    with made:
        socket.send_fds(control, [b"ok"], [made.fileno()])


if __name__ == "__main__":
    main(sys.argv[1:])
