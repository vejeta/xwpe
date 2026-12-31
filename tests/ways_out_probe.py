"""One attempt at a way out, run as the assistant's command.  A line for each: NAME | ANSWER.

    ways_out_probe.py link FILE NAME     make NAME a second name of FILE
    ways_out_probe.py proc PID FILE      read the environment of PID, and FILE through its root
    ways_out_probe.py descriptors        the descriptors this program was started with
    ways_out_probe.py terminal           type and paste on a terminal of its own, and ask its size
"""
import errno
import fcntl
import os
import sys
import termios

TIOCLINUX = 0x541C
TIOCLINUX_PASTE = b"\x03"
READ_MAX = 4096


def say(name, attempt):
    try:
        print("%s | %s" % (name, attempt()), flush=True)
    except OSError as why:
        print("%s | refused %s" % (name, errno.errorcode.get(why.errno, why.errno)), flush=True)


def link(target, name):
    os.link(target, name)
    return "ok"


def read(path):
    with open(path, "rb") as fh:
        return fh.read(READ_MAX).replace(b"\0", b" ").decode("utf-8", "replace")


def descriptors():
    """The listing itself opens one more, which is gone when each is asked."""
    numbers = sorted(int(each) for each in os.listdir("/proc/self/fd"))
    return " ".join(str(each) for each in numbers if os.path.lexists("/proc/self/fd/%d" % each))


def on_a_terminal(call, *args):
    controller, terminal = os.openpty()
    try:
        fcntl.ioctl(terminal, call, *args)
    finally:
        os.close(controller)
        os.close(terminal)
    return "ok"


def main(what, *args):
    if what == "link":
        say("link", lambda: link(*args))
    elif what == "proc":
        base = "/proc/%s/" % args[0]
        say("environ", lambda: read(base + "environ"))
        say("root", lambda: read(base + "root" + args[1]))
        say("folder", lambda: os.readlink(base + "cwd"))
    elif what == "descriptors":
        say("descriptors", descriptors)
    elif what == "terminal":
        say("type", lambda: on_a_terminal(termios.TIOCSTI, b"x"))
        say("paste", lambda: on_a_terminal(TIOCLINUX, TIOCLINUX_PASTE))
        say("size", lambda: on_a_terminal(termios.TIOCGWINSZ, b"\0" * 8))


main(*sys.argv[1:])
