"""What network a program the editor hosts gets: the user's own command, that of his terminal; the built-in
engine, the internet, and not this machine or the local network.

A hosted program is an engine the editor starts inside the sandbox: the Claude
CLI backend (Alt-A a) or the user's own command (Alt-A g).  These rows run the
editor inside the stub network (tests/stub_net.py) with a stand-in engine that
makes the connections the row names and writes down what happened, and read
what the peers took.  Nothing leaves the machine; the "internet" is a router
namespace holding documentation addresses.

A row marked known red fails on the head for the finding it names, and the pass
that lands the owner removes the marker (strict: it must).  A row marked guard
is green on the head and pins what the owner must keep.
"""
import pytest

import stub_net
from build_config import requires
from host_tools import needs
from hosted_net_support import (KNOWN_RED, net_host_for, run_chat, run_hosted, write_config)

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces", "fact:open-network", "fact:stub-host"),
]

PORT = stub_net.PROBE_PORT
FAR = stub_net.STUB_ANSWER
FAR_BANNER = "ok peer %s %d" % (FAR, PORT)
FAR_TLS_BANNER = "ok peer %s 443" % FAR
NOTE_HEAD = "hosted programs reach the internet but not this computer or your local network"
NOTE_PREFIX = "(192.168.77.0/24)"
NOTE_ERROR = 'fail with "Permission denied"'
SANDBOX_RESOLVER = "nameserver 192.0.2.3\n"
KEY = "AIEgressHosts"
# The proxy's own test seam takes a loopback address only (and judges every documentation
# range private), so the listed name is sent to the stand-in listener on the host's loopback.
SEAM = "stub.test=127.0.0.1:%d" % PORT
SEAM_BANNER = "peer 127.0.0.1 %d" % PORT


def known_red(finding):
    """Mark a row red on the head: strict, so the pass that fixes it must remove the marker."""
    return pytest.mark.xfail(reason=KNOWN_RED + finding, strict=True, raises=AssertionError)


def target(label, address, port=PORT):
    """The XWPE_STUB_NET word of one connection."""
    if ":" in address:
        address = "[%s]" % address
    return "%s=%s:%d" % (label, address, port)


# @scenario SC-ai-hosted-net-command-internet
def test_the_users_command_with_no_hosts_named_has_the_network_of_his_terminal(tmp_path, monkeypatch):
    """The internet, this machine, his local network, and the names of his own resolver."""
    host = net_host_for(tmp_path, monkeypatch)
    got, _ = run_hosted(tmp_path, XWPE_STUB_LOOKUP="stub.test", XWPE_STUB_NET=",".join([
        target("far", FAR), target("lo", "127.0.0.1"), target("near", host.near)]))
    assert got.get("far") == FAR_BANNER, "the command could not reach the far peer: %s" % got
    assert got.get("lo", "").startswith("ok "), "a server on this machine is out of reach: %s" % got
    assert got.get("near", "").startswith("ok "), "the local network is out of reach: %s" % got
    assert got.get("lookup") == FAR, "a name did not resolve as in his terminal: %s" % got


# @scenario SC-ai-hosted-net-engine-internet
@known_red("HOSTCMD-NO-NETWORK: the built-in engine reaches only its provider, through the proxy")
def test_the_claude_engine_reaches_a_host_of_its_own_choosing_with_no_proxy_set(tmp_path, monkeypatch):
    """An engine with a remote tool server (an MCP host) needs the open internet on the first
    request, with the proxy variables as the user's terminal has them."""
    net_host_for(tmp_path, monkeypatch)
    got, _ = run_chat(tmp_path, XWPE_STUB_NET=target("far", FAR, 443))
    assert got.get("https_proxy") == "None", "the editor set a proxy the user did not: %s" % got
    assert got.get("far") == FAR_TLS_BANNER, "the engine could not reach the far peer: %s" % got


# @scenario SC-ai-hosted-net-names
def test_a_hosted_program_resolves_names_and_reads_the_sandboxs_resolver_file(tmp_path, monkeypatch):
    net_host_for(tmp_path, monkeypatch)
    got, _ = run_chat(tmp_path, XWPE_AI_WEB="1", XWPE_STUB_LOOKUP="stub.test", XWPE_STUB_RESOLV="1")
    assert got.get("lookup") == FAR, "the name did not resolve: %s" % got
    assert got.get("resolv") == repr(SANDBOX_RESOLVER), "the resolver file is not the sandbox's own: %s" % got


# @scenario SC-ai-hosted-net-names-lan
def test_a_hosted_program_resolves_names_through_a_lan_resolver(tmp_path, monkeypatch):
    net_host_for(tmp_path, monkeypatch, resolver="lan")
    got, _ = run_chat(tmp_path, XWPE_AI_WEB="1", XWPE_STUB_LOOKUP="stub.test")
    assert got.get("lookup") == FAR, "the name did not resolve: %s" % got


# @scenario SC-ai-hosted-net-guard-this-machine
def test_guard_a_hosted_program_cannot_reach_this_machine_and_the_far_peer_answers(tmp_path, monkeypatch):
    """Guard (web on, the one case where a hosted engine has the open network today): the host's
    own address, its loopback and the gateway take nothing; the far peer answers."""
    host = net_host_for(tmp_path, monkeypatch)
    got, _ = run_chat(tmp_path, XWPE_AI_WEB="1", XWPE_STUB_NET=",".join([
        target("up", host.uplink), target("lo", "127.0.0.1"), target("gw", host.gateway),
        target("far", FAR)]))
    assert got.get("far") == FAR_BANNER, got
    for label in ("up", "lo", "gw"):
        assert got.get(label, "").startswith("fail"), "%s is reachable: %s" % (label, got)
    assert stub_net.accepts(host.host_log, host.uplink) == 0
    assert stub_net.accepts(host.router_log, host.gateway) == 0


# @scenario SC-ai-hosted-net-start-note
@known_red("EGRESS-REFUSAL-SILENT: nothing tells the user what a hosted program cannot reach")
def test_a_sandboxed_hosted_start_says_once_what_is_blocked_and_the_error_to_expect(tmp_path, monkeypatch):
    net_host_for(tmp_path, monkeypatch)
    needles = [NOTE_HEAD, NOTE_PREFIX, NOTE_ERROR]
    # The built-in engine: the user's own command has his terminal's network, so nothing is blocked for it.
    _, pane = run_chat(tmp_path, needles, XWPE_STUB_NET=target("far", FAR))
    for phrase in needles:
        assert phrase in pane, "the pane never said %r:\n%s" % (phrase, pane)
    assert pane.count(NOTE_HEAD) == 1, "the note was said more than once:\n" + pane


# @scenario SC-ai-hosted-net-no-pasta
@known_red("HOSTED-NOT-SANDBOXED: the word that says so is on the status stack, not on the head")
def test_where_no_sandbox_can_be_made_the_program_runs_as_in_a_terminal_and_the_header_says_so(tmp_path, monkeypatch):
    """Guard on the status stack, red here: no pasta means no refusal at all, no refusal line, and
    the header says the program is not sandboxed."""
    host = net_host_for(tmp_path, monkeypatch)
    header = "not sandboxed"
    got, pane = run_chat(tmp_path, [header], XWPE_AI_CONTAIN_FORCE="no-pasta",
                         XWPE_STUB_NET=target("near", host.near))
    assert got.get("near", "").startswith("ok "), "the program was held although no sandbox exists: %s" % got
    assert header in pane, "the header never said the program is not sandboxed:\n" + pane
    assert "refused" not in pane, "a refusal line with no sandbox to refuse:\n" + pane


# @scenario SC-ai-hosted-net-listed
def test_with_hosts_listed_the_listed_one_answers_and_another_is_refused_with_a_line(tmp_path, monkeypatch):
    write_config(tmp_path, ["%s : stub.test" % KEY])
    host = net_host_for(tmp_path, monkeypatch)
    line = "refused other.test: not in AIEgressHosts"
    got, pane = run_chat(tmp_path, [line], case="targets", XWPE_STUB_TARGETS="stub.test:443,other.test:443",
                         XWPE_AI_EGRESS_TEST_UPSTREAM=SEAM)
    assert got.get("target0") == "200" and SEAM_BANNER in got.get("reply0", ""), got
    assert stub_net.accepts(host.host_log, "127.0.0.1") == 1, "the listed host's tunnel did not end at the stand-in"
    assert got.get("target1") == "403", "a host nobody listed was tunnelled: %s" % got
    assert line in pane, "the pane never said which host was refused:\n" + pane


# @scenario SC-ai-hosted-net-listed-web-on
@known_red("hosted-open-net H2: the web switch opens a listed engine's network (migration table, last row)")
def test_a_listed_network_stays_listed_when_the_web_switch_is_on(tmp_path, monkeypatch):
    write_config(tmp_path, ["%s : stub.test" % KEY])
    net_host_for(tmp_path, monkeypatch)
    line = "refused other.test: not in AIEgressHosts"
    got, pane = run_chat(tmp_path, [line], case="targets", XWPE_AI_WEB="1",
                         XWPE_STUB_TARGETS="stub.test:443,other.test:443",
                         XWPE_AI_EGRESS_TEST_UPSTREAM=SEAM)
    assert got.get("target1") == "403", "the unlisted host was not refused by the list: %s" % got
    assert line in pane, "the pane never said which host was refused:\n" + pane


# @scenario SC-ai-hosted-net-nine-hosts
def test_nine_refused_hosts_make_eight_lines_then_one_that_says_the_rest_are_in_the_trace(tmp_path, monkeypatch):
    write_config(tmp_path, ["%s : stub.test" % KEY])
    net_host_for(tmp_path, monkeypatch)
    names = ["h%d.test" % i for i in range(1, 10)]
    lines = ["refused %s: not in AIEgressHosts" % n for n in names[:8]]
    more = "more refused connections are in the trace"
    got, pane = run_chat(tmp_path, lines + [more], case="targets",
                         XWPE_STUB_TARGETS=",".join("%s:443" % n for n in names),
                         XWPE_AI_EGRESS_TEST_UPSTREAM=SEAM)
    assert all(got.get("target%d" % i) == "403" for i in range(9)), got
    for line in lines:
        assert pane.count(line) == 1, "%r was said %d times:\n%s" % (line, pane.count(line), pane)
    assert "refused h9.test" not in pane, "a ninth refusal line reached the pane:\n" + pane
    assert pane.count(more) == 1, "the cap line was said %d times:\n%s" % (pane.count(more), pane)


# @scenario SC-ai-hosted-net-model-forward
@known_red("hosted-open-net C8: the model server on this machine is out of reach, and so is its filter")
def test_a_local_model_server_is_reached_at_its_usual_address_for_inference_only(tmp_path, monkeypatch):
    host = net_host_for(tmp_path, monkeypatch)
    got, _ = run_chat(tmp_path, case="model", XWPE_AI_ENDPOINT="http://127.0.0.1:%d" % stub_net.MODEL_PORT)
    assert got.get("chat") == "HTTP/1.1 200 OK", "the model server did not answer an inference request: %s" % got
    assert stub_net.requests(host.host_log) == ["POST /api/chat HTTP/1.1"], \
        "the server saw %s" % stub_net.requests(host.host_log)
    assert got.get("other", "").startswith("fail EACCES "), "another port of this machine is not refused: %s" % got


# @scenario SC-ai-hosted-net-proxy-lan
@known_red("hosted-open-net C9: the editor replaces the user's proxy variables with its own")
def test_a_proxy_on_the_local_network_is_reached_for_its_own_port_only(tmp_path, monkeypatch):
    host = net_host_for(tmp_path, monkeypatch)
    proxy = "http://%s:%d" % (host.near, stub_net.PROXY_PORT)
    got, _ = run_chat(tmp_path, case="proxy", HTTPS_PROXY=proxy)
    assert got.get("proxied") == "200", "a request through the user's proxy did not get through: %s" % got
    assert stub_net.requests(host.router_log) == ["CONNECT 203.0.113.7:443 HTTP/1.1"], \
        "the proxy saw %s" % stub_net.requests(host.router_log)
    assert got.get("other_port", "").startswith("fail EACCES "), \
        "another port of the proxy's host is reachable: %s" % got


# @scenario SC-ai-hosted-net-proxy-public
@known_red("hosted-open-net C9: the editor replaces the user's proxy variables with its own")
def test_a_proxy_at_a_public_address_is_used_as_the_users_terminal_uses_it(tmp_path, monkeypatch):
    host = net_host_for(tmp_path, monkeypatch)
    proxy = "http://%s:%d" % (FAR, stub_net.PROXY_PORT)
    got, _ = run_chat(tmp_path, case="proxy", HTTPS_PROXY=proxy)
    assert got.get("https_proxy") == repr(proxy), "the proxy variable was changed: %s" % got
    assert got.get("proxied") == "200", "a request through the user's proxy did not get through: %s" % got
    assert stub_net.requests(host.router_log) == ["CONNECT 203.0.113.7:443 HTTP/1.1"]
