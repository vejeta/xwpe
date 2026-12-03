"""A command the assistant runs cannot reach the machine's abstract sockets.

An abstract unix socket has no path, so no folder the sandbox hides can hide
it: it belongs to the network namespace.  A command in a network namespace of
its own (loopback only, or the open network behind pasta) has an empty one,
so a listener the machine's session made, an X server's abstract socket for
one, is not there.

The row makes its own abstract listener (`@xwpe-test-<random>`) and asserts
the command's connection is refused; on a tree with no sandbox the connection
succeeds and the row is red.
"""
import socket
import threading
import uuid

import pytest
from contain_support import (python_command, install_probe, run_commands, probe_lines,
                             must_have_sandbox, pasta_available)

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")


class AbstractListener:
    """An abstract stream socket that accepts and closes every connection."""

    def __init__(self):
        self.name = "xwpe-test-" + uuid.uuid4().hex
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.bind("\0" + self.name)
        self.sock.listen(8)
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


def _probe(tmp_path, listener, **env):
    install_probe(tmp_path)
    outs, trace, done = run_commands(
        tmp_path, [python_command(tmp_path, "abstract", listener.name)], env_extra=env)
    answers = probe_lines(outs[0])
    key = "abstract %s" % listener.name
    assert done and key in answers, "the probe never answered:\n%s\n%s" % (outs[0], trace)
    return answers[key]


# @scenario SC-ai-contain-48
def test_an_abstract_socket_of_the_machine_cannot_be_connected_to(tmp_path):
    listener = AbstractListener()
    try:
        answer = _probe(tmp_path, listener)
    finally:
        listener.close()
    assert answer.split()[0] in ("absent", "refused"), \
        "the command connected to the machine's abstract socket: %s" % answer
    assert listener.accepted == 0, "the test's listener took a connection from the command"


# @scenario SC-ai-contain-49
@pytest.mark.skipif(not pasta_available()[0], reason=pasta_available()[1])
def test_the_open_network_has_no_abstract_socket_of_the_machine_either(tmp_path):
    listener = AbstractListener()
    try:
        answer = _probe(tmp_path, listener, XWPE_AI_WEB="1")
    finally:
        listener.close()
    assert answer.split()[0] in ("absent", "refused"), \
        "the command on the open network connected to an abstract socket: %s" % answer
    assert listener.accepted == 0
