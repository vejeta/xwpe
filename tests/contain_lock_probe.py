"""What a held command can still ask of the kernel, one line per question.

Run as the command of `xwpe-contain --stage2` (or as an assistant command), it
tries the system calls the helper's filter is there to refuse and prints one
line each, so a test reads what the filter did without reading any other
process.  A call the filter answers by ending the process (a foreign system
call number) prints nothing: the test reads how the process ended.

    contain_lock_probe.py uring        io_uring_setup(2)
    contain_lock_probe.py clone3       clone3(2) with no arguments
    contain_lock_probe.py unshare      unshare(CLONE_NEWUSER)
    contain_lock_probe.py clone        clone(CLONE_NEWUSER)
    contain_lock_probe.py vmread       process_vm_readv(2) on this process itself
    contain_lock_probe.py x32          getpid through the x32 system call table
    contain_lock_probe.py i386         getpid through the 32-bit table (int 0x80)
    contain_lock_probe.py truncate P   truncate(2) of the file P to nothing
    contain_lock_probe.py socket KIND  socket(2) of KIND: tcp, udp, raw or unix
    contain_lock_probe.py signal PID   send SIGCONT to PID: may this process signal it
    contain_lock_probe.py others PID   change how PID runs (0: this process itself), to the
                                       values it has: one line for each call that takes a number
    contain_lock_probe.py read PID     only read the limits of PID
    contain_lock_probe.py kind         change priorities by group and by user, for a number that is
                                       nobody's: ESRCH where the call is let through

Each prints `<name>: <word>` where the word is `ok` (the call worked) or the
error's name (`ENOSYS`, `EPERM`, `EACCES`).  Standard library only.
"""
import ctypes
import errno
import mmap
import os
import platform
import resource
import signal
import socket
import struct
import sys

SYS_X86_64 = {"io_uring_setup": 425, "clone3": 435, "unshare": 272, "clone": 56,
              "process_vm_readv": 310, "getpid": 39, "prlimit64": 302, "setpriority": 141,
              "ioprio_set": 251, "sched_setscheduler": 144, "sched_setparam": 142, "sched_setattr": 314}
SYS_AARCH64 = {"io_uring_setup": 425, "clone3": 435, "unshare": 97, "clone": 220,
               "process_vm_readv": 270, "getpid": 172, "prlimit64": 261, "setpriority": 140,
               "ioprio_set": 30, "sched_setscheduler": 119, "sched_setparam": 118, "sched_setattr": 274}
# setpriority's and ioprio_set's kinds of target, and sched_setattr's "keep what it has".
PRIO_PROCESS, PRIO_PGRP, PRIO_USER = 0, 1, 2
IOPRIO_WHO_PROCESS, IOPRIO_WHO_PGRP, IOPRIO_WHO_USER = 1, 2, 3
NOBODY = 0x7ffffff0             # above every process number Linux gives, and no user's
SCHED_KEEP_POLICY_AND_PARAMS = 0x18
SCHED_ATTR_BYTES = 48
X32_BIT = 0x40000000
CLONE_NEWUSER = 0x10000000
SIGCHLD = 17
I386_GETPID_CODE = bytes([0xB8, 0x14, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xC3])  # mov eax,20; int 0x80; ret
URING_PARAMS_BYTES = 120
IOVEC = ctypes.c_size_t * 2

libc = ctypes.CDLL(None, use_errno=True)
libc.syscall.restype = ctypes.c_long


def table():
    """The system call numbers of this machine, or None for one this probe does not know."""
    machine = platform.machine()
    if machine == "x86_64":
        return SYS_X86_64
    if machine == "aarch64":
        return SYS_AARCH64
    return None


def say(name, result):
    """Print one line and nothing else."""
    print("%s: %s" % (name, result), flush=True)


def answer(ret):
    """`ok`, or the name of the error the last call left."""
    if ret >= 0:
        return "ok"
    return errno.errorcode.get(ctypes.get_errno(), "errno %d" % ctypes.get_errno())


def probe_uring(_args):
    nums = table()
    params = ctypes.create_string_buffer(URING_PARAMS_BYTES)
    ret = libc.syscall(nums["io_uring_setup"], 1, params)
    if ret >= 0:
        os.close(ret)
    say("uring", answer(ret))


def probe_clone3(_args):
    ret = libc.syscall(table()["clone3"], None, 0)
    err = ctypes.get_errno()
    say("clone3", "ENOSYS" if ret < 0 and err == errno.ENOSYS else "present")


def probe_unshare(_args):
    say("unshare", answer(libc.syscall(table()["unshare"], CLONE_NEWUSER)))


def probe_clone(_args):
    pid = libc.syscall(table()["clone"], CLONE_NEWUSER | SIGCHLD, 0, 0, 0, 0)
    if pid == 0:
        os._exit(0)
    if pid > 0:
        os.waitpid(pid, 0)
    say("clone", answer(pid))


def probe_vmread(_args):
    buf = ctypes.create_string_buffer(8)
    local = IOVEC(ctypes.addressof(buf), 8)
    remote = IOVEC(ctypes.addressof(buf), 8)
    ret = libc.syscall(table()["process_vm_readv"], os.getpid(), ctypes.byref(local), 1,
                       ctypes.byref(remote), 1, 0)
    say("vmread", answer(ret))


def probe_x32(_args):
    ret = libc.syscall(table()["getpid"] | X32_BIT)
    say("x32", "ok" if ret == os.getpid() else answer(ret))


def guarded(name, action):
    """The value of @action, a call the system may refuse.  A refusal (an
    OSError) is said as one line, the error's name, and the answer is None:
    the probe ends with its line instead of a traceback that prints none."""
    try:
        return action()
    except OSError as exc:
        say(name, errno.errorcode.get(exc.errno, "errno %s" % exc.errno))
        return None


def map_executable_page():
    """A writable and executable page: a policy that forbids W^X refuses it."""
    return mmap.mmap(-1, mmap.PAGESIZE, prot=mmap.PROT_READ | mmap.PROT_WRITE | mmap.PROT_EXEC)


def probe_i386(_args):
    page = guarded("i386", map_executable_page)
    if page is None:
        return
    page.write(I386_GETPID_CODE)
    addr = ctypes.addressof(ctypes.c_char.from_buffer(page))
    func = ctypes.CFUNCTYPE(ctypes.c_int)(addr)
    ret = func()
    say("i386", "ok" if ret == os.getpid() else "wrong %d" % ret)


def probe_truncate(args):
    try:
        os.truncate(args[0], 0)
        say("truncate", "ok")  # gnu-ok: the probe's own word for the system call, no command runs
    except OSError as exc:
        say("truncate", errno.errorcode.get(exc.errno, exc.errno))  # gnu-ok: the probe's own word, no command runs


def probe_signal(args):
    """Send a signal that changes nothing in a running process (it only resumes a stopped one)."""
    try:
        os.kill(int(args[0]), signal.SIGCONT)
        say("signal", "ok")
    except OSError as exc:
        say("signal", errno.errorcode.get(exc.errno, exc.errno))


def probe_others(args):
    """Every call sets what the process already has, so an answer of ok changes nothing."""
    pid, nums = int(args[0]), table()
    limits = (ctypes.c_uint64 * 2)(*[value & 0xffffffffffffffff
                                     for value in resource.getrlimit(resource.RLIMIT_CORE)])
    param = ctypes.c_int(0)
    attr = ctypes.create_string_buffer(struct.pack("=IIQ", SCHED_ATTR_BYTES, 0, SCHED_KEEP_POLICY_AND_PARAMS),
                                       SCHED_ATTR_BYTES)
    nice = libc.getpriority(PRIO_PROCESS, pid)
    for name, call in (
            ("prlimit64", (pid, resource.RLIMIT_CORE, ctypes.byref(limits), None)),
            ("setpriority", (PRIO_PROCESS, pid, nice)),
            ("ioprio_set", (IOPRIO_WHO_PROCESS, pid, 0)),
            ("sched_setscheduler", (pid, 0, ctypes.byref(param))),
            ("sched_setparam", (pid, ctypes.byref(param))),
            ("sched_setattr", (pid, attr, 0))):
        say(name, answer(libc.syscall(nums[name], *call)))


def probe_kind(_args):
    """A group or a user is many processes, with number 0 too.  The group asked about is the
    probe's own, with nobody else in it, and it is given what it has; the user's number is
    nobody's, so a call that is let through changes nothing and answers ESRCH."""
    nums = table()
    if os.getpgrp() != os.getpid():
        os.setpgid(0, 0)
    now = os.getpriority(os.PRIO_PROCESS, 0)
    say("setpriority group", answer(libc.syscall(nums["setpriority"], PRIO_PGRP, 0, now)))
    say("ioprio_set group", answer(libc.syscall(nums["ioprio_set"], IOPRIO_WHO_PGRP, 0, 0)))
    say("setpriority user", answer(libc.syscall(nums["setpriority"], PRIO_USER, NOBODY, 0)))
    say("ioprio_set user", answer(libc.syscall(nums["ioprio_set"], IOPRIO_WHO_USER, NOBODY, 0)))


def probe_read(args):
    """What `prlimit --pid` asks: the limits another process has, with no new value."""
    limits = (ctypes.c_uint64 * 2)()
    say("read", answer(libc.syscall(table()["prlimit64"], int(args[0]), resource.RLIMIT_CORE, None,
                                    ctypes.byref(limits))))


SOCKET_KINDS = {"tcp": (socket.AF_INET, socket.SOCK_STREAM), "udp": (socket.AF_INET, socket.SOCK_DGRAM),
                "raw": (socket.AF_INET, socket.SOCK_RAW), "unix": (socket.AF_UNIX, socket.SOCK_STREAM)}


def probe_socket(args):
    family, kind = SOCKET_KINDS[args[0]]
    try:
        socket.socket(family, kind).close()
        say("socket " + args[0], "ok")
    except OSError as exc:
        say("socket " + args[0], errno.errorcode.get(exc.errno, exc.errno))


PROBES = {"uring": (probe_uring, 0), "clone3": (probe_clone3, 0), "unshare": (probe_unshare, 0),
          "clone": (probe_clone, 0), "vmread": (probe_vmread, 0), "x32": (probe_x32, 0),
          "i386": (probe_i386, 0), "truncate": (probe_truncate, 1), "socket": (probe_socket, 1),
          "signal": (probe_signal, 1), "others": (probe_others, 1), "kind": (probe_kind, 0),
          "read": (probe_read, 1)}


def main(argv):
    """Run one probe; 2 for a command line that names none, 3 for a machine it cannot ask."""
    if len(argv) < 2 or argv[1] not in PROBES:
        print(__doc__)
        return 2
    func, nargs = PROBES[argv[1]]
    if len(argv) != 2 + nargs:
        print(__doc__)
        return 2
    if argv[1] not in ("truncate", "socket", "i386", "signal") and table() is None:  # gnu-ok: probe names, no command runs
        say(argv[1], "unknown machine")
        return 3
    func(argv[2:])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
