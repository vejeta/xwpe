#!/usr/bin/env python3
"""A stand-in server for the peers of the stub network (tests/stub_net.py).

It listens on each ADDRESS:PORT[:KIND] it is given, TCP only, and for every
connection it takes it writes one line to LOG: the address the connection
arrived at, the port, and who connected.  A row counts the lines to know
whether a program reached the peer.  It runs inside the stub host's own
namespaces and ends with them.

  peer_server.py LOG READY_FIFO ADDRESS:PORT[:KIND] ...

An IPv6 address is written in brackets: [2001:db8:78::9]:8443.
KIND is `banner` (the default: the server writes `peer ADDRESS PORT` and
closes), `connect` (a stand-in proxy: it reads a request head, answers
`HTTP/1.1 200` and writes the banner, so a client knows it went through) or
`http` (a stand-in model server: it logs the request line and answers 200).

Once every socket is bound it opens READY_FIFO for writing and closes it, so
whoever waits on the other end reads end of file at that moment.
"""
import socket
import sys
import threading

LISTEN_BACKLOG = 16
HEAD_END = b"\r\n\r\n"
HEAD_MAX = 4096
KIND_BANNER = "banner"
KIND_CONNECT = "connect"
KIND_HTTP = "http"
HTTP_ANSWER = b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}"
LOG_LOCK = threading.Lock()


def parse_listener(text):
    """(address, port, kind) of an ADDRESS:PORT[:KIND] word."""
    if text.startswith("["):
        address, _, rest = text[1:].partition("]")
        parts = rest.lstrip(":").split(":")
    else:
        pieces = text.split(":")
        address, parts = pieces[0], pieces[1:]
    kind = parts[1] if len(parts) > 1 else KIND_BANNER
    return address, int(parts[0]), kind


def bind_listener(address, port):
    """A listening TCP socket on @address and @port, IPv4 or IPv6."""
    family = socket.AF_INET6 if ":" in address else socket.AF_INET
    sock = socket.socket(family, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    where = socket.getaddrinfo(address, port, family, socket.SOCK_STREAM, 0,
                               socket.AI_PASSIVE | socket.AI_NUMERICHOST)[0][4]
    sock.bind(where)
    sock.listen(LISTEN_BACKLOG)
    return sock


def note(log, line):
    """Append @line to the log."""
    with LOG_LOCK, open(log, "a") as fh:
        fh.write(line + "\n")


def read_head(conn):
    """The request head a proxy client sent, up to its blank line."""
    head = b""
    while HEAD_END not in head and len(head) < HEAD_MAX:
        chunk = conn.recv(512)
        if not chunk:
            break
        head += chunk
    return head


def talk(conn, log, kind):
    """Serve one connection: log it, then answer as @kind says."""
    try:
        local = conn.getsockname()
        remote = conn.getpeername()
        note(log, "%s:%d from %s" % (local[0], local[1], remote[0]))
        banner = ("peer %s %d\n" % (local[0], local[1])).encode()
        if kind == KIND_CONNECT:
            head = read_head(conn).split(b"\r\n", 1)[0].decode("ascii", "replace")
            note(log, "request %s" % head)
            conn.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
        if kind == KIND_HTTP:
            head = read_head(conn).split(b"\r\n", 1)[0].decode("ascii", "replace")
            note(log, "request %s" % head)
            conn.sendall(HTTP_ANSWER)
            return
        conn.sendall(banner)
    except OSError:
        return
    finally:
        conn.close()


def serve(sock, log, kind):
    """Accept connections on @sock for ever."""
    while True:
        try:
            conn, _ = sock.accept()
        except OSError:
            return
        threading.Thread(target=talk, args=(conn, log, kind), daemon=True).start()


def main(argv):
    log, ready = argv[1], argv[2]
    threads = []
    for word in argv[3:]:
        address, port, kind = parse_listener(word)
        sock = bind_listener(address, port)
        threads.append(threading.Thread(target=serve, args=(sock, log, kind), daemon=True))
    for thread in threads:
        thread.start()
    with open(ready, "w"):
        pass
    for thread in threads:
        thread.join()


if __name__ == "__main__":
    main(sys.argv)
