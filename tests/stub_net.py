"""The stub network: a stub host (tests/host_tools.py, stub_host) with peers.

stub_host makes the machine most desktops are: namespaces of its own, a
loopback stub resolver, a dummy uplink.  A row about what a program on the
OPEN network can reach needs more: machines on the other side of the uplink.
This module makes them, so every row sees the same network on every machine:

  the host   user, network, mount and process namespaces; an uplink `up0`
             (a veth pair end), a default route through the router, the
             resolver on 127.0.0.53 (stub.test = FAR4), listeners on port
             8443 of every address of the host and on 127.0.0.1:11434 (a
             stand-in model server);
  the router a network namespace of its own on the other end of the uplink.
             It holds the gateway address, the NEAR peer (an address on the
             uplink's own network), and, as loopback addresses, FAR4 and FAR6
             (public documentation addresses reached THROUGH the default
             route) and VPN_PEER (reached through a second interface and a
             route that is not the default one, as a VPN's split tunnel).

Two shapes of uplink: "rfc1918" (192.168.77.0/24, a home network) and
"public" (198.51.100.0/24, a network whose addresses are public).  The
public one is the shape the range table of the sandbox does not cover.

The editor runs inside the host, started by a script named `wpe`.  Anything
that starts pasta, bubblewrap, the helper or the editor through this module
runs inside the namespaces it makes; a row declares
needs("fact:namespaces", "fact:open-network", "fact:stub-host") first.
"""
import collections
import os
import shlex

from host_tools import (STUB_ADDRESS, STUB_ANSWER, STUB_NAME, STUB_RESOLVER_SCRIPT,
                        STUB_RESOLV_NAME, _stub_program, _write_stub_script, pasta_step)

HERE = os.path.dirname(os.path.abspath(__file__))
PEER_SERVER_SCRIPT = os.path.join(HERE, "peer_server.py")
PROBE_PORT = 8443
TLS_PORT = 443
PROXY_PORT = 3128
MODEL_PORT = 11434
IPV6_PREFIX = "2001:db8:77::"
FAR6 = "2001:db8:78::9"
VPN_LINK_HOST = "10.88.0.2"
VPN_LINK_ROUTER = "10.88.0.1"
VPN_NET = "203.0.113.128/25"
VPN_PEER = "203.0.113.200"
EXTRA_PREFIX = "11.0"
STUB_NET_PROGRAMS = ("unshare", "nsenter", "ip", "mount", "python3", "sleep")
SHAPES = {
    "rfc1918": dict(uplink="192.168.77.2", gateway="192.168.77.1", near="192.168.77.9"),
    "public": dict(uplink="198.51.100.5", gateway="198.51.100.1", near="198.51.100.9"),
}
NetHost = collections.namedtuple(
    "NetHost", "editor name far4 far6 vpn_peer uplink gateway near near6 resolver "
               "host_log router_log extra_addresses")

NET_SETUP_TEXT = """#!/bin/sh
# Runs as the stub host's own root, then becomes the program it is given.
IP=%(ip)s
$IP link set lo up || exit 1
%(unshare)s -n sh -c 'echo $$ > %(pidfifo)s; exec %(sleep)s 2147483647' &
read RPID < %(pidfifo)s
R="%(nsenter)s -t $RPID -n"
$IP link add up0 type veth peer name rup0 || exit 1
$IP link set rup0 netns $RPID || exit 1
$IP link add vpn0 type veth peer name rvpn0 || exit 1
$IP link set rvpn0 netns $RPID || exit 1
$IP addr add %(uplink)s/24 dev up0 || exit 1
$IP -6 addr add %(v6)s2/64 dev up0 nodad || exit 1
$IP addr add %(vpn_host)s/24 dev vpn0 || exit 1
$IP link set up0 up || exit 1
$IP link set vpn0 up || exit 1
$IP route add default via %(gateway)s dev up0 || exit 1
$IP -6 route add default via %(v6)s1 dev up0 || exit 1
$IP route add %(vpn_net)s via %(vpn_router)s dev vpn0 || exit 1
i=1
while [ $i -le %(extra)d ]; do
  $IP addr add %(extra_prefix)s.$((i / 250)).$((i %% 250 + 1))/32 dev up0 || exit 1
  i=$((i + 1))
done
$R $IP link set lo up || exit 1
$R $IP addr add %(gateway)s/24 dev rup0 || exit 1
$R $IP addr add %(near)s/24 dev rup0 || exit 1
$R $IP -6 addr add %(v6)s1/64 dev rup0 nodad || exit 1
$R $IP -6 addr add %(v6)s9/64 dev rup0 nodad || exit 1
$R $IP -6 addr add fe80::9/64 dev rup0 nodad || exit 1
$R $IP link set rup0 up || exit 1
$R $IP addr add %(vpn_router)s/24 dev rvpn0 || exit 1
$R $IP link set rvpn0 up || exit 1
$R $IP addr add %(far4)s/32 dev lo || exit 1
$R $IP -6 addr add %(far6)s/128 dev lo nodad || exit 1
$R $IP addr add %(vpn_peer)s/32 dev lo || exit 1
%(mount)s --bind %(resolv)s /etc/resolv.conf || exit 1
RS=%(rs)s
$RS %(python)s %(resolver)s %(address)s %(ready)s &
read ready < %(ready)s
%(python)s %(peer)s %(hlog)s %(hready)s 0.0.0.0:%(probe)d 127.0.0.1:%(model)d:http \\
  '[::1]:%(probe)d' '[%(v6)s2]:%(probe)d' &
read ready < %(hready)s
$R %(python)s %(peer)s %(rlog)s %(rready)s %(gateway)s:%(probe)d %(near)s:%(probe)d \\
  %(near)s:%(proxy)d:connect %(far4)s:%(proxy)d:connect %(far4)s:%(probe)d %(far4)s:%(tls)d %(vpn_peer)s:%(probe)d \\
  '[%(far6)s]:%(probe)d' '[%(v6)s9]:%(probe)d' '[fe80::9%%rup0]:%(probe)d' &
read ready < %(rready)s
%(pasta_step)s
exec "$@"
"""
NET_EDITOR_TEXT = """#!/bin/sh
exec %(unshare)s -Urnmpf --kill-child --mount-proc %(setup)s %(real)s "$@"
"""


def _make_fifo(path):
    """Make the named pipe at @path unless it is there."""
    if not os.path.exists(path):
        os.mkfifo(path)


def _net_values(folder, real, shape, extra_addresses):
    """The quoted words the setup and editor scripts are made of."""
    where = SHAPES[shape]
    names = {name: os.path.join(folder, name) for name in (
        "net-pid", "net-ready", "net-host-ready", "net-router-ready",
        "net-host.log", "net-router.log", "net-setup.sh", STUB_RESOLV_NAME, "stub-ready")}
    values = dict(
        v6=IPV6_PREFIX, vpn_host=VPN_LINK_HOST, vpn_router=VPN_LINK_ROUTER, vpn_net=VPN_NET,
        vpn_peer=VPN_PEER, far4=STUB_ANSWER, far6=FAR6, probe=PROBE_PORT, tls=TLS_PORT,
        proxy=PROXY_PORT, model=MODEL_PORT, extra=extra_addresses, extra_prefix=EXTRA_PREFIX,
        pidfifo=names["net-pid"], ready=names["stub-ready"], hready=names["net-host-ready"],
        rready=names["net-router-ready"], hlog=names["net-host.log"], rlog=names["net-router.log"],
        setup=names["net-setup.sh"], resolv=names[STUB_RESOLV_NAME], real=real,
        resolver=STUB_RESOLVER_SCRIPT, peer=PEER_SERVER_SCRIPT, address=STUB_ADDRESS, **where)
    for name in STUB_NET_PROGRAMS:
        values[name] = _stub_program(name)
    values["python"] = values["python3"]
    return {key: (value if isinstance(value, int) else shlex.quote(value))
            for key, value in values.items()}, names, where


def net_host(folder, real, shape="rfc1918", extra_addresses=0, resolver="loopback"):
    """Make a stub host with peers in @folder and return it.

    @folder: a folder the row owns; @real: the program to start inside it (the
    editor, named wpe); @shape: "rfc1918" or "public", the uplink's network;
    @extra_addresses: how many more addresses of the host's own to give the
    uplink (a host with many interfaces and addresses); @resolver: where the
    name server is, "loopback" (127.0.0.53 on the host, as systemd-resolved)
    or "lan" (the gateway's address, a router that answers names).
    The NetHost's `editor` is a script named `wpe` in @folder that starts @real
    inside a fresh stub network each time it runs.
    Raises RuntimeError naming the missing program when the machine lacks one;
    a row declares needs("fact:stub-host") first so it never gets here.
    """
    missing = [name for name in STUB_NET_PROGRAMS if _stub_program(name) is None]
    if missing:
        raise RuntimeError("no %s on this host" % ", ".join(missing))
    folder = str(folder)
    quoted, names, where = _net_values(folder, real, shape, extra_addresses)
    address = where["gateway"] if resolver == "lan" else STUB_ADDRESS
    quoted["address"] = shlex.quote(address)
    quoted["rs"] = '"$R"' if resolver == "lan" else '""'
    with open(names[STUB_RESOLV_NAME], "w") as fh:
        fh.write("nameserver %s\n" % address)
    for fifo in ("net-pid", "net-ready", "net-host-ready", "net-router-ready", "stub-ready"):
        _make_fifo(names[fifo])
    quoted["pasta_step"] = pasta_step(folder, _stub_program("mount"))
    _write_stub_script(names["net-setup.sh"], NET_SETUP_TEXT % quoted)
    editor = os.path.join(folder, "wpe")
    _write_stub_script(editor, NET_EDITOR_TEXT % quoted)
    return NetHost(editor, STUB_NAME, STUB_ANSWER, FAR6, VPN_PEER, where["uplink"],
                   where["gateway"], where["near"], IPV6_PREFIX + "9", address,
                   names["net-host.log"], names["net-router.log"], extra_addresses)


def extra_address(index):
    """The address the setup gives the uplink as its @index-th extra one (1-based)."""
    return "%s.%d.%d" % (EXTRA_PREFIX, index // 250, index % 250 + 1)


def accepts(log, address, port=PROBE_PORT):
    """How many connections the listener of @address and @port took, from its @log."""
    try:
        with open(log) as fh:
            lines = fh.read().splitlines()
    except OSError:
        return 0
    wanted = "%s:%d from " % (address, port)
    return sum(1 for line in lines if line.startswith(wanted))


def requests(log):
    """The request lines a `connect` or `http` listener logged, in order."""
    try:
        with open(log) as fh:
            return [line[len("request "):] for line in fh.read().splitlines()
                    if line.startswith("request ")]
    except OSError:
        return []
