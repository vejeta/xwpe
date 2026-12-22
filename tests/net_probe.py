#!/usr/bin/env python3
"""The program a row runs inside the sandbox to see what its network gives.

  net_probe.py [--quick] [--lookup NAME] [--resolv] [--env NAME] LABEL=HOST:PORT ...

For each LABEL=HOST:PORT it opens a TCP connection and prints one line,
`LABEL: ok <what the peer wrote>` or `LABEL: fail <errno name> <seconds>`.
HOST may be an IPv6 address in brackets.  --lookup NAME prints
`lookup: <address>` or `lookup: fail`; --resolv prints the resolver file
between `resolv:` and `end-resolv`; --env NAME prints `env NAME: <value>`
(`None` when it is not set).  It writes to its standard output only.
"""
import errno
import socket
import sys
import time

CONNECT_TIMEOUT_S = 4
BANNER_BYTES = 64
RESOLV_FILE = "/etc/resolv.conf"


def split_target(word):
    """(label, host, port) of a LABEL=HOST:PORT word; HOST may be [v6]."""
    label, _, rest = word.partition("=")
    host, _, port = rest.rpartition(":")
    return label, host.strip("[]"), int(port)


def banner_of(sock):
    """The first line the peer wrote, or an empty text when it wrote none."""
    try:
        return sock.recv(BANNER_BYTES).decode("ascii", "replace").strip()
    except OSError:
        return ""


def try_connect(host, port):
    """`ok <banner>` or `fail <errno name> <seconds>` for one connection."""
    family = socket.AF_INET6 if ":" in host else socket.AF_INET
    sock = socket.socket(family, socket.SOCK_STREAM)
    sock.settimeout(CONNECT_TIMEOUT_S)
    started = time.monotonic()
    try:
        sock.connect((host, port))
        return "ok " + banner_of(sock)
    except OSError as exc:
        name = errno.errorcode.get(exc.errno, "TIMEOUT" if isinstance(exc, socket.timeout) else "ERR")
        return "fail %s %.2f" % (name, time.monotonic() - started)
    finally:
        sock.close()


def show_lookup(name):
    """Print what the name resolves to."""
    started = time.monotonic()
    try:
        print("lookup: %s" % socket.gethostbyname(name))
    except OSError:
        print("lookup: fail")
    print("took: %.2f" % (time.monotonic() - started))


def show_resolv():
    """Print the resolver file the program reads."""
    print("resolv:")
    try:
        with open(RESOLV_FILE) as fh:
            sys.stdout.write(fh.read())
    except OSError as exc:
        print("unreadable %s" % errno.errorcode.get(exc.errno, "?"))
    print("end-resolv")


def no_banner(sock):
    """What --quick reads of a peer: nothing, so a port that only accepts is `ok` at once."""
    return ""


def main(argv):
    import os
    args = list(argv[1:])
    while args:
        word = args.pop(0)
        if word == "--quick":
            globals()["banner_of"] = no_banner
        elif word == "--lookup":
            show_lookup(args.pop(0))
        elif word == "--resolv":
            show_resolv()
        elif word == "--env":
            name = args.pop(0)
            print("env %s: %s" % (name, os.environ.get(name)))
        else:
            label, host, port = split_target(word)
            print("%s: %s" % (label, try_connect(host, port)))
        sys.stdout.flush()


if __name__ == "__main__":
    main(sys.argv)
