"""A small FUSE folder that stops answering when told to.  Run inside `unshare -Urm`.

usage: deadfs.py MOUNTPOINT FLAGFILE SECONDS -- command...
The folder holds a.txt, b.txt and many/f0..f99.  While FLAGFILE exists no request is
answered: a stat, open or read on it sleeps in the kernel, as on a dead network mount.
The command replaces this process.  The server ends with it, or after SECONDS, and
either end frees every caller, so a red row cannot leave a sleeper behind."""
import ctypes, errno, os, signal, stat, struct, sys

FUSE_DEVICE = "/dev/fuse"
PR_SET_PDEATHSIG = 1

mnt, flag, secs = sys.argv[1], sys.argv[2], int(sys.argv[3])
cmd = sys.argv[5:]
FILES = {2: (b"a.txt", b"alpha one\n" * 200), 3: (b"b.txt", b"bravo two\n" * 200)}
MANY = 4
for i in range(100):
    FILES[10 + i] = (b"f%d" % i, b"x\n")

libc = ctypes.CDLL(None, use_errno=True)
fd = os.open(FUSE_DEVICE, os.O_RDWR)
opts = "fd=%d,rootmode=40000,user_id=0,group_id=0" % fd
if libc.mount(b"deadfs", mnt.encode(), b"fuse.deadfs", 0, opts.encode()) != 0:
    sys.exit("mount: " + os.strerror(ctypes.get_errno()))


def attr(ino):
    if ino in (1, MANY):
        mode, size = stat.S_IFDIR | 0o755, 0
    else:
        mode, size = stat.S_IFREG | 0o644, len(FILES[ino][1])
    return struct.pack("<QQQQQQIIIIIIIIII", ino, size, (size + 511) // 512, 1, 1, 1,
                       0, 0, 0, mode, 1, 0, 0, 0, 4096, 0)


def look(parent, name):
    if parent == 1 and name == b"many":
        return MANY
    for ino, (n, _) in FILES.items():
        if n == name and (ino >= 10) == (parent == MANY):
            return ino
    return 0


def names(ino):
    out = [(ino, b".", 4), (1, b"..", 4)]
    if ino == 1:
        out += [(2, b"a.txt", 8), (3, b"b.txt", 8), (MANY, b"many", 4)]
    else:
        out += [(k, v[0], 8) for k, v in FILES.items() if k >= 10]
    return out


def readdir(ino, off, size):
    buf = b""
    for i, (n, name, kind) in enumerate(names(ino)):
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
        if not got:
            return -errno.ENOENT
        return struct.pack("<QQQQII", got, 0, 0, 0, 0, 0) + attr(got)
    if op == 3:                                        # GETATTR
        return struct.pack("<QII", 0, 0, 0) + attr(ino)
    if op in (14, 27):                                 # OPEN, OPENDIR
        return struct.pack("<QII", 0, 0, 0)
    if op == 15:                                       # READ
        fh, off, size = struct.unpack_from("<QQI", body)
        return FILES[ino][1][off:off + size]
    if op == 28:                                       # READDIR
        fh, off, size = struct.unpack_from("<QQI", body)
        return readdir(ino, off, size)
    if op == 17:                                       # STATFS
        return b"\0" * 80
    if op in (18, 25, 29):                             # FLUSH, RELEASE, RELEASEDIR
        return b""
    return -errno.ENOSYS


def serve():
    """Answer the kernel until the command ends or the time is up."""
    libc.prctl(PR_SET_PDEATHSIG, signal.SIGKILL)
    quiet = os.open(os.devnull, os.O_RDWR)
    for std in (0, 1, 2):
        os.dup2(quiet, std)             # the command's terminal is not held open
    signal.alarm(secs)
    while True:
        try:
            req = os.read(fd, 1 << 18)
        except OSError as e:
            if e.errno in (errno.ENOENT, errno.EINTR):
                continue
            os._exit(0)
        ln, op, uniq, ino = struct.unpack_from("<IIQQ", req)
        if op in (2, 42, 36):                          # FORGET, BATCH_FORGET, INTERRUPT
            continue
        if op != 26 and os.path.exists(flag):
            continue                                   # dead: nobody answers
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
