"""The process owner of the graphical suites, checked without a display.

Every row here starts stand-ins instead of an editor and a server: this
file run as a program is the stand-in.  The rows show what a graphical row
gets from the owner: what an editor leaves behind is found, ended and
named; what the row started itself is left alone; a display the owner did
not start is refused; a wait that runs out names its event and its scale.
"""
import ctypes
import errno
import fcntl
import json
import os
import pty
import queue
import re
import select
import shlex
import signal
import stat
import struct
import socket
import subprocess
import sys
import termios
import threading
import time
import types

import pytest

import gui_owner
import harness_tmp
import procinfo
from host_tools import needs

THIS = os.path.abspath(__file__)
# The stand-in runs with the interpreter of the suite, ignoring the
# machine's PYTHON* variables and the user's site folder.
STANDIN = [sys.executable, "-E", "-s", THIS]

PR_SET_NAME = 15
LEAK_COMM = "standin-leak"
DAEMON_COMM = "standin-daemon"
FAKE_X_DISPLAY = ":4242"
FAKE_SOCKET = "wl-standin"
# The stand-ins announce themselves in their log; a row waits for that.
READY_S = 10.0
SLOW_EXIT_S = 0.8
GRANDCHILD_LINE = "grandchild "
READY_LINE = "ready"

pytestmark = pytest.mark.skipif(
    not hasattr(os, "pidfd_open") or not gui_owner.IS_LINUX,
    reason="the sweep rows need a Linux pidfd and a child subreaper")


# ---------------------------------------------------------------------------
# The stand-ins (this file run as a program)


def _set_comm(name):
    """Give this process the kernel command name the rows look for, where the
    system lets a process name itself (Linux's prctl).  A system with no such
    call (macOS, the BSDs) keeps the interpreter's name: the stand-in goes on
    and the rows that read the name ask gui_owner.IS_LINUX first, so the
    stand-in never dies of a missing prctl before it writes its record."""
    if not gui_owner.IS_LINUX:
        return
    ctypes.CDLL(None).prctl(PR_SET_NAME, name.encode(), 0, 0, 0)


def _say(text):
    """One line on stdout, which the owner sends to the row's log."""
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


def _wait_forever():
    """Sleep until a signal ends the process."""
    while True:
        signal.pause()


def _block_until_released(path):
    """Block in the read of the named pipe at @path until the row writes its
    release byte (a _GoPipe): the stand-in asks the kernel, so no clock runs
    in it and it ends the moment the row says so."""
    with open(path, "rb") as pipe:
        pipe.read(1)


class _GoPipe:
    """A named pipe that makes a stand-in go on when the row releases it.

    The row holds the pipe open for writing from the start, so the byte it
    writes is kept for a stand-in that has not opened its end yet and the
    release is never lost.  Closed when the row ends."""

    def __init__(self, path, request):
        os.mkfifo(str(path))
        self.path = str(path)
        self._fd = os.open(self.path, os.O_RDWR)
        request.addfinalizer(self.close)

    def __str__(self):
        return self.path

    def release(self):
        """Let the stand-in that blocks on this pipe go on."""
        os.write(self._fd, b"x")

    def close(self):
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None


def _standin_leaker(comm, folder=None):
    """An editor that leaves a child behind: the child moves to its own
    session (and to ``folder`` when one is given), ignores SIGTERM and
    outlives the editor."""
    if os.fork() == 0:
        os.setsid()
        if folder is not None:
            os.chdir(folder)
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        _set_comm(comm)
        _say(GRANDCHILD_LINE + str(os.getpid()))
        _wait_forever()
    _wait_forever()


def _standin_zombie_maker():
    """A process that starts a child which ends at once and is never waited
    for, so the child stays a zombie of this process; it says the child's
    pid."""
    child = os.fork()
    if child == 0:
        os._exit(0)
    _say(GRANDCHILD_LINE + str(child))
    _wait_forever()


def _standin_writes_on_term(count, ready):
    """An editor that, when asked to end, writes ``count`` bytes to its
    terminal before it leaves, as one that reports an emergency save does.
    ``ready`` is created once the handler is in place."""
    def on_term(signum, frame):
        _write_all(1, b"x" * count)
        os._exit(0)
    signal.signal(signal.SIGTERM, on_term)
    with open(ready, "w", encoding="utf-8") as fh:
        fh.write(READY_LINE + "\n")
    _wait_forever()


# The last thing an ending stand-in writes: a row that gets it has got
# everything before it.
LAST_MARK = b"LASTFRAME-MARK"


def _write_all(fd, data):
    """Write every byte of data to fd, which may take several writes."""
    while data:
        data = data[os.write(fd, data):]


def _wait_for_release(fifo):
    """Block until the row writes a byte to the named pipe."""
    with open(fifo, "rb") as fh:
        fh.read(1)


def _standin_exits_on_release(count, ready, bulk_done, fifo):
    """An editor that, when asked to end, writes ``count`` bytes to its
    terminal, says so (``bulk_done`` is created), waits for the row to
    release it through the named pipe, then writes the last mark and leaves
    at once.  The row decides when the last write happens, so it comes after
    whatever the owner has read, however slow the owner is."""
    def on_term(signum, frame):
        _write_all(1, b"x" * count)
        with open(bulk_done, "w", encoding="utf-8") as fh:
            fh.write(READY_LINE + "\n")
        _wait_for_release(fifo)
        _write_all(1, LAST_MARK)
        os._exit(0)
    signal.signal(signal.SIGTERM, on_term)
    with open(ready, "w", encoding="utf-8") as fh:
        fh.write(READY_LINE + "\n")
    _wait_forever()


def _standin_hands_the_terminal_on(ready, fifo):
    """An editor that leaves at once when asked to end, after it has handed
    the terminal to a child that writes LAST_MARK only when the row releases
    it through the named pipe and then leaves.  The child holds the pipe open
    for reading and writing itself, so the row's release never waits for it.
    ``ready`` is created once the handler is in place."""
    release = os.open(fifo, os.O_RDWR)
    if os.fork() == 0:
        # The editor leading the session ends first: its terminal's hang-up
        # (SIGHUP) and the end's SIGTERM must not take the child with it.
        signal.signal(signal.SIGHUP, signal.SIG_IGN)
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        os.read(release, 1)
        _write_all(1, LAST_MARK)
        os._exit(0)

    def on_term(signum, frame):
        os._exit(0)
    signal.signal(signal.SIGTERM, on_term)
    with open(ready, "w", encoding="utf-8") as fh:
        fh.write(READY_LINE + "\n")
    _wait_forever()


def _standin_ignores_term_after_writing(ready):
    """An editor that writes a line when asked to end and then keeps
    running, so that only SIGKILL ends it."""
    def on_term(signum, frame):
        _write_all(1, b"ending\n" + LAST_MARK)
    signal.signal(signal.SIGTERM, on_term)
    with open(ready, "w", encoding="utf-8") as fh:
        fh.write(READY_LINE + "\n")
    _wait_forever()


DUMP_FIRST = b"S 0 ctx=key top=0 autosaved=0\nE 0\n"
DUMP_LAST = b"S 1 ctx=key top=0 autosaved=0\nE 1\n"


def _standin_dump_editor(fifo):
    """A stand-in for the editor of the edit-model channel: it writes its
    first dump to the pipe named by XWPE_TEST_DUMP_FD once its end handler
    is in place; asked to end, it waits for the row's release through the
    named pipe, writes one more dump and leaves at once."""
    fd = int(os.environ["XWPE_TEST_DUMP_FD"])

    def on_term(signum, frame):
        _wait_for_release(fifo)
        _write_all(fd, DUMP_LAST)
        os._exit(0)
    signal.signal(signal.SIGTERM, on_term)
    _write_all(fd, DUMP_FIRST)
    _wait_forever()


def _standin_crasher(comm):
    """An editor that ends on its own and leaves a child in its session
    that ignores SIGTERM, as a crashed editor leaves its language server."""
    if os.fork() == 0:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        _set_comm(comm)
        _say(GRANDCHILD_LINE + str(os.getpid()))
        _wait_forever()
    os._exit(0)


def _standin_crasher_apart(comm, go):
    """An editor that starts a child in a session of its own, which ignores
    SIGTERM, and ends on its own once the file `go` exists, as an editor
    that crashes leaves the language server it moved out of its session."""
    if os.fork() == 0:
        os.setsid()
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        _set_comm(comm)
        _say(GRANDCHILD_LINE + str(os.getpid()))
        _wait_forever()
    _block_until_released(go)
    os._exit(0)


def _standin_slow_leaver(comm):
    """An editor whose child is still on its way out when the editor is
    ended: it ends by itself a moment later."""
    if os.fork() == 0:
        _set_comm(comm)
        _say(GRANDCHILD_LINE + str(os.getpid()))
        time.sleep(SLOW_EXIT_S)
        os._exit(0)
    _wait_forever()


def _standin_orphan_maker(seen, go):
    """An editor whose child A has a child B and then ends once the file
    `seen` exists, which leaves B an orphan (it comes to pytest, the
    subreaper); B ends, and becomes a zombie of pytest, once `go` exists."""
    if os.fork() == 0:
        if os.fork() == 0:
            _say(GRANDCHILD_LINE + str(os.getpid()))
            _block_until_released(go)
            os._exit(0)
        _block_until_released(seen)
        os._exit(0)
    _wait_forever()


def _standin_orphan_in_group(comm):
    """An editor whose child starts a program in the editor's group and
    ends at once (a double fork): the program, which ignores SIGTERM, comes
    to pytest while the editor still runs, and no snapshot ever sees it."""
    if os.fork() == 0:
        if os.fork() == 0:
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            _set_comm(comm)
            _say(GRANDCHILD_LINE + str(os.getpid()))
            _wait_forever()
        os._exit(0)
    _wait_forever()


def _standin_env_names():
    """An editor that writes the names of its environment and the display
    it was given, then waits to be ended."""
    for name in sorted(os.environ):
        _say("env " + name)
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "XWPE_BACKEND"):
        _say(name + "=" + os.environ.get(name, ""))
    _say(READY_LINE)
    _wait_forever()


# What the recording stand-in shows the value of: where it may draw and how
# it was set up.  Every other variable is recorded by name only.
RECORD_SHOWN = ("DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "HOME",
                "XWPE_BACKEND", "XDG_CONFIG_HOME", "TERM",
                "XWPE_GDB_INTERFACE", "XWPE_KEYS", "TMPDIR", "XWPE_TEST_SEAMS")
WINCH_LINE = "winch"


def _stdio_size():
    """The window size of the terminal on stdout (else stdin), or None."""
    for fd in (1, 0):
        try:
            packed = fcntl.ioctl(fd, termios.TIOCGWINSZ, b"\0" * 8)
        except OSError:
            continue
        rows, cols = struct.unpack("HHHH", packed)[:2]
        return cols, rows
    return None


CONTROLLING_TERMINAL = "/dev/tty"


def _controlling_terminal_number():
    """A number that is not 0 when this process has a controlling terminal and
    0 when it has none, asked of the process itself with POSIX calls: opening
    /dev/tty works only for a process that has one.  It is the device number
    of that node (the same for every process), so a row compares it with 0
    and with nothing else; /proc's tty_nr is Linux's and holds the terminal's
    own number."""
    try:
        fd = os.open(CONTROLLING_TERMINAL, os.O_RDONLY | os.O_NOCTTY)
    except OSError:
        return 0
    try:
        return os.fstat(fd).st_rdev
    finally:
        os.close(fd)


def _record_header(args):
    """The facts a recording stand-in writes about how it was started."""
    size = _stdio_size()
    lines = ["pid %d ppid %d sid %d pgid %d" % (os.getpid(), os.getppid(),
                                                os.getsid(0), os.getpgid(0)),
             "tty_nr %d" % _controlling_terminal_number(),
             "stdin_tty %d" % os.isatty(0),
             "size %s" % ("none" if size is None else "%dx%d" % size),
             "argv %r" % (args,)]
    for name in sorted(os.environ):
        if name in RECORD_SHOWN:
            lines.append("env %s=%s" % (name, os.environ[name]))
        else:
            lines.append("env " + name)
    for path in _display_files(os.environ.get("DISPLAY", "")):
        identity = _file_identity(path)
        if identity is not None:
            lines.append("served %s %d %d" % ((path,) + identity))
    return lines


def _display_files(display):
    """The lock file and the socket of an X display ":<number>"; none for
    another name."""
    if not re.fullmatch(r":\d+", display):
        return []
    return [path % int(display[1:]) for path in SERVER_FILES]


def _file_identity(path):
    """What tells the file at @path from a later one of the same name, or
    None when there is none.  A display number is free again when its server
    ends, and the next server of the machine takes it."""
    try:
        info = os.lstat(path)
    except OSError:
        return None
    return info.st_ino, info.st_mtime_ns


def _standin_record(out_dir, args):
    """A stand-in for the editor binary: write <out_dir>/<pid>.txt (the pid,
    how its terminal is set up, the names of its environment, the value only
    of the display and style ones), note each SIGWINCH in it, and wait to be
    ended.  The file appears whole or not at all."""
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "%d.txt" % os.getpid())

    def note_winch(signum, frame):
        with open(path, "a", encoding="utf-8") as fh:
            fh.write(WINCH_LINE + "\n")
    # Before the record exists: a row that sees it may resize at once.
    signal.signal(signal.SIGWINCH, note_winch)
    with open(path + ".part", "w", encoding="utf-8") as fh:
        fh.write("\n".join(_record_header(args)) + "\n")
    os.replace(path + ".part", path)
    _wait_forever()


def _standin_print_env(names):
    """Print NAME=value for each variable that is set, NAME unset for the
    rest, then end."""
    for name in names:
        if name in os.environ:
            _say("%s=%s" % (name, os.environ[name]))
        else:
            _say(name + " unset")
    sys.exit(0)


# The exit code of the namespace stand-in on a host that refuses an
# unprivileged pid namespace.
NAMESPACE_REFUSED = 3


def _let_go_of_streams():
    """Point the standard streams at /dev/null, so a tool run that reads
    this process's output to its end is not held by a child that outlives
    it."""
    null = os.open(os.devnull, os.O_RDWR)
    for fd in (0, 1, 2):
        os.dup2(null, fd)
    os.close(null)


def _standin_namespace_orphan(pid_file, go):
    """What a sandbox (bwrap --unshare-pid --new-session) leaves when its
    outer process ends first: the first process of a new pid namespace, in a
    session of its own, orphaned.  It writes that process's pid (as pytest
    sees it) to @pid_file and ends; the orphan ends once @go is released."""
    try:
        os.unshare(os.CLONE_NEWUSER | os.CLONE_NEWPID)
    except (AttributeError, OSError):
        sys.exit(NAMESPACE_REFUSED)
    child = os.fork()
    if child == 0:
        os.setsid()
        _let_go_of_streams()
        with open(go, "rb") as fh:
            fh.read(1)
        os._exit(0)
    with open(pid_file + ".part", "w", encoding="utf-8") as fh:
        fh.write("%d\n" % child)
    os.replace(pid_file + ".part", pid_file)
    sys.exit(0)


def _standin_sandbox_editor():
    """An editor with a sandbox under it: the first process of a new pid
    namespace, in a session of its own, that the kernel ends with the editor
    as it ends bubblewrap's.  Says that process's pid."""
    try:
        os.unshare(os.CLONE_NEWUSER | os.CLONE_NEWPID)
    except (AttributeError, OSError):
        sys.exit(NAMESPACE_REFUSED)
    child = os.fork()
    if child == 0:
        os.setsid()
        ctypes.CDLL(None).prctl(gui_owner.PR_SET_PDEATHSIG, signal.SIGKILL, 0, 0, 0)
        _let_go_of_streams()
        _wait_forever()
    _say("%s%d" % (GRANDCHILD_LINE, child))
    _wait_forever()


def _standin_slow_collector(sandbox, ready, go):
    """A process that keeps the kernel from taking a sandbox down.

    It puts a child into the pid namespace of @sandbox and collects it only
    once @go is released.  The kernel ends a namespace's first process only
    when every other one in it has been collected, so until then a killed
    @sandbox is on its way out and still there, as one is whose file system
    waits for a busy disk."""
    for kind, flag in (("user", os.CLONE_NEWUSER), ("pid", os.CLONE_NEWPID)):
        fd = os.open("/proc/%s/ns/%s" % (sandbox, kind), os.O_RDONLY)
        os.setns(fd, flag)
        os.close(fd)
    child = os.fork()
    if child == 0:
        _wait_forever()
    with open(ready, "wb") as pipe:
        pipe.write(b"x")
    _block_until_released(go)
    os.waitpid(child, 0)
    sys.exit(0)


# The word that keeps the apart-child stand-in running after it has started
# its child (an editor); without it the stand-in ends (a tool).
STAY_WORD = "stay"
# The exit status of the stand-in that ends with a status of the row's choice.
CHOSEN_STATUS = 3


def _standin_apart_child(pid_file, go, stay):
    """What a debugger or a detached upkeep process is to its parent: a
    child in a session of its own that outlives the parent and ends once
    @go is released.  Writes the child's pid to @pid_file; ends at once, or
    keeps running when @stay is the stay word (an editor a row then kills)."""
    child = os.fork()
    if child == 0:
        os.setsid()
        _let_go_of_streams()
        _block_until_released(go)
        os._exit(0)
    with open(pid_file + ".part", "w", encoding="utf-8") as fh:
        fh.write("%d\n" % child)
    os.replace(pid_file + ".part", pid_file)
    if stay == STAY_WORD:
        _wait_forever()
    sys.exit(0)


# What the stand-in that makes a Popen before any owner began prints: the
# exit status that Popen read for its child.
POPEN_STATUS_LINE = "popen-status %d"


def _standin_popen_before_begin(out_dir):
    """A process that makes a Popen before any owner of its own began, whose
    child ends in a session of its own; then begins an owner, runs and ends
    a tool through it (a sweep) and prints the status the Popen reads."""
    own = subprocess.Popen([sys.executable, "-c", OWN_STATUS_SCRIPT],
                           start_new_session=True)
    gui_owner.wait_for(lambda: procinfo.run_state(own.pid) == procinfo.ZOMBIE,
                       "the Popen's child to end", READY_S)
    owner = gui_owner.Owner(out_dir)
    owner.begin()
    gui_owner.install(owner)
    try:
        gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
    finally:
        gui_owner.install(None)
        owner.finish()
    print(POPEN_STATUS_LINE % own.wait())
    sys.exit(0)


def _run_standin(argv):
    """Dispatch this file run as a program."""
    if argv[:1] == ["--namespace-orphan"] and len(argv) == 3:
        _standin_namespace_orphan(*argv[1:])
    if argv == ["--sandbox-editor"]:
        _standin_sandbox_editor()
    if argv[:1] == ["--slow-collector"] and len(argv) == 4:
        _standin_slow_collector(*argv[1:])
    if argv[:1] == ["--apart-child"] and len(argv) in (3, 4):
        _standin_apart_child(argv[1], argv[2], "".join(argv[3:]))
    if argv == ["--exits-with-status"]:
        sys.exit(CHOSEN_STATUS)
    if argv[:1] == ["--popen-before-begin"] and len(argv) == 2:
        _standin_popen_before_begin(argv[1])
    if argv[:1] == ["--record"] and len(argv) >= 2:
        _standin_record(argv[1], argv[2:])
    elif argv[:1] == ["--print-env"]:
        _standin_print_env(argv[1:])
    elif argv[:1] == ["--leaker"] and len(argv) in (2, 3):
        _standin_leaker(*argv[1:])
    elif argv[:1] == ["--dump-editor"] and len(argv) == 2:
        _standin_dump_editor(argv[1])
    elif argv[:1] == ["--exits-on-release"] and len(argv) == 5:
        _standin_exits_on_release(int(argv[1]), *argv[2:])
    elif argv[:1] == ["--hands-terminal-on"] and len(argv) == 3:
        _standin_hands_the_terminal_on(*argv[1:])
    elif argv[:1] == ["--ignores-term"] and len(argv) == 2:
        _standin_ignores_term_after_writing(argv[1])
    elif argv == ["--zombie-maker"]:
        _standin_zombie_maker()
    elif argv == ["--exits"]:
        _say("bye")
        sys.exit(0)
    elif argv[:1] == ["--writes-on-term"] and len(argv) == 3:
        _standin_writes_on_term(int(argv[1]), argv[2])
    elif argv[:1] == ["--crasher"] and len(argv) == 2:
        _standin_crasher(argv[1])
    elif argv[:1] == ["--crasher-apart"] and len(argv) == 3:
        _standin_crasher_apart(argv[1], argv[2])
    elif argv[:1] == ["--slow-leaver"] and len(argv) == 2:
        _standin_slow_leaver(argv[1])
    elif argv[:1] == ["--orphan-maker"] and len(argv) == 3:
        _standin_orphan_maker(argv[1], argv[2])
    elif argv[:1] == ["--orphan-in-group"] and len(argv) == 2:
        _standin_orphan_in_group(argv[1])
    elif argv == ["--sleeper"]:
        _wait_forever()
    elif argv == ["--env-names"]:
        _standin_env_names()
    sys.stderr.write("usage: test_gui_owner.py --leaker COMM [FOLDER] "
                     "| --writes-on-term BYTES READY | --zombie-maker "
                     "| --dump-editor FIFO | --ignores-term READY | --exits "
                     "| --exits-on-release BYTES READY BULK_DONE FIFO "
                     "| --hands-terminal-on READY FIFO "
                     "| --crasher COMM "
                     "| --crasher-apart COMM GO | --orphan-maker SEEN GO "
                     "| --orphan-in-group COMM | --namespace-orphan PID_FILE GO "
                     "| --sandbox-editor | --slow-collector PID READY GO "
                     "| --apart-child PID_FILE GO [stay]| --exits-with-status "
                     "| --popen-before-begin OUT_DIR "
                     "| --sleeper | --env-names | --record DIR [ARG...] "
                     "| --print-env NAME...\n")
    sys.exit(2)


# ---------------------------------------------------------------------------
# Helpers for the rows


@pytest.fixture
def owner(tmp_path):
    """An owner of the row's own, begun as a session fixture would, whose
    leak file goes to the row's folder; it must end with nothing left."""
    own = gui_owner.Owner(str(tmp_path / "out"))
    own.begin()
    yield own
    late = own.finish()
    assert not late, "left at the owner's end: %s" % [l.describe() for l in late]


def _fake_x_display(owner, tmp_path):
    """A display name the owner accepts, served by a stand-in it started."""
    server = owner.start_service(STANDIN + ["--sleeper"], "fake X server",
                                 str(tmp_path), str(tmp_path), kind="server")
    return owner.register_x_display(FAKE_X_DISPLAY, server)


PROGRAM_DEADLINE_S = 40.0       # far over what a shell needs to end
PROGRAM_SHORT_WAIT_S = 1.0      # for what never comes


def _start_program(owner, tmp_path, request, lines):
    """A helper program of the shell lines @lines, on the fake display."""
    display = _fake_x_display(owner, tmp_path)
    return gui_owner.Client.start(owner, ["/bin/sh", "-c", lines], display, str(tmp_path), str(tmp_path),
                                  label="the helper", request=request)


# @scenario SC-harness-owner-117
def test_a_wait_for_a_program_that_failed_ends_at_once_with_its_words(owner, tmp_path, request):
    program = _start_program(owner, tmp_path, request, "echo \"No module named 'Xlib'\" >&2; exit 1")
    with pytest.raises(gui_owner.UnexpectedExit) as said:     # at the deadline it would be an OwnerTimeout
        gui_owner.Client.wait_for([program], lambda: False, "the helper to begin", PROGRAM_DEADLINE_S)
    for words in ("the helper to begin", "exited with code 1", "No module named 'Xlib'"):
        assert words in str(said.value), str(said.value)


# @scenario SC-harness-owner-117
def test_a_wait_for_a_program_takes_what_it_did_before_it_failed(owner, tmp_path, request):
    done = tmp_path / "done"
    program = _start_program(owner, tmp_path, request, ": > done; exit 1")
    program.proc.wait(timeout=gui_owner.scaled(READY_S))
    assert gui_owner.Client.wait_for([program], done.exists, "the helper's file", READY_S)


# @scenario SC-harness-owner-117
def test_a_wait_for_a_program_that_never_does_it_tells_how_the_program_stands(owner, tmp_path, request):
    os.mkfifo(tmp_path / "never")                 # nobody writes to it
    program = _start_program(owner, tmp_path, request, "echo waiting; read word < never")
    with pytest.raises(gui_owner.OwnerTimeout) as said:
        gui_owner.Client.wait_for([program], lambda: False, "what never comes", PROGRAM_SHORT_WAIT_S)
    assert "is still running" in str(said.value) and "waiting" in str(said.value), str(said.value)


def _start_standin(owner, tmp_path, request, mode, daemons=None, detached=False,
                   expect_crash=None):
    """Start a stand-in editor through the launcher on the fake display."""
    display = _fake_x_display(owner, tmp_path)
    return gui_owner.Editor.start(owner, sys.executable,
                                  ["-E", "-s", THIS] + mode, "x11", display,
                                  str(tmp_path), str(tmp_path),
                                  label=request.node.nodeid, request=request,
                                  daemons=daemons,
                                  detached_from_terminal=detached,
                                  expect_crash=expect_crash)


def _grandchild_pid(editor):
    """The pid the stand-in's grandchild wrote to the log, or None yet."""
    for line in editor.log_text().splitlines():
        if line.startswith(GRANDCHILD_LINE):
            return int(line[len(GRANDCHILD_LINE):])
    return None


def _wait_grandchild(editor):
    return gui_owner.wait_for(lambda: _grandchild_pid(editor),
                              "the stand-in's grandchild to announce its pid",
                              READY_S, state_fn=editor.log_text)


def _env_lines(editor):
    """The stand-in's environment listing, once it is complete."""
    gui_owner.wait_for(lambda: READY_LINE in editor.log_text().splitlines(),
                       "the stand-in to list its environment", READY_S,
                       state_fn=editor.log_text)
    return editor.log_text().splitlines()


def _ended(pidfd):
    """True when the process behind pidfd has ended."""
    return bool(select.select([pidfd], [], [], 0)[0])


def _end_leftover(pidfd):
    """End and reap a process a failed row left (red run), by its pidfd."""
    try:
        if not _ended(pidfd):
            signal.pidfd_send_signal(pidfd, signal.SIGKILL)
            select.select([pidfd], [], [], gui_owner.scaled(gui_owner.KILL_WAIT_S))
        os.waitid(os.P_PIDFD, pidfd, os.WEXITED)
    except ChildProcessError:
        pass
    finally:
        os.close(pidfd)


def test_a_refused_group_end_is_a_leak_not_a_crash_of_the_sweep(monkeypatch):
    """The process owner refuses the group of a snapshot pid: the sweep says
    so (False) and signals nothing, so the process is reported as a leak."""
    def refuse(pgid, *, why, **_kw):
        raise procinfo.RefusedEnd("%s: refused to end process group %d" % (why, pgid))

    tree = types.SimpleNamespace(label="a row", groups={4243: (4242, 4241)})
    monkeypatch.setattr(procinfo, "end_group", refuse)
    assert gui_owner._sweep_end_group(tree, 4243) is False
    tree.groups[4243] = (None, None)
    assert gui_owner._sweep_end_group(tree, 4243) is True      # no group known: nothing to end


# ---------------------------------------------------------------------------
# The rows


# @scenario SC-harness-owner-01
def test_end_names_and_ends_a_grandchild_left_in_its_own_session(owner, tmp_path, request):
    editor = _start_standin(owner, tmp_path, request, ["--leaker", LEAK_COMM])
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d comm %s" % (grandchild, LEAK_COMM) in str(raised.value)
        assert request.node.nodeid in str(raised.value)
        assert _ended(pidfd), "the grandchild survived its row"
        assert procinfo.run_state(grandchild) == procinfo.GONE
    finally:
        _end_leftover(pidfd)
    leak_file = owner.write_leak_file()
    with open(leak_file, encoding="utf-8") as fh:
        assert "pid %d comm %s" % (grandchild, LEAK_COMM) in fh.read()


# How long the kernel is kept from taking the row's sandbox down: longer than
# the sweep takes to look, shorter than it waits for an end that has begun.
TAKING_DOWN_S = 0.5


# @scenario SC-harness-owner-01
@needs("fact:namespaces")
def test_a_sandbox_the_kernel_is_still_taking_down_is_not_left_behind(
        owner, tmp_path, request, monkeypatch):
    """The editor's end killed its sandbox, and the kernel needs a while to
    take it down: the sweep waits for that end and the row passes.  Seen when
    a sandbox's file system waited for a busy disk: the row said that the
    editor left a process behind, which it had ended."""
    monkeypatch.setattr(gui_owner, "LEFTOVER_GRACE_S", 0)
    go = _GoPipe(tmp_path / "go", request)
    editor = _start_standin(owner, tmp_path, request, ["--sandbox-editor"])
    sandbox = _wait_grandchild(editor)
    ready = _GoPipe(tmp_path / "ready", request)
    holder = owner.launch(STANDIN + ["--slow-collector", str(sandbox), str(ready), str(go)],
                          gui_owner.tool_env(), None, str(tmp_path), "tool",
                          "what keeps the sandbox from being taken down")
    letting = threading.Thread(target=_release_after, args=(editor, go))
    try:
        _block_until_released(str(ready))
        letting.start()
        editor.end()
        assert procinfo.run_state(sandbox) == procinfo.GONE
    finally:
        go.release()
        letting.join()
        try:
            assert holder.proc.wait(gui_owner.scaled(READY_S)) == 0
        finally:
            holder.end()


def _release_after(editor, go):
    """Release @go TAKING_DOWN_S after @editor has ended."""
    gui_owner.wait_for(lambda: procinfo.run_state(editor.pid) in (procinfo.GONE, procinfo.ZOMBIE),
                       "the stand-in editor to end", READY_S)
    gui_owner.hold_for(TAKING_DOWN_S, "the kernel is still taking the sandbox down")
    go.release()


# @scenario SC-harness-owner-02
def test_a_process_the_row_started_itself_is_not_swept(owner, tmp_path, request):
    apart = subprocess.Popen(STANDIN + ["--sleeper"], start_new_session=True)
    alongside = subprocess.Popen(STANDIN + ["--sleeper"])
    forked, let_go = _running_apart_fork()
    pidfd = None
    try:
        editor = _start_standin(owner, tmp_path, request, ["--leaker", LEAK_COMM])
        grandchild = _wait_grandchild(editor)
        pidfd = os.pidfd_open(grandchild)
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d " % grandchild in str(raised.value)
        assert "pid %d " % apart.pid not in str(raised.value)
        assert "pid %d " % alongside.pid not in str(raised.value)
        assert "pid %d " % forked not in str(raised.value)
        assert apart.poll() is None, "the sweep ended a process in its own session"
        assert alongside.poll() is None, "the sweep ended a process in pytest's session"
        assert procinfo.run_state(forked) not in (procinfo.GONE, procinfo.ZOMBIE), \
            "the sweep ended a process the row forked into a session of its own"
    finally:
        for proc in (apart, alongside):
            proc.kill()
            proc.wait()
        os.close(let_go)
        _exit_status_of(forked)
        if pidfd is not None:
            _end_leftover(pidfd)


def _running_apart_fork():
    """A running child the row forked itself into a session of its own, as
    pty.fork makes one, with no Popen to owe it a wait: only its running
    state keeps it from the sweep.  Returns (its pid, the pipe end whose
    close lets it end)."""
    read_end, write_end = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(write_end)
        os.setsid()
        os.read(read_end, 1)
        os._exit(0)
    os.close(read_end)
    gui_owner.wait_for(lambda: gui_owner.session_of(pid) == pid,
                       "the forked child to take a session of its own", READY_S)
    return pid, write_end


# @scenario SC-harness-owner-03
def test_a_declared_daemon_is_ended_without_an_error(owner, tmp_path, request):
    editor = _start_standin(owner, tmp_path, request, ["--leaker", DAEMON_COMM],
                            daemons=[DAEMON_COMM])
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        editor.end()
        assert _ended(pidfd), "the declared daemon was left running"
    finally:
        _end_leftover(pidfd)
    declared = [l for l in owner.leaks if l.pid == grandchild]
    assert declared and declared[0].declared


# @scenario SC-harness-owner-04
def test_an_editor_is_refused_a_display_the_owner_did_not_start(owner, tmp_path, monkeypatch):
    monkeypatch.setenv("DISPLAY", ":77")
    for display in (":77", ":88", FAKE_X_DISPLAY):
        with pytest.raises(gui_owner.OwnerRefused):
            gui_owner.Editor.start(owner, sys.executable, [THIS, "--sleeper"],
                                   "x11", display, str(tmp_path), str(tmp_path))
    real = gui_owner.WaylandDisplay("/run/user/%d" % os.getuid(), "wayland-0",
                                    None, None)
    with pytest.raises(gui_owner.OwnerRefused):
        gui_owner.Editor.start(owner, sys.executable, [THIS, "--sleeper"],
                               "wayland", real, str(tmp_path), str(tmp_path))
    compositor = owner.start_service(STANDIN + ["--sleeper"], "fake compositor",
                                     str(tmp_path), str(tmp_path), kind="compositor")
    with pytest.raises(gui_owner.OwnerRefused):
        owner.register_wayland(str(tmp_path), FAKE_SOCKET, compositor, None)
    assert not owner.ledger.pids() - {compositor.pid}, \
        "a refused start still started something"


# @scenario SC-harness-owner-04
def test_a_row_may_remove_home_only_with_the_password_file_seam(owner, tmp_path):
    """With no HOME the editor asks the password file for the user's home,
    which is the machine's own.  A row that removes HOME is refused unless it
    also names the seam that makes that step answer "none"."""
    # The editor no longer reads XWPE_TEST_FAIL, so that name proves nothing.
    for extra in ({"HOME": None}, {"HOME": None, "XWPE_TEST_FAULT": "restore:1"},
                  {"HOME": None, "XWPE_TEST_FAIL": "no-passwd-home"}):
        with pytest.raises(gui_owner.OwnerRefused) as raised:
            gui_owner._check_extra_displays(owner, extra)
        assert "no-passwd-home" in str(raised.value), str(raised.value)
    gui_owner._check_extra_displays(owner, {"HOME": None, "XWPE_TEST_FAULT": "no-passwd-home:1"})
    gui_owner._check_extra_displays(owner, {"HOME": None,
                                            "XWPE_TEST_FAULT": "restore:1,no-passwd-home:1"})
    with pytest.raises(gui_owner.OwnerRefused):
        gui_owner._check_extra_displays(owner, {"HOME": os.path.expanduser("~")})


# @scenario SC-harness-owner-05
def test_wait_for_names_the_event_and_the_scale(monkeypatch):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1.5")
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        gui_owner.wait_for(lambda: None, "the stand-in event", 0.2,
                           state_fn=lambda: "nothing there")
    assert str(raised.value) == ("waited 0.3 s (scale 1.5) for the stand-in "
                                 "event; last state: nothing there")


# @scenario SC-harness-owner-06
def test_the_editor_gets_the_whitelist_and_the_owners_display(owner, tmp_path, request, monkeypatch):
    monkeypatch.setenv("WAYLAND_DISPLAY", "wayland-0")
    monkeypatch.setenv("XWPE_TEST_MACHINE_ONLY", "1")
    monkeypatch.setenv("LINES", "40")
    editor = _start_standin(owner, tmp_path, request, ["--env-names"])
    lines = _env_lines(editor)
    names = {line[len("env "):] for line in lines if line.startswith("env ")}
    pinned = {"LC_ALL", "LANG", "SHELL", "HOME", "XDG_CONFIG_HOME",
              "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "DISPLAY", "XWPE_BACKEND",
              "XWPE_LIB", "XWPE_FONT_SIZE", "XWPE_LSP_NO_EAGER", "XWPE_X_DUMP",
              "XWPE_KEYS", "XWPE_TEST_SEAMS", "XWPE_TEST_HOME_IS_A_PROJECT"} | set(gui_owner.GO_STAYS_OFFLINE)
    # The interpreter may add its own (LC_CTYPE when it coerces a locale).
    interpreter_own = {"LC_CTYPE"}
    assert names - pinned - interpreter_own - set(gui_owner.PASS_THROUGH) == set()
    assert "DISPLAY=%s" % FAKE_X_DISPLAY in lines
    assert editor.env["XWPE_BACKEND"] == "x11"
    # A new profile is asked which keys it wants and nobody answers in a row.
    assert editor.env["XWPE_KEYS"] == "borland"
    assert not editor.env["XDG_RUNTIME_DIR"].startswith(gui_owner.REAL_SESSION_RUNTIME)
    editor.end()


# @scenario SC-harness-owner-10
def test_a_wayland_editor_gets_the_owners_socket_and_x_display(owner, tmp_path, request):
    x_display = _fake_x_display(owner, tmp_path)
    compositor = owner.start_service(STANDIN + ["--sleeper"], "fake compositor",
                                     str(tmp_path), str(tmp_path), kind="compositor")
    runtime = owner.make_runtime_dir()
    wayland = owner.register_wayland(runtime, FAKE_SOCKET, compositor, x_display)
    editor = gui_owner.Editor.start(owner, sys.executable,
                                    ["-E", "-s", THIS, "--env-names"], "wayland",
                                    wayland, str(tmp_path), str(tmp_path),
                                    label=request.node.nodeid, request=request)
    lines = _env_lines(editor)
    assert "WAYLAND_DISPLAY=%s" % FAKE_SOCKET in lines
    assert "XDG_RUNTIME_DIR=%s" % runtime in lines
    assert "DISPLAY=%s" % FAKE_X_DISPLAY in lines, "a fallback would not land on the owner's display"
    assert "XWPE_BACKEND=wayland" in lines
    assert "env XWPE_WL_DUMP" in lines and "env XWPE_X_DUMP" not in lines
    editor.end()
    owner.finish()
    assert not os.path.exists(runtime), "the owner left its runtime folder"


# @scenario SC-harness-owner-07
def test_the_subreaper_is_set_only_while_an_owner_is_begun():
    # Another suite's session owner may be begun in this same pytest: the
    # flag must then be set, and unset otherwise.  The child process below
    # proves that importing alone sets nothing.
    assert gui_owner.subreaper_set() == (gui_owner.owners_begun() > 0), \
        "the subreaper flag does not follow the owners begun (%d)" \
        % gui_owner.owners_begun()
    report = subprocess.run([sys.executable, "-E", "-s", gui_owner.__file__,
                             "--report-subreaper"], capture_output=True,
                            text=True, timeout=gui_owner.scaled(READY_S))
    assert report.stdout.strip() == "import 0 begin 1 finish 0", report.stderr


# @scenario SC-harness-owner-08
def test_launching_off_the_main_thread_is_refused(owner, tmp_path):
    refused = []

    def launch():
        try:
            owner.start_service(STANDIN + ["--sleeper"], "off-thread",
                                str(tmp_path), str(tmp_path))
        except gui_owner.OwnerRefused as error:
            refused.append(error)

    thread = threading.Thread(target=launch)
    thread.start()
    thread.join()
    assert refused and not owner.ledger.pids()


# @scenario SC-harness-owner-09
def test_load_processes_are_owned_busy_and_ended_by_their_pid(owner, tmp_path, monkeypatch):
    monkeypatch.setenv(gui_owner.LOAD_VAR, "2")
    hogs = owner.start_hogs(gui_owner.load_count(), str(tmp_path), "load")
    assert len(hogs) == 2 and {h.pid for h in hogs} <= owner.ledger.pids()
    for hog in hogs:
        gui_owner.wait_for(lambda: procinfo.cpu_ticks(hog.pid),
                           "a load process to use the CPU", READY_S)
    pidfds = [os.pidfd_open(h.pid) for h in hogs]
    try:
        for hog in hogs:
            hog.end()
        assert all(_ended(fd) for fd in pidfds)
        assert not owner.ledger.pids()
    finally:
        for fd in pidfds:
            os.close(fd)


def _end_own(proc):
    """End and reap a process the row itself started."""
    if proc.poll() is None:
        proc.kill()
    proc.wait()


def _start_env_standin(owner, display, tmp_path, request, extra_env):
    """Start the environment-listing stand-in with the row's own variables."""
    return gui_owner.Editor.start(owner, sys.executable,
                                  ["-E", "-s", THIS, "--env-names"], "x11",
                                  display, str(tmp_path), str(tmp_path),
                                  label=request.node.nodeid, request=request,
                                  extra_env=extra_env)


def _leave_a_tree_behind(owner, tmp_path, request):
    """Start a stand-in that leaks a grandchild and end it, so the owner
    keeps the ended row's tree for its last sweep.  Returns that tree."""
    editor = _start_standin(owner, tmp_path, request, ["--leaker", LEAK_COMM])
    pidfd = os.pidfd_open(_wait_grandchild(editor))
    try:
        with pytest.raises(gui_owner.LeakedProcesses):
            editor.end()
    finally:
        _end_leftover(pidfd)
    return owner._ended_trees[-1]


# @scenario SC-harness-owner-11
def test_a_process_started_during_the_editors_end_is_not_swept(owner, tmp_path, request):
    """A row that starts a helper of its own in a session of its own, while
    its editor is being ended, keeps that helper: the sweep names only what
    the editor left."""
    editor = _start_standin(owner, tmp_path, request, ["--leaker", LEAK_COMM])
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    sibling = subprocess.Popen(STANDIN + ["--sleeper"], start_new_session=True)
    try:
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d " % grandchild in str(raised.value)
        assert "pid %d " % sibling.pid not in str(raised.value)
        assert sibling.poll() is None, "the sweep ended a process the row started"
    finally:
        _end_own(sibling)
        _end_leftover(pidfd)


# @scenario SC-harness-owner-12
def test_a_reused_session_id_does_not_make_a_row_process_a_leftover(owner, tmp_path, request):
    """The kernel may hand a freed session id to a process the row starts
    later.  The owner's last sweep must not take that process for something
    an ended editor left, or the row's own process would be killed and its
    exit status stolen.  The reuse is stood in for by writing the number into
    the ended row's tree."""
    tree = _leave_a_tree_behind(owner, tmp_path, request)
    sibling = subprocess.Popen(STANDIN + ["--sleeper"], start_new_session=True)
    tree.sids.add(sibling.pid)
    try:
        owner.finish()
        assert sibling.poll() is None, "the last sweep ended a process the row started"
    finally:
        _end_own(sibling)


# @scenario SC-harness-owner-13
def test_a_reused_pid_does_not_make_a_row_process_a_leftover(owner, tmp_path, request):
    """Same protection as the session id row, for a process number the ended
    editor's snapshot held: a number alone does not name a process, its
    start time must match too."""
    tree = _leave_a_tree_behind(owner, tmp_path, request)
    sibling = subprocess.Popen(STANDIN + ["--sleeper"])
    tree.pids.add(sibling.pid)
    try:
        owner.finish()
        assert sibling.poll() is None, "the last sweep ended a process the row started"
    finally:
        _end_own(sibling)


# @scenario SC-harness-owner-14
def test_extra_env_cannot_point_an_editor_off_the_owners_displays(owner, tmp_path, request, monkeypatch):
    """A row's own variables are refused when they would lead the editor to
    the machine's session: its DISPLAY, a display the owner did not start, a
    runtime folder the owner did not make, a Wayland socket given as a path.
    A bare socket name stays allowed, for a row that names a missing
    compositor."""
    monkeypatch.setenv("DISPLAY", ":77")
    display = _fake_x_display(owner, tmp_path)
    before = owner.ledger.pids()
    for extra in ({"DISPLAY": ":77"}, {"DISPLAY": ":88"},
                  {"XDG_RUNTIME_DIR": "/run/user/%d" % os.getuid()},
                  {"WAYLAND_DISPLAY": "/run/user/%d/wayland-0" % os.getuid()}):
        try:
            editor = _start_env_standin(owner, display, tmp_path, request, extra)
        except gui_owner.OwnerRefused:
            continue
        lines = _env_lines(editor)
        editor.end()
        pytest.fail("extra_env %r was accepted: %s"
                    % (extra, [l for l in lines if "=" in l]))
    assert owner.ledger.pids() == before, "a refused start still started something"
    editor = _start_env_standin(owner, display, tmp_path, request,
                                {"WAYLAND_DISPLAY": "wl-missing",
                                 "DISPLAY": display.name})
    _env_lines(editor)
    editor.end()


# @scenario SC-harness-owner-15
def test_extra_env_cannot_point_a_service_at_the_machines_session(owner, tmp_path, monkeypatch):
    """A window manager started with the machine's DISPLAY would manage the
    user's own desktop: the service launcher refuses it before it starts."""
    monkeypatch.setenv("DISPLAY", ":77")
    before = owner.ledger.pids()
    with pytest.raises(gui_owner.OwnerRefused):
        service = owner.start_service(STANDIN + ["--env-names"], "wm",
                                      str(tmp_path), str(tmp_path),
                                      extra_env={"DISPLAY": ":77"})
        service.end()
    assert owner.ledger.pids() == before, "a refused start still started something"


# @scenario SC-harness-owner-16
def test_a_wayland_socket_given_as_a_path_is_refused(owner, tmp_path):
    """libwayland connects to a name with a slash as a path and ignores the
    owner's runtime folder, so a socket such as the user's own
    /run/user/<uid>/wayland-0 must not be registered."""
    x_display = _fake_x_display(owner, tmp_path)
    compositor = owner.start_service(STANDIN + ["--sleeper"], "fake compositor",
                                     str(tmp_path), str(tmp_path), kind="compositor")
    runtime = owner.make_runtime_dir()
    with pytest.raises(gui_owner.OwnerRefused):
        owner.register_wayland(runtime, "/run/user/%d/wayland-0" % os.getuid(),
                               compositor, x_display)


class _LibcRefusingDeathSignal:
    """A C library whose prctl refuses PR_SET_PDEATHSIG and passes the rest."""

    def __init__(self, real):
        self.real = real

    def prctl(self, option, *args):
        """Fail the death signal request, as a kernel without it would."""
        if option == gui_owner.PR_SET_PDEATHSIG:
            return -1
        return self.real.prctl(option, *args)


# @scenario SC-harness-owner-17
def test_a_launch_whose_death_signal_is_refused_starts_nothing(owner, tmp_path, monkeypatch):
    """A process that would outlive a killed pytest is never started, and
    the row is told why in the owner's own words, not by a bare error from
    inside the child."""
    children_before = {pid for pid, _ in gui_owner._direct_children_linux(os.getpid())}
    monkeypatch.setattr(gui_owner, "_LIBC",
                        _LibcRefusingDeathSignal(gui_owner._LIBC))
    with pytest.raises(gui_owner.OwnerRefused) as raised:
        owner.start_service(STANDIN + ["--sleeper"], "refused", str(tmp_path),
                            str(tmp_path))
    monkeypatch.undo()
    assert "PR_SET_PDEATHSIG" in str(raised.value)
    assert not owner.ledger.pids(), "a refused start is still in the ledger"
    children = {pid for pid, _ in gui_owner._direct_children_linux(os.getpid())}
    assert children <= children_before, "a refused start left a child behind"


# @scenario SC-harness-owner-61
def test_a_launch_that_cannot_take_its_terminal_says_so(owner, tmp_path):
    """A process asked to have a controlling terminal whose streams are no
    terminal is not started, and the row is told it was the terminal, not
    the death signal; one asked to be detached too is refused before any
    start."""
    with pytest.raises(gui_owner.OwnerRefused) as raised:
        owner.launch(STANDIN + ["--sleeper"], {"PATH": os.environ["PATH"]},
                     str(tmp_path), str(tmp_path), "probe", "no terminal",
                     controlling_tty=True)
    assert "controlling terminal" in str(raised.value)
    assert "PR_SET_PDEATHSIG" not in str(raised.value)
    with pytest.raises(gui_owner.OwnerRefused) as raised:
        owner.launch(STANDIN + ["--sleeper"], {"PATH": os.environ["PATH"]},
                     str(tmp_path), str(tmp_path), "probe", "both",
                     controlling_tty=True, detached_from_terminal=True)
    assert "detached" in str(raised.value)
    assert not owner.ledger.pids(), "a refused start is still in the ledger"


# @scenario SC-harness-owner-18
def test_a_row_cannot_hand_a_process_the_machines_home_or_compositor(owner, tmp_path, request):
    """The editor reads its settings and keys from HOME, and libwayland
    takes WAYLAND_SOCKET as an open connection to a compositor: a row
    giving either from the machine would run on the user's own session."""
    display = _fake_x_display(owner, tmp_path)
    before = owner.ledger.pids()
    real_home = os.path.expanduser("~")
    for extra in ({"HOME": real_home}, {"WAYLAND_SOCKET": "3"}):
        with pytest.raises(gui_owner.OwnerRefused):
            editor = _start_env_standin(owner, display, tmp_path, request, extra)
            editor.end()
    with pytest.raises(gui_owner.OwnerRefused):
        editor = gui_owner.Editor.start(owner, sys.executable,
                                        ["-E", "-s", THIS, "--sleeper"], "x11",
                                        display, str(tmp_path), real_home,
                                        log_dir=str(tmp_path))
        editor.end()
    assert owner.ledger.pids() == before, "a refused start still started something"


# @scenario SC-harness-owner-19
def test_an_editor_that_ended_on_its_own_is_still_swept(owner, tmp_path, request):
    """An editor that crashes leaves its children in its session.  A row
    that saw it end through running() must still have them found, named
    and ended when it ends the editor.  The editor is detached from the
    terminal, so it has a session of its own to leave them in; an editor
    started as a terminal starts it has none, and its children are found
    through the snapshot instead (the rows below)."""
    editor = _start_standin(owner, tmp_path, request, ["--crasher", LEAK_COMM],
                            detached=True)
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        gui_owner.wait_for(lambda: not editor.running(),
                           "the stand-in editor to end on its own", READY_S,
                           state_fn=editor.log_text)
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d comm %s" % (grandchild, LEAK_COMM) in str(raised.value)
        assert _ended(pidfd), "the crashed editor's child survived its row"
    finally:
        _end_leftover(pidfd)


def _start_apart(owner, tmp_path, request):
    """A stand-in editor with a child in a session of its own, and the
    file that makes it end on its own."""
    go = _GoPipe(tmp_path / "go", request)
    editor = _start_standin(owner, tmp_path, request,
                            ["--crasher-apart", LEAK_COMM, str(go)])
    return editor, go, _wait_grandchild(editor)


def _crash(editor, go):
    """Make the stand-in editor end on its own and wait until it has."""
    go.release()
    gui_owner.wait_for(lambda: not editor.running(),
                       "the stand-in editor to end on its own", READY_S,
                       state_fn=editor.log_text)


# @scenario SC-harness-owner-20
def test_a_child_moved_to_its_own_session_is_found_when_the_editor_crashed(
        owner, tmp_path, request):
    """A row notes what its editor has started while the editor runs; when
    the editor then crashes, a child it had moved to a session of its own is
    still found, named and ended."""
    editor, go, grandchild = _start_apart(owner, tmp_path, request)
    pidfd = os.pidfd_open(grandchild)
    try:
        editor.refresh_tree()
        _crash(editor, go)
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d comm %s" % (grandchild, LEAK_COMM) in str(raised.value)
        assert _ended(pidfd), "the crashed editor's child survived its row"
    finally:
        _end_leftover(pidfd)


# @scenario SC-harness-owner-21
def test_a_child_in_its_own_session_is_known_only_from_the_refresh(
        owner, tmp_path, request):
    """The control of the row above: with no refresh before the crash the
    child in a session of its own is unknown to the owner, so the row's
    result comes from the refresh and from nothing else."""
    editor, go, grandchild = _start_apart(owner, tmp_path, request)
    pidfd = os.pidfd_open(grandchild)
    try:
        _crash(editor, go)
        editor.end()
        assert not _ended(pidfd), "the child was found without a refresh"
    finally:
        _end_leftover(pidfd)


def _orphan_zombie(owner, tmp_path, request):
    """An editor stand-in whose orphan B, known to the snapshot, has ended
    and is a zombie of pytest.  Returns (editor, B's pid)."""
    seen, go = _GoPipe(tmp_path / "seen", request), _GoPipe(tmp_path / "go", request)
    display = _fake_x_display(owner, tmp_path)
    editor = gui_owner.Editor.start(
        owner, sys.executable,
        ["-E", "-s", THIS, "--orphan-maker", str(seen), str(go)], "x11",
        display, str(tmp_path), str(tmp_path), label=request.node.nodeid,
        request=request)
    orphan = _wait_grandchild(editor)
    editor.refresh_tree()
    seen.release()
    gui_owner.wait_for(lambda: procinfo.run_state(orphan) is not None
                       and _parent_of(orphan) == os.getpid(),
                       "the orphan to come to pytest", READY_S)
    go.release()
    gui_owner.wait_for(lambda: procinfo.run_state(orphan) == procinfo.ZOMBIE,
                       "the orphan to end", READY_S)
    return editor, orphan


def _parent_of(pid):
    """The parent pid of pid, or None once it is gone."""
    fields = gui_owner._stat_fields(pid)
    if fields is None:
        return None
    return int(fields[gui_owner.STAT_PPID])


# @scenario SC-harness-owner-26
def test_an_orphan_zombie_in_the_snapshot_is_reaped(owner, tmp_path, request):
    editor, orphan = _orphan_zombie(owner, tmp_path, request)
    assert editor.reap_zombies() == [orphan]
    assert procinfo.run_state(orphan) == procinfo.GONE, \
        "the ended orphan is still a zombie"


# @scenario SC-harness-owner-27
def test_a_zombie_outside_the_snapshot_is_left_alone(owner, tmp_path, request):
    editor, orphan = _orphan_zombie(owner, tmp_path, request)
    own = subprocess.Popen(["true"])
    try:
        gui_owner.wait_for(lambda: procinfo.run_state(own.pid) == procinfo.ZOMBIE,
                           "the row's own child to end", READY_S)
        assert editor.reap_zombies() == [orphan]
        assert procinfo.run_state(own.pid) == procinfo.ZOMBIE, \
            "the owner reaped a child the row started itself"
        assert own.wait() == 0, "the row's own child could not be collected"
    finally:
        own.poll()


# @scenario SC-harness-owner-27
@needs("fact:namespaces")
def test_an_ended_sandbox_namespace_process_pytest_adopted_is_reaped(
        owner, tmp_path, request):
    """The first process of a sandbox's pid namespace that outlived the
    sandbox's outer process comes to pytest in a session no snapshot saw.
    Once it has ended, the next end of anything the owner started collects
    it: left alone, every editor row left one more child in the worker, and
    a listing of the worker's children paid for each."""
    orphan = _ended_namespace_orphan(tmp_path, request)
    gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
    assert procinfo.run_state(orphan) == procinfo.GONE, \
        "the ended namespace process is still a zombie child of pytest"


def _ended_namespace_orphan(tmp_path, request):
    """The pid of a sandbox's first process that came to pytest in a session
    of its own and has ended there, after the last end of anything an owner
    started: no sweep of a tree has run since."""
    go = _GoPipe(tmp_path / "go", request)
    pid_file = str(tmp_path / "orphan.pid")
    made = gui_owner.run_tool(STANDIN + ["--namespace-orphan", pid_file, str(go)],
                              READY_S)
    assert made.returncode == 0, made
    with open(pid_file, encoding="utf-8") as fh:
        orphan = int(fh.read())
    gui_owner.wait_for(lambda: _parent_of(orphan) == os.getpid(),
                       "the namespace process to come to pytest", READY_S)
    go.release()
    gui_owner.wait_for(lambda: procinfo.run_state(orphan) == procinfo.ZOMBIE,
                       "the namespace process to end", READY_S)
    return orphan


# @scenario SC-harness-owner-27
@needs("fact:namespaces")
def test_an_adopted_process_that_ended_after_the_last_owned_end_is_collected_at_the_row_end(
        owner, tmp_path, request):
    """A nested run killed outright leaves its servers to pytest after the
    last process an owner started has ended, so no sweep of a tree follows.
    The row's end collects them: left alone, the worker kept them ended until
    it exited, and the session's leak file listed them."""
    orphan = _ended_namespace_orphan(tmp_path, request)
    owner.end_since(owner.ledger.pids())
    assert procinfo.run_state(orphan) == procinfo.GONE, \
        "the row ended and the adopted process is still a zombie child of pytest"


# @scenario SC-harness-owner-27
@needs("fact:namespaces")
def test_an_adopted_process_is_collected_at_the_session_end_with_no_tree_swept(
        owner, tmp_path, request):
    """An owner none of whose processes ever ended has no tree for its last
    sweep; its finish still collects an ended process pytest adopted, so the
    leak file never lists one from outside pytest's session."""
    orphan = _ended_namespace_orphan(tmp_path, request)
    assert owner.finish() == []
    assert procinfo.run_state(orphan) == procinfo.GONE, \
        "the session ended and the adopted process is still a zombie child of pytest"


# The exit status of a row's own child: not 0, so a wait the sweep took
# (subprocess.Popen then reads ECHILD as 0) cannot pass for it.
OWN_CHILD_STATUS = 7
# What a row's own Popen child runs to end with OWN_CHILD_STATUS.
OWN_STATUS_SCRIPT = "raise SystemExit(%d)" % OWN_CHILD_STATUS


def _ended_own_child():
    """A child of pytest that the row made itself and that has ended with
    OWN_CHILD_STATUS, not reaped yet: the wait for it is the row's."""
    pid = os.fork()
    if pid == 0:
        os._exit(OWN_CHILD_STATUS)
    gui_owner.wait_for(lambda: procinfo.run_state(pid) == procinfo.ZOMBIE,
                       "the row's own child to end", READY_S)
    return pid


def _exit_status_of(pid):
    """The exit status of the row's own child @pid, read by its own wait;
    None when someone else took that wait."""
    try:
        _, status = os.waitpid(pid, 0)
    except ChildProcessError:
        return None
    return os.waitstatus_to_exitcode(status)


# @scenario SC-harness-owner-27
def test_the_sweep_leaves_an_ended_child_of_the_row_to_its_popen(owner):
    """A child the row made itself and that has ended is not the sweep's:
    an ended child outside pytest's session that no Popen owes a wait is
    collected, a child in pytest's session is not, so the row (or its
    Popen) still reads its child's exit status."""
    own = _ended_own_child()
    try:
        gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
        assert procinfo.run_state(own) == procinfo.ZOMBIE, \
            "the sweep reaped a child the row started itself"
    finally:
        status = _exit_status_of(own)
    assert status == OWN_CHILD_STATUS, "the row's own child's exit status was lost"


def _apart_child_of(pid_file):
    """The pid the apart-child stand-in wrote to @pid_file, once it has."""
    gui_owner.wait_for(lambda: os.path.exists(pid_file),
                       "the stand-in to name its child", READY_S)
    with open(pid_file, encoding="utf-8") as fh:
        return int(fh.read())


def _ended_in_pytests_care(pid, go):
    """Wait until @pid, a child in a session of its own whose parent has
    ended, has come to pytest, release it and wait until it has ended."""
    gui_owner.wait_for(lambda: _parent_of(pid) == os.getpid(),
                       "the orphan to come to pytest", READY_S)
    go.release()
    gui_owner.wait_for(lambda: procinfo.run_state(pid) == procinfo.ZOMBIE,
                       "the orphan to end", READY_S)


# @scenario SC-harness-owner-95
def test_an_ended_orphan_in_a_session_of_its_own_is_collected_at_the_next_end(
        owner, tmp_path, request):
    """A tool's child that took a session of its own and outlived the tool
    comes to pytest, ends, and nobody owes it a wait: the next end of
    anything the owner started collects it, and reports no leak."""
    go = _GoPipe(tmp_path / "go", request)
    pid_file = str(tmp_path / "orphan.pid")
    made = gui_owner.run_tool(STANDIN + ["--apart-child", pid_file, str(go)],
                              READY_S)
    assert made.returncode == 0, made
    orphan = _apart_child_of(pid_file)
    _ended_in_pytests_care(orphan, go)
    gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
    assert procinfo.run_state(orphan) == procinfo.GONE, \
        "the ended orphan is still a zombie child of pytest"
    assert not owner.leaks, [leak.describe() for leak in owner.leaks]


# @scenario SC-harness-owner-96
def test_a_debugger_left_by_an_editor_the_row_killed_is_collected_when_the_owner_ends_it(
        owner, tmp_path, request):
    """A row that kills its editor by hand, before any snapshot saw the
    debugger in a session of its own, leaves that debugger to pytest; once it
    has ended, the editor's end collects it and raises nothing for it."""
    go = _GoPipe(tmp_path / "go", request)
    pid_file = str(tmp_path / "debugger.pid")
    editor = _start_standin(owner, tmp_path, request,
                            ["--apart-child", pid_file, str(go), STAY_WORD],
                            expect_crash=signal.SIGKILL)
    debugger = _apart_child_of(pid_file)
    os.kill(editor.pid, signal.SIGKILL)
    _ended_in_pytests_care(debugger, go)
    editor.end()
    assert procinfo.run_state(debugger) == procinfo.GONE, \
        "the ended debugger is still a zombie child of pytest"


# @scenario SC-harness-owner-27
def test_the_sweep_leaves_an_ended_own_session_child_of_the_row_to_its_popen(owner):
    """A child the row's own Popen started in a session of its own is owed a
    wait by that Popen, not collected by an end's sweep: its status is
    still there for the row to read."""
    own = subprocess.Popen([sys.executable, "-c", OWN_STATUS_SCRIPT],
                           start_new_session=True)
    try:
        gui_owner.wait_for(lambda: procinfo.run_state(own.pid) == procinfo.ZOMBIE,
                           "the row's own child to end", READY_S)
        gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
        assert procinfo.run_state(own.pid) == procinfo.ZOMBIE, \
            "the sweep reaped a child the row's Popen still owes a wait"
    finally:
        status = own.wait()
    assert status == OWN_CHILD_STATUS, "the row's own child's exit status was lost"


# @scenario SC-harness-owner-27
def test_process_running_leaves_a_popen_child_its_status(owner):
    """Asking whether the row's own child is running does not take its
    exit status: process_running reads False and the Popen still reads 7."""
    own = subprocess.Popen([sys.executable, "-c", OWN_STATUS_SCRIPT],
                           start_new_session=True)
    try:
        gui_owner.wait_for(lambda: procinfo.run_state(own.pid) == procinfo.ZOMBIE,
                           "the row's own child to end", READY_S)
        running = gui_owner.process_running(own.pid, gui_owner.start_ticks(own.pid))
        assert running is False
    finally:
        status = own.wait()
    assert status == OWN_CHILD_STATUS, "process_running took the child's status"


# @scenario SC-harness-owner-27
def test_a_zombie_another_owners_ledger_holds_is_left_to_that_owner(
        owner, tmp_path):
    """Two owners side by side: the row's owner ends a tool and sweeps, and
    the process the second owner started, ended and not yet waited for, keeps
    the status its own end will read."""
    second = gui_owner.Owner(str(tmp_path / "second-out"))
    second.begin()
    try:
        held = second.launch(STANDIN + ["--exits-with-status"],
                             {"PATH": os.environ["PATH"]}, str(tmp_path),
                             str(tmp_path), "service", "the second owner's",
                             detached_from_terminal=True)
        held.expect_exit(CHOSEN_STATUS)
        gui_owner.wait_for(lambda: procinfo.run_state(held.pid) == procinfo.ZOMBIE,
                           "the second owner's process to end", READY_S)
        gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
        assert procinfo.run_state(held.pid) == procinfo.ZOMBIE, \
            "the sweep of one owner reaped what another owner's ledger holds"
        assert held.proc.wait() == CHOSEN_STATUS
    finally:
        assert not second.finish()


# @scenario SC-harness-owner-97
def test_the_owners_end_names_an_ended_child_nobody_collected(tmp_path):
    """The owner's end lists, in the leak file, each ended child of pytest
    that is still not collected, with its command name and the session it
    is in: a note for the row that forked and never waited, not an error."""
    own = gui_owner.Owner(str(tmp_path / "out"))
    own.begin()
    child = os.fork()
    if child == 0:
        os._exit(OWN_CHILD_STATUS)
    try:
        gui_owner.wait_for(lambda: procinfo.run_state(child) == procinfo.ZOMBIE,
                           "the row's own child to end", READY_S)
        assert own.finish() == []
        path = own.write_leak_file()
        with open(path, encoding="utf-8") as fh:
            lines = [line for line in fh.read().splitlines()
                     if "pid %d " % child in line]
    finally:
        status = _exit_status_of(child)
    assert len(lines) == 1, lines
    assert gui_owner.command_name(os.getpid()) in lines[0], lines
    assert "pytest's session" in lines[0], lines
    assert status == OWN_CHILD_STATUS, "the end of the owner took the row's status"


def _children_by_full_scan(ppid):
    """The direct children of @ppid by reading the stat of every process,
    the way the sweep once did."""
    found = set()
    for entry in os.listdir(gui_owner.PROC_ROOT):
        fields = gui_owner._stat_fields(int(entry)) if entry.isdigit() else None
        if fields is not None and int(fields[gui_owner.STAT_PPID]) == ppid:
            found.add(int(entry))
    return found


def _start_sleepers_from_a_thread(count):
    """Start @count sleeping children from a thread of pytest other than the
    main one, as a row that starts a tool from a helper thread does.  The
    kernel lists each such child under the thread that started it, and moves
    it to another thread only when that thread ends: so the thread stays
    until @leave is set.  Returns (the Popens, the thread, @leave)."""
    started = []
    leave = threading.Event()
    made = threading.Event()

    def start():
        for _ in range(count):
            started.append(subprocess.Popen([sys.executable, "-E", "-s", THIS,
                                             "--sleeper"]))
        made.set()
        leave.wait()

    worker = threading.Thread(target=start)
    worker.start()
    made.wait()
    return started, worker, leave


# @scenario SC-harness-owner-98
def test_the_direct_children_from_the_kernels_lists_match_a_full_scan():
    """The sweep reads pytest's children from the kernel's children lists, of
    every thread: fifty ended children and three live ones started from a
    second thread are the same set a scan of all of /proc gives."""
    ended = []
    for _ in range(50):
        pid = os.fork()
        if pid == 0:
            os._exit(0)
        ended.append(pid)
    live, worker, leave = _start_sleepers_from_a_thread(3)
    try:
        gui_owner.wait_for(
            lambda: all(procinfo.run_state(pid) == procinfo.ZOMBIE
                        for pid in ended), "the fifty children to end", READY_S)
        listed = {pid for pid, _ in gui_owner._direct_children_linux(os.getpid())}
        assert listed == _children_by_full_scan(os.getpid())
        assert {proc.pid for proc in live} <= listed
        assert set(ended) <= listed
    finally:
        leave.set()
        worker.join()
        for proc in live:
            proc.kill()
            proc.wait()
        for pid in ended:
            _exit_status_of(pid)


# @scenario SC-harness-owner-99
def test_the_direct_children_fall_back_to_a_full_scan_without_the_kernels_lists(
        monkeypatch):
    """A kernel without the children lists (no CONFIG_PROC_CHILDREN): the
    sweep still finds the same children, by the scan, and raises nothing."""
    def refuse(_ppid):
        raise FileNotFoundError(errno.ENOENT, "no children list")

    live = subprocess.Popen([sys.executable, "-E", "-s", THIS, "--sleeper"])
    try:
        monkeypatch.setattr(gui_owner, "_read_children_lists", refuse)
        listed = {pid for pid, _ in gui_owner._direct_children_linux(os.getpid())}
        assert listed == _children_by_full_scan(os.getpid())
        assert live.pid in listed
    finally:
        live.kill()
        live.wait()


# @scenario SC-harness-owner-103
def test_a_child_whose_thread_ends_during_the_read_is_still_listed(monkeypatch):
    """A thread of pytest that started a child ends while the sweep reads
    the children lists, after the main thread's list was read: the kernel
    moves the child to the main thread, and the read still lists it."""
    live, worker, leave = _start_sleepers_from_a_thread(1)
    task_dir = os.path.join(gui_owner.PROC_ROOT, str(os.getpid()), "task")
    main_list = os.path.join(task_dir, str(os.getpid()), "children")
    opened = []

    def open_ending_the_thread_after_the_main_list(path, *args, **kwargs):
        if path.startswith(task_dir) and worker.is_alive() \
                and opened and opened[-1] == main_list:
            leave.set()
            worker.join()
        opened.append(path)
        return open(path, *args, **kwargs)

    try:
        monkeypatch.setattr(gui_owner, "open",
                            open_ending_the_thread_after_the_main_list,
                            raising=False)
        listed = {pid for pid, _ in gui_owner._direct_children_linux(os.getpid())}
        monkeypatch.undo()
        assert opened[0] == main_list, opened
        assert not worker.is_alive(), "the thread did not end during the read"
        assert live[0].pid in listed, \
            "a child whose thread ended during the read was not listed"
    finally:
        leave.set()
        worker.join()
        for proc in live:
            proc.kill()
            proc.wait()


class _PopenHeldOnceItsChildExists(subprocess.Popen):
    """A Popen whose start stops, once its child exists and before the start
    returns, until @hold is set: the moment a sweep on another thread can
    meet a child whose Popen has not yet been recorded.  The child's pid is
    put in @seen as soon as there is one."""

    def __init__(self, argv, seen, hold, **how):
        self._seen = seen
        self._hold = hold
        super().__init__(argv, **how)

    def _execute_child(self, *args):
        super()._execute_child(*args)
        self._seen.put(self.pid)
        self._hold.wait()


# @scenario SC-harness-owner-100
def test_a_popen_still_starting_on_another_thread_keeps_its_childs_status(owner):
    """A thread's Popen has made its child, which ended at once in a session
    of its own, but the Popen has not returned yet; a sweep on the main
    thread then must leave that child to it, so the Popen still reads 7."""
    seen = queue.Queue()
    hold = threading.Event()
    made = []

    def start():
        made.append(_PopenHeldOnceItsChildExists(
            [sys.executable, "-c", OWN_STATUS_SCRIPT], seen, hold,
            start_new_session=True))

    starter = threading.Thread(target=start)
    starter.start()
    try:
        pid = seen.get(timeout=READY_S)
        gui_owner.wait_for(lambda: procinfo.run_state(pid) == procinfo.ZOMBIE,
                           "the thread's child to end", READY_S)
        gui_owner.run_tool(STANDIN + ["--exits"], READY_S, check=True)
        assert procinfo.run_state(pid) == procinfo.ZOMBIE, \
            "the sweep reaped a child whose Popen was still starting"
    finally:
        hold.set()
        starter.join()
    assert made[0].wait() == OWN_CHILD_STATUS, "the thread's Popen lost its status"


# @scenario SC-harness-owner-101
def test_a_popen_made_before_any_owner_began_keeps_its_childs_status(owner, tmp_path):
    """A Popen a process made before it began any owner is owed its child's
    wait like any other: a process that makes one, then begins an owner and
    ends a tool through it (a sweep), still reads 7."""
    done = gui_owner.run_tool(STANDIN + ["--popen-before-begin",
                                         str(tmp_path / "inner-out")],
                              READY_S * 3)
    assert done.returncode == 0, done
    assert (POPEN_STATUS_LINE % OWN_CHILD_STATUS) in done.stdout.decode(), done


# @scenario SC-harness-owner-102
def test_the_owners_end_off_linux_lists_no_uncollected_child(tmp_path, monkeypatch):
    """Where there is no /proc (macOS, the BSDs) the owner's end has no
    children lists to read: it lists nothing and raises nothing."""
    monkeypatch.setattr(gui_owner, "IS_LINUX", False)
    monkeypatch.setattr(gui_owner, "PROC_ROOT", str(tmp_path / "no-proc"))
    own = gui_owner.Owner(str(tmp_path / "out"))
    own.begin()
    assert own.finish() == []
    assert own.uncollected_notes == []


# @scenario SC-harness-owner-31
def test_a_child_still_on_its_way_out_when_the_editor_ends_is_no_leak(
        owner, tmp_path, request):
    """A debugger the editor told to stop may need a moment after the
    editor is gone; only what is still running after the grace is a leak."""
    editor = _start_standin(owner, tmp_path, request, ["--slow-leaver", LEAK_COMM])
    grandchild = _wait_grandchild(editor)
    editor.refresh_tree()
    editor.end()
    assert procinfo.run_state(grandchild) == procinfo.GONE
    assert not [l for l in owner.leaks if l.pid == grandchild]


# @scenario SC-harness-owner-32
def test_an_orphan_left_in_the_editors_group_is_found(owner, tmp_path, request):
    """An editor started as a terminal starts it shares pytest's session, so
    a program it orphaned before any snapshot saw it is found by the
    editor's own group: named, ended, and the row errors."""
    editor = _start_standin(owner, tmp_path, request,
                            ["--orphan-in-group", LEAK_COMM])
    orphan = _wait_grandchild(editor)
    gui_owner.wait_for(lambda: _parent_of(orphan) == os.getpid(),
                       "the orphan to come to pytest", READY_S)
    pidfd = os.pidfd_open(orphan)
    try:
        editor.refresh_tree()
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d comm %s" % (orphan, LEAK_COMM) in str(raised.value)
        assert _ended(pidfd), "the orphan in the editor's group survived its row"
    finally:
        _end_leftover(pidfd)


# @scenario SC-harness-owner-28
def test_an_editor_is_not_a_session_leader_unless_detached(owner, tmp_path, request):
    """A terminal starts an editor without a session of its own; a desktop
    launcher does.  The default is the first, the option the second."""
    attached = _start_standin(owner, tmp_path, request, ["--sleeper"])
    detached = _start_standin(owner, tmp_path, request, ["--sleeper"],
                              detached=True)
    assert gui_owner.session_of(attached.pid) != attached.pid
    assert gui_owner.session_of(attached.pid) == os.getsid(0)
    assert gui_owner.session_of(detached.pid) == detached.pid


# A bare DISPLAY: not inside quotes (an environment variable's name) and not
# the start of a longer name.
BARE_DISPLAY = re.compile(r"(?<![\"\w])DISPLAY(?![\"\w])")
CONFTESTS = ("x11", "wayland")


# @scenario SC-harness-owner-23
def test_no_x11_module_reads_a_display_constant_and_both_conftests_have_the_accessor():
    """The X server picks its display number, so a module asks for it when
    it needs it, by the one accessor both suites share, and imports no
    constant."""
    found = []
    for suite in CONFTESTS:
        folder = os.path.join(gui_owner.HERE, suite)
        for name in sorted(os.listdir(folder)):
            if not name.endswith(".py"):
                continue
            with open(os.path.join(folder, name), encoding="utf-8") as fh:
                for number, line in enumerate(fh, 1):
                    if BARE_DISPLAY.search(line):
                        found.append("tests/%s/%s:%d: %s"
                                     % (suite, name, number, line.strip()))
    assert not found, "a constant display is still read:\n  " + "\n  ".join(found)
    for suite in CONFTESTS:
        path = os.path.join(gui_owner.HERE, suite, "conftest.py")
        with open(path, encoding="utf-8") as fh:
            assert "def display_name():" in fh.read(), \
                "tests/%s/conftest.py has no display_name()" % suite


# ---------------------------------------------------------------------------
# What a test may start, and what an editor is given (the process owner)

SUITES = ["x11", "wayland"]

CANARY_VALUES = {"DISPLAY": ":99", "WAYLAND_DISPLAY": "wayland-9",
                 "DBUS_SESSION_BUS_ADDRESS": "unix:path=/nonexistent/bus",
                 "XAUTHORITY": "/nonexistent/Xauthority",
                 "SSH_AUTH_SOCK": "/nonexistent/agent",
                 "TPAS_FAKE_API_KEY": "canary-value"}
# The names a graphical editor, or one on a terminal, may be given: the
# owner's own, what it passes through, and what the interpreter or the shell
# of the stand-in's launcher adds by itself.
EDITOR_PINNED = {"LC_ALL", "LANG", "SHELL", "HOME", "XDG_CONFIG_HOME",
                 "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "XWPE_LIB",
                 "XWPE_LSP_NO_EAGER", "XWPE_KEYS", "TERM", "XWPE_TEST_SEAMS",
                 "XWPE_TEST_HOME_IS_A_PROJECT"} | set(gui_owner.GO_STAYS_OFFLINE)
LAUNCHER_OWN = {"LC_CTYPE", "PWD", "OLDPWD", "SHLVL", "_"} | set(
    gui_owner.TRACE_PASS_THROUGH)
INNER_START_S = 90.0
INNER_END_S = 120.0
SETTLE_S = 8.0
SERVER_FILES = ("/tmp/.X%d-lock", "/tmp/.X11-unix/X%d")
INNER_ROW = "test_block_marking.py"
# The probe rows of tests/x11/test_session_hooks_probe.py: they write what
# the nested session's hooks did to the file this variable names, and skip
# themselves when it is not set.
PROBE_ROW = "test_session_hooks_probe.py"
PROBE_RECORD_VAR = "INNER_PROBE_RECORD"
PROBE_HOOKS = "test_the_session_hooks_ran"
PROBE_ENGINE = "test_a_denied_program_ends_the_row_in_an_error"
REPO_ROOT = os.path.dirname(gui_owner.HERE)


def _write_launcher(folder, record_dir):
    """An executable the suites take for the editor binary: it records how
    it was started in record_dir and waits to be ended."""
    path = os.path.join(str(folder), "standin-editor")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("#!/bin/sh\nexec %s -E -s %s --record %s \"$@\"\n" % (
            shlex.quote(sys.executable), shlex.quote(THIS),
            shlex.quote(str(record_dir))))
    os.chmod(path, 0o755)
    return path


def _parse_record(text):
    """The facts one recording stand-in wrote, as a dict."""
    rec = {"names": set(), "values": {}, "winch": 0, "served": {}}
    for line in text.splitlines():
        words = line.split()
        if line.startswith("pid "):
            rec.update(pid=int(words[1]), ppid=int(words[3]),
                       sid=int(words[5]), pgid=int(words[7]))
        elif line.startswith("tty_nr "):
            rec["tty_nr"] = int(words[1])
        elif line.startswith("stdin_tty "):
            rec["stdin_tty"] = int(words[1])
        elif line.startswith("size "):
            rec["size"] = words[1]
        elif line.startswith("served "):
            rec["served"][words[1]] = (int(words[2]), int(words[3]))
        elif line.startswith("env "):
            name, equals, value = line[len("env "):].partition("=")
            rec["names"].add(name)
            if equals:
                rec["values"][name] = value
        elif line == WINCH_LINE:
            rec["winch"] += 1
    return rec


def _read_record(record_dir):
    """The first record in record_dir, or None while there is none."""
    try:
        names = sorted(n for n in os.listdir(str(record_dir)) if n.endswith(".txt"))
    except OSError:
        return None
    if not names:
        return None
    with open(os.path.join(str(record_dir), names[0]), encoding="utf-8") as fh:
        return _parse_record(fh.read())


def _wait_record(record_dir):
    """Wait for the stand-in's record and return it parsed."""
    return gui_owner.wait_for(lambda: _read_record(record_dir),
                              "the recording stand-in to start", READY_S)


def _under(folder, cwd):
    """True when cwd is folder or inside it."""
    return cwd is not None and (cwd == folder or cwd.startswith(folder + os.sep))


def _processes_under(folder):
    """(pid, command name) of every process whose working directory is
    under folder: what a run started there and left.  Only stat and cwd
    are read."""
    found = []
    for entry in os.listdir(gui_owner.PROC_ROOT):
        if entry.isdigit() and int(entry) != os.getpid() \
                and _under(folder, gui_owner.working_dir(int(entry))):
            found.append((int(entry), gui_owner.command_name(int(entry))))
    return found


def _kill_by_pid(pid, folder):
    """SIGKILL pid through a pidfd, after its working directory was seen
    under folder again, so a pid the kernel reused is never touched."""
    try:
        pidfd = os.pidfd_open(pid)
    except OSError:
        return
    try:
        if _under(folder, gui_owner.working_dir(pid)):
            signal.pidfd_send_signal(pidfd, signal.SIGKILL)
            select.select([pidfd], [], [], gui_owner.scaled(gui_owner.KILL_WAIT_S))
    except ProcessLookupError:
        pass
    finally:
        os.close(pidfd)


def _running(pid):
    """True while the editor the stand-in recorded is still there."""
    return gui_owner.process_running(pid)


class _InnerRun:
    """One pytest of its own, started by a row, running one graphical row of
    a suite against the recording stand-in, with the caller's session and
    some keys in its environment.  The row ends what a red run leaves by the
    pids it finds, so a red run of the row itself leaves nothing."""

    def __init__(self, root, suite, row=INNER_ROW, probe=None):
        self.suite = suite
        self.work = os.path.join(str(root), "work")
        self.records = os.path.join(str(root), "records")
        # The inner session's TMPDIR: its root (and with a path this long its
        # short root in /tmp) belongs to the inner pid, which end() sweeps.
        self.tmpdir = os.path.join(str(root), "tmp")
        for folder in (self.work, self.records, self.tmpdir,
                       os.path.join(str(root), "home")):
            os.makedirs(folder)
        self.exit_code = None
        env = {"PATH": os.environ.get("PATH", ""),
               "HOME": os.path.join(str(root), "home"), "TERM": "xterm",
               "TMPDIR": self.tmpdir,
               "XWPE_BIN": _write_launcher(root, self.records)}
        env["WPE_BIN"] = env["XWPE_BIN"]
        env.update(CANARY_VALUES)
        self.probe_record = os.path.join(str(root), "probe.json")
        if probe is not None:
            env[PROBE_RECORD_VAR] = self.probe_record
        self.log = os.path.join(str(root), "inner.log")
        # --rootdir: started from a folder outside the repository, pytest
        # would take the suite's own folder as its root and never load
        # tests/conftest.py, which holds the row's begin, the owner's session
        # fixture, the row clock and the engine guard's verdict.
        argv = [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider",
                "--rootdir", REPO_ROOT,
                "--basetemp", os.path.join(self.work, "base"), "-x",
                os.path.join(gui_owner.HERE, suite, row)]
        if probe is not None:
            argv += ["-k", probe]
        with open(self.log, "wb") as log:
            self.proc = subprocess.Popen(argv, cwd=self.work, env=env,
                                         stdin=subprocess.DEVNULL, stdout=log,
                                         stderr=subprocess.STDOUT,
                                         start_new_session=True)

    def text(self):
        """The end of what the inner pytest printed, for a failure message."""
        with open(self.log, encoding="utf-8", errors="replace") as fh:
            return "exit %s:\n%s" % (self.proc.poll(), fh.read()[-1500:])

    def wait_record(self):
        """The stand-in's record, once it exists; fails if the run ended
        without starting one."""
        return gui_owner.wait_for(
            lambda: _read_record(self.records) or self.proc.poll() is not None,
            "the inner run to start its editor", INNER_START_S,
            state_fn=self.text) and _read_record(self.records)

    def wait_exit(self):
        """Wait for the inner pytest to end, and note how."""
        try:
            self.exit_code = self.proc.wait(timeout=gui_owner.scaled(INNER_END_S))
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.exit_code = self.proc.wait()
        return self.exit_code

    def settle(self, editor_pid):
        """What is left SETTLE_S (scaled) after the inner pytest ended: the
        editor still running, other processes it started and left, and the
        X server files of its display."""
        def state():
            return {"editor_alive": _running(editor_pid),
                    "leftovers": [p for p in _processes_under(self.work)
                                  if p[0] != editor_pid],
                    "server_files": self.server_files()}

        def settled():
            now = state()
            return not now["editor_alive"] and not now["leftovers"] \
                and not now["server_files"]
        try:
            gui_owner.wait_for(settled, "the run's processes and display to be gone",
                               SETTLE_S)
        except gui_owner.OwnerTimeout:
            pass
        return state()

    def server_files(self):
        """The lock file and socket of the run's own display server that still
        exist: the very files the editor saw, not those of another session's
        server that has taken the display number since."""
        served = (_read_record(self.records) or {}).get("served", {})
        return [path for path, identity in served.items()
                if _file_identity(path) == identity]

    def end(self):
        """End what the run left: the inner pytest, then every process still
        under its folder, each by its pid, then the files its servers left on
        a hard kill, then the roots of the inner pid in its TMPDIR and in the
        short folder (a sweep narrowed to that pid: the lock decides, and the
        sweep touches no other session's root)."""
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=gui_owner.scaled(INNER_END_S))
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        for pid, _ in _processes_under(self.work):
            _kill_by_pid(pid, self.work)
        for path in self.server_files():
            os.unlink(path)
        for parent in (self.tmpdir, harness_tmp.SHORT_PARENT):
            harness_tmp.sweep(parent, maker_pid=self.proc.pid)


class _InnerRuns:
    """The plain failing run of each suite, made once for the rows that
    only read what it left."""

    def __init__(self, root):
        self.root = root
        self.runs = {}

    def get(self, suite):
        """The finished run of suite (its editor never showed a window), with
        what was left after it."""
        if suite not in self.runs:
            run = _InnerRun(self.root / suite, suite)
            self.runs[suite] = run
            run.record = run.wait_record()
            run.wait_exit()
            run.after = run.settle(run.record["pid"]) if run.record else None
        return self.runs[suite]

    def end(self):
        """End everything the runs left."""
        for run in self.runs.values():
            run.end()


@pytest.fixture(scope="module")
def inner_runs(tmp_path_factory):
    """The failing runs of the graphical suites, for the rows below."""
    runs = _InnerRuns(tmp_path_factory.mktemp("inner"))
    yield runs
    runs.end()


class _ProbeRuns:
    """The finished nested runs of the probe rows, one per suite and row,
    made once for the rows that read what they wrote."""

    def __init__(self, root):
        self.root = root
        self.runs = {}

    def get(self, suite, probe):
        """The run of the probe row @probe in @suite, ended, with its facts
        (the record it wrote, None when it wrote none)."""
        key = (suite, probe)
        if key not in self.runs:
            run = _InnerRun(self.root / ("%s-%s" % key), suite, PROBE_ROW, probe)
            run.wait_exit()
            run.facts = None
            if os.path.exists(run.probe_record):
                with open(run.probe_record, encoding="utf-8") as handle:
                    run.facts = json.load(handle)
            self.runs[key] = run
        return self.runs[key]

    def end(self):
        """End everything the runs left."""
        for run in self.runs.values():
            run.end()


@pytest.fixture(scope="module")
def probe_runs(tmp_path_factory):
    """The nested probe runs, for the session-hook rows below."""
    runs = _ProbeRuns(tmp_path_factory.mktemp("probe"))
    yield runs
    runs.end()


def _hook_facts(probe_runs, suite):
    """What the nested session's hooks did, or a failure naming the run."""
    run = probe_runs.get(suite, PROBE_HOOKS)
    assert run.facts, "the probe row wrote nothing: " + run.text()
    # The row's id is repo-relative only when --rootdir is the repository:
    # without it pytest takes another folder as the root, in every layout.
    assert run.facts["node"].startswith("tests/%s/" % suite), run.facts["node"]
    return run.facts


# @scenario SC-harness-tmp-P2C
@pytest.mark.parametrize("suite", SUITES)
def test_a_nested_session_begins_the_row_in_the_owner(suite, probe_runs):
    """Started from outside the repository the nested session still runs the
    row's begin: the owner knows which row runs."""
    facts = _hook_facts(probe_runs, suite)
    assert facts["row_node"] == facts["node"], facts


# @scenario SC-harness-tmp-P2C
@pytest.mark.parametrize("suite", SUITES)
def test_a_nested_session_has_the_owners_session_fixture(suite, probe_runs):
    facts = _hook_facts(probe_runs, suite)
    assert facts["process_owner_fixture"], facts


# @scenario SC-harness-tmp-P2C
@pytest.mark.parametrize("suite", SUITES)
def test_a_nested_session_runs_the_row_under_its_clock(suite, probe_runs):
    """The row clock is armed with the row's own id and a budget."""
    facts = _hook_facts(probe_runs, suite)
    assert facts["clock_armed"] and facts["clock_row"] == facts["node"], facts
    assert facts["clock_budget_s"] > 0, facts


# @scenario SC-harness-tmp-P2C
@pytest.mark.parametrize("suite", SUITES)
def test_a_nested_session_notes_its_basetemp(suite, probe_runs):
    facts = _hook_facts(probe_runs, suite)
    assert facts["noted_basetemp"] == facts["basetemp"], facts


# @scenario SC-harness-tmp-P2C
@pytest.mark.parametrize("suite", SUITES)
def test_a_denied_program_fails_the_row_of_a_nested_session(suite, probe_runs):
    """The engine guard's verdict reaches the nested row: the row ends in an
    error that names EngineReached, so the outer run sees a failure."""
    _hook_facts(probe_runs, suite)      # the session is the repository's
    run = probe_runs.get(suite, PROBE_ENGINE)
    assert run.exit_code != 0 and "EngineReached" in run.text(), run.text()


def _signalled_run(tmp_path, request, suite, sig):
    """A run of suite, sent sig once its editor has started, the folders of
    the editor it held then (path to "is there"), and what it left after it
    was gone."""
    run = _InnerRun(tmp_path, suite)
    request.addfinalizer(run.end)
    run.record = run.wait_record()
    assert run.record, "the editor never started: " + run.text()
    run.held = {run.record["values"][name]:
                os.path.isdir(run.record["values"][name])
                for name in ("TMPDIR", "XDG_RUNTIME_DIR")}
    run.proc.send_signal(sig)
    run.wait_exit()
    run.after = run.settle(run.record["pid"])
    return run


def _describe_after(run):
    """What the run left, for a failure message."""
    return "editor %d %s, other processes %s, server files %s; inner run %s" % (
        run.record["pid"], "STILL RUNNING" if run.after["editor_alive"] else "gone",
        run.after["leftovers"], run.after["server_files"], run.text())


# @scenario SC-harness-owner-33
@pytest.mark.parametrize("suite", SUITES)
def test_a_graphical_row_that_fails_before_yield_leaves_no_editor(suite, inner_runs):
    """A row whose fixture fails before its first yield (the window never
    appears) must still have its editor ended."""
    run = inner_runs.get(suite)
    assert run.record, "the editor never started: " + run.text()
    assert run.exit_code != 0, "the inner row did not fail: " + run.text()
    assert not run.after["editor_alive"], \
        "the editor outlived its failed row: " + _describe_after(run)


# @scenario SC-harness-owner-34
@pytest.mark.parametrize("suite", SUITES)
def test_a_gui_editor_never_sees_the_callers_display(suite, inner_runs):
    """The caller's display and session variables, and a key in its
    environment, do not reach the editor; the display it has is the run's
    own."""
    rec = inner_runs.get(suite).record
    assert rec, "the editor never started: " + inner_runs.get(suite).text()
    names, values = rec["names"], rec["values"]
    assert values.get("DISPLAY") != CANARY_VALUES["DISPLAY"], \
        "the editor was given the caller's DISPLAY"
    assert values.get("WAYLAND_DISPLAY") != CANARY_VALUES["WAYLAND_DISPLAY"], \
        "the editor was given the caller's WAYLAND_DISPLAY"
    carried = sorted(set(CANARY_VALUES) - {"DISPLAY", "WAYLAND_DISPLAY"} & names)
    assert not carried, "the machine's variables reached the editor: %s" % carried


# @scenario SC-harness-owner-35
@pytest.mark.parametrize("suite", SUITES)
def test_a_killed_run_leaves_no_server_and_no_editor(suite, tmp_path, request):
    """A pytest that is killed outright takes its display server, its
    compositor and its editor along, and the display files with them."""
    run = _signalled_run(tmp_path, request, suite, signal.SIGKILL)
    assert not run.after["editor_alive"] and not run.after["leftovers"] \
        and not run.after["server_files"], _describe_after(run)
    assert run.exit_code == -signal.SIGKILL, \
        "the run had ended before the kill: " + _describe_after(run)
    values = run.record["values"]
    display_files = _display_files(values.get("DISPLAY", ""))
    # Its socket only: a server that chooses its number itself makes no lock.
    assert display_files and display_files[-1] in run.record["served"], \
        "the live server was without the socket of its display: %s" % run.record
    tmpdir, runtime = values["TMPDIR"], values["XDG_RUNTIME_DIR"]
    assert run.held == {tmpdir: True, runtime: True}, \
        "the live run was without a folder of its editor: %s; %s" % (
            run.held, _describe_after(run))
    # A kill removes no folder.  Only the TMPDIR can show it: it lies in this
    # row's own folder.  The runtime folder lies in /tmp, where any session
    # that starts sweeps the roots of the dead, so from the kill on it may be
    # gone before this row looks.
    assert os.path.isdir(tmpdir), \
        "a killed run removed its editor's TMPDIR itself: " + _describe_after(run)
    run.end()
    assert not os.path.exists(tmpdir), \
        "the editor's TMPDIR outlived the run: " + _describe_after(run)
    assert not os.path.exists(runtime), \
        "the compositor's runtime folder outlived the run: " + _describe_after(run)


# @scenario SC-harness-owner-36
@pytest.mark.parametrize("suite", SUITES)
def test_an_interrupted_run_leaves_no_editor(suite, tmp_path, request):
    """An interrupt that lands while the fixture waits for the window ends
    the editor the fixture had started."""
    run = _signalled_run(tmp_path, request, suite, signal.SIGINT)
    assert not run.after["editor_alive"] and not run.after["leftovers"], \
        _describe_after(run)


def _scan(folder, pattern, skip=()):
    """The lines of the .py files under folder that match pattern, as
    "path:line: text"; folders in skip are not entered."""
    found = []
    for root, dirs, files in os.walk(folder):
        dirs[:] = [d for d in dirs if d not in skip and not d.startswith(".")]
        for name in sorted(files):
            if not name.endswith(".py") or os.path.join(root, name) == THIS:
                continue
            with open(os.path.join(root, name), encoding="utf-8") as fh:
                for number, line in enumerate(fh, 1):
                    if pattern.search(line):
                        found.append("%s:%d: %s" % (os.path.relpath(
                            os.path.join(root, name), gui_owner.HERE), number,
                            line.strip()))
    return found


WL_DISPLAY_VARIABLE = re.compile(r"XWPE_TEST_WL_DISPLAY")


# @scenario SC-harness-owner-37
@pytest.mark.parametrize("suite", SUITES)
def test_a_fixed_display_number_is_not_used(suite):
    """No suite reads a constant display number, and none takes one from the
    environment: the X server picks its own."""
    found = _scan(os.path.join(gui_owner.HERE, suite), BARE_DISPLAY)
    if suite == "wayland":
        found += _scan(gui_owner.HERE, WL_DISPLAY_VARIABLE, ("harness",))
    assert not found, "a fixed display is still used:\n  " + "\n  ".join(found)


@pytest.fixture
def current_owner(owner):
    """The row's owner as the process's current one, for the module-level
    helpers (tool_env, run_tool), put back afterwards."""
    previous = gui_owner._CURRENT
    gui_owner.install(owner)
    yield owner
    gui_owner.install(previous)


def _pty_for_a_session(request):
    """A pty whose slave side the row closes itself right after the start, as
    a session does, so that only the editor (and what it starts) holds it;
    only the master is closed with the row."""
    master, slave = pty.openpty()
    request.addfinalizer(lambda: _close_quietly(master))
    return master, slave


def _pty_pair(request):
    """A pty whose master the row reads or sizes; both ends are closed with
    the row."""
    master, slave = pty.openpty()
    request.addfinalizer(lambda: _close_quietly(master))
    request.addfinalizer(lambda: _close_quietly(slave))
    return master, slave


def _close_quietly(fd):
    """Close fd; closing it twice is not an error."""
    try:
        os.close(fd)
    except OSError:
        pass


def _start_terminal_standin(owner, tmp_path, request, **kwargs):
    """Start the recording stand-in as a terminal editor; return the owned
    process, the pty master and the parsed record."""
    master, slave = _pty_pair(request)
    records = tmp_path / "records"
    home = tmp_path / "home"
    home.mkdir()
    owned = gui_owner.Terminal.start(
        owner, _write_launcher(tmp_path, records), [], str(tmp_path), str(home),
        master, slave, label=request.node.nodeid, request=request, **kwargs)
    return owned, master, _wait_record(records)


# @scenario SC-harness-owner-38
def test_a_terminal_editor_gets_only_the_allow_list(owner, tmp_path, request, monkeypatch):
    for name, value in CANARY_VALUES.items():
        monkeypatch.setenv(name, value)
    monkeypatch.setenv("LINES", "40")
    monkeypatch.setenv("COLUMNS", "100")
    owned, master, rec = _start_terminal_standin(owner, tmp_path, request)
    allowed = EDITOR_PINNED | LAUNCHER_OWN | set(gui_owner.PASS_THROUGH)
    assert rec["names"] - allowed == set(), \
        "names outside the allow-list: %s" % sorted(rec["names"] - allowed)
    assert not rec["names"] & {"DISPLAY", "WAYLAND_DISPLAY", "LINES", "COLUMNS"}
    assert rec["values"]["TERM"] == gui_owner.TERM_NAME
    assert rec["values"]["XWPE_KEYS"] == "borland"
    assert not os.path.exists(tmp_path / "home" / gui_owner.INHERITED_FILE)


# @scenario SC-harness-owner-39
def test_a_terminal_editor_has_the_pty_as_its_size_and_controlling_terminal(
        owner, tmp_path, request):
    """The pty gets its size before the start, the editor leads a session of
    its own with the pty as its controlling terminal, and a size set later
    reaches it as SIGWINCH."""
    owned, master, rec = _start_terminal_standin(owner, tmp_path, request,
                                                 size=(100, 40))
    assert rec["size"] == "100x40"
    assert rec["sid"] == rec["pid"] and rec["tty_nr"] != 0
    gui_owner.set_pty_size(master, 90, 25)
    gui_owner.wait_for(lambda: _read_record(tmp_path / "records")["winch"],
                       "the editor to see the new size", READY_S)


# @scenario SC-harness-owner-40
def test_a_terminal_editor_whose_input_is_a_pipe_still_has_its_terminal(
        owner, tmp_path, request):
    """A row that feeds the editor a pipe keeps the pty for the screen: the
    terminal is then taken from stdout."""
    reader, writer = os.pipe()
    request.addfinalizer(lambda: _close_quietly(writer))
    try:
        owned, master, rec = _start_terminal_standin(owner, tmp_path, request,
                                                     stdin_fd=reader)
    finally:
        os.close(reader)
    assert rec["stdin_tty"] == 0 and rec["tty_nr"] != 0 and rec["size"] == "80x30"


# @scenario SC-harness-owner-41
def test_a_row_env_reaches_the_editor_under_the_rows_own_extra_env(
        owner, tmp_path, request):
    """A fixture's variables (a debugger interface) reach every editor of
    the row, the row's own extra_env wins over them, and they are gone
    when the row ends."""
    owner.row_env(request)["XWPE_GDB_INTERFACE"] = "mi"
    owned, master, rec = _start_terminal_standin(owner, tmp_path, request)
    assert rec["values"]["XWPE_GDB_INTERFACE"] == "mi"
    other = tmp_path / "second"
    other.mkdir()
    owned, master, rec = _start_terminal_standin(
        owner, other, request, extra_env={"XWPE_GDB_INTERFACE": "cli"})
    assert rec["values"]["XWPE_GDB_INTERFACE"] == "cli"


MACHINE_TMPDIR = "/machines/own/tmp"
EDITOR_TMP_PART = os.sep + gui_owner.EDITOR_TMP_DIR + os.sep


def _editor_tmpdirs(owner, tmp_path, request, monkeypatch):
    """The TMPDIR of a terminal editor, of a second one and of a graphical
    one, while the machine's own TMPDIR is set to MACHINE_TMPDIR."""
    monkeypatch.setenv("TMPDIR", MACHINE_TMPDIR)
    first, _master, rec_first = _start_terminal_standin(owner, tmp_path, request)
    other = tmp_path / "second"
    other.mkdir()
    second, _master, rec_second = _start_terminal_standin(owner, other, request)
    records = tmp_path / "graphical"
    _start_standin(owner, tmp_path / "gfx", request, ["--record", str(records)])
    return (rec_first["values"]["TMPDIR"], rec_second["values"]["TMPDIR"],
            _wait_record(records)["values"]["TMPDIR"])


# @scenario SC-run-folder-21
def test_an_editor_gets_a_TMPDIR_of_its_own(owner, tmp_path, request,
                                            monkeypatch):
    """No editor gets the machine's TMPDIR: each gets a folder of its own
    below the owner's base, so what it makes there never lies in /tmp."""
    (tmp_path / "gfx").mkdir()
    first, second, graphical = _editor_tmpdirs(owner, tmp_path, request,
                                               monkeypatch)
    assert MACHINE_TMPDIR not in (first, second, graphical)
    for value in (first, second, graphical):
        assert EDITOR_TMP_PART in value, value
        assert os.path.isdir(value)
    assert len({first, second, graphical}) == 3, "two editors share a TMPDIR"


# @scenario SC-run-folder-21
def test_the_machines_TMPDIR_still_reaches_a_tool_and_a_row_may_name_its_own(
        owner, tmp_path, monkeypatch):
    monkeypatch.setenv("TMPDIR", MACHINE_TMPDIR)
    home = tmp_path / "home"
    home.mkdir()
    before = owner.ledger.pids()
    tool = gui_owner.run_tool(STANDIN + ["--print-env", "TMPDIR"], READY_S)
    assert tool.stdout.decode().split("\n")[0] == "TMPDIR=" + MACHINE_TMPDIR
    own = gui_owner.Terminal.run(
        owner, sys.executable, ["-E", "-s", THIS, "--print-env", "TMPDIR"],
        READY_S, extra_env={"TMPDIR": "/the/rows/own"}, home=str(home))
    assert own.stdout.decode().split("\n")[0] == "TMPDIR=/the/rows/own"
    run = gui_owner.Terminal.run(
        owner, sys.executable, ["-E", "-s", THIS, "--print-env", "TMPDIR"],
        READY_S, home=str(home))
    value = run.stdout.decode().split("\n")[0]
    assert value.startswith("TMPDIR=") and EDITOR_TMP_PART in value
    edtmp = value[len("TMPDIR="):]
    assert os.path.isdir(edtmp), "the run's TMPDIR went before the row's process sweep"
    owner.end_since(before)
    assert not os.path.exists(edtmp), "a finished run left its TMPDIR after the row's end"


class _EndedEditor:
    """What the owner asks of an editor it has seen end."""

    def __init__(self, abrupt=False, crash=None, early=None, cut_short=False):
        self.ended = True
        self.abrupt = abrupt
        self.cut_short = cut_short
        self.crash_declared = crash
        self.early_returncode = early
        self.final_returncode = early

    def describe(self):
        return "a stand-in editor"


def _leave_a_run_folder(owner, tmp_path, editor):
    """Note a TMPDIR of @editor that holds a run folder, as an editor that
    ended and left its folder would."""
    edtmp = tmp_path / "edtmp-left"
    (edtmp / "xwpe_AbCdEf").mkdir(parents=True)
    owner.note_editor_tmp(editor, str(edtmp))
    return edtmp


# @scenario SC-run-folder-35
def test_an_editor_that_ended_and_left_its_run_folder_fails_the_row(owner, tmp_path):
    edtmp = _leave_a_run_folder(owner, tmp_path, _EndedEditor())
    with pytest.raises(gui_owner.LeakedFolder, match="xwpe_AbCdEf"):
        owner._remove_editor_tmps()
    assert not edtmp.exists(), "the leftover was not removed"
    owner.run_folder_notes.clear()


# @scenario SC-run-folder-35
def test_an_editor_the_row_killed_is_excused_but_a_sigterm_end_is_judged(owner, tmp_path):
    import signal
    _leave_a_run_folder(owner, tmp_path, _EndedEditor(early=-signal.SIGKILL))
    owner._remove_editor_tmps()
    other = tmp_path / "second"
    other.mkdir()
    _leave_a_run_folder(owner, other, _EndedEditor(early=-signal.SIGTERM))
    with pytest.raises(gui_owner.LeakedFolder):
        owner._remove_editor_tmps()
    owner.run_folder_notes.clear()


# @scenario SC-run-folder-35
def test_a_killed_or_crashed_editor_is_not_failed_for_its_run_folder(owner, tmp_path):
    _leave_a_run_folder(owner, tmp_path, _EndedEditor(abrupt=True))
    owner._remove_editor_tmps()
    other = tmp_path / "second"
    other.mkdir()
    _leave_a_run_folder(owner, other, _EndedEditor(crash=11))
    owner._remove_editor_tmps()
    third = tmp_path / "third"
    third.mkdir()
    _leave_a_run_folder(owner, third, _EndedEditor(cut_short=True))    # a tool of the row ended it in mid work
    owner._remove_editor_tmps()
    assert not owner.run_folder_notes


# @scenario SC-run-folder-31
def test_removing_a_tmpdir_unlinks_a_link_to_a_folder_and_never_follows_it(tmp_path):
    """An editor's TMPDIR holds overlay copies and tool output, where a link
    to a folder is normal: it is unlinked, what it leads to is left alone."""
    kept = tmp_path / "kept"
    kept.mkdir()
    (kept / "file").write_text("x")
    tmpdir = tmp_path / "edtmp"
    (tmpdir / "xwpe_AbCdEf" / "inner").mkdir(parents=True)
    os.symlink(str(kept), str(tmpdir / "xwpe_AbCdEf" / "inner" / "to-folder"))
    os.symlink(str(kept), str(tmpdir / "top-link"))
    gui_owner._remove_tree_forced(str(tmpdir))
    assert not os.path.lexists(str(tmpdir))
    assert (kept / "file").read_text() == "x"
    os.symlink(str(kept), str(tmp_path / "whole-link"))
    gui_owner._remove_tree_forced(str(tmp_path / "whole-link"))
    assert not os.path.lexists(str(tmp_path / "whole-link"))
    assert (kept / "file").read_text() == "x"


# @scenario SC-run-folder-31
def test_giving_owner_bits_never_changes_the_mode_of_what_a_link_leads_to(tmp_path):
    """A link at the top or inside a tree to a folder of someone else's, with
    a mode the harness must not change, leaves that folder's mode alone."""
    kept = tmp_path / "kept"
    kept.mkdir()
    kept.chmod(0o500)
    tree = tmp_path / "tree"
    tree.mkdir()
    os.symlink(str(kept), str(tree / "inside"))
    os.symlink(str(kept), str(tmp_path / "top"))
    try:
        gui_owner._give_owner_bits(str(tmp_path / "top"))
        gui_owner._give_owner_bits(str(tree))
        assert stat.S_IMODE(kept.stat().st_mode) == 0o500
        gui_owner._remove_tree_forced(str(tmp_path / "top"))
        gui_owner._remove_tree_forced(str(tree))
        assert stat.S_IMODE(kept.stat().st_mode) == 0o500
    finally:
        kept.chmod(0o700)


class _EndRemovals:
    """The removals of a session's end, one of which fails."""

    def __init__(self):
        self.called = []

    def _remove_editor_tmps(self, everything=False):
        self.called.append("editor tmps")
        raise OSError("a folder that cannot be removed")

    def _remove_group(self):
        self.called.append("group")


# @scenario SC-run-folder-32
def test_one_failed_removal_at_the_sessions_end_does_not_stop_the_others():
    ends = _EndRemovals()
    error = gui_owner.Owner._remove_everything_made(ends)
    assert ends.called == ["editor tmps", "group"]
    assert isinstance(error, OSError)


class _FakeRow:
    """What the owner takes from a pytest request: its id and finalizers."""

    class node:
        nodeid = "tests/test_fake.py::row"

    def __init__(self):
        self.finalizers = []

    def addfinalizer(self, function):
        """Record a finalizer, as pytest does."""
        self.finalizers.append(function)


# @scenario SC-harness-owner-42
def test_the_row_env_is_cleared_when_the_row_ends(owner):
    row = _FakeRow()
    owner.row_env(row)["XWPE_UI_TRACE"] = "/x"
    assert owner.merged_env({"A": "1"}) == {"XWPE_UI_TRACE": "/x", "A": "1"}
    for function in row.finalizers:
        function()
    assert owner.merged_env(None) == {}


# @scenario SC-harness-owner-43
def test_a_row_can_inherit_one_more_variable_and_only_its_name_is_recorded(
        owner, tmp_path, monkeypatch):
    monkeypatch.setenv("TPAS_KEY", "s3cret-value")
    home = tmp_path / "home"
    home.mkdir()
    done = gui_owner.Terminal.run(
        owner, sys.executable, ["-E", "-s", THIS, "--print-env", "TPAS_KEY",
                                "TPAS_UNSET", "DISPLAY"], READY_S,
        inherit=("TPAS_KEY", "TPAS_UNSET"), home=str(home))
    assert done.stdout.decode().split("\n")[:3] == [
        "TPAS_KEY=s3cret-value", "TPAS_UNSET unset", "DISPLAY unset"]
    with open(home / gui_owner.INHERITED_FILE, encoding="utf-8") as fh:
        recorded = fh.read()
    assert recorded.split() == ["TPAS_KEY"] and "s3cret" not in recorded


# @scenario SC-harness-owner-44
def test_a_row_cannot_inherit_the_machines_session_or_home(current_owner):
    for name in gui_owner.NEVER_INHERITED + gui_owner.NEVER_PASSED:
        with pytest.raises(gui_owner.OwnerRefused):
            gui_owner.tool_env(inherit=(name,))
        with pytest.raises(gui_owner.OwnerRefused):
            gui_owner.run_tool(STANDIN + ["--sleeper"], READY_S, inherit=(name,))
    assert not current_owner.ledger.pids(), "a refused run still started something"


# @scenario SC-harness-owner-45
def test_tool_env_is_built_from_the_allow_list_with_the_owners_home(
        current_owner, tmp_path, monkeypatch):
    monkeypatch.setenv("DISPLAY", ":77")
    for name, value in CANARY_VALUES.items():
        monkeypatch.setenv(name, value)
    env = gui_owner.tool_env()
    assert set(env) - set(gui_owner.PASS_THROUGH) <= {
        "LC_ALL", "LANG", "SHELL", "HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME", "GOPROXY", "GOTOOLCHAIN"}
    assert (env["GOPROXY"], env["GOTOOLCHAIN"]) == ("off", "local"), "a tool's go may fetch"
    assert env["HOME"] == current_owner.tool_home()
    assert os.path.realpath(env["HOME"]) != os.path.realpath(os.path.expanduser("~"))
    display = _fake_x_display(current_owner, tmp_path)
    assert gui_owner.tool_env(display)["DISPLAY"] == FAKE_X_DISPLAY
    for extra in ({"HOME": os.path.expanduser("~")}, {"DISPLAY": ":77"},
                  {"WAYLAND_SOCKET": "3"}):
        with pytest.raises(gui_owner.OwnerRefused):
            gui_owner.tool_env(extra_env=extra)
    with pytest.raises(gui_owner.OwnerRefused):
        gui_owner.tool_env(":77")


# @scenario SC-harness-owner-46
def test_run_tool_returns_the_output_and_takes_a_home_and_extra_variables(
        current_owner, tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    done = gui_owner.run_tool(STANDIN + ["--print-env", "HOME", "TPAS_X"],
                              READY_S, home=str(home),
                              extra_env={"TPAS_X": "1"})
    assert done.returncode == 0
    assert done.stdout.decode().split("\n")[:2] == ["HOME=%s" % home, "TPAS_X=1"]
    assert not current_owner.ledger.pids(), "an ended tool is still on the ledger"


# @scenario SC-harness-owner-47
def test_run_tool_ends_a_tool_that_outlives_its_deadline_and_names_it(current_owner):
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        gui_owner.run_tool(STANDIN + ["--sleeper"], 0.5)
    # The owner stretches the deadline by the wait scale and says so.
    assert "python" in str(raised.value)
    assert "%.1f s" % gui_owner.scaled(0.5) in str(raised.value)
    assert not current_owner.ledger.pids(), "the late tool is still running"


# @scenario SC-harness-owner-48
def test_run_tool_check_raises_on_a_failing_tool(current_owner):
    with pytest.raises(subprocess.CalledProcessError) as raised:
        gui_owner.run_tool(STANDIN + ["--no-such-mode"], READY_S, check=True)
    assert raised.value.returncode == 2 and b"usage" in raised.value.stderr


# @scenario SC-harness-owner-49
def test_run_nested_passes_the_harness_variables_and_nothing_of_the_session(
        current_owner, monkeypatch):
    monkeypatch.setenv("XWPE_BIN", "/the/editor")
    monkeypatch.setenv("XWPE_TEST_OS", "somewhere")
    monkeypatch.setenv("DISPLAY", ":77")
    done = gui_owner.run_nested(
        STANDIN + ["--print-env", "XWPE_BIN", "XWPE_TEST_OS", "DISPLAY"], READY_S)
    assert done.stdout.decode().split("\n")[:3] == [
        "XWPE_BIN=/the/editor", "XWPE_TEST_OS=somewhere", "DISPLAY unset"]


# @scenario SC-harness-owner-50
def test_process_running_says_ended_for_a_zombie_and_a_reused_pid(tmp_path):
    live = subprocess.Popen(STANDIN + ["--sleeper"])
    done = subprocess.Popen(["true"])
    try:
        started = gui_owner.start_ticks(live.pid)
        assert gui_owner.process_running(live.pid)
        assert gui_owner.process_running(live.pid, started)
        assert not gui_owner.process_running(live.pid, started + 1), \
            "a pid with another start time was taken for the same process"
        gui_owner.wait_for(lambda: procinfo.run_state(done.pid) == procinfo.ZOMBIE,
                           "the short process to end", READY_S)
        assert not gui_owner.process_running(done.pid), "a zombie counts as running"
        assert procinfo.run_state(done.pid) == procinfo.ZOMBIE, \
            "a zombie was reaped though the caller did not name its start time"
        assert done.wait() == 0, "the row's own child lost its exit status"
    finally:
        live.kill()
        live.wait()
        done.wait()
    assert not gui_owner.process_running(live.pid)


# @scenario SC-harness-owner-51
def test_process_running_reaps_an_adopted_orphan_by_its_pid_and_start_time(
        owner, tmp_path, request):
    editor, orphan = _orphan_zombie(owner, tmp_path, request)
    started = editor.tree.started[orphan]
    own = subprocess.Popen(["true"])
    try:
        gui_owner.wait_for(lambda: procinfo.run_state(own.pid) == procinfo.ZOMBIE,
                           "the row's own child to end", READY_S)
        assert not gui_owner.process_running(orphan)
        assert procinfo.run_state(orphan) == procinfo.ZOMBIE
        assert not gui_owner.process_running(orphan, started)
        assert procinfo.run_state(orphan) == procinfo.GONE
        assert procinfo.run_state(own.pid) == procinfo.ZOMBIE, \
            "another child of pytest was reaped"
    finally:
        own.wait()


# @scenario SC-harness-owner-52
def test_a_host_without_pidfd_gets_a_poll_watch_and_the_same_sweep(
        owner, tmp_path, request, monkeypatch):
    """A container may filter pidfd_open: no row errors with an OSError, the
    owner watches by the process table, and a leftover is found, named and
    ended as with a pidfd."""
    def refused(pid, flags=0):
        raise OSError(errno.ENOSYS, "pidfd_open filtered")
    grandchild = None
    try:
        with monkeypatch.context() as filtered:
            filtered.setattr(os, "pidfd_open", refused)
            assert isinstance(gui_owner.watch_process(os.getpid()),
                              gui_owner._PollWatch)
            editor = _start_standin(owner, tmp_path, request,
                                    ["--leaker", LEAK_COMM])
            assert isinstance(editor.watch, gui_owner._PollWatch)
            grandchild = _wait_grandchild(editor)
            with pytest.raises(gui_owner.LeakedProcesses) as raised:
                editor.end()
            assert "pid %d comm %s" % (grandchild, LEAK_COMM) in str(raised.value)
        assert procinfo.run_state(grandchild) == procinfo.GONE, \
            "the grandchild survived its row"
        assert not editor.running()
    finally:
        if grandchild is not None and procinfo.run_state(grandchild) != procinfo.GONE:
            _end_leftover(os.pidfd_open(grandchild))


# @scenario SC-harness-owner-53
def test_a_pidfd_error_that_is_not_unavailability_is_still_an_error(monkeypatch):
    def gone(pid, flags=0):
        raise OSError(errno.ESRCH, "no such process")
    monkeypatch.setattr(os, "pidfd_open", gone)
    with pytest.raises(OSError):
        gui_owner.watch_process(os.getpid())


# @scenario SC-harness-owner-54
def test_current_is_the_installed_owner_and_a_script_gets_one_of_its_own(owner):
    previous = gui_owner._CURRENT
    try:
        gui_owner.install(owner)
        assert gui_owner.current() is owner
    finally:
        gui_owner.install(previous)
    report = subprocess.run([sys.executable, "-E", "-s", gui_owner.__file__,
                             "--report-current"], capture_output=True,
                            text=True, timeout=gui_owner.scaled(READY_S))
    assert report.stdout.strip() == "current begun 1 same 1", report.stderr


# @scenario SC-harness-owner-62
def test_process_running_does_not_reap_a_process_the_owner_started(
        owner, tmp_path, request):
    previous = gui_owner._CURRENT
    gui_owner.install(owner)
    try:
        owned = owner.start_service(
            [sys.executable, "-E", "-s", "-c", "raise SystemExit(3)"],
            "exits 3", str(tmp_path), str(tmp_path), request=request)
        started = gui_owner.start_ticks(owned.pid)
        gui_owner.wait_for(
            lambda: procinfo.run_state(owned.pid) == procinfo.ZOMBIE,
            "the owned process to end", READY_S)
        assert not gui_owner.process_running(owned.pid, started)
        assert procinfo.run_state(owned.pid) == procinfo.ZOMBIE, \
            "the owner's own child was reaped by process_running"
        assert owned.proc.wait() == 3, "the owned process lost its exit status"
    finally:
        gui_owner.install(previous)


# @scenario SC-harness-owner-55
def test_running_and_entries_since_name_what_a_row_started_and_end_since_ends_it(
        owner, tmp_path, request):
    before = owner.ledger.pids()
    first = _start_standin(owner, tmp_path, request, ["--sleeper"])
    second = _start_standin(owner, tmp_path, request, ["--sleeper"])
    assert {o.pid for o in owner.entries_since(before)} >= {first.pid, second.pid}
    assert {first.pid, second.pid} <= {o.pid for o in owner.running("xwpe")}
    owner.end_since(before)
    assert not first.running() and not second.running()
    assert not owner.entries_since(before)


# @scenario SC-harness-owner-56
def test_end_since_errors_the_row_naming_what_a_process_left(owner, tmp_path, request):
    before = owner.ledger.pids()
    editor = _start_standin(owner, tmp_path, request, ["--leaker", LEAK_COMM])
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            owner.end_since(before)
        assert "pid %d comm %s" % (grandchild, LEAK_COMM) in str(raised.value)
        assert _ended(pidfd)
    finally:
        _end_leftover(pidfd)


# @scenario SC-harness-owner-57
def test_the_root_fixtures_are_installed_for_every_row():
    """The owner's session and row fixtures in tests/conftest.py are autouse,
    so every row, terminal or graphical, runs under the one owner and the
    subreaper, and a row that started an editor in its body has it ended."""
    with open(os.path.join(gui_owner.HERE, "conftest.py"), encoding="utf-8") as fh:
        text = fh.read()
    for name in ("process_owner", "end_row_processes"):
        assert re.search(r"@pytest\.fixture\([^)]*autouse=True[^)]*\)\s*def %s\("
                         % name, text), "%s is not an autouse fixture" % name


# @scenario SC-harness-owner-63
def test_a_row_that_asks_for_no_owner_runs_under_the_session_owner():
    """With no fixture of its own, a row finds the session's owner current
    and begun: pytest is the child subreaper, which the sweep relies on."""
    assert gui_owner.subreaper_set(), "pytest is not the child subreaper"
    assert gui_owner.current().is_begun()


# @scenario SC-harness-owner-58
@needs("Xvfb", "weston", "xdotool")
def test_the_owner_starts_an_x_server_and_a_compositor_it_registers(
        current_owner, tmp_path, request):
    """The starters both graphical suites use: Xvfb on a number of its own,
    weston on it in a runtime folder the owner made, both registered and
    ended with the row."""
    display = gui_owner.start_x_server(current_owner, request, str(tmp_path))
    assert re.fullmatch(r":\d+", display.name)
    assert current_owner.x_display(display.name) is display
    # It stays up when its last client leaves, so it keeps the typed layout.
    assert display.typed_layout is True
    done = gui_owner.run_tool(["xdotool", "getdisplaygeometry"], READY_S,
                              display=display)
    assert done.stdout.split() == [b"1024", b"768"]
    wayland = gui_owner.start_compositor(current_owner, request, display,
                                         str(tmp_path), 640, 480)
    assert os.path.exists(wayland.socket_path())
    assert wayland.runtime_dir in current_owner.runtime_dirs()
    assert current_owner.wayland_display(wayland) is wayland
    env = gui_owner.tool_env(wayland)
    assert env["WAYLAND_DISPLAY"] == wayland.socket
    assert env["DISPLAY"] == display.name


# A stand-in for the Xvfb of XQuartz: it writes its words to a log and tells
# whoever asks with -displayfd that it serves the display 0, whatever it was
# given and whatever else is running; it then waits to be ended.
ZERO_XVFB = """#!%(python)s
import os
import signal
import sys

with open(%(log)r, "a") as fh:
    fh.write(" ".join(sys.argv[1:]) + "\\n")
if "-displayfd" in sys.argv:
    os.write(int(sys.argv[sys.argv.index("-displayfd") + 1]), b"0\\n")
signal.pause()
"""


def plant_zero_xvfb(monkeypatch, tmp_path):
    """Put the stand-in first on PATH; return the file its words go to."""
    folder = tmp_path / "bin"
    folder.mkdir()
    log = tmp_path / "xvfb-words.log"
    stand_in = folder / "Xvfb"
    stand_in.write_text(ZERO_XVFB % {"python": sys.executable, "log": str(log)})
    stand_in.chmod(0o755)
    monkeypatch.setenv("PATH", "%s:%s" % (folder, os.environ["PATH"]))
    return log


# @scenario SC-harness-owner-91
def test_two_servers_that_each_answer_display_zero_get_numbers_of_their_own(
        current_owner, tmp_path, request, monkeypatch):
    """XQuartz's Xvfb answers ":0" to -displayfd for every server, and the end
    of the second removed the socket of the first.  With the owner giving the
    numbers, each server is started on a number the owner chose and the name
    it answers is not believed."""
    log = plant_zero_xvfb(monkeypatch, tmp_path)
    monkeypatch.setenv(gui_owner.X_NUMBERED_VARIABLE, "1")
    first = gui_owner.start_x_server(current_owner, request, str(tmp_path), noreset=False)
    second = gui_owner.start_x_server(current_owner, request, str(tmp_path), noreset=False)
    assert first.name != ":0" and second.name != ":0"
    assert first.name != second.name
    asked = [line.split()[0] for line in log.read_text().splitlines()]
    assert asked == [first.name, second.name]
    assert current_owner.x_display(first.name) is first
    assert current_owner.x_display(second.name) is second


# @scenario SC-harness-owner-91
def test_a_host_whose_xvfb_picks_its_number_is_asked_for_it(
        current_owner, tmp_path, request, monkeypatch):
    """Where the numbers are not the owner's (Linux), the server is not given
    one: it names its own on the pipe, as before."""
    log = plant_zero_xvfb(monkeypatch, tmp_path)
    monkeypatch.delenv(gui_owner.X_NUMBERED_VARIABLE, raising=False)
    monkeypatch.setattr(gui_owner.sys, "platform", "linux")
    display = gui_owner.start_x_server(current_owner, request, str(tmp_path), noreset=False)
    assert display.name == ":0"
    assert log.read_text().split()[0] == "-displayfd"


# @scenario SC-harness-owner-91
def test_macos_gives_the_numbers_whatever_a_row_says(monkeypatch):
    monkeypatch.delenv(gui_owner.X_NUMBERED_VARIABLE, raising=False)
    monkeypatch.setattr(gui_owner.sys, "platform", "darwin")
    assert gui_owner.x_servers_are_numbered()
    monkeypatch.setattr(gui_owner.sys, "platform", "linux")
    assert not gui_owner.x_servers_are_numbered()
    monkeypatch.setenv(gui_owner.X_NUMBERED_VARIABLE, "1")
    assert gui_owner.x_servers_are_numbered()


# @scenario SC-harness-owner-91
def test_a_number_with_a_socket_a_lock_or_an_owner_is_not_free(monkeypatch, tmp_path):
    sockets = tmp_path / "sockets"
    sockets.mkdir()
    monkeypatch.setattr(gui_owner, "X_SOCKET_DIR", str(sockets))
    monkeypatch.setattr(gui_owner.os, "getpid", lambda: gui_owner.X_NUMBER_SPAN)
    first = gui_owner.X_NUMBER_FIRST
    assert gui_owner.free_display_number([]) == first
    assert gui_owner.free_display_number([":%d" % first]) == first + 1
    (sockets / ("X%d" % first)).write_text("")
    assert gui_owner.free_display_number([]) == first + 1
    assert gui_owner.free_display_number([], skip=1) == first + 1
    assert gui_owner.free_display_number([], skip=2) == first + 2


def plant_xlib_header(prefix):
    """A prefix with an X11/Xlib.h in it; the prefix."""
    folder = prefix / "include" / "X11"
    folder.mkdir(parents=True)
    (folder / "Xlib.h").write_text("")
    return str(prefix)


# @scenario SC-harness-owner-91
def test_a_helper_links_xlib_by_the_systems_own_header_where_it_has_one(monkeypatch, tmp_path):
    header = tmp_path / "Xlib.h"
    header.write_text("")
    monkeypatch.setattr(gui_owner, "X11_SYSTEM_HEADER", str(header))
    assert gui_owner.x11_build_flags() == ["-lX11"]


# @scenario SC-harness-owner-91
def test_a_helper_finds_the_xlib_of_xquartz_and_of_a_job_prefix(monkeypatch, tmp_path):
    """Where the system folder has no X11/Xlib.h, the helper's compile names
    the prefix that has: the one a job gives first, then XQuartz's."""
    monkeypatch.setattr(gui_owner, "X11_SYSTEM_HEADER", str(tmp_path / "none.h"))
    quartz = plant_xlib_header(tmp_path / "opt-x11")
    job = plant_xlib_header(tmp_path / "job")
    monkeypatch.setattr(gui_owner, "X11_PREFIXES", (str(tmp_path / "absent"), quartz))
    monkeypatch.delenv(gui_owner.X11_PREFIX_VARIABLE, raising=False)
    assert gui_owner.x11_build_flags() == [
        "-I" + quartz + "/include", "-L" + quartz + "/lib", "-Wl,-rpath," + quartz + "/lib", "-lX11"]
    monkeypatch.setenv(gui_owner.X11_PREFIX_VARIABLE, job)
    assert gui_owner.x11_build_flags()[0] == "-I" + job + "/include"


# @scenario SC-harness-owner-91
def test_a_helper_with_no_xlib_anywhere_gets_the_plain_flag_and_fails_to_build(monkeypatch, tmp_path):
    """No prefix holds it: the compile says so itself, and the row that built
    the helper reads the compiler's words, as before."""
    monkeypatch.setattr(gui_owner, "X11_SYSTEM_HEADER", str(tmp_path / "none.h"))
    monkeypatch.setattr(gui_owner, "X11_PREFIXES", (str(tmp_path / "absent"),))
    monkeypatch.delenv(gui_owner.X11_PREFIX_VARIABLE, raising=False)
    assert gui_owner.x11_build_flags() == ["-lX11"]


# @scenario SC-harness-owner-91
def test_a_server_that_takes_the_display_zero_is_ready(request):
    """The display handshake reads the display's name, so the display 0 is a
    ready value and the wait ends at once.  A number is false at 0: a server
    that took :0 then never looked ready, the wait ran to its deadline, and
    the first run on a runner (where :0 was free) lost the session display of
    every graphical job to it."""
    read_fd, write_fd = os.pipe()
    request.addfinalizer(lambda: _close_quietly(read_fd))
    try:
        os.write(write_fd, b"0\n")
    finally:
        os.close(write_fd)
    chunks = []
    name = gui_owner.wait_for(lambda: gui_owner._display_name(read_fd, chunks),
                              "the server to print its display", READY_S)
    assert name == ":0"


# @scenario SC-harness-owner-60
def test_the_x11_conftest_takes_the_starters_from_the_owner():
    """The X11 suite keeps its names for the moved code, so a row that
    imports PreviousRowLeft from it still gets the one class, and it starts
    its X server only through the display state, which takes the starter
    from the owner: the conftest names no starter and runs no process of its
    own."""
    with open(os.path.join(gui_owner.HERE, "x11", "conftest.py"), encoding="utf-8") as fh:
        text = fh.read()
    with open(os.path.join(gui_owner.HERE, "display_state.py"), encoding="utf-8") as fh:
        state_text = fh.read()
    assert "owner_api.start_x_server(" in state_text
    assert "DisplayState(" in text
    assert "start_x_server" not in text
    assert "from gui_owner import PreviousRowLeft" in text
    assert "subprocess.Popen" not in text


# @scenario SC-harness-owner-59
def test_a_wpe_session_editor_gets_only_the_allow_list(tmp_path, monkeypatch):
    """The terminal driver gives its editor the allow-list and no display."""
    wpe_driver = pytest.importorskip("wpe_driver")
    records = tmp_path / "records"
    monkeypatch.setattr(wpe_driver, "WPE_BIN", _write_launcher(tmp_path, records))
    for name, value in CANARY_VALUES.items():
        monkeypatch.setenv(name, value)
    workdir = tmp_path / "work"
    workdir.mkdir()
    with wpe_driver.WpeSession(str(workdir), "int main(){}\n", wait=0.2):
        rec = _wait_record(records)
        allowed = EDITOR_PINNED | LAUNCHER_OWN | set(gui_owner.PASS_THROUGH)
        assert rec["names"] - allowed == set(), \
            "names outside the allow-list: %s" % sorted(rec["names"] - allowed)
        assert not rec["names"] & {"DISPLAY", "WAYLAND_DISPLAY"}


# What an ending editor writes to its terminal in the row below: far more than
# a terminal holds, so an editor nobody reads blocks in the write.
PTY_FLOOD_BYTES = 262144


# @scenario SC-harness-owner-64
def test_an_editor_that_writes_when_ended_is_read_and_not_killed_for_it(
        owner, tmp_path, request):
    """The owner reads an ending editor's terminal, so one that writes more
    than the terminal holds (a report of its emergency save) finishes and
    leaves by itself instead of being killed after the ladder."""
    master, slave = _pty_pair(request)
    ready = tmp_path / "ready"
    home = tmp_path / "home"
    home.mkdir()
    owned = gui_owner.Terminal.start(
        owner, sys.executable,
        ["-E", "-s", THIS, "--writes-on-term", str(PTY_FLOOD_BYTES), str(ready)],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        request=request)
    gui_owner.wait_for(ready.exists, "the stand-in to be ready to end", READY_S)
    owned.end()
    assert not owned.abrupt, "the editor was killed while it wrote its report"
    assert owned.final_returncode == 0, \
        "the editor did not leave by itself: %r" % owned.final_returncode


def hold_the_last_write(owned, fifo, bulk_done=None):
    """Make the stand-in's last write come after the owner's last read.

    The owner's watch is wrapped: at its first wait after SIGTERM (and, when
    bulk_done is named, once the stand-in has said it wrote its bulk), the
    stand-in is released through the named pipe, and the wrapper waits for
    it to exit before it returns to the owner.  So the last bytes are
    written and the process ends inside that one wait, with no read of the
    owner's in between: whatever the owner then gets, it gets from its read
    after the process has ended.  The release is not sent from the owner's
    output callback, which would let the owner's own pass pick the bytes up
    and make the order a matter of timing again."""
    real_wait, real_signal = owned.watch.wait, owned.watch.signal
    state = {"term": False, "released": False}

    def signal_(sig):
        if sig == signal.SIGTERM:
            state["term"] = True
        real_signal(sig)

    def wait_(timeout_s):
        ready = bulk_done is None or os.path.exists(bulk_done)
        if state["term"] and not state["released"] and ready:
            state["released"] = True
            if _release_stand_in(real_wait, fifo):
                real_wait(gui_owner.scaled(READY_S))
        return real_wait(timeout_s)
    owned.watch.signal = signal_
    owned.watch.wait = wait_


def _release_stand_in(real_wait, fifo):
    """Write the release byte to the named pipe once the stand-in has it
    open for reading; False when the stand-in ended (or never opened it
    within READY_S) and there is nobody to release.  Opening without
    blocking and trying again while the process runs (real_wait is the
    watch's own wait, which says when it ended) keeps a stand-in that died
    early from hanging the row in the open."""
    sent = {"done": False}

    def try_to_release_once():
        if real_wait(0):
            return True
        try:
            fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
        except OSError as error:
            if error.errno != errno.ENXIO:      # no reader yet
                raise
            return False
        try:
            os.write(fd, b"x")
        finally:
            os.close(fd)
        sent["done"] = True
        return True
    return gui_owner.holds_within(
        try_to_release_once, "the stand-in to open the release pipe or end",
        READY_S) and sent["done"]


# @scenario SC-harness-owner-78
@pytest.mark.parametrize("written", [16, PTY_FLOOD_BYTES])
def test_every_byte_an_editor_writes_when_ended_reaches_the_drivers_callback(
        owner, tmp_path, request, written):
    """What an editor writes on its way out, up to its very last byte, is
    handed to the driver that keeps the screen: the owner reads the terminal
    once more after the process has ended.  The last write is made by the
    stand-in when the owner waits for its end (see hold_the_last_write), so
    it is after every read the owner makes before that wait, on any machine."""
    master, slave = _pty_pair(request)
    ready, bulk_done, fifo = (tmp_path / "ready", tmp_path / "bulk", tmp_path / "go")
    os.mkfifo(str(fifo))
    home = tmp_path / "home"
    home.mkdir()
    chunks = []
    owned = gui_owner.Terminal.start(
        owner, sys.executable,
        ["-E", "-s", THIS, "--exits-on-release", str(written), str(ready),
         str(bulk_done), str(fifo)],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        request=request, on_output=chunks.append)
    gui_owner.wait_for(ready.exists, "the stand-in to be ready to end", READY_S)
    hold_the_last_write(owned, str(fifo), str(bulk_done))
    owned.end()
    got = b"".join(chunks)
    assert len(got) == written + len(LAST_MARK), \
        "%d bytes arrived of %d" % (len(got), written + len(LAST_MARK))
    assert got.endswith(LAST_MARK)


# @scenario SC-harness-owner-81
def test_a_grandchild_that_keeps_the_terminal_costs_the_final_read_its_bound_only(
        owner, tmp_path, request):
    """The final read waits for the end of the terminal's stream, but a
    process the editor left holding the terminal costs it no more than the
    deadline the row owns (FINAL_READ_CEILING_S, not the owner's own
    constant, which is itself held to FINAL_DRAIN_CEILING_S); the end then
    names and ends the leftover.  A final read with no deadline fails the
    row instead of hanging it."""
    assert gui_owner.FINAL_DRAIN_S <= FINAL_DRAIN_CEILING_S
    owned, master, final_read = _start_timed_standin(
        owner, tmp_path, request, ["--leaker", LEAK_COMM])
    seen = bytearray()
    gui_owner.wait_for(lambda: _terminal_says(master, seen, GRANDCHILD_LINE),
                       "the stand-in's child to say it started", READY_S)
    grandchild = int(seen.split(GRANDCHILD_LINE.encode())[1].split()[0])
    leaks = _end_or_kill(owned, grandchild)
    assert [leak.comm for leak in leaks] == [LEAK_COMM]
    assert final_read and final_read[0] <= gui_owner.scaled(FINAL_READ_CEILING_S), \
        "the final read took %s s, ceiling %.1f s" % (
            final_read, gui_owner.scaled(FINAL_READ_CEILING_S))


# @scenario SC-harness-owner-82
def test_a_final_read_with_no_grandchild_ends_with_the_stream_not_the_deadline(
        owner, tmp_path, request):
    """Nobody holds the terminal once the editor has left, so the final read
    sees the end of the stream at once and does not wait out its deadline.
    The editor leaves inside the owner's wait (hold_the_last_write), so the
    end of the stream is first met by the final read."""
    ready, bulk_done, fifo = (tmp_path / "ready", tmp_path / "bulk", tmp_path / "go")
    os.mkfifo(str(fifo))
    owned, master, final_read = _start_timed_standin(
        owner, tmp_path, request,
        ["--exits-on-release", "16", str(ready), str(bulk_done), str(fifo)])
    gui_owner.wait_for(ready.exists, "the stand-in to be ready to end", READY_S)
    hold_the_last_write(owned, str(fifo), str(bulk_done))
    owned.end_collect()
    assert final_read and final_read[0] <= gui_owner.scaled(FINAL_READ_CLEAN_MAX_S), \
        "the final read took %s s with nothing holding the terminal" % final_read


def release_when_the_last_read_waits(owned, fifo):
    """Make a writer's bytes come only once the owner's last read waits for
    the end of the stream.

    The owner's _drain_source is wrapped: the first time it is called to
    read until the end (to_end, the last pass of _drain_last), the writer is
    released through the named pipe, then the real read runs.  The pass
    before it, which only takes what is already there, releases nothing, so
    the bytes are on their way from the writer only while the end-of-stream
    pass is the one reading: a final read that stops when nothing is ready
    misses them."""
    real = owned._drain_source
    state = {"released": False}

    def drain_source(source, deadline, to_end=False):
        if to_end and not state["released"]:
            state["released"] = True
            fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
            try:
                os.write(fd, b"x")
            finally:
                os.close(fd)
        return real(source, deadline, to_end)
    owned._drain_source = drain_source


# @scenario SC-harness-owner-92
def test_bytes_still_in_flight_when_the_last_read_starts_are_read_to_the_end(
        owner, tmp_path, request):
    """The editor is gone, a child it left holds the terminal and writes only
    once the final read waits for the end of the stream (see
    release_when_the_last_read_waits): the bytes are in flight, not in the
    terminal, when that read starts, and it still hands them to the driver.
    A final read that stops at "nothing ready" never releases the child and
    gets nothing."""
    master, slave = _pty_for_a_session(request)
    ready, fifo = tmp_path / "ready", tmp_path / "go"
    os.mkfifo(str(fifo))
    home = tmp_path / "home"
    home.mkdir()
    chunks = []
    owned = gui_owner.Terminal.start(
        owner, sys.executable,
        ["-E", "-s", THIS, "--hands-terminal-on", str(ready), str(fifo)],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        request=request, on_output=chunks.append)
    os.close(slave)
    gui_owner.wait_for(ready.exists, "the stand-in to be ready to end", READY_S)
    release_when_the_last_read_waits(owned, str(fifo))
    owned.end()
    assert b"".join(chunks) == LAST_MARK, \
        "the final read got %r, not the bytes in flight" % b"".join(chunks)


# @scenario SC-harness-owner-83
def test_a_stand_in_that_died_before_the_release_does_not_hang_the_end(
        owner, tmp_path, request):
    """The release helper opens its pipe without blocking: an editor killed
    before it opened the other end leaves nobody to release, and the end
    returns."""
    master, slave = _pty_for_a_session(request)
    ready, fifo = tmp_path / "ready", tmp_path / "go"
    os.mkfifo(str(fifo))
    home = tmp_path / "home"
    home.mkdir()
    owned = gui_owner.Terminal.start(
        owner, sys.executable,
        ["-E", "-s", THIS, "--exits-on-release", "16", str(ready),
         str(tmp_path / "bulk"), str(fifo)],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid)
    os.close(slave)
    gui_owner.wait_for(ready.exists, "the stand-in to be ready to end", READY_S)
    hold_the_last_write(owned, str(fifo))
    os.kill(owned.pid, signal.SIGKILL)
    gui_owner.wait_for(lambda: not owned.running(), "the stand-in to die", READY_S)
    runner = threading.Thread(target=owned.end_collect, daemon=True)
    runner.start()
    runner.join(gui_owner.scaled(HELPER_END_CEILING_S))
    assert not runner.is_alive(), "the end hung in the release helper"


# What the rows above own, whatever the code under test says: the owner's
# deadline for the final read may not exceed FINAL_DRAIN_CEILING_S; a final
# read with a grandchild holding the terminal may take FINAL_READ_CEILING_S,
# one with nothing holding it FINAL_READ_CLEAN_MAX_S; an end that never
# returns is given THREAD_JOIN_S, and the release helper's end
# HELPER_END_CEILING_S (all but the first scaled).
FINAL_DRAIN_CEILING_S = 2.0
FINAL_READ_CEILING_S = 3.0
FINAL_READ_CLEAN_MAX_S = 0.5
THREAD_JOIN_S = 30.0
HELPER_END_CEILING_S = 8.0


def _start_timed_standin(owner, tmp_path, request, mode):
    """Start a stand-in on a terminal whose slave side only the stand-in
    holds (as a session has it), with its final read timed.  Returns the
    owned process, the master, and the list the duration goes to."""
    master, slave = _pty_for_a_session(request)
    home = tmp_path / "home"
    home.mkdir()
    owned = gui_owner.Terminal.start(
        owner, sys.executable, ["-E", "-s", THIS] + mode, str(tmp_path),
        str(home), master, slave, label=request.node.nodeid)
    os.close(slave)
    final_read = []
    real = owned._drain_last

    def timed():
        started = time.monotonic()
        real()
        final_read.append(time.monotonic() - started)
    owned._drain_last = timed
    return owned, master, final_read


def _end_or_kill(owned, grandchild):
    """End the process in a thread; when it has not returned within
    THREAD_JOIN_S (a final read with no deadline), kill the grandchild that
    holds it up and fail the row instead of hanging it."""
    result = []
    runner = threading.Thread(target=lambda: result.append(owned.end_collect()))
    runner.start()
    runner.join(gui_owner.scaled(THREAD_JOIN_S))
    if runner.is_alive():
        os.kill(grandchild, signal.SIGKILL)
        runner.join()
        pytest.fail("the end did not return: the final read has no deadline")
    return result[0]


def _terminal_says(master, seen, text):
    """Read what the terminal holds into seen; True once it has said text."""
    while select.select([master], [], [], 0)[0]:
        try:
            seen.extend(os.read(master, 4096))
        except OSError:
            break
    return text.encode() in bytes(seen)


# @scenario SC-harness-owner-79
def test_a_callback_that_raises_does_not_leave_the_editor_or_escape_the_end(
        owner, tmp_path, request):
    """An error in the driver's output handler is held for the row's end: the
    editor is still ended (SIGKILL, here, as it ignores SIGTERM), the end
    raises nothing, and the row's last word names the error."""
    master, slave = _pty_pair(request)
    ready = tmp_path / "ready"
    home = tmp_path / "home"
    home.mkdir()
    calls = []

    def failing(data):
        calls.append(data)
        raise RuntimeError("handler broke")
    before = owner.ledger.pids()
    owned = gui_owner.Terminal.start(
        owner, sys.executable, ["-E", "-s", THIS, "--ignores-term", str(ready)],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        on_output=failing)
    gui_owner.wait_for(ready.exists, "the stand-in to be ready to end", READY_S)
    owned.end_for_row()
    assert not owned.running(), "the editor was left running"
    assert owned.pid not in owner.ledger.pids()
    assert len(calls) == 1, "a callback that failed was called again"
    with pytest.raises(gui_owner.OutputHandlerFailed) as raised:
        owner.end_since(before)
    assert "handler broke" in str(raised.value)
    owner.end_since(before)         # reported once


# @scenario SC-harness-owner-65
def test_end_for_row_keeps_what_the_process_left_for_the_rows_own_end(
        owner, tmp_path, request):
    """A driver that ends its editor where an error would hide the row's own
    failure does not raise: the leaks are held, and the row's end names
    them once."""
    before = owner.ledger.pids()
    editor = _start_standin(owner, tmp_path, request, ["--leaker", LEAK_COMM])
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        leaks = editor.end_for_row()
        assert [leak.pid for leak in leaks] == [grandchild]
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            owner.end_since(before)
        assert "pid %d comm %s" % (grandchild, LEAK_COMM) in str(raised.value)
        owner.end_since(before)         # reported once, then nothing is held
    finally:
        _end_leftover(pidfd)


def _start_server_standin(owner, tmp_path, request, comm, folder):
    """A stand-in editor that leaves a child named comm, running in folder,
    which ignores SIGTERM."""
    return _start_standin(owner, tmp_path, request,
                          ["--leaker", comm, str(folder)])


# @scenario SC-harness-owner-66
def test_the_shared_build_server_is_left_running_and_is_no_leak(
        owner, tmp_path, request, monkeypatch):
    """The Scala build server an editor started is shared with the user's own
    tools and with the next row: the sweep does not signal it and the row
    does not error for it."""
    folder = tmp_path / "bloop"
    folder.mkdir()
    monkeypatch.setattr(gui_owner, "shared_server_folder", lambda: str(folder))
    editor = _start_server_standin(owner, tmp_path, request,
                                   gui_owner.SHARED_SERVER_COMM, folder)
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        editor.end()
        assert not _ended(pidfd), "the shared build server was ended by the sweep"
    finally:
        _end_leftover(pidfd)


# @scenario SC-harness-owner-67
def test_a_java_process_that_is_not_the_shared_server_is_still_a_leak(
        owner, tmp_path, request, monkeypatch):
    """Only the server in its own folder is kept: a program with the same
    command name that runs anywhere else is what the row left."""
    folder = tmp_path / "bloop"
    elsewhere = tmp_path / "elsewhere"
    folder.mkdir()
    elsewhere.mkdir()
    monkeypatch.setattr(gui_owner, "shared_server_folder", lambda: str(folder))
    editor = _start_server_standin(owner, tmp_path, request,
                                   gui_owner.SHARED_SERVER_COMM, elsewhere)
    grandchild = _wait_grandchild(editor)
    pidfd = os.pidfd_open(grandchild)
    try:
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            editor.end()
        assert "pid %d comm %s" % (grandchild, gui_owner.SHARED_SERVER_COMM) \
            in str(raised.value)
        assert _ended(pidfd)
    finally:
        _end_leftover(pidfd)


def _start_zombie_maker():
    """Start the zombie-making stand-in in a group of its own; return it and
    the pid of its zombie child."""
    maker = subprocess.Popen(STANDIN + ["--zombie-maker"], stdout=subprocess.PIPE,
                             start_new_session=True)
    line = maker.stdout.readline().decode()
    assert line.startswith(GRANDCHILD_LINE), "the stand-in said %r" % line
    child = int(line[len(GRANDCHILD_LINE):])
    gui_owner.wait_for(lambda: procinfo.run_state(child) == procinfo.ZOMBIE,
                       "the stand-in's child to end", READY_S)
    return maker, child


# @scenario SC-harness-owner-74
def test_process_gone_counts_an_orphan_pytest_adopted_but_not_a_zombie_of_the_editor(
        owner):
    """A zombie whose parent still runs is not gone (that parent never waited
    for it); once its parent ends pytest adopts it and it is."""
    maker, child = _start_zombie_maker()
    try:
        assert not gui_owner.process_gone(child), \
            "a zombie its own parent never waited for was taken for gone"
        maker.kill()
        maker.wait()
        gui_owner.wait_for(lambda: gui_owner.process_gone(child),
                           "pytest to adopt the orphan", READY_S)
        os.waitpid(child, 0)
        assert gui_owner.process_gone(child), "a collected process is not gone"
    finally:
        maker.stdout.close()
        if maker.poll() is None:
            maker.kill()
            maker.wait()


# @scenario SC-harness-owner-75
def test_group_running_ignores_members_that_have_ended(owner):
    """A group whose only members ended, and wait to be collected, is not
    running, though killpg(pgid, 0) still finds them."""
    maker, child = _start_zombie_maker()
    pgid = maker.pid
    try:
        assert gui_owner.group_running(pgid), "a running member was not counted"
        maker.kill()
        gui_owner.wait_for(lambda: not gui_owner.group_running(pgid),
                           "the group to have no running member", READY_S)
        assert procinfo.ZOMBIE in procinfo.group_member_states(pgid), \
            "the zombies are still in the group"
        maker.wait()
        gui_owner.wait_for(lambda: gui_owner.process_gone(child),
                           "pytest to adopt the orphan", READY_S)
        os.waitpid(child, 0)
    finally:
        maker.stdout.close()
        if maker.poll() is None:
            maker.kill()
            maker.wait()


# @scenario SC-harness-owner-86
def test_group_member_states_names_a_running_and_a_zombie_member_by_ps_too(
        owner, monkeypatch):
    """The members of a group come from the process table the way the system
    gives it: /proc where it describes processes, ps(1) elsewhere.  Here both
    routes are asked of the same group (a running stand-in and its zombie
    child), so the route a BSD takes is read on Linux too."""
    maker, child = _start_zombie_maker()
    pgid = maker.pid
    try:
        for route in ("proc", "ps"):
            if route == "ps":
                monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
            states = procinfo.group_member_states(pgid)
            assert procinfo.ZOMBIE in states, \
                "%s: the zombie member was not listed: %r" % (route, states)
            assert any(s != procinfo.ZOMBIE for s in states), \
                "%s: the running member was not listed: %r" % (route, states)
    finally:
        maker.stdout.close()
        maker.kill()
        maker.wait()
        gui_owner.wait_for(lambda: gui_owner.process_gone(child),
                           "pytest to adopt the orphan", READY_S)
        os.waitpid(child, 0)


# @scenario SC-harness-owner-87
def test_group_running_off_linux_does_not_count_a_zombie_member(owner, monkeypatch):
    """Where the group is read from ps(1) (not Linux), a group whose members
    have all ended is not running, though a zombie is still in it: the answer
    kill(-pgid, 0) gave counted it, as BT20 did for a launcher."""
    monkeypatch.setattr(gui_owner, "IS_LINUX", False)
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    maker, child = _start_zombie_maker()
    pgid = maker.pid
    try:
        assert gui_owner.group_running(pgid), "a running member was not counted"
        maker.kill()
        gui_owner.wait_for(lambda: not gui_owner.group_running(pgid),
                           "the group to have no running member", READY_S)
        monkeypatch.undo()      # the clean-up below reads the real system
        maker.wait()
        gui_owner.wait_for(lambda: gui_owner.process_gone(child),
                           "pytest to adopt the orphan", READY_S)
        os.waitpid(child, 0)
    finally:
        monkeypatch.undo()
        maker.stdout.close()
        if maker.poll() is None:
            maker.kill()
            maker.wait()


# @scenario SC-harness-owner-89
def test_a_failed_ps_is_an_error_not_an_empty_group(monkeypatch):
    """A ps(1) that fails must not read as "the group has no member": that
    answer means the group ended, and the row would pass on a broken ps."""
    failed = subprocess.CompletedProcess([], 1, stdout="", stderr="no ps here")
    monkeypatch.setattr(procinfo, "_ps_run", lambda argv: failed)
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    with pytest.raises(RuntimeError):
        procinfo.group_member_states(1)


# @scenario SC-harness-owner-90
def test_a_tree_is_made_when_the_system_has_no_session_for_the_caller(monkeypatch):
    """OpenBSD answers getsid(0) with ESRCH once the caller's session leader
    has ended (a run left in the background after its ssh session closed).
    The owner then has no session of its own to keep out of a sweep, and a
    tree is still made and still extended."""
    real = os.getsid

    def getsid(pid):
        if pid == 0:
            raise ProcessLookupError(errno.ESRCH, "No such process")
        return real(pid)

    monkeypatch.setattr(os, "getsid", getsid)
    assert gui_owner.own_session() is None
    tree = gui_owner.Tree(os.getpid(), "no session")
    tree.extend(os.getpid())
    tree.close()


# Ticks (10 ms) a child may start after the mark: spawning and reading its
# stat take well under a second; the bound only has to be far below the
# hour-scale error of a wrong clock.
CLOCK_MARK_SLACK_TICKS = 300


# @scenario SC-harness-owner-84
def test_tree_close_marks_on_the_kernel_start_clock_without_clock_boottime(monkeypatch):
    """A Python with no time.CLOCK_BOOTTIME (NetBSD's) still closes a tree,
    and the mark is on the clock /proc start times use (measured against
    the kernel's own start times, not against now_ticks itself)."""
    monkeypatch.delattr(time, "CLOCK_BOOTTIME", raising=False)
    tree = gui_owner.Tree(os.getpid(), "no boot clock")
    tree.close()
    assert tree.closed_at is not None, "the sweep was not marked closed"
    assert gui_owner.start_ticks(os.getpid()) < tree.closed_at, \
        "the mark is before this process started: wrong clock"
    child = subprocess.Popen(["sleep", "30"])
    try:
        late = gui_owner.start_ticks(child.pid) - tree.closed_at
        assert 0 <= late <= CLOCK_MARK_SLACK_TICKS, \
            "a child started after the mark is %d ticks from it" % late
    finally:
        child.kill()
        child.wait()


# @scenario SC-harness-owner-85
def test_tree_close_makes_no_mark_where_start_times_are_not_ticks(monkeypatch):
    """Off Linux no start time is compared, so the mark stays None."""
    monkeypatch.setattr(gui_owner, "IS_LINUX", False)
    tree = gui_owner.Tree(os.getpid(), "bsd")
    tree.close()
    assert tree.closed_at is None, "a mark was made where no start time exists"


# ---------------------------------------------------------------------------
# A held editor, and the seed helpers that wait on the editor's own state

STOPPED = "T"
SEED_TEXT = "one\ntwo\n"
SEED_KEY_COUNT = len(SEED_TEXT)      # a key a letter and a Return a line end
SHORT_SEED_WAIT_S = 0.3
# The bytes of one record a stand-in sends for a socket's sender to fill up.
FILLER = b"x" * 48


def _process_state(pid):
    """The kernel's one-letter state of @pid ("T" stopped), or None."""
    fields = gui_owner._stat_fields(pid)
    return fields[gui_owner.STAT_STATE] if fields else None


# @scenario SC-harness-owner-04
def test_the_end_continues_an_editor_a_row_left_stopped(owner, tmp_path, request):
    """A stopped process acts on no signal but SIGKILL.  The end continues it
    first, so an editor left held by a failing row ends by SIGTERM, not as an
    abrupt kill after the whole grace."""
    editor = _start_standin(owner, tmp_path, request, ["--sleeper"])
    editor.watch.signal(signal.SIGSTOP)
    gui_owner.wait_for(lambda: _process_state(editor.pid) == STOPPED,
                       "the stand-in to stop", READY_S,
                       state_fn=lambda: _process_state(editor.pid))
    editor.end()
    assert not editor.abrupt, "the stopped editor was killed after the grace"


# @scenario SC-harness-owner-04
def test_held_continues_the_editor_when_the_body_fails(owner, tmp_path, request):
    """The editor is stopped in the body of held() and running after a body
    that raised."""
    editor = _start_standin(owner, tmp_path, request, ["--sleeper"])
    session = types.SimpleNamespace(owned=editor)
    with pytest.raises(RuntimeError, match="the body failed"):
        with gui_owner.held(session):
            gui_owner.wait_for(lambda: _process_state(editor.pid) == STOPPED,
                               "the stand-in to stop", READY_S,
                               state_fn=lambda: _process_state(editor.pid))
            raise RuntimeError("the body failed")
    gui_owner.wait_for(lambda: _process_state(editor.pid) not in (STOPPED, None),
                       "the stand-in to run again", READY_S,
                       state_fn=lambda: _process_state(editor.pid))


# One whole dump, as the editor writes it (we_testdump.h): the first window is
# not the top one, and the text of the top one has a hard line, a line that
# holds an escaped byte and a space, and a soft row.
DUMP_TOP_TEXT = (b"S 7 ctx=edit top=2 autosaved=0 says=0\n"
                 b"W 1 a.c ro=0 mx=80\n"
                 b"L 1 H other\n"
                 b"W 2 t.c ro=0 mx=80\n"
                 b"L 2 H one\n"
                 b"L 2 H t\\x77o x\\x5cy\n"
                 b"L 2 S wrapped\n"
                 b"L 2 H \n"
                 b"E 7\n")
DUMP_TOP_WANTS = b"one\ntwo x\\y\nwrapped\n"

# A dump whose top window says where its frame is (the W line of
# we_testdump.c): the cursor on text row 5, the frame from row 1 down to row
# 22 and from column 0 to column 99.
DUMP_VIEW = (b"S 3 ctx=edit top=1 autosaved=0 says=0\n"
             b"W 1 t.c ro=0 mx=80 y=5 x=2 mb=-1,-1 me=-1,-1 ks=-1,-1 ins=1 flg=0 "
             b"save=0 view=4,2,1,0,22,99 pt= brp=-\n"
             b"L 1 H one\n"
             b"E 3\n")


def _state_dump():
    """A StateDump on a pipe nobody writes, fed by the row."""
    read_fd, write_fd = os.pipe()
    os.close(write_fd)
    return gui_owner.StateDump(read_fd)


# @scenario SC-harness-owner-04
@pytest.mark.parametrize("piece", [len(DUMP_TOP_TEXT), 7, 1])
def test_the_state_dump_reader_gives_the_top_windows_text_whole(piece):
    """The reader keeps the key count and the top window's text of the newest
    whole dump, however its bytes arrive."""
    state = _state_dump()
    try:
        for at in range(0, len(DUMP_TOP_TEXT), piece):
            state.feed(DUMP_TOP_TEXT[at:at + piece])
        assert (state.keys, state.dumps) == (7, 1)
        assert state.text == DUMP_TOP_WANTS, state.text
    finally:
        state.close()


# @scenario SC-harness-owner-04
def test_the_state_dump_reader_gives_the_top_windows_frame_and_arrows():
    """A row aims at the scroll arrows of the window from the cells its frame
    has in the dump, not from the size of the grid: the down arrow is the cell
    above the bottom frame at the right frame, the up arrow the cell under
    the top frame."""
    state = _state_dump()
    try:
        state.feed(DUMP_VIEW)
        window = state.window
        assert window is not None, "the dump named no window frame"
        assert (window.row, window.top, window.left, window.bottom, window.right) \
            == (5, 1, 0, 22, 99)
        assert window.down_arrow == (99, 21) and window.up_arrow == (99, 2)
        state.feed(DUMP_TOP_TEXT)
        assert state.window is None, "a window the dump gave no frame for kept one"
    finally:
        state.close()


# @scenario SC-harness-owner-04
def test_the_state_dump_reader_keeps_only_the_newest_whole_dump():
    """A dump that has begun is not the newest until it ends; a later one
    replaces the earlier, and a top that is no text window leaves no text."""
    state = _state_dump()
    try:
        state.feed(DUMP_TOP_TEXT)
        state.feed(b"S 8 ctx=edit top=2 autosaved=0 says=0\nL 2 H newer\n")
        assert (state.keys, state.text) == (7, DUMP_TOP_WANTS)
        state.feed(b"E 8\n")
        assert (state.keys, state.text) == (8, b"newer\n")
        state.feed(b"S 9 ctx=menu top=-1 autosaved=0 says=0\nE 9\n")
        assert (state.keys, state.text, state.dumps) == (9, None, 3)
    finally:
        state.close()


class _TakesFewKeys:
    """A stand-in for a graphical editor session that takes the first
    @takes keys it is sent and says what it holds in a dump after each, as the
    editor does; a key it did not take is lost."""

    def __init__(self, takes):
        read_fd, self.write_fd = os.pipe()
        self.owned = types.SimpleNamespace(state=gui_owner.StateDump(read_fd))
        self.owned.state.start_drain()
        self.takes = takes
        self.keys = 0
        self.typed = ""

    def _take(self, character):
        if self.keys < self.takes:
            self.typed += character
            self.keys += 1
        lines = "".join("L 1 H %s\n" % line for line in self.typed.split("\n"))
        dump = "S %d ctx=edit top=1 autosaved=0 says=0\n%sE %d\n" % (
            self.keys, lines, self.keys)
        os.write(self.write_fd, dump.encode())

    def type_now(self, text):
        for character in text:
            self._take(character)

    def key_now(self, key):
        assert key == "Return", key
        self._take("\n")

    def close(self):
        os.close(self.write_fd)
        self.owned.state.close()


@pytest.fixture
def stand_in_editor(request):
    """A factory of _TakesFewKeys, each closed when the row ends."""
    made = []

    def make(takes):
        editor = _TakesFewKeys(takes)
        made.append(editor)
        return editor
    yield make
    for editor in made:
        editor.close()


# @scenario SC-harness-owner-04
def test_seed_text_returns_once_the_editor_shows_the_text(owner, stand_in_editor):
    """An editor that takes every key shows the text, and the helper returns
    the count the editor reports."""
    editor = stand_in_editor(SEED_KEY_COUNT)
    taken = gui_owner.seed_text(editor, SEED_TEXT.rstrip("\n") + "\n")
    assert taken == SEED_KEY_COUNT, taken


# @scenario SC-harness-owner-04
def test_seed_text_types_a_long_line_in_pieces_the_compositor_can_hold(
        owner, stand_in_editor):
    """No single send of a seed holds more than SEED_AHEAD_KEYS keys: a
    compositor whose client has not read for about 85 key events ends the
    client's connection, so a 300 key line typed whole was lost under load."""
    length = 3 * gui_owner.SEED_AHEAD_KEYS + 5
    editor = stand_in_editor(length + 1)
    sends = []
    send = editor.type_now
    editor.type_now = lambda text: (sends.append(len(text)), send(text))[1]
    taken = gui_owner.seed_text(editor, "H" * length + "\n")
    assert taken == length + 1, taken
    assert max(sends) <= gui_owner.SEED_AHEAD_KEYS, sends
    assert sum(sends) == length, sends


# @scenario SC-harness-owner-04
def test_seed_text_names_the_keys_lost_and_the_line_that_differs(owner, stand_in_editor):
    """An editor that took fewer keys than were sent fails the wait with both
    counts and the first line that differs: whose fault it is shows at once."""
    lost = SEED_KEY_COUNT - 4
    editor = stand_in_editor(lost)
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        gui_owner.seed_text(editor, SEED_TEXT, timeout=SHORT_SEED_WAIT_S)
    message = str(raised.value)
    assert "counted %d keys of the %d sent" % (lost, SEED_KEY_COUNT) in message, message
    assert "line 2 is '', wanted 'two'" in message, message


# @scenario SC-harness-owner-04
def test_keys_taken_waits_for_the_editors_count(owner, stand_in_editor):
    """A count the editor reaches returns; one it does not reach names the
    count it stopped at."""
    editor = stand_in_editor(3)
    editor.type_now("abc")
    assert gui_owner.keys_taken(editor, 3) == 3
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        gui_owner.keys_taken(editor, 4, timeout=SHORT_SEED_WAIT_S)
    assert "counted 3 keys" in str(raised.value), str(raised.value)


# @scenario SC-harness-owner-04
def test_seed_text_refuses_an_editor_started_without_the_state_dump(owner):
    """The state is the only event: an editor with none is refused with the
    way to ask for it, never waited on."""
    editor = types.SimpleNamespace(owned=types.SimpleNamespace(state=None))
    with pytest.raises(gui_owner.OwnerRefused, match="XWPE_TEST_STATE_DUMP"):
        gui_owner.seed_text(editor, SEED_TEXT)


ONE_PIPE_PAGE = 4096
DRAIN_TOTAL_BYTES = 1 << 20
DRAIN_FILLER_BYTES = 400
DRAIN_WAIT_S = 20.0
DRAIN_SMALL_LIMIT = 1000


def _numbered_dump(number):
    """The bytes of one whole dump that says the editor has taken @number
    keys, about DRAIN_FILLER_BYTES long, as the editor writes it."""
    return (b"S %d ctx=edit top=1 autosaved=0 says=0\n"
            b"L 1 H %s\nE %d\n" % (number, b"x" * DRAIN_FILLER_BYTES, number))


class _DumpWriter:
    """The editor's end of a dump pipe of one page, written without ever
    waiting (a full pipe is the thing the reader must prevent): each call of
    `write_more` puts as many whole numbered dumps as fit and says whether
    the wanted bytes are all written."""

    def __init__(self, total):
        read_fd, self.write_fd = gui_owner._open_state_pipe(ONE_PIPE_PAGE)
        os.set_blocking(self.write_fd, False)
        self.state = gui_owner.StateDump(read_fd)
        self.total = total
        self.written = 0
        self.count = 0
        self.rest = b""

    def write_more(self):
        """Write until the pipe is full; true once `total` bytes are in."""
        while self.written < self.total or self.rest:
            if not self.rest:
                self.count += 1
                self.rest = _numbered_dump(self.count)
            try:
                put = os.write(self.write_fd, self.rest)
            except BlockingIOError:
                return False
            self.rest = self.rest[put:]
            self.written += put
        return True

    def report(self):
        return "%d of %d bytes written (%d dumps)" % (
            self.written, self.total, self.count)

    def end_writing(self):
        """Close the writer's end, as an editor that ended does."""
        if self.write_fd is not None:
            os.close(self.write_fd)
            self.write_fd = None


@pytest.fixture
def dump_writer(owner):
    """A factory of _DumpWriter whose reader and writer end with the row."""
    made = []

    def make(total):
        writer = _DumpWriter(total)
        made.append(writer)
        return writer
    yield make
    for writer in made:
        writer.end_writing()
        writer.state.close()


def _live_drain_threads():
    """The reader threads of a state dump that are still running."""
    return [t for t in threading.enumerate()
            if t.name == gui_owner.DRAIN_THREAD_NAME and t.is_alive()]


# @scenario SC-harness-owner-04
def test_a_started_state_dump_reader_never_lets_the_writer_block(dump_writer):
    """A megabyte of whole dumps goes through a pipe of one page with no call
    of the row that takes them, the writer never waiting, and one pump gives
    the count of the last dump."""
    writer = dump_writer(DRAIN_TOTAL_BYTES)
    writer.state.start_drain()
    gui_owner.wait_for(writer.write_more, "the writer to put %d bytes through "
                       "a pipe of one page" % DRAIN_TOTAL_BYTES, DRAIN_WAIT_S,
                       state_fn=writer.report)
    last = writer.count

    def counted():
        writer.state.pump()
        return writer.state.keys == last

    gui_owner.wait_for(counted, "the reader to hand over the last dump",
                       DRAIN_WAIT_S, state_fn=lambda: "the count is %d, wanted %d"
                       % (writer.state.keys, last))


# @scenario SC-harness-owner-04
def test_a_state_dump_that_is_never_taken_fails_the_row_and_not_the_writer(
        dump_writer, monkeypatch):
    """Past the limit the reader keeps reading and keeps nothing: the writer
    still finishes, the next pump raises with the bytes kept, dropped and the
    limit, and the end of a row that never pumps again reports it too."""
    monkeypatch.setattr(gui_owner, "DRAIN_BUFFER_MAX", DRAIN_SMALL_LIMIT)
    writer = dump_writer(10 * DRAIN_SMALL_LIMIT)
    writer.state.start_drain()
    gui_owner.wait_for(writer.write_more, "the writer to finish with no reader "
                       "call", DRAIN_WAIT_S, state_fn=writer.report)
    gui_owner.wait_for(lambda: writer.state.drained_bytes == writer.written,
                       "the reader to take every written byte", DRAIN_WAIT_S,
                       state_fn=lambda: "%d of %d bytes taken"
                       % (writer.state.drained_bytes, writer.written))
    with pytest.raises(gui_owner.OwnerFailure) as raised:
        writer.state.pump()
    message = str(raised.value)
    assert "dropped" in message and str(DRAIN_SMALL_LIMIT) in message, message
    writer.end_writing()
    errors = writer.state.close()
    assert any("dropped" in str(error) for error in errors), errors


# @scenario SC-harness-owner-04
def test_closing_a_state_dump_hands_over_the_last_dump_and_ends_the_reader(dump_writer):
    """The last dump an editor wrote before it ended is the state after
    close, with no pump; no reader thread and no descriptor is left, and a
    second close does nothing.  A writer that is still open does not hold
    the close."""
    writer = dump_writer(0)
    writer.state.start_drain()
    # Stop the reader first, so the dump stays in the pipe and only the
    # close's own last read can deliver it.
    writer.state._stop_reader()
    os.write(writer.write_fd, _numbered_dump(7))
    writer.end_writing()
    assert writer.state.close() == []
    assert (writer.state.keys, writer.state.dumps) == (7, 1)
    assert writer.state.fd is None and not _live_drain_threads()
    assert writer.state.close() == []
    open_writer = dump_writer(0)
    open_writer.state.start_drain()
    assert open_writer.state.close() == []
    assert not _live_drain_threads()


# @scenario SC-harness-owner-04
def test_a_state_dump_reader_has_every_signal_blocked(dump_writer):
    """A signal the row clock or a child's end raises is taken by the main
    thread's own call and never by the reader: the reader thread has them
    blocked, and the thread that started it has its own mask back."""
    watched = {signal.SIGALRM, signal.SIGCHLD, signal.SIGTERM, signal.SIGINT}
    before = signal.pthread_sigmask(signal.SIG_BLOCK, [])
    writer = dump_writer(0)
    writer.state.start_drain()
    gui_owner.wait_for(lambda: writer.state.reader_signal_mask is not None,
                       "the reader to record its signal mask", DRAIN_WAIT_S)
    assert watched <= writer.state.reader_signal_mask, writer.state.reader_signal_mask
    assert signal.pthread_sigmask(signal.SIG_BLOCK, []) == before


# @scenario SC-harness-owner-04
def test_only_the_state_dump_reader_reads_the_dump_pipe():
    """Inside StateDump the pipe is read in the reader thread's loop and in
    the one last read of close; a method that reads it for the row would be a
    second reader, and the editor's end must not drain it as a source."""
    import inspect
    readers = {name for name, method in inspect.getmembers(
        gui_owner.StateDump, inspect.isfunction)
        if "os.read(" in inspect.getsource(method)}
    assert readers == {"_drain_loop", "_read_rest"}, readers
    assert "add_drain_source" not in inspect.getsource(gui_owner.Editor.start)


# @scenario SC-harness-owner-04
def test_a_state_dump_reader_that_cannot_read_is_raised_by_the_pump(tmp_path):
    """A reader that dies of an error is never silent, as the editor would
    block again: the next pump raises with the error, and a second start of
    one reader is refused."""
    folder_fd = os.open(str(tmp_path), os.O_RDONLY)
    state = gui_owner.StateDump(folder_fd)
    try:
        state.start_drain()
        with pytest.raises(gui_owner.OwnerRefused):
            state.start_drain()

        def failed():
            try:
                state.pump()
            except gui_owner.OwnerFailure as error:
                return str(error)
            return None

        message = gui_owner.wait_for(failed, "the pump to name the reader's error",
                                     DRAIN_WAIT_S)
        assert "reader" in message and "Is a directory" in message, message
    finally:
        state.close()


# @scenario SC-harness-owner-04
def test_a_sender_that_cannot_send_more_is_seen_in_the_kernels_own_count():
    """The held editor's socket gathers a burst until the compositor's end is
    out of memory for it.  Read from sock_diag, that state is false while the
    end can send, true when its send ran into the limit, and false again once
    the reader has taken the bytes."""
    reader, sender = socket.socketpair()
    hold = gui_owner.Hold(None)
    hold.fd = reader.fileno()
    sender.setblocking(False)
    try:
        assert hold.queued_bytes() == 0 and not hold.sender_is_full()
        sent = 0
        while True:
            try:
                sent += sender.send(FILLER)
            except BlockingIOError:
                break
        assert hold.queued_bytes() == sent, "the queue is what was sent"
        assert hold.sender_is_full(), "the sender ran into its limit"
        while hold.queued_bytes():
            reader.recv(65536)
        assert not hold.sender_is_full(), "the reader has taken what was sent"
    finally:
        hold.fd = None
        reader.close()
        sender.close()


WAIT_KEYS = 5
SHORT_QUEUE_WAIT_S = 0.3


@pytest.fixture
def socket_hold():
    """A Hold on one end of a socket pair (the editor's X11 socket), the
    other end the row sends from, never blocking."""
    reader, sender = socket.socketpair()
    sender.setblocking(False)
    hold = gui_owner.Hold(types.SimpleNamespace(backend="x11"))
    hold.fd = reader.fileno()
    yield hold, sender
    hold.fd = None
    reader.close()
    sender.close()


# @scenario SC-harness-owner-04
def test_wait_queued_wants_the_bytes_of_every_key(owner, socket_hold):
    """One key short of the burst is not the burst: the wait runs out naming
    the bytes queued, and the last key's bytes end it."""
    hold, sender = socket_hold
    per_key = gui_owner.KEY_BYTES["x11"]
    sender.send(b"x" * (per_key * (WAIT_KEYS - 1)))
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        hold.wait_queued(WAIT_KEYS, timeout=SHORT_QUEUE_WAIT_S)
    assert "%d bytes queued" % (per_key * (WAIT_KEYS - 1)) in str(raised.value)
    sender.send(b"x" * per_key)
    hold.wait_queued(WAIT_KEYS, timeout=SHORT_QUEUE_WAIT_S)


# @scenario SC-harness-owner-04
def test_wait_queued_ends_when_the_sender_is_full(owner, socket_hold):
    """A burst the socket cannot hold ends the wait once the sender is full,
    and not before."""
    hold, sender = socket_hold
    sender.send(FILLER)
    with pytest.raises(gui_owner.OwnerTimeout):
        hold.wait_queued(WAIT_KEYS * 100000, timeout=SHORT_QUEUE_WAIT_S)
    while True:
        try:
            sender.send(FILLER)
        except BlockingIOError:
            break
    hold.wait_queued(WAIT_KEYS * 100000, timeout=SHORT_QUEUE_WAIT_S)


class _RefusingLibc:
    """A C library whose syscall is refused with @code, as a host that
    forbids ptrace access refuses pidfd_getfd."""

    def __init__(self, code):
        self.code = code

    def syscall(self, *_args):
        ctypes.set_errno(self.code)
        return -1


# @scenario SC-harness-owner-04
@pytest.mark.parametrize("code", [errno.EPERM, errno.EACCES, errno.ENOSYS])
def test_a_host_that_refuses_pidfd_getfd_is_named_and_the_row_skips(monkeypatch, code):
    """The refusal names the call and the errno, and a row inside
    skipping_when_refused skips with those words."""
    monkeypatch.setattr(gui_owner, "_LIBC", _RefusingLibc(code))
    with pytest.raises(gui_owner.OwnerRefused) as raised:
        gui_owner._pidfd_getfd(0, 0)
    assert "pidfd_getfd" in str(raised.value) and errno.errorcode[code] in str(raised.value)
    with pytest.raises(pytest.skip.Exception) as skipped:
        with gui_owner.skipping_when_refused():
            gui_owner._pidfd_getfd(0, 0)
    assert errno.errorcode[code] in str(skipped.value)


# @scenario SC-harness-owner-04
def test_a_gone_descriptor_is_not_a_refusal(monkeypatch):
    """EBADF is a descriptor that went away: no copy, no refusal."""
    monkeypatch.setattr(gui_owner, "_LIBC", _RefusingLibc(errno.EBADF))
    assert gui_owner._pidfd_getfd(0, 0) is None


# @scenario SC-harness-owner-04
def test_a_host_that_refuses_the_netlink_socket_is_named_and_the_row_skips(monkeypatch):
    """sock_diag's netlink socket refused: the same words and the same skip."""
    real = socket.socket

    def refuse(family, *args, **kwargs):
        if family == socket.AF_NETLINK:
            raise PermissionError(errno.EPERM, os.strerror(errno.EPERM))
        return real(family, *args, **kwargs)

    monkeypatch.setattr(gui_owner.socket, "socket", refuse)
    with pytest.raises(pytest.skip.Exception) as skipped:
        with gui_owner.skipping_when_refused():
            gui_owner._unix_diag(1)
    assert "netlink" in str(skipped.value) and "EPERM" in str(skipped.value)


# @scenario SC-test-seams-12
def test_every_door_gives_the_editor_the_test_seams_guard(owner, tmp_path, request, monkeypatch):
    """The editor honours the test fault and crash variables only with
    XWPE_TEST_SEAMS=1.  A graphical start, a terminal start and a terminal
    run each give it, and the machine's own value never reaches the editor,
    so the fault rows of every suite keep running and a stray variable of
    the machine does nothing."""
    monkeypatch.setenv("XWPE_TEST_SEAMS", "0")
    monkeypatch.setenv("XWPE_TEST_FAULT", "undo:1")
    editor = _start_standin(owner, tmp_path, request, ["--env-names"])
    _env_lines(editor)
    assert editor.env["XWPE_TEST_SEAMS"] == "1"
    assert "XWPE_TEST_FAULT" not in editor.env
    editor.end()
    (tmp_path / "t").mkdir()
    owned, master, rec = _start_terminal_standin(owner, tmp_path / "t", request)
    assert rec["values"]["XWPE_TEST_SEAMS"] == "1"
    assert "XWPE_TEST_FAULT" not in rec["names"]
    home = tmp_path / "run-home"
    home.mkdir()
    run = gui_owner.Terminal.run(
        owner, sys.executable, ["-E", "-s", THIS, "--print-env", "XWPE_TEST_SEAMS"],
        READY_S, home=str(home))
    assert run.stdout.decode().split("\n")[0] == "XWPE_TEST_SEAMS=1"


SAYS_TWO_THINGS = "echo said; echo complained >&2"


def _say_two_things(owner, tmp_path, stdio):
    """Start a shell that writes one word to each stream with @stdio, text
    mode, wait for it, end it, and return (stdout, stderr or None)."""
    owned = owner.launch(["/bin/sh", "-c", SAYS_TWO_THINGS],
                         {"PATH": os.environ["PATH"]}, str(tmp_path),
                         str(tmp_path), "tool", "two things", stdio=stdio,
                         text=True)
    out, err = owned.proc.communicate(timeout=gui_owner.scaled(READY_S))
    owned.end()
    return out, err


# @scenario SC-harness-owner-113
def test_a_launched_process_can_have_its_error_written_into_its_output(owner, tmp_path):
    out, err = _say_two_things(owner, tmp_path, gui_owner.PIPES_MERGED)
    assert sorted(out.split()) == ["complained", "said"] and err is None, (out, err)


# @scenario SC-harness-owner-114
def test_a_launched_process_can_give_the_row_a_pipe_of_its_own_for_its_error(owner, tmp_path):
    out, err = _say_two_things(owner, tmp_path, gui_owner.PIPES_ALL)
    assert out.split() == ["said"] and err.split() == ["complained"], (out, err)


if __name__ == "__main__":
    _run_standin(sys.argv[1:])
