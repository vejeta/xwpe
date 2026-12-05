"""What a command sees of names on the open network, on a host whose resolver
is a loopback stub (the usual desktop: systemd-resolved).

The stub host (host_tools.stub_host) is the machine made on purpose: own user,
network, mount and process namespaces, /etc/resolv.conf listing 127.0.0.53, a
stand-in server answering one name on it, a dummy uplink with a default route.
The editor runs inside it, so these rows see the same thing on every machine
that can make one, whatever resolver the machine itself has.

Two kinds of row:

 * the evidence row says what the editor does TODAY on such a host: names do
   not resolve and the network wrapper's own sentence is in the command's
   result.  It is the baseline the design's passes are measured against, and it
   goes when the pass that changes it lands;
 * the rows below it assert what the open network is meant to give.  They are
   recorded as known incoherences (xfail, AssertionError only) with the pass
   that turns them green; that pass removes the marker.
"""
import os
import re

import pytest

import wpe_driver
from contain_support import must_have_sandbox, pasta_available, run_for_results
from host_tools import stub_host, stub_host_available
from wpe_driver import incoherence

pytestmark = [
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    pytest.mark.skipif(not pasta_available()[0], reason=pasta_available()[1]),
    pytest.mark.skipif(not stub_host_available()[0], reason=stub_host_available()[1]),
]

WEB_ON = {"XWPE_AI_WEB": "1"}
BOTH_STREAMS = "echo out; echo err >&2"
LOOKUP = "python3 -c 'import socket; print(socket.gethostbyname(\"%s\"))'"
RESOLV_FILE = "cat /etc/resolv.conf"
NETWORK_WRAPPER_WORDS = "Couldn't get any nameserver address"
FORWARDED_RESOLVER = "nameserver 192.0.2.3\n"
ENDS_WITH_OWN_LINE = re.compile(r"^out\nerr\n\Z")


def run_on_stub_host(tmp_path, monkeypatch, commands):
    """The result of each of @commands, run with the network open on a stub host.

    @tmp_path: the row's folder; the stub host's scripts live in a folder of
    their own beside the workspace, which is the one place a command writes.
    A command with a %s gets the stand-in server's name there."""
    folder = tmp_path / "stub"
    folder.mkdir()
    workspace = tmp_path / "ws"
    workspace.mkdir()
    host = stub_host(folder, os.path.abspath(wpe_driver.WPE_BIN))
    monkeypatch.setattr(wpe_driver, "WPE_BIN", host.editor)
    texts = [c % host.name if "%s" in c else c for c in commands]
    results, trace, done = run_for_results(tmp_path, texts, env_extra=WEB_ON, workspace=workspace)
    # A broken stub host is not the incoherence the xfail rows record (those
    # swallow AssertionError only), so these are errors, not assertions.
    if not done:
        raise RuntimeError("the run did not finish:\n" + trace)
    if len(results) != len(commands):
        raise RuntimeError("the model was told %d results:\n%s" % (len(results), trace))
    return results, host


# @scenario SC-ai-contain-names-evidence
def test_evidence_today_names_do_not_resolve_and_the_wrapper_speaks_in_the_result(tmp_path, monkeypatch):
    """The baseline: on a stub host the open network answers no name, and the
    network wrapper's own sentence leads the result of every command.  When the
    pass that fixes either lands this row is replaced by the two below."""
    outs, host = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS, LOOKUP])
    assert NETWORK_WRAPPER_WORDS in outs[0], "the wrapper's words are not in the result: " + outs[0]
    assert host.answer not in outs[1], "the name resolved: " + outs[1]
    assert "out" in outs[0] and "err" in outs[0], outs[0]


# @scenario SC-ai-contain-names-resolve
@incoherence("names: on a stub host the open network answers no name until the names pass forwards them")
def test_a_name_resolves_on_the_open_network_of_a_stub_host(tmp_path, monkeypatch):
    outs, host = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP])
    assert host.answer in outs[0], "the stand-in server's name did not resolve: " + outs[0]


# @scenario SC-ai-contain-names-clean-result
@incoherence("words: a sandbox program's sentence is in the result until the helper stream is parted")
def test_a_commands_result_holds_only_what_the_command_wrote(tmp_path, monkeypatch):
    outs, host = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS])
    assert ENDS_WITH_OWN_LINE.match(outs[0]), "the result holds more than the command wrote: " + outs[0]


# @scenario SC-ai-contain-names-own-resolv
@incoherence("names: the command reads the host's resolver file until the sandbox is shown its own")
def test_the_command_reads_the_sandboxs_own_resolver_file(tmp_path, monkeypatch):
    outs, host = run_on_stub_host(tmp_path, monkeypatch, [RESOLV_FILE])
    assert outs[0] == FORWARDED_RESOLVER, "the file the command reads is not the sandbox's own: " + outs[0]
