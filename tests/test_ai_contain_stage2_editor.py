"""The helper's own restrictions, reached through the editor.

The model's `run_command` runs under the helper whether or not bubblewrap is
there: inside the namespaces it is a second wall, and on a system without
bubblewrap (the seam says `no-bwrap`) it is the only one, built from the same
view with the host's own paths.  Each row plants the thing it probes (its own
socket, its own file outside the workspace), runs the probe as the model's
command, and has a control run with the seam `none` (the environment and the
limits only: what the command could do on the tree before this layer), so a row
that passes is the restriction's doing and not a probe that could not reach.

The marker files are put beside the tests, not under /tmp.  Without
bubblewrap the command is given a scratch folder of its own, never the host's
/tmp; a marker beside the tests is outside the view either way.
"""
import os
import shutil
import socket
import tempfile

import pytest

from contain_support import (probe_lines, python_command, run_commands, install_probe, HERE)
from wpe_driver import assistant_build

pytestmark = pytest.mark.skipif(not assistant_build(), reason="wpe built without --enable-ai")

LOCK_PROBE = os.path.join(HERE, "contain_lock_probe.py")
LOCK_PROBE_NAME = "contain_lock_probe.py"
NO_BWRAP = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}
UNCONTAINED = {"XWPE_AI_CONTAIN_FORCE": "none"}
SIGSYS_SHELL_STATUS = "rc=159"     # a shell reports 128 + SIGSYS for a process the filter ended


def lock_command(workspace, *args):
    """The shell command that runs one of the filter's probes."""
    quoted = " ".join("'%s'" % a for a in args)
    return "python3 '%s/%s' %s" % (workspace, LOCK_PROBE_NAME, quoted)


def prepared(tmp_path):
    """A workspace with both probes in it; its path."""
    workspace = tmp_path / "ws"
    workspace.mkdir()
    install_probe(workspace)
    shutil.copyfile(LOCK_PROBE, str(workspace / LOCK_PROBE_NAME))
    return workspace


def outside_marker():
    """A file the workspace does not hold and /tmp does not hold either; (path, folder to remove)."""
    folder = tempfile.mkdtemp(prefix="p3-outside-", dir=HERE)
    marker = os.path.join(folder, "marker.txt")
    with open(marker, "w") as fh:
        fh.write("outside-the-workspace\n")
    return marker, folder


def run_one(tmp_path, workspace, command, env_extra):
    """The output of one command run as the model's `run_command` under @env_extra.

    The editor's HOME is a folder of its own unless @env_extra names one: the
    test driver's HOME is the workspace, and the editor's state folder (the
    saved sessions, which no command may read) would then lie inside it."""
    env = dict(env_extra)
    if "HOME" not in env:
        home = tmp_path / "home"
        home.mkdir(exist_ok=True)
        env["HOME"] = str(home)
    # Each run has a trace of its own (the wait for "agent done" must not see an
    # earlier run's) and an output file nobody wrote yet (a command that was
    # refused must read as no output, not as the previous run's).
    run_dir = tmp_path / ("run%d" % len(list(tmp_path.glob("run*"))))
    run_dir.mkdir()
    stale = workspace / "cmd0.out"
    if stale.exists():
        stale.unlink()
    outs, trace, finished = run_commands(run_dir, [command], env_extra=env, workspace=workspace)
    assert finished, "the run did not finish:\n" + trace
    return outs[0], trace


def test_the_flash_says_the_files_are_held_by_landlock_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    _, trace = run_one(tmp_path, workspace, "true", NO_BWRAP)
    assert "agent containment flash=contained: landlock, net off" in trace, trace


def test_a_file_outside_the_workspace_is_refused_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    marker, folder = outside_marker()
    try:
        command = python_command(workspace, "read", marker)
        control, _ = run_one(tmp_path, workspace, command, UNCONTAINED)
        assert probe_lines(control)["read %s" % marker] == "ok | outside-the-workspace", control
        held, _ = run_one(tmp_path, workspace, command, NO_BWRAP)
        assert probe_lines(held)["read %s" % marker].startswith("refused"), held
    finally:
        shutil.rmtree(folder)


def test_a_file_outside_the_workspace_cannot_be_written_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    marker, folder = outside_marker()
    target = os.path.join(folder, "made.txt")
    try:
        command = python_command(workspace, "write", target, "x")
        held, _ = run_one(tmp_path, workspace, command, NO_BWRAP)
        assert probe_lines(held)["write %s" % target].startswith("refused"), held
        assert not os.path.exists(target), "the command made a file outside its workspace"
    finally:
        shutil.rmtree(folder)


def test_the_workspace_itself_stays_writable_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    target = workspace / "made.txt"
    held, _ = run_one(tmp_path, workspace, python_command(workspace, "write", target, "x"), NO_BWRAP)
    assert probe_lines(held)["write %s" % target] == "ok", held
    assert target.read_text() == "x"


def test_udp_to_a_listener_is_refused_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.settimeout(2)
    port = udp.getsockname()[1]
    try:
        command = python_command(workspace, "udp", "127.0.0.1", port)
        run_one(tmp_path, workspace, command, UNCONTAINED)
        assert udp.recv(64).startswith(b"xwpe-contain-probe"), "the control datagram did not arrive"
        held, _ = run_one(tmp_path, workspace, command, NO_BWRAP)
        assert probe_lines(held)["udp 127.0.0.1:%d" % port].startswith("refused"), held
        with pytest.raises(socket.timeout):
            udp.recv(64)
    finally:
        udp.close()


def test_a_path_socket_in_the_shared_tmp_is_refused_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    folder = tempfile.mkdtemp(prefix="p3-sock-", dir="/tmp")
    path = os.path.join(folder, "s")
    server = socket.socket(socket.AF_UNIX)
    server.bind(path)
    server.listen(4)
    try:
        command = python_command(workspace, "unix", path)
        control, _ = run_one(tmp_path, workspace, command, UNCONTAINED)
        assert probe_lines(control)["unix %s" % path] == "ok", control
        held, _ = run_one(tmp_path, workspace, command, NO_BWRAP)
        assert probe_lines(held)["unix %s" % path].startswith("refused"), \
            "the host's /tmp is scratch space for files, never a way to the desktop's sockets: " + held
    finally:
        server.close()
        shutil.rmtree(folder)


def test_an_abstract_socket_is_refused_without_bubblewrap(tmp_path):
    workspace = prepared(tmp_path)
    name = "xwpe-p3-%d" % os.getpid()
    server = socket.socket(socket.AF_UNIX)
    server.bind("\0" + name)
    server.listen(4)
    try:
        command = python_command(workspace, "abstract", name)
        control, _ = run_one(tmp_path, workspace, command, UNCONTAINED)
        assert probe_lines(control)["abstract %s" % name] == "ok", control
        held, _ = run_one(tmp_path, workspace, command, NO_BWRAP)
        assert probe_lines(held)["abstract %s" % name].startswith("refused"), held
    finally:
        server.close()


# The same three questions on an older kernel.  Below Landlock level 9 the
# filter refuses socket() itself, so the probe must report that refusal as one
# line and not die of it: the seam caps the level the way an older kernel would.
#
# Level 6 is the lowest the editor still runs a command at without
# bubblewrap: below it (abi=5) it cannot hold the host's signals and
# processes, so it refuses the start ("not started: without bubblewrap this
# system cannot hold ...") and runs no command at all, so there is no probe
# to read.
CAPPED = [{"XWPE_AI_CONTAIN_FORCE": "no-bwrap,abi=8"}, {"XWPE_AI_CONTAIN_FORCE": "no-bwrap,abi=6"}]
CAPPED_IDS = ["landlock-8", "landlock-6"]


@pytest.mark.parametrize("seam", CAPPED, ids=CAPPED_IDS)
def test_udp_to_a_listener_is_refused_under_an_older_landlock(tmp_path, seam):
    workspace = prepared(tmp_path)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.settimeout(2)
    port = udp.getsockname()[1]
    try:
        command = python_command(workspace, "udp", "127.0.0.1", port)
        held, _ = run_one(tmp_path, workspace, command, seam)
        assert probe_lines(held)["udp 127.0.0.1:%d" % port].startswith("refused"), held
        with pytest.raises(socket.timeout):
            udp.recv(64)
    finally:
        udp.close()


@pytest.mark.parametrize("seam", CAPPED, ids=CAPPED_IDS)
def test_a_path_socket_in_the_shared_tmp_is_refused_under_an_older_landlock(tmp_path, seam):
    workspace = prepared(tmp_path)
    folder = tempfile.mkdtemp(prefix="p3-sock-", dir="/tmp")
    path = os.path.join(folder, "s")
    server = socket.socket(socket.AF_UNIX)
    server.bind(path)
    server.listen(4)
    try:
        held, _ = run_one(tmp_path, workspace, python_command(workspace, "unix", path), seam)
        assert probe_lines(held)["unix %s" % path].startswith("refused"), held
    finally:
        server.close()
        shutil.rmtree(folder)


@pytest.mark.parametrize("seam", CAPPED, ids=CAPPED_IDS)
def test_an_abstract_socket_is_refused_under_an_older_landlock(tmp_path, seam):
    workspace = prepared(tmp_path)
    name = "xwpe-p3-%d" % os.getpid()
    server = socket.socket(socket.AF_UNIX)
    server.bind("\0" + name)
    server.listen(4)
    try:
        held, _ = run_one(tmp_path, workspace, python_command(workspace, "abstract", name), seam)
        assert probe_lines(held)["abstract %s" % name].startswith("refused"), held
    finally:
        server.close()


@pytest.mark.parametrize("seam", [NO_BWRAP, {}], ids=["without-bubblewrap", "default"])
def test_io_uring_answers_enosys_wherever_the_command_runs(tmp_path, seam):
    workspace = prepared(tmp_path)
    command = lock_command(workspace, "uring")
    control, _ = run_one(tmp_path, workspace, command, UNCONTAINED)
    if "uring: ok" not in control:
        pytest.skip("this kernel gives no io_uring to an unrestricted process: " + control)
    held, _ = run_one(tmp_path, workspace, command, seam)
    assert "uring: ENOSYS" in held, held


@pytest.mark.parametrize("seam", [NO_BWRAP, {}], ids=["without-bubblewrap", "default"])
def test_a_32_bit_system_call_ends_the_command(tmp_path, seam):
    workspace = prepared(tmp_path)
    command = lock_command(workspace, "i386") + "; echo rc=$?"
    control, _ = run_one(tmp_path, workspace, command, UNCONTAINED)
    if "i386: ok" not in control:
        pytest.skip("this machine does not run 32-bit system calls from a 64-bit process: " + control)
    held, _ = run_one(tmp_path, workspace, command, seam)
    assert SIGSYS_SHELL_STATUS in held and "i386: ok" not in held, held


@pytest.mark.parametrize("seam", [NO_BWRAP, {}], ids=["without-bubblewrap", "default"])
def test_the_calls_that_make_a_namespace_are_refused_wherever_the_command_runs(tmp_path, seam):
    workspace = prepared(tmp_path)
    command = lock_command(workspace, "unshare")
    control, _ = run_one(tmp_path, workspace, command, UNCONTAINED)
    held, _ = run_one(tmp_path, workspace, command, seam)
    assert "unshare: EPERM" in held, (control, held)


def test_an_older_kernel_is_refused_and_does_not_run_with_less(tmp_path):
    """Landlock below 6 cannot stop a command signalling the user's programs, and no filter can tell
    whose process a kill names: the step is not offered there (the floor, we_contain_proto.h), so the
    command does not run.  This row held the older answer (a command on version 5 held by the filter)
    and is the one the design of the floor withdrew; its network facts are the floor rows' now."""
    workspace = prepared(tmp_path)
    seam = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap,abi=5"}
    held, _ = run_one(tmp_path, workspace, lock_command(workspace, "socket", "udp"), seam)
    assert held == "", "the command ran on a version below the floor: " + held
    ui = (tmp_path / "run0" / "ui.trace").read_text()
    assert "[AI] not started: without bubblewrap this system cannot hold" in ui, ui[-600:]


def test_a_workspace_that_holds_a_credential_folder_is_refused_without_bubblewrap(tmp_path):
    """Landlock grants a folder whole: the command must not run with ~/.ssh in reach."""
    home = tmp_path / "home"
    (home / ".ssh").mkdir(parents=True)
    (home / ".ssh" / "id_test").write_text("secret\n")
    install_probe(home)
    seam = dict(NO_BWRAP)
    seam["HOME"] = str(home)
    command = python_command(home, "read", home / ".ssh" / "id_test")
    held, _ = run_one(tmp_path, home, command, seam)
    assert "secret" not in held, "a credential was readable: " + held
    ui = (tmp_path / "run0" / "ui.trace").read_text()
    assert "child uncontained the tool command" in ui, \
        "the start was not refused although ~/.ssh lies inside the workspace:\n" + ui[-600:]
