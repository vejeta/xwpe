"""A command the assistant runs cannot reach the services of this machine or its network.

With the network off the command has a network namespace of its own with only
a loopback device: a service on the machine's own loopback is not there, and
neither is a datagram's way out.  With the web switch on the command is given
the outside world through pasta, with the machine's own addresses and every
private, link-local and shared range blackholed, so a service bound to every
address of the machine, or one on the LAN, is still not reachable.

Each row makes its own listeners (TCP and UDP on the machine's loopback, a TCP
listener bound to every address) and asserts the command's connection or
datagram never arrives; on a tree with no sandbox it arrives and the row is
red.  The rows of the endpoint (the one forwarded port) belong to the pass
that makes the egress proxy.
"""
import socket
import threading

import pytest
from host_tools import needs
from contain_support import (python_command, install_probe, run_commands, probe_lines,
                             must_have_sandbox, pasta_available)

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

DEFAULT_ROUTE_VIA = "192.0.2.1"
OWN_ADDRESS = "192.0.2.2"


class TcpListener:
    """A TCP listener that counts the connections it accepts."""

    def __init__(self, host):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind((host, 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self.accepted = 0
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            self.accepted += 1
            conn.close()

    def close(self):
        self.sock.close()


class UdpListener:
    """A UDP socket that counts the datagrams it receives."""

    def __init__(self, host):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((host, 0))
        self.port = self.sock.getsockname()[1]
        self.received = 0
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                self.sock.recvfrom(64)
            except OSError:
                return
            self.received += 1

    def close(self):
        self.sock.close()


def _machine_address():
    """An IPv4 address of this machine that is not loopback, or None."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("192.0.2.77", 9))     # nothing is sent: it only picks the route
        address = probe.getsockname()[0]
    except OSError:
        return None
    finally:
        probe.close()
    return None if address.startswith("127.") or address == "0.0.0.0" else address


# @scenario SC-ai-contain-72
def test_with_the_network_off_the_machines_loopback_services_are_not_there(tmp_path):
    tcp = TcpListener("127.0.0.1")
    udp = UdpListener("127.0.0.1")
    try:
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, [python_command(tmp_path, "tcp", "127.0.0.1", str(tcp.port)),
                       python_command(tmp_path, "udp", "127.0.0.1", str(udp.port))])
        # the datagram was sent before the command ended and the session closed:
        # the listener's thread has long had it if it was ever to
    finally:
        tcp.close()
        udp.close()
    assert done, trace
    answer = probe_lines(outs[0]).get("tcp 127.0.0.1:%d" % tcp.port, "no line")
    assert answer.split()[0] in ("refused", "unreachable", "absent"), \
        "the command reached a service on the machine's loopback: %s" % answer
    assert tcp.accepted == 0, "the test's TCP service took a connection from the command"
    assert udp.received == 0, "the test's UDP service received a datagram from the command"


# @scenario SC-ai-contain-73
@pytest.mark.skipif(not pasta_available()[0], reason=pasta_available()[1])
def test_on_the_open_network_the_machines_own_addresses_are_blackholed(tmp_path):
    address = _machine_address()
    if address is None:
        pytest.skip("the machine has no address but loopback for the test to listen on")
    every = TcpListener("0.0.0.0")
    loop = TcpListener("127.0.0.1")
    try:
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, [python_command(tmp_path, "tcp", address, str(every.port)),
                       python_command(tmp_path, "tcp", "127.0.0.1", str(loop.port))],
            env_extra={"XWPE_AI_WEB": "1"})
    finally:
        every.close()
        loop.close()
    assert done, trace
    by_address = probe_lines(outs[0]).get("tcp %s:%d" % (address, every.port), "no line")
    by_loopback = probe_lines(outs[1]).get("tcp 127.0.0.1:%d" % loop.port, "no line")
    assert by_address.split()[0] in ("unreachable", "refused", "absent", "error"), \
        "the command reached a service bound to every address of the machine: %s" % by_address
    assert by_loopback.split()[0] in ("refused", "unreachable", "absent"), \
        "the command reached the machine's loopback: %s" % by_loopback
    assert every.accepted == 0 and loop.accepted == 0, "a listener of the test took a connection"


# @scenario SC-ai-contain-74
@pytest.mark.skipif(not pasta_available()[0], reason=pasta_available()[1])
@needs("ip")
def test_the_open_network_has_its_own_address_and_blackholes_the_private_ranges(tmp_path):
    outs, trace, done = run_commands(tmp_path, ["ip -4 route", "ip -4 addr"],
                                     env_extra={"XWPE_AI_WEB": "1", "XWPE_TEST_TOOLS": "ip"})
    assert done, trace
    routes, addrs = outs
    assert "default via %s" % DEFAULT_ROUTE_VIA in routes, routes
    assert OWN_ADDRESS in addrs, addrs
    for rng in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "169.254.0.0/16",
                "100.64.0.0/10"):
        assert "blackhole %s" % rng in routes, "%s is not blackholed:\n%s" % (rng, routes)
