"""The witness a row asks about a process it knows (tests/procwitness.c).

A row that asks the owner of the process table what another process holds needs
a process whose answer it knows in advance.  The witness is that process: it
puts a known state up, prints one line per fact, and then waits for its input to
close.  These rows check that report against the system itself -- os.fstat,
os.stat, os.isatty, resource, the pid the row was given -- so a witness that
lies about one of its facts is red here, before a reader is written against it.

No row reads /proc and none skips for want of it: the witness answers with POSIX
calls about itself, and the row answers with the same calls about its own end of
the same object, so the two readings are independent and both work on Linux,
macOS, FreeBSD, NetBSD and OpenBSD.

Run: tests/.venv/bin/python -m pytest -q tests/test_procwitness.py
"""
import os
import pty
import resource
import shlex
import shutil
import signal
import socket
import stat
import subprocess

import pytest

import procinfo

TESTS = os.path.dirname(os.path.abspath(__file__))
WITNESS_PROGRAM = "procwitness"
WITNESS_SOURCE = "procwitness.c"
WITNESS_VARIABLE = "PROCWITNESS"
RECORDER_SCRIPT = "procinfo-record.sh"
SHELL = "sh"
READY_LINE = "ready"
EXIT_OK = 0
BUILD_S = 120                 # one compile of the witness

# The tools a recording asks, alphabetically: one file per command of the ones
# this system has, named after the tool, and none for the ones it has not.
RECORDED_TOOLS = ("fstat", "lsof", "procstat", "ps")

# The kind words the witness names a descriptor by.
KIND_FILE = "file"
KIND_FOLDER = "folder"
KIND_PIPE = "pipe"
KIND_TERMINAL = "terminal"
KIND_DEVICE = "device"
KIND_NULL = "null"
KIND_LOCAL = "local"
KIND_INTERNET = "internet"
KIND_CLOSED = "closed"

# The roles the hold mode gives what it opens, in the order it opens them: the
# report names a descriptor by its role, so a row asks for the one it means.
HELD_ROLES = ("stdin", "stdout", "stderr", "held-file", "held-folder",
              "pipe-read", "pipe-write", "local-a", "local-b", "tcp-listen",
              "udp", "pty-master", "pty-slave")
HELD_FILE = "held.txt"
HELD_FOLDER = "held.d"

# A soft core limit no system defaults to, so an answer that repeats it is a
# reading and not a constant.
DISTINCT_CORE_LIMIT = 12345
UNLIMITED_WORD = "unlimited"
WORD_NONE = "none"

# Whether a process may still gain privileges is a facility of the kernel, and
# configure measures it here: it compiles a program that uses the call (prctl on
# Linux, procctl on FreeBSD) and writes what it found into config.h, which is
# the config.h the witness is compiled with.  The row reads that fact, so the
# answer it expects is this system's own and not a list of system names.
PRIVILEGE_FACT = "WPE_HAS_NO_NEW_PRIVS"
PRIVILEGES_FREE = "free"

# The three descriptors every process is started with, the only numbers POSIX
# fixes: what the witness opens after them is numbered by the system, which may
# hold a descriptor of its own in between.
STANDARD_DESCRIPTORS = (0, 1, 2)

# A descriptor number the witness is not given, so it answers for a number it
# does not hold.
ABSENT_DESCRIPTOR = 42


def descriptor_not_given(given):
    """The first number from ABSENT_DESCRIPTOR up that is none of @given.  The
    system numbers a row's own descriptors, and a test process that already
    holds many can be handed ABSENT_DESCRIPTOR itself; the witness is then
    given that number and rightly reports what it holds."""
    number = ABSENT_DESCRIPTOR
    while number in given:
        number += 1
    return number


def start_program(argv, **options):
    """Start @argv.  The one start of this file: the witness and the recorder
    are programs of this tree, never a tool of the machine, and the rows reach
    no engine through them."""
    return subprocess.Popen(argv, **options)


def find_the_witness(tmp_path):
    """The path of the witness to run: the one `make check` built beside the
    sources, the one the environment names (a changed copy of it, for the rows
    that prove a report is read and not assumed), or one compiled into
    @tmp_path with the build's config.h, as the signal stand-in is."""
    given = os.environ.get(WITNESS_VARIABLE)
    if given:
        return given
    top = os.path.join(TESTS, "..")
    built = os.path.join(top, WITNESS_PROGRAM)
    source = os.path.join(TESTS, WITNESS_SOURCE)
    if os.path.exists(built) and os.path.getmtime(built) >= os.path.getmtime(source):
        return built
    return build_the_witness(tmp_path, top, source)


def build_the_witness(tmp_path, top, source):
    """Compile the witness into @tmp_path.  A row skips by name when this host
    cannot build it (no C compiler, or no config.h with the declarations the
    witness needs), which is a fact about the host and not about the witness."""
    out = str(tmp_path / WITNESS_PROGRAM)
    cmd = shlex.split(os.environ.get("CC") or "cc") + ["-o", out]
    config_h = os.path.join(top, "config.h")
    if os.path.exists(config_h):
        cmd += ["-include", config_h]
    cmd += [source, "-lpthread"]
    try:
        built = subprocess.run(cmd, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL,
                               timeout=BUILD_S).returncode == EXIT_OK
    except OSError:
        built = False
    if not built:
        pytest.skip("tests/procwitness.c does not build here")
    return out


def kind_of_fd(fd):
    """The kind word for one of the ROW's descriptors, from os.fstat, os.isatty
    and the device number of /dev/null: the row's own reading of the object the
    witness holds an end of, which is what the witness's word is compared with."""
    info = os.fstat(fd)
    if stat.S_ISREG(info.st_mode):
        return KIND_FILE
    if stat.S_ISDIR(info.st_mode):
        return KIND_FOLDER
    if stat.S_ISFIFO(info.st_mode):
        return KIND_PIPE
    if stat.S_ISSOCK(info.st_mode):
        return kind_of_socket_fd(fd)
    if stat.S_ISCHR(info.st_mode):
        return kind_of_character_fd(fd, info)
    if stat.S_ISBLK(info.st_mode):
        return KIND_DEVICE
    return "other"


def kind_of_character_fd(fd, info):
    """The kind of a character device the row holds: /dev/null, a terminal, or
    another device."""
    null_device = os.stat("/dev/null")
    if (info.st_dev, info.st_rdev) == (null_device.st_dev, null_device.st_rdev):
        return KIND_NULL
    if os.isatty(fd):
        return KIND_TERMINAL
    return KIND_DEVICE


def kind_of_socket_fd(fd):
    """The kind of a socket the row holds, by the family it was made with."""
    held = socket.socket(fileno=fd)
    try:
        family = held.family
    finally:
        held.detach()
    if family in (socket.AF_INET, socket.AF_INET6):
        return KIND_INTERNET
    if family == socket.AF_UNIX:
        return KIND_LOCAL
    return "socket"


def pty_master_kind_here():
    """What a pty's master is on this system, asked of the system: a master is
    a character device, and whether this system's isatty accepts it decides
    between the two kind words, so no row has to assume one of them."""
    master, slave = pty.openpty()
    try:
        return KIND_TERMINAL if os.isatty(master) else KIND_DEVICE
    finally:
        os.close(master)
        os.close(slave)


def limit_word(value):
    """A limit as the witness prints it: the word for no bound, or the number."""
    if value == resource.RLIM_INFINITY:
        return UNLIMITED_WORD
    return str(value)


def set_core_limit(limit):
    """A child that runs with the core-file limit @limit, so the answer cannot
    be the limit this process happens to have."""
    def prepare():
        resource.setrlimit(resource.RLIMIT_CORE, limit)
    return prepare


def the_build_can_ask_about_privileges():
    """Whether configure found this system's call for giving up the right to
    gain privileges.  False where there is no config.h beside the editor: a
    witness compiled without one has no declaration to compile the call from,
    so it has nothing to ask and says so."""
    return procinfo.build_has(PRIVILEGE_FACT) is True


def read_until_ready(proc):
    """The lines a witness in hold mode printed, up to the one that says every
    fact is in place.  No clock and no poll: the line arrives as soon as the
    state is up, and a witness that ended before it closes the pipe this reads,
    which ends the read and fails the row with what the witness said."""
    lines = []
    for line in proc.stdout:
        text = line.rstrip("\n")
        lines.append(text)
        if text == READY_LINE:
            return lines
    raise AssertionError("the witness ended before it was ready:\n%s\n%s"
                         % ("\n".join(lines), proc.stderr.read()))


def what_it_said(proc):
    """What the witness said on stderr, unless the row read it already."""
    if proc.stderr is None or proc.stderr.closed:
        return ""
    return proc.stderr.read()


def end_and_wait(proc):
    """Close the witness's input, which is the only thing it waits for, and
    wait for it to leave.  Returns its status and whatever it said on stderr."""
    if proc.stdin is not None and not proc.stdin.closed:
        proc.stdin.close()
    status = proc.wait()
    return status, what_it_said(proc)


class Descriptor:
    """One "fd N KIND role=R dev=D ino=I ..." line of a witness report."""

    def __init__(self, words):
        self.fd = int(words[1])
        self.kind = words[2]
        self.fields = dict(word.split("=", 1) for word in words[3:])

    @property
    def role(self):
        return self.fields["role"]

    @property
    def device(self):
        return int(self.fields["dev"])

    @property
    def inode(self):
        return int(self.fields["ino"])

    @property
    def name(self):
        return self.fields.get("name")

    @property
    def protocol(self):
        return self.fields.get("proto")

    @property
    def address(self):
        return self.fields.get("addr")

    @property
    def port(self):
        return int(self.fields["port"])


class Thread:
    """One "thread NAME blocks A B nameset yes" line of a witness report."""

    def __init__(self, name, blocked, nameset):
        self.name = name
        self.blocked = blocked
        self.nameset = nameset


def parse_thread(words):
    """The thread line @words: its name, the signals it blocks and whether the
    system took the name the witness asked for."""
    at = words.index("nameset")
    blocked = words[3:at]
    if blocked == [WORD_NONE]:
        blocked = []
    return Thread(words[1], set(blocked), words[at + 1])


class Report:
    """A witness report, as the facts its lines are."""

    def __init__(self, lines):
        self.lines = lines
        self.facts = {}
        self.descriptors = []
        self.threads = []
        self.signals = {}
        for line in lines:
            self.take(line.split())

    def take(self, words):
        """One line of the report, by the fact it names."""
        if not words or words[0] == READY_LINE:
            return
        if words[0] == "fd":
            self.descriptors.append(Descriptor(words))
        elif words[0] == "thread":
            self.threads.append(parse_thread(words))
        elif words[0] == "signal":
            named = words[2:]
            self.signals[words[1]] = set() if named == [WORD_NONE] else set(named)
        else:
            self.facts[words[0]] = " ".join(words[1:])

    def descriptor(self, role):
        """The one descriptor the witness holds for @role."""
        found = [d for d in self.descriptors if d.role == role]
        assert len(found) == 1, (role, self.lines)
        return found[0]

    def of_kind(self, kind):
        """The descriptors of one kind."""
        return [d for d in self.descriptors if d.kind == kind]


class Witness:
    """A running witness in hold mode, its report and its end."""

    def __init__(self, proc, folder, lines):
        self.proc = proc
        self.pid = proc.pid
        self.folder = folder
        self.report = Report(lines)

    def end(self):
        """Close its input and wait: the witness leaves then, on a host of any
        speed, and its status says whether it did."""
        return end_and_wait(self.proc)


class Witnesses:
    """The witnesses of one row, and the end of every one of them.

    A row that fails halfway must not leave a process holding a pty, a listening
    socket and a folder open: the owner of the session's processes would report
    the leak against the row that runs next."""

    def __init__(self, program):
        self.program = program
        self.started = []

    def start(self, arguments, **options):
        """Start the witness with @arguments and the standard streams of a
        report, unless the row says otherwise."""
        given = {"stdin": subprocess.PIPE, "stdout": subprocess.PIPE,
                 "stderr": subprocess.PIPE, "text": True}
        given.update(options)
        proc = start_program([self.program] + list(arguments), **given)
        self.started.append(proc)
        return proc

    def hold(self, folder, *flags):
        """A witness holding its state in @folder, read until it is ready."""
        proc = self.start(["hold", "--dir", str(folder)] + list(flags))
        return Witness(proc, folder, read_until_ready(proc))

    def report(self, arguments, **options):
        """The lines of one report run, its status and its stderr: the witness
        answers and ends, holding nothing to wait for."""
        proc = self.start(["report"] + list(arguments), **options)
        out, err = proc.communicate()
        return out.splitlines(), proc.returncode, err

    def end_all(self):
        """End every witness this row started, by closing its input."""
        for proc in self.started:
            end_and_wait(proc)
        self.started = []


@pytest.fixture
def witnesses(tmp_path):
    """The row's witness starter, which ends every witness the row started."""
    started = Witnesses(find_the_witness(tmp_path))
    yield started
    started.end_all()


@pytest.fixture
def held_folder(tmp_path):
    """The folder a witness holds its file and its folder in."""
    folder = tmp_path / "witness-holds"
    folder.mkdir()
    return folder


@pytest.fixture
def holding(held_folder, witnesses):
    """A witness in hold mode, ready, in a folder of the row's own."""
    return witnesses.hold(held_folder)


# ------------------------------------------------------- report: descriptors

def test_report_fds_gives_the_kind_the_rows_own_fstat_gives(witnesses, tmp_path):
    """One descriptor of every kind, and the witness names each with the word
    the row's own os.fstat gives for the same object."""
    regular = tmp_path / "a-regular-file"
    regular.write_text("held\n")
    fds = []
    sockets = []
    try:
        regular_fd = os.open(str(regular), os.O_RDONLY)
        folder_fd = os.open(str(tmp_path), os.O_RDONLY)
        null_fd = os.open("/dev/null", os.O_WRONLY)
        pipe_read, pipe_write = os.pipe()
        local, peer = socket.socketpair()
        master, slave = pty.openpty()
        fds.extend([regular_fd, folder_fd, null_fd, pipe_read, pipe_write,
                    master, slave])
        sockets.extend([local, peer])
        given = {regular_fd: KIND_FILE, folder_fd: KIND_FOLDER,
                 null_fd: KIND_NULL, pipe_read: KIND_PIPE,
                 local.fileno(): KIND_LOCAL, slave: KIND_TERMINAL}
        absent = descriptor_not_given(given)
        numbers = [0, 1, 2] + sorted(given) + [absent]
        proc = witnesses.start(["report", "fds"] + [str(n) for n in numbers],
                               pass_fds=tuple(given))
        expected = {0: kind_of_fd(proc.stdin.fileno()),
                    1: kind_of_fd(proc.stdout.fileno()),
                    2: kind_of_fd(proc.stderr.fileno())}
        for fd, kind in given.items():
            assert kind_of_fd(fd) == kind, (fd, kind)
            expected[fd] = kind
        expected[absent] = KIND_CLOSED
        out, err = proc.communicate()
        assert proc.returncode == EXIT_OK, err
    finally:
        for sock in sockets:
            sock.close()
        for fd in fds:
            os.close(fd)
    assert out.splitlines() == ["fd%d=%s" % (n, expected[n]) for n in numbers], \
        (out, err)


def test_report_fds_of_a_descriptor_it_does_not_hold_says_closed(witnesses):
    """A number nobody gave it is an answer, not an error: a row asks what the
    three descriptors of a program the editor started are, and one of them may
    be closed on purpose."""
    lines, status, err = witnesses.report(("fds", str(ABSENT_DESCRIPTOR)),
                                          stdin=subprocess.DEVNULL,
                                          stdout=subprocess.PIPE)
    assert status == EXIT_OK, err
    assert lines == ["fd%d=%s" % (ABSENT_DESCRIPTOR, KIND_CLOSED)], lines


def test_report_fds_tells_a_terminal_from_the_null_device(witnesses):
    """/dev/null and a pty are both character devices; the witness names one
    "null" and the other "terminal", which is the difference a row needs when
    it asks what a program the editor started was given."""
    master, slave = pty.openpty()
    try:
        null = os.open("/dev/null", os.O_WRONLY)
        try:
            lines, status, err = witnesses.report(
                ("fds", str(slave), str(null)), pass_fds=(slave, null),
                stdin=subprocess.DEVNULL)
        finally:
            os.close(null)
    finally:
        os.close(master)
        os.close(slave)
    assert status == EXIT_OK, err
    assert lines == ["fd%d=%s" % (slave, KIND_TERMINAL),
                     "fd%d=%s" % (null, KIND_NULL)], lines


# ----------------------------------------------------------- report: limits

def test_report_limits_gives_the_core_limit_the_witness_runs_with(witnesses):
    """The core-file limit the process really has, in the numbers the row's own
    resource module gives, and not a limit of the witness's own choosing."""
    _soft, hard = resource.getrlimit(resource.RLIMIT_CORE)
    wanted = (min(DISTINCT_CORE_LIMIT, hard), hard)
    lines, status, err = witnesses.report(("limits",),
                                          stdin=subprocess.DEVNULL,
                                          preexec_fn=set_core_limit(wanted))
    assert status == EXIT_OK, err
    assert lines == ["core=%s %s" % (limit_word(wanted[0]), limit_word(wanted[1]))], \
        (lines, wanted)


# ------------------------------------------------------ report: privileges

def test_report_privileges_says_what_this_system_can_answer(witnesses):
    """A process that gave nothing up says so on a system that has the call,
    and says it has nothing to ask on a system that has not: the row asserts
    the answer of this system instead of dropping the question.  Which of the
    two this is comes from the build's own fact, measured by configure on this
    system, so the row follows a system that gains or loses the call."""
    lines, status, err = witnesses.report(("privileges",),
                                          stdin=subprocess.DEVNULL)
    assert status == EXIT_OK, err
    assert len(lines) == 1 and lines[0].startswith("privileges="), lines
    answer = lines[0].split("=", 1)[1]
    if the_build_can_ask_about_privileges():
        assert answer == PRIVILEGES_FREE, (lines, PRIVILEGE_FACT)
    else:
        assert answer == WORD_NONE, (lines, PRIVILEGE_FACT)


# --------------------------------------------------------- report: terminal

def test_report_terminal_names_the_pty_the_witness_reads_from(witnesses):
    """The controlling terminal of a program the editor started, by the name
    the row's own os.ttyname gives for the same pty."""
    master, slave = pty.openpty()
    try:
        lines, status, err = witnesses.report(("terminal",), stdin=slave)
        expected = os.ttyname(slave)
    finally:
        os.close(master)
        os.close(slave)
    assert status == EXIT_OK, err
    assert lines == ["terminal=%s" % expected], (lines, expected)


def test_report_terminal_without_a_terminal_says_none(witnesses):
    """A program started with /dev/null as its input has no terminal, and says
    so in the same word on every system."""
    lines, status, err = witnesses.report(("terminal",),
                                          stdin=subprocess.DEVNULL)
    assert status == EXIT_OK, err
    assert lines == ["terminal=%s" % WORD_NONE], lines


# ------------------------------------------------------------- hold: state

def test_hold_prints_one_line_for_every_descriptor_it_holds(holding):
    """Every descriptor of the process is in the report, in the order it was
    opened: a reader that finds one the witness did not print, or misses one it
    did, is comparing different processes.  The NUMBERS are the system's, not a
    sequence the row knows in advance: only the three descriptors a process is
    started with have fixed numbers, and between them and what the witness
    opened the system may hold a descriptor of its own (OpenBSD 8.0 holds 11,
    so the witness's pty pair is 12 and 13 there)."""
    roles = [d.role for d in holding.report.descriptors]
    assert roles == list(HELD_ROLES), roles
    numbers = [d.fd for d in holding.report.descriptors]
    standard = list(STANDARD_DESCRIPTORS)
    assert numbers[:len(standard)] == standard, numbers
    held = numbers[len(standard):]
    assert len(set(held)) == len(held), numbers
    assert min(held) >= len(standard), numbers


def test_hold_names_the_file_it_holds_by_device_and_inode(holding):
    """The file the witness holds is the file the row asked for, by the two
    numbers every system gives: a path is not one of them on two of the five."""
    held = holding.report.descriptor("held-file")
    mine = os.stat(str(holding.folder / HELD_FILE))
    assert held.kind == KIND_FILE, held.kind
    assert held.name == str(holding.folder / HELD_FILE), held.name
    assert (held.device, held.inode) == (mine.st_dev, mine.st_ino), held.fields


def test_hold_names_the_folder_it_holds_by_device_and_inode(holding):
    """The folder the witness holds open, by the same two numbers: the rows
    that ask whether an editor still holds a folder open are answered this
    way."""
    held = holding.report.descriptor("held-folder")
    mine = os.stat(str(holding.folder / HELD_FOLDER))
    assert held.kind == KIND_FOLDER, held.kind
    assert held.name == str(holding.folder / HELD_FOLDER), held.name
    assert (held.device, held.inode) == (mine.st_dev, mine.st_ino), held.fields


def test_hold_reports_two_ends_of_its_pipe_and_of_its_local_socket(holding):
    """A pipe and a local socket pair are two descriptors each, and neither pair
    is an internet socket: a row that counts the connections of a process is
    wrong by exactly this much otherwise."""
    roles = dict((d.role, d.kind) for d in holding.report.descriptors)
    assert roles["pipe-read"] == KIND_PIPE, roles
    assert roles["pipe-write"] == KIND_PIPE, roles
    assert roles["local-a"] == KIND_LOCAL, roles
    assert roles["local-b"] == KIND_LOCAL, roles
    assert len(holding.report.of_kind(KIND_INTERNET)) == 2, roles
    assert len(holding.report.of_kind(KIND_FILE)) == 1, roles
    assert len(holding.report.of_kind(KIND_FOLDER)) == 1, roles


def test_hold_reports_the_loopback_sockets_the_system_gave_a_port(holding):
    """The two internet sockets, with the protocol and the port the system gave
    them, on the loopback and nowhere else: this is what a reader matches a
    socket of a process by, and the witness connects to nothing.  The two ports
    are not required to differ, because a system numbers its TCP ports and its
    UDP ports apart from each other and may hand out the same number twice
    (NetBSD 11.1 gave the witness 65529 for both); what tells the two sockets
    apart here is the protocol and the descriptor that holds each."""
    tcp = holding.report.descriptor("tcp-listen")
    udp = holding.report.descriptor("udp")
    assert (tcp.kind, tcp.protocol, tcp.address) == \
        (KIND_INTERNET, "tcp", "127.0.0.1"), tcp.fields
    assert (udp.kind, udp.protocol, udp.address) == \
        (KIND_INTERNET, "udp", "127.0.0.1"), udp.fields
    assert 0 < tcp.port < 65536, tcp.fields
    assert 0 < udp.port < 65536, udp.fields
    assert tcp.fd != udp.fd, (tcp.fields, udp.fields)


def test_hold_really_holds_the_two_ports_it_reports(holding):
    """Both ports are ports somebody holds: binding either of them again is
    refused, so the numbers are a reading of the sockets and not two words the
    witness made up.  Nothing connects to the witness, which opens no
    connection of its own."""
    tcp = holding.report.descriptor("tcp-listen")
    udp = holding.report.descriptor("udp")
    assert_a_second_bind_is_refused(socket.SOCK_STREAM, tcp.port)
    assert_a_second_bind_is_refused(socket.SOCK_DGRAM, udp.port)


def assert_a_second_bind_is_refused(kind, port):
    """Bind a new socket of @kind to the loopback port @port, which the witness
    already holds, and require the system to refuse it."""
    probe = socket.socket(socket.AF_INET, kind)
    try:
        with pytest.raises(OSError):
            probe.bind(("127.0.0.1", port))
    finally:
        probe.close()


def test_hold_reports_the_pty_as_this_system_sees_its_two_ends(holding):
    """The slave of a pty is a terminal and its name is a device of this
    system; the master is whatever this system's own isatty makes of it, which
    the row asks the system instead of assuming."""
    master = holding.report.descriptor("pty-master")
    slave = holding.report.descriptor("pty-slave")
    assert master.kind == pty_master_kind_here(), master.kind
    assert slave.kind == KIND_TERMINAL, slave.kind
    assert slave.name is not None and slave.name.startswith("/dev/"), slave.fields
    assert stat.S_ISCHR(os.stat(slave.name).st_mode), slave.name


def test_hold_reports_three_threads_with_a_mask_each(holding):
    """Two named threads beside the main one, each blocking what the witness
    said it would block: a reader that answers per thread has three answers to
    give here, and one that gives the process's mask for all of them is wrong
    about two of them."""
    threads = dict((t.name, t) for t in holding.report.threads)
    assert sorted(threads) == ["main", "wit-a", "wit-b"], sorted(threads)
    assert threads["main"].blocked == {"USR1"}, threads["main"].blocked
    assert threads["wit-a"].blocked == {"CHLD"}, threads["wit-a"].blocked
    assert threads["wit-b"].blocked == {"CHLD", "USR1"}, threads["wit-b"].blocked


def test_hold_says_whether_the_system_took_the_names_of_its_threads(holding):
    """A thread's name is the one fact no POSIX call carries, so the report says
    whether this system took it: where it did not, a row asserts the count of
    threads and not their names, and knows which of the two it is looking at."""
    threads = dict((t.name, t) for t in holding.report.threads)
    assert threads["main"].nameset == "no", threads["main"].nameset
    assert threads["wit-a"].nameset == threads["wit-b"].nameset
    assert threads["wit-a"].nameset in ("yes", "no"), threads["wit-a"].nameset


def test_hold_reports_the_signal_it_ignores_and_the_one_it_catches(holding):
    """What the report says of its signals is what sigaction says of them, with
    whatever the row that started it left ignored named as well: a reader
    answers the same question from the outside and must name these two."""
    assert "USR2" in holding.report.signals["ignored"], holding.report.signals
    assert "HUP" in holding.report.signals["caught"], holding.report.signals
    assert not holding.report.signals["ignored"] & holding.report.signals["caught"]


def test_hold_stays_alive_through_the_signals_it_reports(holding):
    """Sending the caught signal and the ignored one leaves the witness waiting
    for its input, and it still ends at zero: the report is what the process
    does, not what it intended."""
    os.kill(holding.pid, signal.SIGHUP)
    os.kill(holding.pid, signal.SIGUSR2)
    status, err = holding.end()
    assert status == EXIT_OK, (status, err)


def test_hold_reports_the_process_numbers_the_row_was_given(holding):
    """The pid is the one the row started and the parent is the row itself: a
    reader that answers about another pid would be answered about this one."""
    facts = holding.report.facts
    assert facts["pid"] == str(holding.pid), facts
    assert facts["ppid"] == str(os.getpid()), facts


def _session_of_the_row():
    """What the witness prints for the session this row is in: -1 where the
    system names none once the session's leader has exited (OpenBSD)."""
    session = procinfo.own_session()
    return "-1" if session is None else str(session)


def test_hold_reports_the_session_it_was_started_in(holding):
    """Without a session of its own the witness is in the row's, which is the
    answer a reader gives for a child the editor started."""
    assert holding.report.facts["session"] == _session_of_the_row()
    assert holding.report.facts["session"] != holding.report.facts["pid"]


def test_hold_with_a_session_of_its_own_leads_it(held_folder, witnesses):
    """With --session the witness leads a session and a group of its own, which
    is what tells a reused pid from the process the row started."""
    witness = witnesses.hold(held_folder, "--session")
    facts = witness.report.facts
    assert facts["session"] == str(witness.pid), facts
    assert facts["group"] == str(witness.pid), facts
    assert facts["session"] != _session_of_the_row(), facts
    status, err = witness.end()
    assert status == EXIT_OK, (status, err)


def test_hold_works_where_the_row_started_it(holding):
    """Its folder is the one it was started in, which is the answer a reader
    gives for a process nobody moved."""
    assert holding.report.facts["cwd"] == os.getcwd()


def test_hold_with_cwd_works_in_the_folder_it_holds(held_folder, witnesses):
    """With --cwd its folder is the one it holds open, by the resolved path:
    the rows that ask where an editor works are answered about this folder."""
    witness = witnesses.hold(held_folder, "--cwd")
    wanted = os.path.realpath(str(held_folder / HELD_FOLDER))
    assert witness.report.facts["cwd"] == wanted, witness.report.facts
    status, err = witness.end()
    assert status == EXIT_OK, (status, err)


def test_hold_waits_for_its_input_and_not_for_a_clock(holding):
    """The whole report is printed and the witness is still there: what it waits
    for is the end of its input, so a slow host changes no answer and a row
    never has to guess how long to give it."""
    assert holding.report.lines[-1] == READY_LINE, holding.report.lines
    assert holding.proc.poll() is None
    status, err = holding.end()
    assert status == EXIT_OK, (status, err)


def test_two_witnesses_hold_different_sockets_and_different_files(held_folder,
                                                                  tmp_path,
                                                                  witnesses):
    """A second witness is a second process: another pid, another pair of ports
    and another file, so a reader that answers from a stale pid or a shared
    number is red here and not in a row that only ran one."""
    other_folder = tmp_path / "the-other-witness"
    other_folder.mkdir()
    first = witnesses.hold(held_folder)
    second = witnesses.hold(other_folder)
    assert first.pid != second.pid
    assert first.report.descriptor("tcp-listen").port != \
        second.report.descriptor("tcp-listen").port
    assert first.report.descriptor("udp").port != \
        second.report.descriptor("udp").port
    assert first.report.descriptor("held-file").inode != \
        second.report.descriptor("held-file").inode
    assert first.report.descriptor("held-file").name != \
        second.report.descriptor("held-file").name
    for witness in (first, second):
        status, err = witness.end()
        assert status == EXIT_OK, (status, err)


# --------------------------------------------------------------- recorder

def test_the_recorder_saves_what_every_tool_it_found_printed(tmp_path,
                                                             witnesses):
    """One run of the recorder into a folder of the row's own: a file per
    command of every tool this system has, none for a tool it has not, the
    witness's own report beside them and the system's uname line, so a reader
    can be written from what the tools really printed."""
    folder = tmp_path / "recording"
    script = os.path.join(TESTS, RECORDER_SCRIPT)
    env = dict(os.environ)
    env[WITNESS_VARIABLE] = witnesses.program
    proc = start_program([SHELL, script, str(folder)], env=env,
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True)
    out, err = proc.communicate()
    assert proc.returncode == EXIT_OK, (out, err)

    recorded = sorted(os.listdir(str(folder)))
    commands = (folder / "commands.txt").read_text()
    for tool in RECORDED_TOOLS:
        files = [n for n in recorded
                 if n.startswith(tool + "-") and n.endswith(".txt")]
        if shutil.which(tool) is None:
            assert files == [], (tool, files)
            continue
        assert files, (tool, recorded)
        for name in files:
            assert (folder / name).read_text().strip(), name
            assert name[:-len(".txt")] in commands, name

    uname_line = (folder / "uname-a.txt").read_text().splitlines()
    assert len(uname_line) == 1, uname_line
    assert os.uname().sysname in uname_line[0], uname_line
    assert os.uname().release in uname_line[0], uname_line

    report = (folder / "witness.txt").read_text().splitlines()
    assert report[-1] == READY_LINE, report
    assert report[0].split()[0] == "pid", report


def test_the_recorder_saves_no_other_process_of_the_table(tmp_path, witnesses):
    """The one command that reads the whole process table is saved with the
    witness's rows in it and nobody else's: another process of this machine is
    no row's evidence, and its name does not belong in a file or a log."""
    folder = tmp_path / "recording"
    script = os.path.join(TESTS, RECORDER_SCRIPT)
    env = dict(os.environ)
    env[WITNESS_VARIABLE] = witnesses.program
    proc = start_program([SHELL, script, str(folder)], env=env,
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True)
    out, err = proc.communicate()
    assert proc.returncode == EXIT_OK, (out, err)

    report = (folder / "witness.txt").read_text().splitlines()
    pid = [line for line in report if line.startswith("pid ")][0].split()[1]
    table = (folder / "ps-A-table.txt").read_text().splitlines()
    assert table, (out, err)
    for line in table:
        assert line.split()[0] == pid or line.split()[1] == pid, line
