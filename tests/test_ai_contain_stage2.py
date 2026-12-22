"""The second layer of a sandbox, tried on the helper itself.

`xwpe-contain --stage2` puts Landlock and seccomp on itself and so on the
command it runs.  Each row starts the helper the way the editor does (its
channel on the standard input), runs a probe as the command, and reads what the
probe saw.  Every row creates the thing it probes (its own file, its own
listener) and each breach has a control that shows the probe can reach the
thing when nothing is restricted, so a row that passes is the restriction's
doing and never a probe that could not reach.

The rows run against every helper the environment names: the built one, and
(XWPE_CONTAIN_TABLE_BIN) one built without libseccomp, so both ways of
building the system call filter are held to the same rows.
"""
import os
import platform
import shutil
import signal
import socket
import subprocess
import sys

import pytest

import gui_owner
from contain_support import CHANNEL_READ_MAX, PROBE_SRC, channel_status, probe_lines, start_owned
from host_tools import needs

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOCK_PROBE_SRC = os.path.join(HERE, "contain_lock_probe.py")
PYTHON = shutil.which("python3") or "/usr/bin/python3"
SYSTEM_VIEW = ["/usr", "/etc", "/lib", "/lib64", "/bin", "/sbin"]
RUN_TIMEOUT_S = 60
SIGSYS_STATUS = signal.SIGSYS            # how a foreign system call number ends a process
EXIT_LOCK_FAILED = 126


def helper_binaries():
    """The helpers the rows run against, as (id, path)."""
    found = []
    built = os.environ.get("XWPE_CONTAIN_BIN") or os.path.join(ROOT, "xwpe-contain")
    if os.access(built, os.X_OK):
        found.append(("built", built))
    table = os.environ.get("XWPE_CONTAIN_TABLE_BIN")
    if table and os.access(table, os.X_OK):
        found.append(("table", table))
    return found


@pytest.fixture(params=[h[1] for h in helper_binaries()] or [None],
                ids=[h[0] for h in helper_binaries()] or ["missing"])
def helper(request):
    """One helper binary; a skip that names it when there is none."""
    if request.param is None:
        pytest.skip("xwpe-contain is not built (configure --enable-ai)")
    if sys.platform != "linux":
        pytest.skip("Landlock and seccomp are Linux's")
    return request.param


def landlock_abi(helper_path):
    """The Landlock ABI the helper reports (0: none)."""
    out = subprocess.run([helper_path, "--probe"], capture_output=True, text=True, timeout=20).stdout
    for word in out.split():
        if word.startswith("landlock="):
            return int(word.split("=", 1)[1])
    pytest.fail("the helper does not answer --probe, so its restrictions cannot be known: %r" % out)


def need_abi(helper_path, abi):
    """Skip a row whose right needs a newer kernel than this one, naming both."""
    have = landlock_abi(helper_path)
    if have < abi:
        pytest.skip("Landlock ABI %d needed, this kernel has %d" % (abi, have))


class Held:
    """What the helper left of one run: the command's output and how it ended."""

    def __init__(self, out, rc, status):
        self.out = out
        self.rc = rc
        self.status = status

    def lines(self):
        """The probe's answers, {"kind target": "word detail"}."""
        return probe_lines(self.out)

    def killed_by(self):
        """The signal that ended the command, or 0."""
        if self.status is None:
            return 0
        return self.status & 0x7F


def run_held(helper_path, options, command, timeout=RUN_TIMEOUT_S):
    """Run @command under `--stage2 @options --` with the channel on stdin."""
    mine, theirs = socket.socketpair()
    try:
        proc = start_owned([helper_path, "--stage2"] + list(options) + ["--"] + list(command),
                           gui_owner.PIPES_MERGED, stdin_fd=theirs.fileno())
        theirs.close()
        out, _ = proc.communicate(timeout=timeout)
        data = mine.recv(CHANNEL_READ_MAX)
    finally:
        mine.close()
    return Held(out.decode("utf-8", "replace"), proc.returncode, channel_status(data))


def view(tmp_path, *extra_ro):
    """The probes copied where the command can read them, and the options that
    show only the system, that folder and @extra_ro (read-only), and /dev."""
    place = tmp_path / "view"
    place.mkdir(exist_ok=True)
    shutil.copyfile(PROBE_SRC, str(place / "contain_probe.py"))
    shutil.copyfile(LOCK_PROBE_SRC, str(place / "contain_lock_probe.py"))
    options = ["--fs"]
    for path in SYSTEM_VIEW + [str(place)] + list(extra_ro):
        if os.path.exists(path):
            options += ["--ro", path]
    options += ["--rw", "/dev"]
    return place, options


def probe(helper_path, options, place, which, *args):
    """Run one probe of @which ("contain_probe.py" or "contain_lock_probe.py") as the command."""
    return run_held(helper_path, options, [PYTHON, "-I", str(place / which)] + [str(a) for a in args])


def unrestricted(place, which, *args):
    """Run a probe with no helper at all: what the command could do with nothing
    on it.  (A helper with no file rules still scopes sockets and signals.)"""
    done = subprocess.run([PYTHON, "-I", str(place / which)] + [str(a) for a in args],
                          capture_output=True, text=True, timeout=RUN_TIMEOUT_S)
    return Held(done.stdout, done.returncode, None)


def outside_marker(tmp_path):
    """A file the view does not show, with a first line the probe can read back."""
    folder = tmp_path / "outside"
    folder.mkdir()
    marker = folder / "marker.txt"
    marker.write_text("outside-the-view\n")
    return marker


# ---- files ---------------------------------------------------------------------

def test_a_file_outside_the_view_is_refused(helper, tmp_path):
    place, options = view(tmp_path)
    marker = outside_marker(tmp_path)
    control = probe(helper, [], place, "contain_probe.py", "read", marker)
    assert control.lines()["read %s" % marker] == "ok | outside-the-view", \
        "the control must read the file when nothing is restricted: " + control.out
    held = probe(helper, options, place, "contain_probe.py", "read", marker)
    assert held.lines()["read %s" % marker].startswith("refused"), held.out


def test_a_file_in_the_view_is_read(helper, tmp_path):
    place, options = view(tmp_path)
    inside = place / "inside.txt"
    inside.write_text("inside-the-view\n")
    held = probe(helper, options, place, "contain_probe.py", "read", inside)
    assert held.lines()["read %s" % inside] == "ok | inside-the-view", held.out


def test_a_place_read_only_cannot_be_written_and_a_read_write_one_can(helper, tmp_path):
    place, options = view(tmp_path)
    target = place / "written.txt"
    refused = probe(helper, options, place, "contain_probe.py", "write", target, "x")
    assert refused.lines()["write %s" % target].startswith("refused"), refused.out
    assert not target.exists()
    done = probe(helper, options + ["--rw", str(place)], place, "contain_probe.py", "write", target, "x")
    assert done.lines()["write %s" % target] == "ok", done.out
    assert target.read_text() == "x"


def test_a_file_cannot_be_made_outside_the_view(helper, tmp_path):
    place, options = view(tmp_path)
    outside = tmp_path / "outside"
    outside.mkdir()
    target = outside / "made.txt"
    control = probe(helper, [], place, "contain_probe.py", "write", target, "x")
    assert control.lines()["write %s" % target] == "ok", control.out
    target.unlink()
    held = probe(helper, options, place, "contain_probe.py", "write", target, "x")
    assert held.lines()["write %s" % target].startswith("refused"), held.out
    assert not target.exists()


@needs("fact:landlock-9")
def test_a_path_socket_outside_the_view_is_refused(helper, tmp_path):
    place, options = view(tmp_path)
    folder = tmp_path / "sockets"
    folder.mkdir()
    path = str(folder / "s")
    server = socket.socket(socket.AF_UNIX)
    server.bind(path)
    server.listen(4)
    try:
        control = probe(helper, [], place, "contain_probe.py", "unix", path)
        assert control.lines()["unix %s" % path] == "ok", control.out
        held = probe(helper, options, place, "contain_probe.py", "unix", path)
        assert held.lines()["unix %s" % path].startswith("refused"), held.out
        given = probe(helper, options + ["--rw", str(folder)], place, "contain_probe.py", "unix", path)
        assert given.lines()["unix %s" % path] == "ok", given.out
        scratch = probe(helper, options + ["--scratch", str(folder)], place, "contain_probe.py", "unix", path)
        assert scratch.lines()["unix %s" % path].startswith("refused"), \
            "a scratch place (the host's /tmp) must not reach the sockets in it: " + scratch.out
    finally:
        server.close()


# ---- the network ---------------------------------------------------------------

def listeners():
    """A TCP and a UDP socket on loopback, and their port numbers."""
    tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    tcp.bind(("127.0.0.1", 0))
    tcp.listen(4)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.settimeout(2)
    return tcp, tcp.getsockname()[1], udp, udp.getsockname()[1]


def datagram_arrived(udp):
    """Did the probe's datagram come to the listener?"""
    try:
        return udp.recv(64).startswith(b"xwpe-contain-probe")
    except socket.timeout:
        return False


@needs("fact:landlock-10")
def test_no_network_refuses_tcp_and_udp(helper, tmp_path):
    place, options = view(tmp_path)
    tcp, tcp_port, udp, udp_port = listeners()
    try:
        control = probe(helper, [], place, "contain_probe.py", "udp", "127.0.0.1", udp_port)
        assert control.lines()["udp 127.0.0.1:%d" % udp_port].startswith("ok"), control.out
        assert datagram_arrived(udp), "the control datagram must reach the listener"
        held = probe(helper, options + ["--net-off"], place, "contain_probe.py", "udp", "127.0.0.1", udp_port)
        assert held.lines()["udp 127.0.0.1:%d" % udp_port].startswith("refused"), held.out
        assert not datagram_arrived(udp), "a datagram reached the listener through no-network"
        held = probe(helper, options + ["--net-off"], place, "contain_probe.py", "tcp", "127.0.0.1", tcp_port)
        assert held.lines()["tcp 127.0.0.1:%d" % tcp_port].startswith("refused"), held.out
    finally:
        tcp.close()
        udp.close()


def test_udp_below_abi_10_is_refused_by_the_filter(helper, tmp_path):
    need_abi(helper, 4)
    place, options = view(tmp_path)
    tcp, tcp_port, udp, udp_port = listeners()
    options = options + ["--net-off", "--abi-max", "9"]
    try:
        held = probe(helper, options, place, "contain_lock_probe.py", "socket", "udp")
        assert held.lines()["socket udp"] == "EPERM", held.out
        probe(helper, options, place, "contain_probe.py", "udp", "127.0.0.1", udp_port)
        assert not datagram_arrived(udp), "a datagram reached the listener below ABI 10"
        held = probe(helper, options, place, "contain_probe.py", "tcp", "127.0.0.1", tcp_port)
        assert held.lines()["tcp 127.0.0.1:%d" % tcp_port].startswith("refused"), \
            "TCP is still refused by Landlock at ABI 9: " + held.out
    finally:
        tcp.close()
        udp.close()


def test_every_internet_socket_is_refused_below_abi_4(helper, tmp_path):
    need_abi(helper, 1)
    place, options = view(tmp_path)
    options = options + ["--net-off", "--abi-max", "3"]
    for kind in ("tcp", "udp"):
        held = probe(helper, options, place, "contain_lock_probe.py", "socket", kind)
        assert held.lines()["socket " + kind] == "EPERM", held.out
    held = probe(helper, options, place, "contain_lock_probe.py", "socket", "unix")
    assert held.lines()["socket unix"] == "ok", "unix sockets are not the network: " + held.out


def test_no_unix_refuses_unix_sockets_and_leaves_the_internet(helper, tmp_path):
    place, options = view(tmp_path)
    held = probe(helper, options + ["--no-unix"], place, "contain_lock_probe.py", "socket", "unix")
    assert held.lines()["socket unix"] == "EPERM", held.out
    held = probe(helper, options + ["--no-unix"], place, "contain_lock_probe.py", "socket", "tcp")
    assert held.lines()["socket tcp"] == "ok", held.out


def test_an_abstract_socket_outside_is_refused_from_abi_6(helper, tmp_path):
    need_abi(helper, 6)
    place, options = view(tmp_path)
    name = "xwpe-stage2-%d" % os.getpid()
    server = socket.socket(socket.AF_UNIX)
    server.bind("\0" + name)
    server.listen(4)
    try:
        control = unrestricted(place, "contain_probe.py", "abstract", name)
        assert control.lines()["abstract %s" % name] == "ok", control.out
        held = probe(helper, options, place, "contain_probe.py", "abstract", name)
        assert held.lines()["abstract %s" % name].startswith("refused"), held.out
        older = probe(helper, options + ["--abi-max", "5"], place, "contain_probe.py", "abstract", name)
        assert older.lines()["abstract %s" % name] == "ok", \
            "below ABI 6 the scope right does not exist; only it is lost: " + older.out
    finally:
        server.close()


def test_a_process_outside_cannot_be_signalled_from_abi_6(helper, tmp_path):
    need_abi(helper, 6)
    place, options = view(tmp_path)
    other = subprocess.Popen(["sleep", "30"])
    try:
        control = unrestricted(place, "contain_lock_probe.py", "signal", other.pid)
        assert control.lines()["signal"] == "ok", control.out
        held = probe(helper, options, place, "contain_lock_probe.py", "signal", other.pid)
        assert held.lines()["signal"] == "EPERM", held.out
    finally:
        other.kill()
        other.wait()


# ---- the filter ----------------------------------------------------------------

def uring_present(tmp_path):
    """Does this kernel give an io_uring to a process with no restriction?"""
    place, _ = view(tmp_path)
    done = subprocess.run([PYTHON, "-I", str(place / "contain_lock_probe.py"), "uring"],
                          capture_output=True, text=True, timeout=20)
    return done.stdout.strip() == "uring: ok"


def test_io_uring_is_refused_with_enosys(helper, tmp_path):
    if not uring_present(tmp_path):
        pytest.skip("this kernel gives no io_uring to an unrestricted process (io_uring_disabled)")
    place, options = view(tmp_path)
    held = probe(helper, options, place, "contain_lock_probe.py", "uring")
    assert held.lines()["uring"] == "ENOSYS", \
        "ENOSYS, not EPERM: libuv and the runtimes on it fall back to their ordinary path on it: " + held.out


def test_the_calls_that_make_a_namespace_are_refused(helper, tmp_path):
    place, options = view(tmp_path)
    for name, want in (("unshare", "EPERM"), ("clone", "EPERM"), ("clone3", "ENOSYS"), ("vmread", "EPERM")):
        held = probe(helper, options, place, "contain_lock_probe.py", name)
        assert held.lines()[name] == want, (name, held.out)


def test_the_filter_applies_without_a_file_restriction(helper, tmp_path):
    """The restrictions are layers: a profile with no file rules still has the filter."""
    place, _ = view(tmp_path)
    held = probe(helper, [], place, "contain_lock_probe.py", "unshare")
    assert held.lines()["unshare"] == "EPERM", held.out


@pytest.mark.skipif(platform.machine() != "x86_64", reason="the 32-bit and x32 tables are x86-64's")
def test_a_32_bit_system_call_ends_the_process(helper, tmp_path):
    place, options = view(tmp_path)
    plain = subprocess.run([PYTHON, "-I", str(place / "contain_lock_probe.py"), "i386"],
                           capture_output=True, text=True, timeout=20)
    if plain.stdout.strip() != "i386: ok":
        pytest.skip("this kernel does not run 32-bit system calls from a 64-bit process")
    held = probe(helper, options, place, "contain_lock_probe.py", "i386")
    assert held.killed_by() == SIGSYS_STATUS, \
        "a foreign architecture's call must end the process, not reach its table: " + repr(held.status)
    assert "i386: ok" not in held.out


@pytest.mark.skipif(platform.machine() != "x86_64", reason="the x32 table is x86-64's")
def test_an_x32_system_call_ends_the_process(helper, tmp_path):
    place, options = view(tmp_path)
    held = probe(helper, options, place, "contain_lock_probe.py", "x32")
    assert held.killed_by() == SIGSYS_STATUS, \
        "the x32 bit must end the process whether or not this kernel runs x32: " + repr(held.status)


# ---- masking by version, the probe, the exit of a command that cannot be held --

def test_an_older_version_loses_only_what_it_lacks(helper, tmp_path):
    need_abi(helper, 3)
    place, options = view(tmp_path)
    target = place / "tru.txt"
    target.write_text("data")
    marker = outside_marker(tmp_path)
    full = probe(helper, options, place, "contain_lock_probe.py", "truncate", target)
    assert full.lines()["truncate"] == "EACCES", full.out  # gnu-ok: the probe's own word, no command runs
    older = probe(helper, options + ["--abi-max", "2"], place, "contain_lock_probe.py", "truncate", target)
    assert older.lines()["truncate"] == "ok", "truncate is the right ABI 3 added: " + older.out  # gnu-ok: the probe's own word, no command runs
    still = probe(helper, options + ["--abi-max", "2"], place, "contain_probe.py", "read", marker)
    assert still.lines()["read %s" % marker].startswith("refused"), \
        "every right ABI 2 has stays enforced: " + still.out


def test_probe_line_names_version_and_filter(helper):
    out = subprocess.run([helper, "--probe"], capture_output=True, text=True, timeout=20).stdout.split()
    assert out[0].startswith("landlock=") and out[1] in ("seccomp=libseccomp", "seccomp=table"), out
    capped = subprocess.run([helper, "--probe", "--abi-max", "1"], capture_output=True, text=True,
                            timeout=20).stdout.split()
    assert capped[0] == "landlock=1"


NODE_SCRIPT = ("const fs=require('fs');"
               "fs.promises.readFile('/etc/passwd','utf8').then(t=>{"
               "setTimeout(()=>{console.log('node-ok',process.version.length>0,t.length>0)},20)})")


def test_node_starts_and_does_its_async_io_under_the_filter(helper, tmp_path):
    """A runtime that tries io_uring first must take its ordinary path on ENOSYS: the
    answer of the filter is the one libuv and Node are written to live with."""
    node = shutil.which("node")
    if not node:
        pytest.skip("node is not installed")
    place, options = view(tmp_path)
    held = run_held(helper, options + ["--net-off"], [os.path.realpath(node), "-e", NODE_SCRIPT])
    assert "node-ok true true" in held.out, held.out


def test_a_command_that_cannot_be_held_is_not_run(helper, tmp_path):
    """An unknown option is a refusal, not a command run without its restrictions."""
    held = run_held(helper, ["--no-such-option"], ["/usr/bin/true"])
    assert held.rc == 2 and "usage" in held.out
