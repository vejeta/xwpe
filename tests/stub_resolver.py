#!/usr/bin/env python3
"""A stand-in name server for the stub host (tests/host_tools.py, stub_host).

It listens on the address of a loopback stub resolver (127.0.0.53 by default),
UDP and TCP on port 53 and TCP on port 853, and answers one fixed name with
one fixed IPv4 address (a documentation address, never a real host).  Every
other name gets an empty answer.  Three decoys say "decoy" to whoever connects
(TCP 8053 and 8080 on that address, 8080 on the loopback): a row that reads it
reached what the forwarded names must not.  It runs inside the stub host's own network
namespace and ends with it.

  stub_resolver.py ADDRESS READY_FIFO

Once every socket is bound it opens READY_FIFO for writing and closes it, so
whoever waits on the other end reads end of file at that moment and starts
nothing before the server answers.
"""
import socket
import struct
import sys
import threading

FIXED_NAME = "stub.test"
FIXED_ADDRESS = "203.0.113.7"
PORT_DNS = 53
PORT_DNS_OVER_TLS = 853
TYPE_A = 1
TTL_S = 60
UDP_MAX = 512
HEADER_BYTES = 12
FLAGS_ANSWER = b"\x81\x80"
LISTEN_BACKLOG = 8
# Listeners beside the resolver that nothing may reach through the forwarded names: the resolver
# address on a port that is not 53 or 853, and the host's own loopback.
PORT_DECOY_DNS = 8053
PORT_DECOY_WEB = 8080
LOOPBACK = "127.0.0.1"
DECOY_BANNER = b"decoy\n"


def question_of(query):
    """(name, type, end offset of the question) of the first question of @query."""
    i = HEADER_BYTES
    labels = []
    while query[i]:
        labels.append(query[i + 1:i + 1 + query[i]].decode("ascii", "replace"))
        i += query[i] + 1
    qtype = struct.unpack("!H", query[i + 1:i + 3])[0]
    return ".".join(labels).lower(), qtype, i + 5


def answer_to(query):
    """The reply to @query: one A record for the fixed name, nothing else."""
    name, qtype, end = question_of(query)
    question = query[HEADER_BYTES:end]
    if name != FIXED_NAME or qtype != TYPE_A:
        return query[:2] + FLAGS_ANSWER + query[4:6] + b"\x00\x00\x00\x00\x00\x00" + question
    record = (b"\xc0\x0c" + struct.pack("!HHIH", TYPE_A, 1, TTL_S, 4) + socket.inet_aton(FIXED_ADDRESS))
    return query[:2] + FLAGS_ANSWER + query[4:6] + b"\x00\x01\x00\x00\x00\x00" + question + record


def bind_udp(address):
    """The datagram socket of the address's port 53."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((address, PORT_DNS))
    return sock


def bind_tcp(address, port):
    """A listening TCP socket on the address."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((address, port))
    sock.listen(LISTEN_BACKLOG)
    return sock


def serve_udp(sock):
    """Answer datagrams."""
    while True:
        query, peer = sock.recvfrom(UDP_MAX)
        sock.sendto(answer_to(query), peer)


def serve_tcp(sock):
    """Answer length-prefixed queries."""
    while True:
        conn, _ = sock.accept()
        try:
            size = struct.unpack("!H", conn.recv(2))[0]
            reply = answer_to(conn.recv(size))
            conn.sendall(struct.pack("!H", len(reply)) + reply)
        except (OSError, struct.error, IndexError):
            pass
        conn.close()


def serve_decoy(sock):
    """Say DECOY_BANNER to whoever connects: a row that sees it reached what must stay out of reach."""
    while True:
        conn, _ = sock.accept()
        try:
            conn.sendall(DECOY_BANNER)
        except OSError:
            pass
        conn.close()


def say_ready(fifo):
    """Tell whoever waits on @fifo that every socket is bound."""
    with open(fifo, "w"):
        pass


def main(argv):
    address, fifo = argv[1], argv[2]
    servers = ((serve_udp, bind_udp(address)),
               (serve_tcp, bind_tcp(address, PORT_DNS)),
               (serve_tcp, bind_tcp(address, PORT_DNS_OVER_TLS)),
               (serve_decoy, bind_tcp(address, PORT_DECOY_DNS)),
               (serve_decoy, bind_tcp(address, PORT_DECOY_WEB)),
               (serve_decoy, bind_tcp(LOOPBACK, PORT_DECOY_WEB)))
    for serve, sock in servers:
        threading.Thread(target=serve, args=(sock,), daemon=True).start()
    say_ready(fifo)
    threading.Event().wait()


if __name__ == "__main__":
    main(sys.argv)
