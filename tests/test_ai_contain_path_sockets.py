"""A command the assistant runs cannot reach the machine's path sockets.

A socket in a folder is reached by its path, whatever namespaces the process
is in: the session bus, the container daemon, an agent, a desktop's own
socket.  The sandbox shows a command only the system, the workspace and what
the user granted, with an empty private /tmp and /run, so a socket anywhere
else is a path that leads nowhere.

Each row makes its own listener (a socket the test binds and accepts on, in
the real /tmp or the real runtime folder), runs the probe through the mock
agent's `run_command`, and asserts the connection finds no such path.  On a
tree with no sandbox the connection succeeds and the row is red; it does not
count the machine's own sockets, which are not the test's to rely on.
"""
import os
import shutil
import socket
import tempfile
import threading

import pytest
from contain_support import (python_command, install_probe, run_commands, probe_lines,
                             must_have_sandbox, MARKER)

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")


class Listener:
    """A unix stream socket at @path that accepts and closes every connection."""

    def __init__(self, path):
        self.path = path
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.bind(path)
        self.sock.listen(8)
        self.accepted = 0
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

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
        try:
            os.unlink(self.path)
        except OSError:
            pass


def _gone(answer):
    """The command found no listener: nothing at the path, or it said no."""
    return answer.split()[0] in ("absent", "refused")


# @scenario SC-ai-contain-44
def test_a_socket_in_the_machines_tmp_cannot_be_connected_to(tmp_path):
    folder = tempfile.mkdtemp(prefix="xwpe-test-sock-", dir="/tmp")
    listener = Listener(os.path.join(folder, "s.sock"))
    try:
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, [python_command(tmp_path, "unix", listener.path)])
    finally:
        listener.close()
        shutil.rmtree(folder, ignore_errors=True)
    answers = probe_lines(outs[0])
    key = "unix %s" % listener.path
    assert done and key in answers, "the probe never answered:\n%s\n%s" % (outs[0], trace)
    assert _gone(answers[key]), \
        "the command connected to a socket in the machine's /tmp: %s" % answers[key]
    assert listener.accepted == 0, "the test's listener took a connection from the command"


# @scenario SC-ai-contain-45
def test_a_socket_in_the_runtime_folder_cannot_be_connected_to(tmp_path):
    run = os.environ.get("XDG_RUNTIME_DIR")
    if not run or not os.path.isdir(run) or not os.access(run, os.W_OK):
        pytest.skip("the machine has no writable XDG_RUNTIME_DIR for the test to make a socket in")
    folder = tempfile.mkdtemp(prefix="xwpe-test-sock-", dir=run)
    listener = Listener(os.path.join(folder, "bus"))
    try:
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, [python_command(tmp_path, "unix", listener.path)])
    finally:
        listener.close()
        shutil.rmtree(folder, ignore_errors=True)
    answers = probe_lines(outs[0])
    key = "unix %s" % listener.path
    assert done and key in answers, "the probe never answered:\n%s\n%s" % (outs[0], trace)
    assert _gone(answers[key]), \
        "the command connected to a socket under the runtime folder: %s" % answers[key]
    assert listener.accepted == 0


# @scenario SC-ai-contain-46
def test_a_socket_inside_the_workspace_is_the_commands_own_to_reach(tmp_path):
    """The guard that the sandbox does not over-hide: a socket the workspace
    holds is the workspace's, and a build server there keeps working."""
    listener = Listener(str(tmp_path / "ws.sock"))
    try:
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, [python_command(tmp_path, "unix", listener.path)])
    finally:
        listener.close()
    answers = probe_lines(outs[0])
    key = "unix %s" % listener.path
    assert done and key in answers, "the probe never answered:\n%s\n%s" % (outs[0], trace)
    assert answers[key].split()[0] == "ok", answers[key]


# @scenario SC-ai-contain-47
def test_the_agent_sockets_and_the_bus_are_not_in_the_commands_environment(tmp_path):
    folder = tempfile.mkdtemp(prefix="xwpe-test-sock-", dir="/tmp")
    agent = Listener(os.path.join(folder, "agent.sock"))
    try:
        env = {"SSH_AUTH_SOCK": agent.path,
               "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + agent.path,
               "GPG_AGENT_INFO": agent.path + ":1:1", "DOCKER_HOST": "unix://" + agent.path,
               "ANTHROPIC_API_KEY": MARKER}
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, ["env", python_command(tmp_path, "unix", agent.path)], env_extra=env)
    finally:
        agent.close()
        shutil.rmtree(folder, ignore_errors=True)
    names = {line.split("=", 1)[0] for line in outs[0].splitlines() if "=" in line}
    assert done, trace
    for name in env:
        assert name not in names, "%s reached the command:\n%s" % (name, outs[0])
    assert MARKER not in outs[0]
    assert _gone(probe_lines(outs[1])["unix %s" % agent.path]), outs[1]
