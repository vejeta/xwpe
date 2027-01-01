"""The Python side of the platform owner: what the system says about paths,
descriptors, CPU time, signals and the pty's name (tests/procinfo.py).

Each helper answers on every system, and the rows that used to read Linux's
/proc by hand now ask it.  The rows here run the helper twice where the
answer comes from two places: once as Linux gives it, and once with the
procfs switched off (has_procfs answers False, as on macOS and the BSDs), so
the path macOS takes is run on Linux and must give the same answer.  A row
that returns the old defect (None where a number is due, an assert on a
missing line) is red on a tree without the helper.

Run: tests/.venv/bin/python -m pytest -q tests/test_procinfo.py
"""
import ctypes
import os
import pty
import shutil
import signal
import subprocess
import sys
import time

import pytest

import gui_owner
import procinfo
import program_gate
from host_tools import needs

SLEEP_S = 60
SIGSTATE_RUN_S = 30           # the sigstate program prints and ends
CLOCK_TOLERANCE_S = 1.5     # ps prints whole seconds where /proc has ticks
BURN_S = 1.2
OPENBSD_FSTAT = """USER     CMD          PID   FD MOUNT        INUM MODE         R/W    SZ|DV
user     fake sleep  %(pid)d   wd /           2 drwxr-xr-x     r      512
user     fake sleep  %(pid)d text /           9 -rwxr-xr-x     r    12288
user     fake sleep  %(pid)d    0* pipe 0xfffffd803 state: R
user     fake sleep  %(pid)d    1 /dev     12 crw--w----   rw    pts/3
user     fake sleep  %(pid)d    2 /dev     12 crw--w----   rw    pts/3
user     other       %(other)d    9 /dev     12 crw--w----   rw    pts/3
"""


def _sleeper(*pass_fds):
    """A child that sleeps, holding @pass_fds open at the same numbers.  The process table may still show the Python
    that started it for a moment, so it is handed over once its own words are there."""
    child = subprocess.Popen(["sleep", str(SLEEP_S)], pass_fds=pass_fds)
    _until(lambda: procinfo.command_line(child.pid) or "", lambda said: said.startswith("sleep"))
    return child


def _end(child):
    child.kill()
    child.wait()


@pytest.fixture
def no_procfs(monkeypatch):
    """Make the helper answer as it does where there is no /proc."""
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)


# ----------------------------------------------------------------- held_kb

BLOCKS = 64
BLOCK_BYTES = 1024 * 1024
BLOCKS_KB = BLOCKS * BLOCK_BYTES // 1024
# Takes the blocks, writes every page and gives them all back, a word after each step.  The allocator of macOS keeps
# large freed blocks for the next ones, since macOS 26 also when it is asked for them, and they count as the
# program's; no variable changes that.  There the blocks are taken from the system itself and given back to it.
TAKES_AND_GIVES_BACK = """
import ctypes, mmap, sys
SIZE, COUNT = %d, %d
libc = ctypes.CDLL(None)
libc.malloc.restype = ctypes.c_void_p
libc.malloc.argtypes = [ctypes.c_size_t]
libc.free.argtypes = [ctypes.c_void_p]
from_system = hasattr(libc, "malloc_zone_pressure_relief")
print("before", flush=True)
sys.stdin.readline()
if from_system:
    blocks = [mmap.mmap(-1, SIZE) for _ in range(COUNT)]
    for block in blocks:
        for page in range(0, SIZE, mmap.PAGESIZE):
            block[page] = 1
else:
    blocks = [libc.malloc(SIZE) for _ in range(COUNT)]
    for block in blocks:
        ctypes.memset(block, 1, SIZE)
print("taken", flush=True)
sys.stdin.readline()
for block in blocks:
    if from_system:
        block.close()
    else:
        libc.free(block)
print("given back", flush=True)
sys.stdin.readline()
""" % (BLOCK_BYTES, BLOCKS)


def test_the_memory_a_program_gave_back_is_not_held():
    """64 MB taken show, and once freed they are gone from the figure, on a
    system that leaves the freed pages resident too."""
    child = subprocess.Popen([sys.executable, "-c", TAKES_AND_GIVES_BACK],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                             env=gui_owner.tool_env(extra_env=procinfo.GIVES_BACK_AT_ONCE))
    held = {}
    try:
        for step in ("before", "taken", "given back"):
            assert child.stdout.readline().strip() == step
            held[step] = procinfo.held_kb(child.pid)
            print(step, held[step], "kB held,", procinfo.resident_kb(child.pid), "kB resident")
            child.stdin.write("\n")
            child.stdin.flush()
    finally:
        _end(child)
    assert held["taken"] - held["before"] >= BLOCKS_KB * 9 // 10, held
    assert held["given back"] - held["before"] <= BLOCKS_KB // 10, held


FOOTPRINT_AT = 72          # its place in struct rusage_info_v0
FOOTPRINT_KB = 4321


def test_on_macos_the_footprint_is_read_from_its_place(monkeypatch):
    """A stand-in for the system's call fills the structure's bytes: the
    footprint is taken from its own place, not from the resident size before it."""
    class Library:
        @staticmethod
        def proc_pid_rusage(pid, flavor, answer):
            if pid.value != FAKE_PID:
                return -1
            raw = bytearray(b"\xff" * ctypes.sizeof(answer._obj))
            raw[FOOTPRINT_AT:FOOTPRINT_AT + 8] = (FOOTPRINT_KB * 1024).to_bytes(8, sys.byteorder)
            ctypes.memmove(answer, bytes(raw), len(raw))
            return 0
    monkeypatch.setattr(procinfo, "IS_MACOS", True)
    monkeypatch.setattr(procinfo.ctypes, "CDLL", lambda name: Library)
    assert procinfo.held_kb(FAKE_PID) == FOOTPRINT_KB
    assert procinfo.held_kb(FAKE_PID + 1) is None


# ---------------------------------------------------------------- path_max

def test_path_max_is_the_systems_limit_for_a_folder_that_exists(tmp_path):
    assert procinfo.path_max(tmp_path) == os.pathconf(str(tmp_path), "PC_PATH_MAX")


def test_path_max_of_a_folder_not_made_yet_asks_the_nearest_one(tmp_path):
    """A row asks before it makes its deep folder."""
    below = tmp_path / "not" / "made" / "yet"
    assert procinfo.path_max(below) == procinfo.path_max(tmp_path)


def test_path_max_when_the_system_will_not_say_is_the_smallest_limit(tmp_path, monkeypatch):
    def refuse(path, name):
        raise OSError("no limit")
    monkeypatch.setattr(os, "pathconf", refuse)
    assert procinfo.path_max(tmp_path) == procinfo.PATH_MAX_FALLBACK


# ------------------------------------------------------- open_descriptors

def test_open_descriptors_lists_the_numbers_a_child_holds():
    reader, writer = os.pipe()
    child = _sleeper(writer)
    try:
        held = procinfo.open_descriptors(child.pid)
    finally:
        _end(child)
        os.close(reader)
        os.close(writer)
    assert held is not None
    assert {0, 1, 2, writer} <= set(held), held


def test_open_descriptors_of_a_process_that_is_gone_is_none():
    child = _sleeper()
    _end(child)
    assert procinfo.open_descriptors(child.pid) is None


@needs("lsof")
def test_open_descriptors_without_a_procfs_answers_as_the_procfs_does(monkeypatch):
    """The macOS route (lsof) gives the same numbers as /proc does."""
    if not procinfo.has_procfs():
        pytest.skip("needs /proc to compare with")
    reader, writer = os.pipe()
    child = _sleeper(writer)
    try:
        # a child just started still holds the library its loader reads
        by_procfs = _until(lambda: procinfo.open_descriptors(child.pid), lambda held: held == [0, 1, 2, writer])
        monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
        by_lsof = procinfo.open_descriptors(child.pid)
    finally:
        _end(child)
        os.close(reader)
        os.close(writer)
    assert by_lsof is not None and by_lsof == by_procfs, (by_lsof, by_procfs)


def _only_fstat_on_the_path(tmp_path, monkeypatch, pid):
    """A PATH that has an fstat in the BSD format and no lsof."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    listing = tmp_path / "fstat.out"
    listing.write_text(OPENBSD_FSTAT % {"pid": pid, "other": pid + 1})
    tool = bindir / "fstat"
    tool.write_text("#!/bin/sh\ncat %s\n" % listing)
    tool.chmod(0o755)
    monkeypatch.setenv("PATH", "%s:/bin:/usr/bin" % bindir)
    # keep the system's own lsof out of the way
    monkeypatch.setattr(procinfo, "_lsof_descriptors", lambda pid: None)


def test_open_descriptors_reads_the_fstat_of_the_bsds(tmp_path, monkeypatch, no_procfs):
    """The row for the BSDs, where lsof is not in the base system: fstat -p
    prints the working folder and the program by a word, the others by number,
    and another process's rows are not taken."""
    _only_fstat_on_the_path(tmp_path, monkeypatch, 4242)
    assert procinfo.open_descriptors(4242) == [0, 1, 2]


def test_open_descriptors_with_no_tool_that_answers_is_none(tmp_path, monkeypatch, no_procfs):
    """The row then skips by name: needs a descriptor table."""
    monkeypatch.setenv("PATH", str(tmp_path))
    assert procinfo.open_descriptors(os.getpid()) is None


# ------------------------------------------------------------- cpu_seconds

def _burn(seconds):
    """Use CPU in this process for about @seconds."""
    end = time.process_time() + seconds
    while time.process_time() < end:
        pass


def test_cpu_seconds_counts_the_time_a_process_burned():
    before = procinfo.cpu_seconds(os.getpid())
    _burn(BURN_S)
    spent = procinfo.cpu_seconds(os.getpid()) - before
    assert BURN_S - CLOCK_TOLERANCE_S <= spent <= BURN_S + CLOCK_TOLERANCE_S, spent


def test_cpu_seconds_without_a_procfs_is_a_number_not_none(no_procfs):
    """The file-manager rows asked a /proc file by hand and got None on
    macOS; ps(1) answers there."""
    spent = procinfo.cpu_seconds(os.getpid())
    assert spent is not None and spent >= 0


def test_cpu_seconds_of_a_process_that_is_gone_is_none():
    child = _sleeper()
    _end(child)
    assert procinfo.cpu_seconds(child.pid) is None


# ------------------------------------------------------------- signal state

def _state_of_a_program_started_as(prog, ignoring=(), blocking=()):
    """What the sigstate program prints when it is started with @ignoring
    ignored and @blocking blocked, as the editor would hand them on.  Every
    other signal is put back to its default and unblocked first: what pytest
    inherited from the job that ran it (SIGINT and SIGQUIT are ignored under a
    background or nohup job) is not what the row asks about."""
    def prepare():
        for number in signal.valid_signals():
            if number not in (signal.SIGKILL, signal.SIGSTOP) and number < signal.NSIG:
                try:
                    signal.signal(number, signal.SIG_DFL)
                except (OSError, ValueError):
                    pass
        signal.pthread_sigmask(signal.SIG_SETMASK, [])
        for number in ignoring:
            signal.signal(number, signal.SIG_IGN)
        signal.pthread_sigmask(signal.SIG_BLOCK, blocking)
    return subprocess.run([prog], preexec_fn=prepare, capture_output=True,
                          text=True, check=True, timeout=SIGSTATE_RUN_S).stdout


def test_sigstate_names_the_signals_it_was_started_ignoring_and_blocking(tmp_path):
    prog = procinfo.sigstate_program(tmp_path)
    out = _state_of_a_program_started_as(
        prog, ignoring=(signal.SIGINT, signal.SIGXFSZ), blocking=(signal.SIGCHLD,))
    ignored = procinfo.signal_names(out, procinfo.SIGSTATE_IGNORED)
    blocked = procinfo.signal_names(out, procinfo.SIGSTATE_BLOCKED)
    assert {"INT", "XFSZ"} <= set(ignored) and "PIPE" not in ignored, out
    assert blocked == ["CHLD"], out


def test_sigstate_of_a_program_started_plain_names_nothing(tmp_path):
    out = _state_of_a_program_started_as(procinfo.sigstate_program(tmp_path))
    assert procinfo.signal_names(out, procinfo.SIGSTATE_IGNORED) == [], out
    assert procinfo.signal_names(out, procinfo.SIGSTATE_BLOCKED) == [], out


def test_a_state_with_no_line_for_the_set_asked_is_an_error_of_the_row():
    """The old helper asserted too, but on a /proc line that only Linux has."""
    with pytest.raises(AssertionError, match="no BLOCKED line"):
        procinfo.signal_names("IGNORED: INT\n", procinfo.SIGSTATE_BLOCKED)


def test_sigstate_answers_without_a_procfs(tmp_path, no_procfs):
    """The state of a program the row supplies comes from the program, so it
    needs no /proc; the state of a running process says it cannot."""
    out = _state_of_a_program_started_as(procinfo.sigstate_program(tmp_path),
                                         ignoring=(signal.SIGINT,))
    assert "INT" in procinfo.signal_names(out, procinfo.SIGSTATE_IGNORED)
    assert procinfo.signal_state_of(os.getpid()) is None


def test_the_state_of_a_running_process_agrees_with_sigstate(tmp_path):
    prog = procinfo.sigstate_program(tmp_path)

    def prepare():
        signal.signal(signal.SIGUSR1, signal.SIG_IGN)
        signal.pthread_sigmask(signal.SIG_BLOCK, (signal.SIGUSR2,))
    child = subprocess.Popen(["sleep", str(SLEEP_S)], preexec_fn=prepare)
    try:
        running = procinfo.signal_state_of(child.pid)
    finally:
        _end(child)
    if running is None:
        pytest.skip("needs the signal state of a running process: /proc")
    assert "USR1" in procinfo.signal_names(running, procinfo.SIGSTATE_IGNORED)
    assert "USR2" in procinfo.signal_names(running, procinfo.SIGSTATE_BLOCKED)
    plain = _state_of_a_program_started_as(prog, ignoring=(signal.SIGUSR1,),
                                           blocking=(signal.SIGUSR2,))
    assert "USR1" in procinfo.signal_names(plain, procinfo.SIGSTATE_IGNORED)


# ---------------------------------------------------------------- is_pty_path

@pytest.mark.parametrize("name", ["/dev/pts/3", "/dev/ttys004", "/dev/ttyp0",
                                  "/dev/ttyq1", "/dev/ttyT7"])
def test_is_pty_path_knows_the_names_of_every_system(name):
    assert procinfo.is_pty_path(name)


@pytest.mark.parametrize("name", ["/tmp/x", "/dev/null", "/dev/tty", "/dev/ttyS0",
                                  "/dev/pts", "pts/3"])
def test_is_pty_path_does_not_take_other_names(name):
    assert not procinfo.is_pty_path(name)


def test_is_pty_path_takes_the_name_this_system_gave_a_real_pty():
    master, slave = pty.openpty()
    try:
        assert procinfo.is_pty_path(os.ttyname(slave))
    finally:
        os.close(master)
        os.close(slave)


# ------------------------------------------------------- self_memory_file

def test_self_memory_file_is_a_file_whose_read_fails():
    path = procinfo.self_memory_file()
    if path is None:
        pytest.skip("this system has no /proc/self/mem")
    with open(path, "rb") as fh:
        with pytest.raises(OSError):
            fh.read(1)


def test_self_memory_file_is_none_without_a_procfs(no_procfs):
    assert procinfo.self_memory_file() is None


# ------------------------------------------------------ program identity

CHILD_ARGV_WAIT_S = 5
GRANDCHILD_WAIT_S = 10
GRANDCHILD_POLL_S = 0.05
FAKE_PID = 4242
BINARY_MAGIC = b"\x7fELF"


def _write_script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(0o755)
    return path


# The name env finds Python by: NetBSD's packages install it under its version only.
ENV_PYTHON = "python3" if shutil.which("python3") else "python%d.%d" % sys.version_info[:2]


def _stub_sleeper(gate, tmp_path):
    """A stub script that stays alive via the program gate."""
    stub_text = ("#!/usr/bin/env %s\n" % ENV_PYTHON +
                 "import os\n"
                 "import time\n"
                 "def stay():\n"
                 "@@STAY@@\n"
                 "stay()\n")
    return _write_script(tmp_path / "bin" / "sdb",
                         gate.fill_markers(stub_text, "py"))


def _stand_in_sleep(gate, tmp_path):
    """A stand-in named sleep that stays alive via the program gate: the row
    does not race a clock, the gate's stay holds the program instead."""
    stub_text = ("#!/bin/sh\n"
                 "@@STAY@@\n")
    return _write_script(tmp_path / "bin" / "sleep",
                         gate.fill_markers(stub_text, "sh"))


def _write_binary(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(BINARY_MAGIC)
    path.chmod(0o755)
    return path


def _fake_table(monkeypatch, args, comm, state="S"):
    """Make the process table answer as ps(1) does on a system with no /proc:
    one process, FAKE_PID, with these words and command column, and no lsof."""
    fields = {"state": state, "args": args, "comm": comm}
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    monkeypatch.setattr(
        procinfo, "_ps_field",
        lambda pid, field, *options: fields[field] if pid == FAKE_PID else None)
    monkeypatch.setattr(procinfo, "_tool_output", lambda argv: None)
    return FAKE_PID


def _until(read, done, wait_s=CHILD_ARGV_WAIT_S):
    """read() until done(value) holds or @wait_s seconds pass (the owner
    stretches them); the last value.  A child that has just been exec'd shows
    an empty command line for an instant, so a row that needs the line waits
    for it."""
    seen = []

    def settled():
        seen.append(read())
        return done(seen[-1])

    if gui_owner.holds_within(settled, "the child to show what the row reads",
                              wait_s, poll=GRANDCHILD_POLL_S):
        return seen[-1]
    return seen[-1]             # the last value either way: the row's own assert judges it


def test_a_script_is_the_program_whatever_interpreter_runs_it(tmp_path):
    """An env shebang leaves python3 as argv[0] and the kernel's command name
    python3, so no name tells the stub from any other python3."""
    gate = program_gate.ProgramGate(tmp_path)
    stub = _stub_sleeper(gate, tmp_path)
    child = subprocess.Popen([str(stub)])
    try:
        prog = procinfo.program("sdb", path=str(tmp_path / "bin"))
        found = _until(lambda: procinfo.children_running(os.getpid(), prog),
                       bool)
    finally:
        _end(child)
    assert prog.kind == procinfo.SCRIPT, prog.describe()
    assert found == [child.pid], prog.describe()


def test_another_script_is_not_the_program(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    stub = _stub_sleeper(gate, tmp_path)
    other = _write_script(tmp_path / "other" / "sdb",
                          "#!/usr/bin/env python3\n")
    child = subprocess.Popen([str(stub)])
    try:
        prog = procinfo.program("sdb", path=str(other.parent))
        found = procinfo.children_running(os.getpid(), prog)
    finally:
        _end(child)
    assert found == [], prog.describe()


def test_the_legacy_stub_under_the_framework_python_is_its_backend(
        tmp_path, monkeypatch):
    """Recorded on macOS: a "#!" stub run by the framework Python shows the
    Python.app as argv[0] and as the command column, the stub as argv[1]."""
    stub = _write_script(tmp_path / "work" / "bin" / "sdb",
                         "#!/tmp/ptenv/bin/python\n")
    app = _write_binary(tmp_path / "opt" / "Python.framework" / "Versions"
                        / "3.15" / "Resources" / "Python.app" / "Contents"
                        / "MacOS" / "Python")
    pid = _fake_table(monkeypatch, "%s %s" % (app, stub), str(app))
    prog = procinfo.program("sdb", path=str(stub.parent))
    facts = procinfo.child_facts(pid)
    assert prog.runs(facts), (prog.describe(), prog.verdict(facts))
    other = procinfo.program("dbx", path=str(stub.parent.parent))
    assert other.kind == procinfo.MISSING and not other.runs(facts)


def _framework_tree(tmp_path):
    """A fake Homebrew layout: python3 -> python3.15 in the framework's bin,
    and the Python.app beside it that the launcher re-executes."""
    version = (tmp_path / "Cellar" / "Frameworks" / "Python.framework"
               / "Versions" / "3.15")
    real = _write_binary(version / "bin" / "python3.15")
    (version / "bin" / "python3").symlink_to("python3.15")
    app = _write_binary(version / "Resources" / "Python.app" / "Contents"
                        / "MacOS" / "Python")
    return version / "bin", real, app


def test_pdb_under_the_framework_launcher_is_python3(tmp_path, monkeypatch):
    """Recorded on macOS: python3 runs as the Python.app, whose path is the
    command column, not as the python3.15 the PATH names."""
    bindir, real, app = _framework_tree(tmp_path)
    pid = _fake_table(monkeypatch, "%s -m pdb t.py" % app, str(app))
    prog = procinfo.program("python3", path=str(bindir))
    facts = procinfo.child_facts(pid)
    assert os.path.realpath(real) in prog.executables
    assert prog.runs(facts), (prog.describe(), prog.verdict(facts))


def test_a_binary_is_known_by_its_executable_not_its_comm(tmp_path):
    child = _sleeper()
    try:
        prog = procinfo.program("sleep")
        facts = procinfo.child_facts(child.pid)
        runs = prog.runs(facts)
        # the same name, another file: not the program the editor would run
        copy = tmp_path / "other" / "sleep"
        copy.parent.mkdir()
        # bytes and execute mode only: copy2 also copies file flags, which a
        # user cannot set on a copy of a SIP-protected system binary (macOS)
        original = shutil.which("sleep")
        shutil.copyfile(original, copy)
        os.chmod(copy, os.stat(original).st_mode & 0o755)
        impostor = procinfo.program("sleep", path=str(copy.parent))
        assert impostor.kind == procinfo.EXECUTABLE, impostor.describe()
        impostor_runs = impostor.runs(facts)
    finally:
        _end(child)
    assert facts.exe == os.path.realpath(shutil.which("sleep"))
    assert runs, prog.verdict(facts)
    assert not impostor_runs, impostor.describe()


def test_openbsds_fstat_confirms_the_file_a_program_was_started_from(tmp_path, monkeypatch):
    """The kernel keeps no path there: the inode of the text row decides, not the name."""
    first, second = tmp_path / "first" / "tool", tmp_path / "second" / "tool"
    for file in (first, second):
        file.parent.mkdir()
        file.write_text("x")
    monkeypatch.setenv("PATH", "%s:%s" % (first.parent, second.parent))
    mount = str(tmp_path)               # any folder of the same file system stands for its mount point
    listing = ("USER     CMD          PID   FD MOUNT        INUM  MODE          R/W    SZ|DV\n"
               "me       my tool    86972 text %s  %d  -r-xr-xr-x      r   157888\n"
               "me       my tool    86972   wd /home    17651762  drwxr-xr-x      r      512\n"
               % (mount, second.stat().st_ino))
    identity = procinfo._text_identity(listing)
    assert identity == (mount, second.stat().st_ino)
    assert procinfo._confirmed_exe("tool", None, identity) == os.path.realpath(second)
    assert procinfo._confirmed_exe("second/tool", str(tmp_path), identity) == os.path.realpath(second)
    assert procinfo._confirmed_exe(str(first), None, identity) is None      # the same name, another file
    assert procinfo._text_identity("") is None


def test_without_an_exe_a_bare_argv0_is_looked_up_on_the_editors_path(
        tmp_path, monkeypatch):
    """The BSDs print a base name as the command column and ship no lsof; the
    editor's execvp left argv[0] as the bare word, so it is looked up on the
    PATH the editor was given."""
    tool = _write_binary(tmp_path / "bin" / "gdb")
    pid = _fake_table(monkeypatch, "gdb --interpreter=mi", "gdb")
    prog = procinfo.program("gdb", path=str(tool.parent))
    facts = procinfo.child_facts(pid)
    assert facts.exe is None
    assert prog.runs(facts), prog.verdict(facts)
    _write_binary(tmp_path / "bin" / "lldb")
    other = procinfo.program("lldb", path=str(tool.parent))
    assert not other.runs(facts), other.describe()


def test_an_exe_found_by_lsof_is_resolved_to_its_real_path(tmp_path, monkeypatch):
    real = _write_binary(tmp_path / "real" / "gdb")
    link = tmp_path / "bin" / "gdb"
    link.parent.mkdir()
    link.symlink_to(real)
    pid = _fake_table(monkeypatch, "gdb", "gdb")
    monkeypatch.setattr(procinfo, "_tool_output",
                        lambda argv: "p%d\nftxt\nn%s\n" % (FAKE_PID, link))
    facts = procinfo.child_facts(pid)
    assert facts.exe == os.path.realpath(real)
    assert procinfo.program("gdb", path=str(link.parent)).runs(facts)


def test_a_command_column_cut_short_is_read_on_in_the_command_line(tmp_path, monkeypatch):
    """NetBSD cuts the column at 80 characters: a program in a deep folder is
    still the program."""
    app = _write_binary(tmp_path / ("deep" * 25) / "p.e")
    pid = _fake_table(monkeypatch, "%s one two" % app, str(app)[:80])
    prog = procinfo.program(str(app))
    facts = procinfo.child_facts(pid)
    assert facts.exe == os.path.realpath(app)
    assert prog.runs(facts), prog.verdict(facts)


@pytest.mark.parametrize("system", ["freebsd15", "netbsd11"])
def test_a_bsds_kernel_says_the_words_the_executable_and_the_folder(tmp_path, monkeypatch, system):
    """ps gives a bare name there and there is no lsof: the kernel names the interpreter, the script's word by the
    folder the child stands in, and a word that holds a blank stays one word."""
    shell = _write_binary(tmp_path / "bin" / "sh")
    script = tmp_path / "work" / "tool"
    script.parent.mkdir()
    script.write_text("#!%s\n" % shell)
    script.chmod(0o755)
    pid = _fake_table(monkeypatch, "sh ./tool one word", "sh")
    monkeypatch.setattr(procinfo.sys, "platform", system)
    folder = str(script.parent)
    said = {procinfo._kernel_question(pid, "argv"): b"sh\0./tool\0one word\0",
            procinfo._kernel_question(pid, "exe"): os.fsencode(str(shell)) + b"\0",
            procinfo._kernel_question(pid, "cwd"): os.fsencode(folder) + b"\0"}
    monkeypatch.setattr(procinfo, "_sysctl", said.get)
    if system == "freebsd15":                     # which asks pwdx for the folder
        monkeypatch.setattr(procinfo, "_tool_output",
                            lambda argv: "%d:  %s\n" % (pid, folder) if argv == ["pwdx", str(pid)] else None)
    facts = procinfo.child_facts(pid)
    assert facts.argv == ["sh", "./tool", "one word"]
    assert (facts.exe, facts.cwd) == (os.path.realpath(shell), str(script.parent))
    assert procinfo.program("tool", path=str(script.parent)).runs(facts)


def test_the_command_column_is_resolved_to_its_real_path(tmp_path, monkeypatch):
    """macOS prints the executable as the command column; a Homebrew link
    in it points into the Cellar the PATH's own lookup also ends in."""
    real = _write_binary(tmp_path / "cellar" / "gdb")
    link = tmp_path / "bin" / "gdb"
    link.parent.mkdir()
    link.symlink_to(real)
    pid = _fake_table(monkeypatch, "%s --interpreter=mi" % link, str(link))
    prog = procinfo.program("gdb", path=str(link.parent))
    facts = procinfo.child_facts(pid)
    assert facts.exe == os.path.realpath(real)
    assert prog.runs(facts), prog.verdict(facts)


def test_a_relative_argv0_is_never_looked_up_against_this_processes_folder(
        tmp_path, monkeypatch):
    """The child runs ./bin/gdb from its own folder B and the system names no
    executable and no folder; the asked PATH is A/bin, where this process
    stands in A.  The answer is no, not a match against A/bin/gdb."""
    here = tmp_path / "A"
    _write_binary(here / "bin" / "gdb")
    monkeypatch.chdir(here)
    pid = _fake_table(monkeypatch, "./bin/gdb --interpreter=mi", "gdb")
    prog = procinfo.program("gdb", path=str(here / "bin"))
    facts = procinfo.child_facts(pid)
    assert facts.exe is None and facts.argv0_file is None
    assert not prog.runs(facts), prog.verdict(facts)


def test_children_running_leaves_out_a_grandchild_that_runs_the_program(tmp_path):
    """The shell is the child; the program it started is below it."""
    gate = program_gate.ProgramGate(tmp_path)
    stub = _stand_in_sleep(gate, tmp_path)
    child = subprocess.Popen(["sh", "-c", "'%s'; :" % str(stub)],
                             start_new_session=True)
    try:
        prog = procinfo.program("sleep", path=str(tmp_path / "bin"))
        below = _until(lambda: procinfo.descendants_running(os.getpid(), prog),
                       bool, GRANDCHILD_WAIT_S)
        direct = procinfo.children_running(os.getpid(), prog)
    finally:
        procinfo.end_group(child.pid, why="the grandchild row's shell")
        child.wait()
    assert below, "the shell started no program"
    assert child.pid not in below
    assert direct == [], direct


def test_an_ended_child_is_not_the_program(tmp_path, monkeypatch):
    app = _write_binary(tmp_path / "bin" / "gdb")
    pid = _fake_table(monkeypatch, "%s" % app, str(app), state=procinfo.ZOMBIE)
    prog = procinfo.program("gdb", path=str(app.parent))
    assert prog.verdict(procinfo.child_facts(pid)) == procinfo.VERDICT_ENDED
    assert prog.verdict(None) == procinfo.VERDICT_ENDED


def test_a_program_not_on_the_editors_path_matches_nothing_and_says_so(tmp_path):
    child = _sleeper()
    try:
        prog = procinfo.program("nosuch", path=str(tmp_path))
        facts = procinfo.child_facts(child.pid)
        verdict = prog.verdict(facts)
        found = procinfo.children_running(os.getpid(), prog)
    finally:
        _end(child)
    assert prog.kind == procinfo.MISSING
    assert found == [] and verdict == procinfo.VERDICT_NOT_ON_PATH
    assert "not on the editor's PATH" in prog.describe()


@pytest.mark.parametrize("path", ["bin", "", "/usr/bin" + os.pathsep + "bin"])
def test_a_relative_path_entry_is_refused(path):
    with pytest.raises(ValueError, match="not absolute"):
        procinfo.program("sleep", path=path)


def test_a_relative_argument_is_resolved_against_the_childs_folder(tmp_path):
    """The child runs ./tool from its own folder; this process, in another
    folder, must still find the file that word names."""
    work = tmp_path / "work"
    tool = _write_script(work / "tool", "#!/bin/sh\nread line\n")
    assert os.path.realpath(os.getcwd()) != os.path.realpath(work)
    child = subprocess.Popen(["./tool"], cwd=str(work), stdin=subprocess.PIPE)
    try:
        prog = procinfo.program("tool", path=str(work))
        facts = _until(lambda: procinfo.child_facts(child.pid),
                       lambda f: f and os.path.realpath(tool) in f.argv_files)
        runs = prog.runs(facts)
    finally:
        child.stdin.close()
        _end(child)
    assert os.path.realpath(tool) in facts.argv_files, facts.argv_files
    assert runs, prog.verdict(facts)


# ------------------------------------------------- a session asks by program

class _Asker(procinfo.ChildAsker):
    """The part of a session a row uses to ask: the editor's Popen and the
    PATH it was started with."""

    def __init__(self, proc, exec_path):
        self.proc = proc
        self.exec_path = exec_path


def test_a_session_finds_an_env_shebang_stub_by_the_word_it_was_started_as(
        tmp_path):
    """The editor's execvp of "sdb" ends in a script whose process is named
    python3 by the kernel; the session asks for "sdb" and gets that child, and
    remembers which file it looked for."""
    gate = program_gate.ProgramGate(tmp_path)
    stub = _stub_sleeper(gate, tmp_path)
    child = subprocess.Popen([str(stub)])
    try:
        asker = _Asker(_Me(), str(stub.parent))
        found = _until(lambda: asker.running("sdb"), bool)
    finally:
        _end(child)
    assert found == [child.pid], asker.asked.describe()
    assert asker.asked.describe() == "sdb -> script %s" % os.path.realpath(stub)


def test_a_session_whose_row_removed_the_path_asks_on_the_default_path():
    """A removed PATH means execvp's own default path, not this process's."""
    asker = _Asker(_Me(), None)
    asker.running("sleep")
    expected = os.confstr("CS_PATH") if hasattr(os, "confstr") else None
    assert asker.asked.path == (expected or "/usr/bin:/bin")

def test_a_session_asking_for_a_program_not_on_its_path_says_so(tmp_path):
    asker = _Asker(_Me(), str(tmp_path))
    assert asker.running("sdb") == []
    assert "not on the editor's PATH" in asker.asked.describe()


def test_running_below_the_editor_leaves_out_what_is_not_below_it(tmp_path):
    gate = program_gate.ProgramGate(tmp_path)
    stub = _stand_in_sleep(gate, tmp_path)
    child = subprocess.Popen(["sh", "-c", "'%s'; :" % str(stub)],
                             start_new_session=True)
    try:
        asker = _Asker(_Me(), str(tmp_path / "bin"))
        below = _until(lambda: asker.running_below("sleep"), bool)
        direct = asker.running("sleep")
    finally:
        procinfo.end_group(child.pid, why="the asker row's shell")
        child.wait()
    assert below and child.pid not in below
    assert direct == []


class _Me:
    """The pid of this process, as a session's `proc` gives the editor's."""
    pid = os.getpid()


def test_a_cwd_keeps_only_the_processes_working_in_that_folder(tmp_path):
    here = tmp_path / "here"
    there = tmp_path / "there"
    here.mkdir()
    there.mkdir()
    near = subprocess.Popen(["sleep", str(SLEEP_S)], cwd=str(here))
    far = subprocess.Popen(["sleep", str(SLEEP_S)], cwd=str(there))
    try:
        prog = procinfo.program("sleep")
        both = _until(lambda: procinfo.children_running(os.getpid(), prog),
                      lambda pids: {near.pid, far.pid} <= set(pids))
        in_here = procinfo.children_running(os.getpid(), prog, str(here))
        anywhere = procinfo.processes_running(prog, str(there))
        # A program of another name than the one asked for (a Run's JVM is not
        # the build server's) is found by its folder, and this process never is.
        by_folder_here = procinfo.processes_in_folder(str(here))
        by_folder_there = procinfo.processes_in_folder(str(there))
        by_folder_nobody = procinfo.processes_in_folder(str(tmp_path / "nobody"))
        me_in_my_folder = os.getpid() in procinfo.processes_in_folder(os.getcwd())
    finally:
        _end(near)
        _end(far)
    assert {near.pid, far.pid} <= set(both)
    assert in_here == [near.pid]
    assert anywhere == [far.pid]
    assert by_folder_here == [near.pid]
    assert by_folder_there == [far.pid]
    assert by_folder_nobody == []
    assert not me_in_my_folder


# ------------------------------------------------ ending a process or group

@pytest.fixture
def sent(monkeypatch):
    """Record every signal end_group and end_pid would send, and send none."""
    calls = []
    monkeypatch.setattr(procinfo.os, "killpg", lambda *a: calls.append(("killpg",) + a))
    monkeypatch.setattr(procinfo.os, "kill", lambda *a: calls.append(("kill",) + a))
    return calls


def _fake_group(monkeypatch, pgid, member, parent):
    """A group @pgid with one member @member whose parent is @parent, in a
    process table that holds only that and pid 1."""
    monkeypatch.setattr(procinfo, "_group_pids",
                        lambda g: [member] if g == pgid else [])
    monkeypatch.setattr(procinfo, "process_table",
                        lambda: {1: (0, "S"), member: (parent, "S")})


@pytest.mark.parametrize("pgid", [1, 0, -1])
def test_end_group_refuses_a_group_below_the_first_user_pid(sent, pgid):
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_group(pgid, why="the row")
    assert sent == []


@pytest.mark.parametrize("pgid", [1, 0])
def test_end_group_refuses_group_one_even_when_a_descendant_is_in_it(sent, monkeypatch, pgid):
    """A stand-in in a PID namespace reports group 1, and its host process is
    below this one: the descendant test alone would let killpg(1, ...) go."""
    _fake_group(monkeypatch, pgid, 4243, os.getpid())
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_group(pgid, why="the row")
    assert sent == []


NOT_A_GROUP = 999999      # a number that is no group of this machine


@pytest.mark.parametrize("which", ["group", "session"])
def test_end_group_refuses_the_callers_own_group_and_session(sent, monkeypatch, which):
    """A child in a group of its own is below this process, so the descendant
    rule would let it go; the caller (made to be that group or session) is the
    only reason it is refused.  Red when the own-group refusal is removed."""
    child = subprocess.Popen(["sleep", str(SLEEP_S)], start_new_session=True)
    try:
        mine = child.pid
        monkeypatch.setattr(procinfo.os, "getpgid", lambda pid: mine if which == "group" else NOT_A_GROUP)
        monkeypatch.setattr(procinfo.os, "getsid", lambda pid: mine if which == "session" else NOT_A_GROUP)
        with pytest.raises(procinfo.RefusedEnd, match="the row"):
            procinfo.end_group(child.pid, why="the row")
        assert sent == []
    finally:
        monkeypatch.undo()
        _end(child)


def test_end_pid_passes_the_signal_it_was_given(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, os.getpid())
    assert procinfo.end_pid(4243, why="the row", sig=signal.SIGUSR1) is True
    assert sent == [("kill", 4243, signal.SIGUSR1)]


def test_end_group_refuses_a_group_that_is_not_below_this_process(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, 1)
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_group(4242, why="the row")
    assert sent == []


def test_end_group_refuses_a_group_that_is_not_below_the_named_root(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, os.getpid())
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_group(4242, why="the row", below=4000)
    assert sent == []


def test_end_group_signals_a_group_below_this_process(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, os.getpid())
    assert procinfo.end_group(4242, why="the row") is True
    assert sent == [("killpg", 4242, signal.SIGKILL)]


def test_end_group_signals_a_vouched_orphan(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, 1)
    assert procinfo.end_group(4242, why="the row", vouched=(4243,)) is True
    assert sent == [("killpg", 4242, signal.SIGKILL)]


def test_end_group_leaves_a_group_with_no_member_alone(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, os.getpid())
    assert procinfo.end_group(4244, why="the row") is False
    assert sent == []


@pytest.mark.parametrize("pid", [0, 1, -1])
def test_end_pid_refuses_a_pid_below_the_first_user_pid(sent, pid):
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_pid(pid, why="the row")
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_pid(os.getpid(), why="the row")
    assert sent == []


def test_end_pid_refuses_a_process_that_is_not_below_this_one(sent, monkeypatch):
    _fake_group(monkeypatch, 4242, 4243, 1)
    with pytest.raises(procinfo.RefusedEnd, match="the row"):
        procinfo.end_pid(4243, why="the row")
    assert sent == []


def test_an_orphan_is_vouched_for_by_the_session_it_was_started_in(sent, monkeypatch):
    """A process whose parent ended is a child of the system's first process
    (as on macOS): refused by its number alone and with another session, ended
    with the session it is in."""
    orphan, session = 4243, 4200
    _fake_group(monkeypatch, 4242, orphan, 1)
    monkeypatch.setattr(procinfo.os, "getsid", lambda pid: session)
    for vouched in ((), procinfo.in_session(orphan, session + 1), procinfo.in_session(orphan, None)):
        with pytest.raises(procinfo.RefusedEnd, match="the row"):
            procinfo.end_pid(orphan, why="the row", vouched=vouched)
    assert sent == []
    assert procinfo.end_pid(orphan, why="the row", vouched=procinfo.in_session(orphan, session)) is True
    assert sent == [("kill", orphan, signal.SIGKILL)]


@pytest.mark.parametrize("procfs", [True, False], ids=["procfs", "ps"])
def test_end_group_ends_a_real_group_below_this_process(monkeypatch, procfs):
    if not procfs:
        monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    child = subprocess.Popen(["sleep", str(SLEEP_S)], start_new_session=True)
    try:
        assert procinfo.end_group(child.pid, why="the row") is True
        assert child.wait(timeout=10) == -signal.SIGKILL
    finally:
        _end(child)


@pytest.mark.parametrize("procfs", [True, False], ids=["procfs", "ps"])
def test_end_group_refuses_a_real_group_of_another_tree(sent, monkeypatch, procfs):
    """A real group none of whose members descends from this process: the
    first group of the process table that is not ours."""
    if not procfs:
        monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    table = procinfo.process_table()
    own = {os.getpgid(0), procinfo.own_session()}
    foreign = None
    for pid in sorted(table):
        try:
            group = os.getpgid(pid)
        except OSError:
            continue
        members = procinfo._group_pids(group)
        if group >= procinfo.FIRST_USER_PID and group not in own and not any(
                procinfo._is_below(m, os.getpid(), table) for m in members):
            foreign = group
            break
    if foreign is None:
        pytest.skip("every group of this process table descends from the test")
    with pytest.raises(procinfo.RefusedEnd):
        procinfo.end_group(foreign, why="the row")
    assert sent == []


@pytest.mark.parametrize("procfs", [True, False], ids=["as the host has it", "without a procfs"])
def test_where_it_stands_says_a_sleeper_sleeps(monkeypatch, procfs):
    """The message of a program that did not end names the state it is in, also from ps(1)."""
    if not procfs:
        monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    child = _sleeper()
    try:
        gui_owner.wait_for(lambda: procinfo.where_it_stands(child.pid).startswith(("state S", "state I")),
                           "the sleeper to sleep", 5)
    finally:
        child.kill()
        child.wait()


def test_the_ps_table_names_a_child_by_its_parent(monkeypatch):
    """The table read from ps(1), the way macOS and the BSDs get it (the procfs switched off), holds
    a child of this process with this process as its parent.  FreeBSD's ps reads a comma list after
    one -o as the heading of its first column, so every row had a pid and nothing else and no tree
    was ever found there."""
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    child = _sleeper()
    try:
        table = procinfo.process_table()
        assert child.pid in table, "the child is not in the table"
        assert table[child.pid][0] == os.getpid()
        assert child.pid in procinfo.descendants(os.getpid())
    finally:
        child.kill()
        child.wait()
