"""A small FUSE folder that stops answering when told to.  Run inside `unshare -Urm`.

usage: deadfs.py MOUNTPOINT FLAGFILE SECONDS -- command...
The folder holds a.txt, b.txt, d1/x, d2/x and many/f0..f99, and takes new files and writes.  While
FLAGFILE exists no request is answered: a stat, open or read on it sleeps in the kernel,
as on a dead network mount.  The command replaces this process.  The server ends with it,
or after SECONDS, and either end frees every caller, so a red row cannot leave a sleeper
behind.  On SIGUSR1 to the server the mount is taken away (lazily), the folder is mounted
anew at the same place and FLAGFILE is removed; what was asked of the old mount stays
unanswered.  With "hold" in FLAGFILE the folder is slow instead of dead: requests are kept,
and on SIGUSR2 FLAGFILE is removed and they are answered.  With "slow S" in it each request
is answered S seconds after it is taken up, as on a slow network, and with "slow S full" a write
finds no space there.  With "at OP ..." the folder is quick until the first request of one of these
FUSE opcodes (or OP/NODE: on that file only), which it keeps as with "hold", and writes "hold" into FLAGFILE: a folder that dies in
the middle of a Save.  With "nolist" in it everything is answered but the reading of a folder: a mount
that dies in the middle of a list.  With DEADFS_OUTLIVES set the
server stays after the command has ended, up to SECONDS, for a child the command left
writing.  DEADFS_MODE gives a.txt another mode (octal).  With DEADFS_NAMES set the folder also renames, makes
and reads symbolic links and removes folders; without it each of these gets "not implemented" there."""
import ctypes, errno, os, select, signal, stat, struct, sys, time

FUSE_DEVICE = "/dev/fuse"
PR_SET_PDEATHSIG = 1
ROOT, MANY = 1, 4
READDIRS = (28, 44)                                    # READDIR, READDIRPLUS
FATTR_MODE, FATTR_SIZE = 1, 8
NAME_MAX = 255

mnt, flag, secs = sys.argv[1], sys.argv[2], int(sys.argv[3])
cmd = sys.argv[5:]


class Node:
    """A file (data) or a folder (kids)."""

    def __init__(self, parent, name, mode, data=b""):
        self.parent, self.name, self.mode, self.data = parent, name, mode, bytearray(data)
        self.mtime = 1


NODES = {ROOT: Node(0, b"", stat.S_IFDIR | 0o755),
         2: Node(ROOT, b"a.txt", stat.S_IFREG | 0o644, b"alpha one\n" * 200),
         3: Node(ROOT, b"b.txt", stat.S_IFREG | 0o644, b"bravo two\n" * 200),
         MANY: Node(ROOT, b"many", stat.S_IFDIR | 0o755),
         5: Node(ROOT, b"d1", stat.S_IFDIR | 0o755),
         6: Node(ROOT, b"d2", stat.S_IFDIR | 0o755),
         7: Node(5, b"x", stat.S_IFREG | 0o644, b"delta one\n"),
         8: Node(6, b"x", stat.S_IFREG | 0o644, b"delta two\n")}
if os.environ.get("DEADFS_MODE"):            # a.txt's mode, in octal; a node of this process, no file of the system's
    NODES[2].mode = stat.S_IFREG | int(os.environ["DEADFS_MODE"], 8)
for i in range(100):
    NODES[10 + i] = Node(MANY, b"f%d" % i, stat.S_IFREG | 0o644, b"x\n")
next_ino = 200

libc = ctypes.CDLL(None, use_errno=True)
MNT_DETACH = 2


held = []                              # requests of a slow folder, not answered yet


def mounted():
    """The folder mounted at @mnt, and the descriptor its requests come on."""
    got = os.open(FUSE_DEVICE, os.O_RDWR | os.O_NONBLOCK)
    opts = "fd=%d,rootmode=40000,user_id=0,group_id=0" % got
    if libc.mount(b"deadfs", mnt.encode(), b"fuse.deadfs", 0, opts.encode()) != 0:
        sys.exit("mount: " + os.strerror(ctypes.get_errno()))
    return got


fd = mounted()


def attr(ino):
    node = NODES[ino]
    size = 0 if stat.S_ISDIR(node.mode) else len(node.data)
    return struct.pack("<QQQQQQIIIIIIIIII", ino, size, (size + 511) // 512, node.mtime, node.mtime,
                       node.mtime, 0, 0, 0, node.mode, 1, 0, 0, 0, 4096, 0)


def look(parent, name):
    for ino, node in NODES.items():
        if node.parent == parent and node.name == name:
            return ino
    return 0


def entry(ino):
    return struct.pack("<QQQQII", ino, 0, 0, 0, 0, 0) + attr(ino)


def make(parent, name, mode):
    global next_ino
    next_ino += 1
    NODES[next_ino] = Node(parent, name, mode)
    return next_ino


def readdir(ino, off, size):
    names = [(ino, b".", 4), (ROOT, b"..", 4)]
    names += [(k, n.name, 4 if stat.S_ISDIR(n.mode) else 8) for k, n in NODES.items() if n.parent == ino]
    buf = b""
    for i, (n, name, kind) in enumerate(names):
        if i < off:
            continue
        e = struct.pack("<QQII", n, i + 1, len(name), kind) + name
        e += b"\0" * (-len(e) % 8)
        if len(buf) + len(e) > size:
            break
        buf += e
    return buf


def answer(op, ino, body):
    if op == 26:                                       # INIT
        major, minor, ra, fl = struct.unpack_from("<IIII", body)
        return struct.pack("<IIIIHHIIHHI", 7, 31, ra, 0, 12, 9, 65536, 1, 16, 0, 0) + b"\0" * 24
    if op == 1:                                        # LOOKUP
        got = look(ino, body.split(b"\0")[0])
        return entry(got) if got else -errno.ENOENT
    if op == 3:                                        # GETATTR
        return struct.pack("<QII", 0, 0, 0) + attr(ino)
    if op == 4:                                        # SETATTR
        valid, _, _, size = struct.unpack_from("<IIQQ", body)
        node = NODES[ino]
        if valid & FATTR_SIZE:
            del node.data[size:]
            node.data.extend(bytes(size - len(node.data)))
            node.mtime += 1
        if valid & FATTR_MODE:
            node.mode = struct.unpack_from("<I", body, 68)[0]
        return struct.pack("<QII", 0, 0, 0) + attr(ino)
    if op == 9:                                        # MKDIR
        mode = struct.unpack_from("<I", body)[0]
        return entry(make(ino, body[8:].split(b"\0")[0], stat.S_IFDIR | (mode & 0o7777)))
    if op == 10:                                       # UNLINK
        got = look(ino, body.split(b"\0")[0])
        if not got:
            return -errno.ENOENT
        NODES[got].parent = 0
        return b""
    if op in (14, 27):                                 # OPEN, OPENDIR
        return struct.pack("<QII", 0, 0, 0)
    if op == 15:                                       # READ
        fh, off, size = struct.unpack_from("<QQI", body)
        return bytes(NODES[ino].data[off:off + size])
    if op == 16:                                       # WRITE
        fh, off, size = struct.unpack_from("<QQI", body)
        node = NODES[ino]
        node.data.extend(bytes(max(0, off - len(node.data))))
        node.data[off:off + size] = body[40:40 + size]
        node.mtime += 1
        return struct.pack("<II", size, 0)
    if op == 17:                                       # STATFS
        return struct.pack("<QQQQQIIII", 1 << 20, 1 << 19, 1 << 19, 1 << 20, 1 << 19,
                           4096, NAME_MAX, 4096, 0) + b"\0" * 24
    if op == 28:                                       # READDIR
        fh, off, size = struct.unpack_from("<QQI", body)
        return readdir(ino, off, size)
    if op in (18, 20, 25, 29, 30):                     # RELEASE, FSYNC, FLUSH, RELEASEDIR, FSYNCDIR
        return b""
    if op == 35:                                       # CREATE
        mode = struct.unpack_from("<I", body, 4)[0]
        name = body[16:].split(b"\0")[0]
        got = look(ino, name) or make(ino, name, stat.S_IFREG | (mode & 0o7777))
        return entry(got) + struct.pack("<QII", 0, 0, 0)
    if os.environ.get("DEADFS_NAMES") and op in NAME_WORK:
        return NAME_WORK[op](ino, body)
    return -errno.ENOSYS


def rename(ino, body, head=8, flags=0):
    """RENAME: @head bytes of numbers, then the old and the new name.  RENAME_NOREPLACE is the one flag known."""
    old, new = body[head:].split(b"\0")[:2]
    folder = struct.unpack_from("<Q", body)[0]
    got, there = look(ino, old), look(folder, new)
    if not got:
        return -errno.ENOENT
    if flags & ~RENAME_NOREPLACE:
        return -errno.EINVAL
    if there and flags & RENAME_NOREPLACE:
        return -errno.EEXIST
    if there and there != got:
        NODES[there].parent = 0
    NODES[got].parent, NODES[got].name = folder, new
    return b""


def rename2(ino, body):
    return rename(ino, body, 16, struct.unpack_from("<I", body, 8)[0])


def symlink(ino, body):
    name, target = body.split(b"\0")[:2]
    got = make(ino, name, stat.S_IFLNK | 0o777)
    NODES[got].data.extend(target)
    return entry(got)


def rmdir(ino, body):
    got = look(ino, body.split(b"\0")[0])
    if not got:
        return -errno.ENOENT
    if any(node.parent == got for node in NODES.values()):
        return -errno.ENOTEMPTY
    NODES[got].parent = 0
    return b""


RENAME_NOREPLACE = 1
NAME_WORK = {5: lambda ino, body: bytes(NODES[ino].data), 6: symlink, 11: rmdir, 12: rename, 45: rename2}


def signals_kept():
    """The descriptor on which the two signals come, a byte each.

    They are taken between two requests: one that broke into the read lost the request just read,
    and its caller slept until the server ended."""
    told, tell = os.pipe2(os.O_NONBLOCK | os.O_CLOEXEC)
    signal.set_wakeup_fd(tell, warn_on_full_buffer=False)
    for one in (signal.SIGUSR1, signal.SIGUSR2):
        signal.signal(one, lambda signum, frame: None)
    return told


def serve():
    """Answer the kernel until the command ends or the time is up."""
    if os.environ.get("DEADFS_OUTLIVES"):
        os.setsid()                     # the hangup of the command's terminal does not reach it
    else:
        libc.prctl(PR_SET_PDEATHSIG, signal.SIGKILL)
    quiet = os.open(os.devnull, os.O_RDWR)
    for std in (0, 1, 2):
        os.dup2(quiet, std)             # the command's terminal is not held open
    signal.alarm(secs)
    told = signals_kept()
    global fd
    old = []                            # held open: a request of a mount taken away stays unanswered
    while True:
        ready, _, _ = select.select([told, fd], [], [])
        if told not in ready:
            answer_one()
        elif os.read(told, 1)[0] == signal.SIGUSR1:
            libc.umount2(mnt.encode(), MNT_DETACH)
            old.append(fd)
            fd = mounted()
            os.unlink(flag)
        else:
            os.unlink(flag)
            while held:
                reply(held.pop(0))


def answer_one():
    """The next request of the kernel, answered unless the folder is dead."""
    try:
        req = os.read(fd, 1 << 18)
    except OSError as e:
        if e.errno in (errno.ENOENT, errno.EINTR, errno.EAGAIN):
            return
        os._exit(0)
    op = struct.unpack_from("<I", req, 4)[0]
    if op in (2, 42, 36):                              # FORGET, BATCH_FORGET, INTERRUPT
        return
    if op != 26 and os.path.exists(flag):
        with open(flag) as fh:
            how = fh.read().split()
        if how[:1] == ["at"]:
            node = struct.unpack_from("<Q", req, 16)[0]
            if not {"%d" % op, "%d/%d" % (op, node)} & set(how[1:]):
                reply(req)                             # quick until the call it dies in
                return
            with open(flag, "w") as fh:
                fh.write("hold")                       # the sign that the call is there
            how = ["hold"]
        if how[:1] == ["hold"]:
            held.append(req)                           # answered when released
        if how[:1] == ["nolist"]:
            if op in READDIRS:
                return                                 # dies in the middle of a list
        elif how[:1] != ["slow"]:
            return                                     # dead: nobody answers
        else:
            time.sleep(float(how[1]))
            if op == 16 and how[2:] == ["full"]:
                refuse(req, errno.ENOSPC)
                return
    reply(req)


def refuse(req, why):
    """Answer the request @req with the error @why."""
    os.write(fd, struct.pack("<IiQ", 16, -why, struct.unpack_from("<Q", req, 8)[0]))


def reply(req):
    """Answer the request @req."""
    ln, op, uniq, ino = struct.unpack_from("<IIQQ", req)
    r = answer(op, ino, req[40:])
    err, data = (r, b"") if isinstance(r, int) else (0, r)
    try:
        os.write(fd, struct.pack("<IiQ", 16 + len(data), err, uniq) + data)
    except OSError:
        pass


if os.fork() == 0:
    serve()
os.close(fd)                            # the folder is mounted: a request waits for the server in the kernel
os.execvp(cmd[0], cmd)
