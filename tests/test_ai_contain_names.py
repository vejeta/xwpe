"""What a command sees of names on the open network, on a host whose resolver
is a loopback stub (the usual desktop: systemd-resolved).

The stub host (host_tools.stub_host) is the machine made on purpose: own user,
network, mount and process namespaces, /etc/resolv.conf listing 127.0.0.53, a
stand-in server answering one name on it, a dummy uplink with a default route.
The editor runs inside it, so these rows see the same thing on every machine
that can make one, whatever resolver the machine itself has.

Two kinds of row:

 * the evidence row says what the editor does TODAY on such a host: names do
   not resolve, and the network wrapper's own sentence is in the trace and
   never in the command's result.  It is the baseline the design's passes are
   measured against, and its names half goes when the pass that changes it lands;
 * the rows below it assert what the open network is meant to give.  They are
   recorded as known incoherences (xfail, AssertionError only) with the pass
   that turns them green; that pass removes the marker.
"""
import os
import re

import pytest

import wpe_driver
from contain_support import must_have_sandbox, pasta_available, read_text, run_for_results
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


def run_on_stub_host(tmp_path, monkeypatch, commands, env_extra=None):
    """The result of each of @commands, run with the network open on a stub host.

    @tmp_path: the row's folder; the stub host's scripts live in a folder of
    their own beside the workspace, which is the one place a command writes;
    @env_extra: more variables for the editor (the seam).
    A command with a %s gets the stand-in server's name there.
    Returns (the results, the host, the traces: the AI trace and the editor's own)."""
    folder = tmp_path / "stub"
    folder.mkdir()
    workspace = tmp_path / "ws"
    workspace.mkdir()
    host = stub_host(folder, os.path.abspath(wpe_driver.WPE_BIN))
    monkeypatch.setattr(wpe_driver, "WPE_BIN", host.editor)
    texts = [c % host.name if "%s" in c else c for c in commands]
    results, trace, done = run_for_results(tmp_path, texts, env_extra=dict(WEB_ON, **(env_extra or {})),
                                           workspace=workspace)
    # A broken stub host is not the incoherence the xfail rows record (those
    # swallow AssertionError only), so these are errors, not assertions.
    if not done:
        raise RuntimeError("the run did not finish:\n" + trace)
    if len(results) != len(commands):
        raise RuntimeError("the model was told %d results:\n%s" % (len(results), trace))
    return results, host, trace + read_text(tmp_path / "ui.trace")


# @scenario SC-ai-contain-names-evidence
def test_evidence_today_names_do_not_resolve_and_the_wrapper_speaks_in_the_trace(tmp_path, monkeypatch):
    """The baseline: on a stub host the open network answers no name, and the
    network wrapper's own sentence is in the editor's trace, not in the result
    of any command.  The names half goes when the pass that forwards names lands."""
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS, LOOKUP])
    assert NETWORK_WRAPPER_WORDS not in outs[0], "the wrapper's words are in the result: " + outs[0]
    assert NETWORK_WRAPPER_WORDS in seen, "the wrapper's words are nowhere: " + seen[-800:]
    assert host.answer not in outs[1], "the name resolved: " + outs[1]
    assert "out" in outs[0] and "err" in outs[0], outs[0]


# @scenario SC-ai-contain-names-resolve
@incoherence("names: on a stub host the open network answers no name until the names pass forwards them")
def test_a_name_resolves_on_the_open_network_of_a_stub_host(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP])
    assert host.answer in outs[0], "the stand-in server's name did not resolve: " + outs[0]


# @scenario SC-ai-contain-names-clean-result
def test_a_commands_result_holds_only_what_the_command_wrote(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS])
    assert ENDS_WITH_OWN_LINE.match(outs[0]), "the result holds more than the command wrote: " + outs[0]


# @scenario SC-ai-contain-words-shell-form
def test_without_a_helper_the_wrappers_words_stay_out_of_the_result(tmp_path, monkeypatch):
    """The sandbox with no helper as its first process: the shell before the command makes
    its errors its output, so the network wrapper's sentence (descriptor 2) is not in the result."""
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [BOTH_STREAMS],
                                        env_extra={"XWPE_AI_CONTAIN_FORCE": "naive-pid1"})
    assert ENDS_WITH_OWN_LINE.match(outs[0]), "the result holds more than the command wrote: " + outs[0]
    assert NETWORK_WRAPPER_WORDS in seen, "the wrapper's words are nowhere: " + seen[-800:]


# @scenario SC-ai-contain-names-own-resolv
@incoherence("names: the command reads the host's resolver file until the sandbox is shown its own")
def test_the_command_reads_the_sandboxs_own_resolver_file(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [RESOLV_FILE])
    assert outs[0] == FORWARDED_RESOLVER, "the file the command reads is not the sandbox's own: " + outs[0]
