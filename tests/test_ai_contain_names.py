"""What a command sees of names on the open network, on a host whose resolver
is a loopback stub (the usual desktop: systemd-resolved).

The stub host (host_tools.stub_host) is the machine made on purpose: own user,
network, mount and process namespaces, /etc/resolv.conf listing 127.0.0.53, a
stand-in server answering one name on it, a dummy uplink with a default route,
and decoy listeners beside the resolver.  The editor runs inside it, so these
rows see the same thing on every machine that can make one, whatever resolver
the machine itself has.

With the network open a command asks its names of one address inside the
sandbox's own link (192.0.2.3), which is forwarded to the machine's first IPv4
resolver on ports 53 and 853 and nothing else.  The file it reads as
/etc/resolv.conf is the sandbox's own: the one line that names that address.
"""
import os
import re
import shutil

import wpe_driver
from build_config import requires
from contain_support import read_text, run_for_results
from host_tools import needs, stub_host

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces", "fact:open-network", "fact:stub-host"),
]

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE = "net_probe.py"
WEB_ON = {"XWPE_AI_WEB": "1"}
BOTH_STREAMS = "echo out; echo err >&2"
LOOKUP = "python3 -c 'import socket; print(socket.gethostbyname(\"%s\"))'"
RESOLV_FILE = "cat /etc/resolv.conf"
NETWORK_WRAPPER_WORDS = "Couldn't get any nameserver address"
FORWARDED_RESOLVER = "nameserver 192.0.2.3\n"
FORWARD_ADDRESS = "192.0.2.3"
HOST_RESOLV_FILE = "stub-resolv.conf"
ENDS_WITH_OWN_LINE = re.compile(r"^out\nerr\n\Z")
PLANTED_FILE = "search planted.example\nnameserver 127.0.0.53\noptions edns0\n"
IPV6_ONLY_FILE = "nameserver ::1\n"
DNS_NONE_TRACE = "agent containment dns none"
# What a command that asks the forward address and the things beside it sees: the lookup and the
# resolver's two ports answer; a decoy beside the resolver, the resolver itself and the host's loopback do not.
COST_PROBE = ("python3 %s --quick --lookup %%s dns=%s:53 tls=%s:853 alt=%s:8053 web=%s:8080 "
              "stub=127.0.0.53:53 own=127.0.0.53:8080 lo=127.0.0.1:8080") % ((PROBE,) + (FORWARD_ADDRESS,) * 4)
LOOKUP_ONLY = "python3 %s --quick --lookup %%s" % PROBE


def run_on_stub_host(tmp_path, monkeypatch, commands, env_extra=None, resolv_text=None, probe=False,
                     config=None, project=None, before=None, session=None, setup=None):
    """The result of each of @commands, run with the network open on a stub host.

    @tmp_path: the row's folder; the stub host's scripts live in a folder of
    their own beside the workspace, which is the one place a command writes;
    @env_extra: more variables for the editor (the seam); @resolv_text: what the
    host's /etc/resolv.conf says (default: the stub's own server); @probe: put
    the network probe in the workspace; @config: lines of the user's own xwperc
    ([Programming] section); @project: lines of an xwperc in the start folder.
    A command with a %s gets the stand-in server's name there.
    Returns (the results, the host, the traces: the AI trace and the editor's own)."""
    folder = tmp_path / "stub"
    folder.mkdir()
    workspace = tmp_path / "ws"
    workspace.mkdir()
    host = stub_host(folder, os.path.abspath(wpe_driver.WPE_BIN))
    if resolv_text is not None:
        (folder / HOST_RESOLV_FILE).write_text(resolv_text)
    if probe:
        shutil.copyfile(os.path.join(HERE, PROBE), str(workspace / PROBE))
    if config is not None:
        (workspace / ".config" / "xwpe").mkdir(parents=True)
        (workspace / ".config" / "xwpe" / "xwperc").write_text("[Programming]\n" + "\n".join(config) + "\n")
        env_extra = dict(env_extra or {}, XDG_CONFIG_HOME="")
    if project is not None:
        (workspace / "xwperc").write_text("[Programming]\n" + "\n".join(project) + "\n")
    if setup is not None:
        setup(workspace)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", host.editor)
    texts = [c % host.name if "%s" in c else c for c in commands]
    results, trace, done = run_for_results(tmp_path, texts, env_extra=dict(WEB_ON, **(env_extra or {})),
                                           workspace=workspace, before=before, session=session)
    if not done:
        raise RuntimeError("the run did not finish:\n" + trace)
    if len(results) != len(commands):
        raise RuntimeError("the model was told %d results:\n%s" % (len(results), trace))
    return results, host, trace + read_text(tmp_path / "ui.trace")


def probe_lines(text):
    """The probe's `label: what` lines as a dict."""
    return dict(line.split(": ", 1) for line in text.splitlines() if ": " in line)


# @scenario SC-ai-contain-names-evidence
def test_a_stub_host_gives_names_and_the_network_wrapper_says_nothing(tmp_path, monkeypatch):
    """On a stub host the open network answers the stand-in server's name, and the network
    wrapper has nothing to say: it is told not to read the machine's resolver file, so its
    warning about a stub is nowhere, neither in the result nor in the trace."""
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS, LOOKUP])
    assert NETWORK_WRAPPER_WORDS not in outs[0], "the wrapper's words are in the result: " + outs[0]
    assert NETWORK_WRAPPER_WORDS not in seen, "the wrapper said it: " + seen[-800:]
    assert host.answer in outs[1], "the name did not resolve: " + outs[1]
    assert "out" in outs[0] and "err" in outs[0], outs[0]


# @scenario SC-ai-contain-names-resolve
def test_a_name_resolves_on_the_open_network_of_a_stub_host(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP])
    assert host.answer in outs[0], "the stand-in server's name did not resolve: " + outs[0]


# @scenario SC-ai-contain-words-shell-form
def test_without_a_helper_the_wrappers_words_stay_out_of_the_result(tmp_path, monkeypatch):
    """The sandbox with no helper as its first process: the shell before the command makes
    its errors its output, so the result is what the command wrote and nothing else."""
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS],
                                        env_extra={"XWPE_AI_CONTAIN_FORCE": "naive-pid1"})
    assert ENDS_WITH_OWN_LINE.match(outs[0]), "the result holds more than the command wrote: " + outs[0]


# @scenario SC-ai-contain-names-clean-result
def test_a_commands_result_holds_only_what_the_command_wrote(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS])
    assert ENDS_WITH_OWN_LINE.match(outs[0]), "the result holds more than the command wrote: " + outs[0]


# @scenario SC-ai-contain-names-own-resolv
def test_the_command_reads_the_sandboxs_own_resolver_file(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [RESOLV_FILE])
    assert outs[0] == FORWARDED_RESOLVER, "the file the command reads is not the sandbox's own: " + outs[0]


# @scenario SC-ai-contain-names-cost
def test_the_forward_reaches_the_resolvers_two_ports_and_nothing_beside_them(tmp_path, monkeypatch):
    """The one new path: from a command to the machine's resolver, ports 53 and 853.  The
    lookup (UDP 53) and a TCP connection to each port answer; a decoy on the resolver's address
    at another port, the resolver address itself and the machine's loopback do not."""
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [COST_PROBE], probe=True)
    got = probe_lines(outs[0])
    assert got.get("lookup") == host.answer, "the name did not resolve: " + outs[0]
    for label in ("dns", "tls"):
        assert got.get(label, "").startswith("ok"), "%s did not answer: %s" % (label, outs[0])
    for label in ("alt", "web", "stub", "own", "lo"):
        assert got.get(label, "").startswith("fail"), "%s was reached: %s" % (label, outs[0])


# @scenario SC-ai-contain-names-no-leak
def test_the_hosts_resolver_file_and_its_search_list_are_not_shown_to_the_command(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [RESOLV_FILE], resolv_text=PLANTED_FILE)
    assert outs[0] == FORWARDED_RESOLVER, "the command reads more than the sandbox's line: " + outs[0]
    assert "planted" not in outs[0] and "127.0.0.53" not in outs[0], outs[0]


# @scenario SC-ai-contain-names-none
def test_a_host_with_only_an_ipv6_resolver_gives_addresses_only_and_says_so_once(tmp_path, monkeypatch):
    """Nothing to forward (the sandbox has IPv4 only): the command is shown a file with no server,
    so a lookup fails at once, and the pane says why once."""
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [RESOLV_FILE, LOOKUP_ONLY, LOOKUP_ONLY],
                                        resolv_text=IPV6_ONLY_FILE, probe=True)
    assert not re.search(r"^nameserver", outs[0], re.M), "the command is shown a server: " + outs[0]
    assert probe_lines(outs[1]).get("lookup") == "fail", "a name resolved with no resolver: " + outs[1]
    assert seen.count(DNS_NONE_TRACE) == 1, "the notice was not said exactly once: " + seen[-600:]
    assert NETWORK_WRAPPER_WORDS not in outs[0] + outs[1]
