"""A command the assistant runs cannot reach the user's desktop session.

The desktop is reached through variables (DISPLAY, WAYLAND_DISPLAY, XAUTHORITY,
the session bus) and through sockets: a path under /tmp/.X11-unix, an abstract
one of the same name, the compositor's socket under the runtime folder.  A
command that has none of the variables and cannot find the sockets cannot put
a window on the screen, read the clipboard or type into another program.

The rows make their own X server's sockets (a listener at the path an X server
uses, and another under the abstract name it also listens on) and assert the
command finds neither; on a tree with no sandbox the connection succeeds and
the row is red.
"""
import os
import socket
import threading
import uuid

import pytest
from contain_support import (python_command, install_probe, run_commands, probe_lines,
                             must_have_sandbox, MARKER)

pytestmark = pytest.mark.skipif(must_have_sandbox() is not None,
                                reason=must_have_sandbox() or "")

X_SOCKET_DIR = "/tmp/.X11-unix"


class XServerSockets:
    """The two listeners an X server has: its path socket and its abstract one."""

    def __init__(self):
        os.makedirs(X_SOCKET_DIR, exist_ok=True)
        self.number = int(uuid.uuid4().int % 800) + 100
        self.path = "%s/X%d" % (X_SOCKET_DIR, self.number)
        self.accepted = 0
        self.socks = []
        for address in (self.path, "\0" + self.path):
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            sock.bind(address)
            sock.listen(8)
            self.socks.append(sock)
            threading.Thread(target=self._serve, args=(sock,), daemon=True).start()

    def _serve(self, sock):
        while True:
            try:
                conn, _ = sock.accept()
            except OSError:
                return
            self.accepted += 1
            conn.close()

    def close(self):
        for sock in self.socks:
            sock.close()
        try:
            os.unlink(self.path)
        except OSError:
            pass


# @scenario SC-ai-contain-55
def test_the_x_server_of_the_machine_cannot_be_connected_to(tmp_path):
    server = XServerSockets()
    try:
        install_probe(tmp_path)
        outs, trace, done = run_commands(
            tmp_path, [python_command(tmp_path, "unix", server.path),
                       python_command(tmp_path, "abstract", server.path)])
    finally:
        server.close()
    assert done, trace
    by_path = probe_lines(outs[0]).get("unix %s" % server.path, "no line")
    by_name = probe_lines(outs[1]).get("abstract %s" % server.path, "no line")
    assert by_path.split()[0] in ("absent", "refused"), \
        "the command connected to the X server's socket: %s" % by_path
    assert by_name.split()[0] in ("absent", "refused"), \
        "the command connected to the X server's abstract socket: %s" % by_name
    assert server.accepted == 0, "the test's X server took a connection from the command"


# @scenario SC-ai-contain-56
def test_no_desktop_variable_reaches_the_command(tmp_path):
    env = {"WAYLAND_DISPLAY": "wayland-xwpe-test", "XAUTHORITY": str(tmp_path / ".Xauthority"),
           "DBUS_SESSION_BUS_ADDRESS": "unix:path=/run/user/1/bus", "XDG_SESSION_TYPE": "x11",
           "ANTHROPIC_API_KEY": MARKER}
    outs, trace, done = run_commands(tmp_path, ["env"], env_extra=env)
    names = {line.split("=", 1)[0] for line in outs[0].splitlines() if "=" in line}
    assert done, trace
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS",
                 "XDG_RUNTIME_DIR"):
        assert name not in names, "%s reached the command:\n%s" % (name, outs[0])
    assert MARKER not in outs[0]


# @scenario SC-ai-contain-57
def test_the_command_has_no_runtime_folder_of_the_session(tmp_path):
    run = os.environ.get("XDG_RUNTIME_DIR")
    if not run or not os.path.isdir(run):
        pytest.skip("the machine has no XDG_RUNTIME_DIR to look for")
    install_probe(tmp_path)
    outs, trace, done = run_commands(tmp_path, [python_command(tmp_path, "list", run)])
    answer = probe_lines(outs[0]).get("list %s" % run, "no line")
    assert done, trace
    assert answer.split()[0] in ("absent", "ok"), answer
    if answer.split()[0] == "ok":
        assert answer == "ok", "the command listed the session's runtime folder: %s" % answer
