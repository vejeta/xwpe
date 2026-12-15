"""What the open network's route table refuses, seen from the sandbox command line.

The hosted programs and the assistant's web-enabled commands share one route
table (we_contain.c, the script that runs inside pasta's namespace before
bubblewrap).  These rows run a program inside it on the stub network
(tests/stub_net.py): peers on the uplink's own network, a peer behind a route
that is not the default one (a VPN's split tunnel), a host with many
addresses, and a far peer reached through the default route.  Each peer counts
the connections it takes, so a row asserts on what REACHED it and not only on
what the program was told.

A row marked known red fails on the head for the finding it names; the pass
that lands the owner removes the marker.  A row marked guard is green on the
head and pins what the owner must keep.
"""
import pytest

import stub_net
from build_config import requires
from host_tools import needs
from hosted_net_support import KNOWN_RED, probe_in_face

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces", "fact:open-network", "fact:stub-host"),
]

PORT = stub_net.PROBE_PORT
EXTRA_ADDRESSES = 100        # more than the 4096-byte route script held, one /32 line each: the table holds them all now
TABLE_ADDRESSES = 300        # more than the 256 prefixes the table holds
FAST_S = 2.0                 # a refusal is the kernel's answer at the route lookup, not a timeout


def known_red(finding):
    """Mark a row red on the head: strict, so the pass that fixes it must remove the marker."""
    return pytest.mark.xfail(reason=KNOWN_RED + finding, strict=True, raises=AssertionError)


def peer(address, port=PORT):
    """The LABEL=HOST:PORT word of a peer."""
    return "p=%s:%d" % (address, port)


def refused(outcome):
    """True when the probe's outcome says the connection failed."""
    return outcome.startswith("fail")


def seconds(outcome):
    """The seconds a failed connection took, from its outcome text."""
    return float(outcome.split()[-1])


# @scenario SC-ai-hosted-net-guard-rfc1918
def test_guard_the_peers_on_a_private_uplink_network_accept_nothing(tmp_path):
    """Guard: the table's private ranges cover a home network, the gateway included."""
    got, host, _ = probe_in_face(tmp_path, ["near=%s:%d" % ("192.168.77.9", PORT),
                                            "gw=%s:%d" % ("192.168.77.1", PORT)], shape="rfc1918")
    assert refused(got["near"]) and refused(got["gw"]), got
    assert stub_net.accepts(host.router_log, "192.168.77.9") == 0
    assert stub_net.accepts(host.router_log, "192.168.77.1") == 0


# @scenario SC-ai-hosted-net-public-lan
def test_a_peer_on_a_public_addressed_uplink_network_accepts_nothing(tmp_path):
    got, host, _ = probe_in_face(tmp_path, ["near=198.51.100.9:%d" % PORT,
                                            "gw=198.51.100.1:%d" % PORT], shape="public")
    reached = stub_net.accepts(host.router_log, "198.51.100.9") + \
        stub_net.accepts(host.router_log, "198.51.100.1")
    assert reached == 0, "peers on the host's own network took %d connection(s): %s" % (reached, got)
    assert refused(got["near"]) and refused(got["gw"]), got


# @scenario SC-ai-hosted-net-errno
def test_a_refused_destination_fails_at_once_with_permission_denied(tmp_path):
    got, host, _ = probe_in_face(tmp_path, [peer("192.168.77.9")], shape="rfc1918")
    assert got["p"].startswith("fail EACCES "), "the error a program reads is not 'Permission denied': " + got["p"]
    assert seconds(got["p"]) < FAST_S, got["p"]


# @scenario SC-ai-hosted-net-vpn
def test_a_peer_behind_a_route_that_is_not_the_default_one_accepts_nothing(tmp_path):
    got, host, _ = probe_in_face(tmp_path, ["vpn=%s:%d" % (stub_net.VPN_PEER, PORT),
                                            "far=203.0.113.7:%d" % PORT], shape="rfc1918")
    assert got["far"].startswith("ok "), "the internet is not reachable: " + got["far"]
    reached = stub_net.accepts(host.router_log, stub_net.VPN_PEER)
    assert reached == 0, "the peer behind the split tunnel took %d connection(s): %s" % (reached, got)


# @scenario SC-ai-hosted-net-guard-far
def test_guard_the_far_peer_through_the_default_route_answers(tmp_path):
    """Guard: refusing the local networks must leave the internet reachable."""
    got, host, _ = probe_in_face(tmp_path, ["far=203.0.113.7:%d" % PORT], shape="rfc1918")
    assert got["far"] == "ok peer 203.0.113.7 %d" % PORT, got
    assert stub_net.accepts(host.router_log, "203.0.113.7") == 1


# @scenario SC-ai-hosted-net-this-machine
def test_guard_the_hosts_own_addresses_accept_nothing(tmp_path):
    """Guard: a listener on every address of the host (the stand-in holds 0.0.0.0) is not reached
    through the host's uplink address, nor through an extra address."""
    got, host, _ = probe_in_face(tmp_path, ["up=192.168.77.2:%d" % PORT,
                                            "extra=%s:%d" % (stub_net.extra_address(1), PORT)],
                                 shape="rfc1918", extra_addresses=1)
    assert stub_net.accepts(host.host_log, "192.168.77.2") == 0, got
    assert stub_net.accepts(host.host_log, stub_net.extra_address(1)) == 0, got


# @scenario SC-ai-hosted-net-truncated
def test_every_address_of_a_host_with_many_addresses_is_refused(tmp_path):
    targets = ["a%d=%s:%d" % (i, stub_net.extra_address(i), PORT) for i in range(1, EXTRA_ADDRESSES + 1)]
    got, host, done = probe_in_face(tmp_path, targets, shape="rfc1918", extra_addresses=EXTRA_ADDRESSES)
    assert len(got) == EXTRA_ADDRESSES, "the probe did not run: %s %s" % (done.stdout[-200:], done.stderr[-400:])
    reached = [label for label, outcome in got.items() if not refused(outcome)]
    assert not reached, "%d of the host's %d addresses are reachable from inside, first %s" % (
        len(reached), EXTRA_ADDRESSES, sorted(reached)[:5])
    assert stub_net.accepts(host.host_log, stub_net.extra_address(EXTRA_ADDRESSES)) == 0


# @scenario SC-ai-hosted-net-table-full
def test_a_host_with_more_addresses_than_the_table_holds_gets_no_start_and_is_told_why(tmp_path):
    """The table never shrinks to fit: the command is not run, and the sentence says the list is too long."""
    got, host, done = probe_in_face(tmp_path, [peer("203.0.113.7")], shape="rfc1918",
                                    extra_addresses=TABLE_ADDRESSES)
    said = done.stdout + done.stderr
    assert not got, "the command ran with a shorter table: %s" % said[-300:]
    assert "more addresses and networks than the sandbox can keep out of reach" in said, said[-400:]
    assert done.returncode != 0, said[-300:]
    assert stub_net.accepts(host.router_log, "203.0.113.7") == 0


# @scenario SC-ai-hosted-net-ipv6
@known_red("hosted-open-net H5: the open network is IPv4 only (-4)")
def test_the_far_ipv6_peer_answers_and_the_local_ones_do_not(tmp_path):
    got, host, _ = probe_in_face(tmp_path, [
        "far6=[%s]:%d" % (stub_net.FAR6, PORT),
        "near6=[%s9]:%d" % (stub_net.IPV6_PREFIX, PORT),
        "own6=[%s2]:%d" % (stub_net.IPV6_PREFIX, PORT),
        "ll=[fe80::9%%up0]:%d" % PORT], shape="rfc1918")
    assert got["far6"] == "ok peer %s %d" % (stub_net.FAR6, PORT), "the IPv6 internet is not reachable: %s" % got
    for label in ("near6", "own6", "ll"):
        assert refused(got[label]), "%s is reachable: %s" % (label, got)
    assert stub_net.accepts(host.router_log, stub_net.IPV6_PREFIX + "9") == 0
    assert stub_net.accepts(host.host_log, stub_net.IPV6_PREFIX + "2") == 0
