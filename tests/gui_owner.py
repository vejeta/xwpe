"""The one owner of every process a graphical test starts.

A graphical row starts an X server or a compositor, a window manager, the
editor, sometimes a helper client.  Before this module each of those was
started by hand: with the whole environment of the machine (so an editor
that lost its compositor opened on the user's own desktop), under fixed
display and socket names (so two suites broke each other), waited for by
fixed sleeps, and ended by one SIGTERM (so what the editor left behind
lived on).  This module is where all of that is decided once:

- ``Editor.start`` / ``Client.start`` / ``Owner.start_service``: one
  launcher.  The environment is built from a whitelist, never copied from
  the machine; the display must be one this owner started; every process
  runs in its own session, ends with pytest (PR_SET_PDEATHSIG on Linux),
  logs into the row's own folder, and is recorded in the ``Ledger`` with a
  pidfd (a kqueue watch on macOS) before anything waits on it.
- ``wait_for``: every wait is for a named event, stretched by
  XWPE_TEST_WAIT_SCALE, and a timeout says which event and which scale.
- ``OwnedProcess.end``: SIGTERM, the editor's own end ladder, SIGKILL, then
  the sweep: what the process left behind is found, ended, reaped and
  reported, and the row errors.  On Linux the owner is a child subreaper
  (set by the session fixture, never at import), so orphans of an editor
  come back to pytest; only processes that were in the editor's tree when
  it was ended, or in one of the sessions that tree used, are candidates,
  and so is any ended child outside pytest's session that no Popen of this
  process still owes a wait (a debugger whose editor the row killed, a
  detached upkeep process): it is collected at the next sweep.
  A process a Popen of this process still owes a wait is never collected,
  and a running process the test body started itself is never signalled.
- the ``load`` fixture: XWPE_TEST_LOAD=<n> busy processes, owned and ended
  like any other, so a row can be run under a known CPU load.
- ``reject_reruns``: a graphical conftest calls it from
  ``pytest_configure`` so a run cannot hide a flaky row behind a rerun.
- ``Terminal.start`` / ``Terminal.run``: the editor on a pty, or run to
  completion, with the same whitelist and no display variable at all.
- ``tool_env`` / ``run_tool`` / ``run_nested``: a short tool, bounded, on the
  ledger, with an environment built from the whitelist and never a copy of the
  machine's; ``inherit=`` names the one more variable a row needs.
- ``run_nested_cut_on_mark``: a nested run cut once a row of it has left its
  mark, the way a job's own cut (tests/harness/job_cut.py) cuts it, so the cut
  is an event and not a deadline a loaded runner runs out of first.
- ``current`` / ``install``: the process's owner, for code that is not a
  fixture.
- ``OwnedProcess.end_for_row``: the end a driver calls where an error would
  hide the row's own failure (the exit of a ``with`` block); what the process
  left is held and the row's last word (``Owner.end_since``, run by the root
  fixtures) names it.
- ``is_shared_server``: the build server an editor starts for a language
  server is shared with the user's tools and the next row, so the sweep never
  signals it.

Only /proc/<pid>/stat and /proc/<pid>/cwd of other processes are read,
never their command lines or environments.
"""
import atexit
import codecs
import collections
import contextlib
import ctypes
import errno
import faulthandler
import fcntl
import functools
import glob
import itertools
import os
import pwd
import re
import resource
import select
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import traceback
import weakref

import harness_tmp
import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import engine_guard  # noqa: E402
import procinfo  # noqa: E402  (needs HERE on the path)
import typed_keymap  # noqa: E402  (needs HERE on the path)

IS_LINUX = procinfo.IS_LINUX
IS_MACOS = procinfo.IS_MACOS

# prctl(2) options this module uses (linux/prctl.h).
PR_SET_PDEATHSIG = 1
PR_SET_CHILD_SUBREAPER = 36
PR_GET_CHILD_SUBREAPER = 37

PROC_ROOT = "/proc"
# Fields of /proc/<pid>/stat after the command name: the state is the first
# (field 3 of the whole line), then ppid, pgrp and session.
STAT_STATE, STAT_PPID, STAT_PGRP, STAT_SESSION = 0, 1, 2, 3
# Field 22 of the whole line: when the process started, in clock ticks
# since boot.  A pid and its start time name one process for good.
STAT_STARTTIME = 19
ZOMBIE = "Z"

WAIT_SCALE_VAR = "XWPE_TEST_WAIT_SCALE"
LOAD_VAR = "XWPE_TEST_LOAD"
# Set to 0 only to show that a leaking row is caught by the sweep and by
# nothing else: with it off the stand-in's grandchild survives its row.
# The rows of test_gui_owner.py end their own grandchild by its pidfd; any
# other row run with it off leaves what its editor left running, so after
# such a run look for leftovers and end each one by its exact pid.
SWEEP_VAR = "XWPE_TEST_OWNER_SWEEP"

DEFAULT_POLL_S = 0.05
# The longest stretch read_for reads without looking at the row's budget.
# The same grain as wpe_driver.TURN_S, which is not imported here.
TURN_READ_S = 0.4
# After SIGKILL a process ends as soon as the kernel delivers it; this is
# only the bound on that, before the scale.
KILL_WAIT_S = 2.0
# The bound for a process that was killed before the sweep came and that the
# kernel is still taking down, before the scale: the end of a sandbox writes
# out the file system its layer lies on, 21 s measured beside a large copy.
TAKEN_DOWN_WAIT_S = 30.0
# How long a process the owner started without its own end ladder (a
# server, a client, a busy process) gets after SIGTERM, before the scale.
SERVICE_GRACE_S = 2.0
# How long what an editor left is given to end by itself before it counts as
# a leak, before the scale.
LEFTOVER_GRACE_S = 2.0
# Every sweep round ends one level of what was left: a killed process's
# own children come back to the subreaper and are found by the next round.
SWEEP_MAX_ROUNDS = 16
# How many times pytest's children lists are read while its threads keep
# ending during the read, before the full scan of /proc is used instead.
CHILDREN_READ_ROUNDS = 4
# The path of a Unix socket must fit sun_path (108 bytes with its NUL);
# a runtime folder deeper than this leaves no room for the socket name.  The
# limit and the rule that picks the folder for a runtime path are
# harness_tmp's; this is the same number, for the backstop check.
SOCKET_PATH_MAX = harness_tmp.SOCKET_PATH_MAX
REAL_SESSION_RUNTIME = "/run/user/"
MS_PER_S = 1000.0

UTF8_LOCALE = "en_US.UTF-8"
TEST_SHELL = "/bin/sh"
FONT_SIZE = "10"
WL_WIDTH, WL_HEIGHT = "1024", "768"
BACKENDS = ("x11", "wayland")

# Where each editor's own TMPDIR is made (<process root>/o<N>/edtmp/<n>, in
# the root harness_tmp keeps for the process) and the start of the name of
# the temporary folder the editor makes inside it.
EDITOR_TMP_DIR = "edtmp"
# The names of the folders an owner takes in its group: the tool farm, the
# tool home, and one runtime folder per compositor (numbered by the group).
FARM_FOLDER = "farm"
TOOL_HOME_FOLDER = "tool"
RUNTIME_FOLDER = "rt"
EDITOR_RUN_FOLDER_PREFIX = "xwpe_"

# Passed through from the machine when set: where the tools are, and the
# options of a sanitizer build.  Nothing else of the machine's environment
# reaches a process this owner starts.  TMPDIR stays here for services, tools
# and nested runs; an editor never gets the machine's value (Owner.editor_tmp).
PASS_THROUGH = ("PATH", "TMPDIR", "RUSTUP_HOME", "CARGO_HOME", "JAVA_HOME",
                "GOPATH", "GOMODCACHE", "LD_LIBRARY_PATH", "ASAN_OPTIONS",
                "UBSAN_OPTIONS", "LSAN_OPTIONS")
# A row's HOME is new, and there gopls has go download its telemetry's module,
# and a go.mod can ask for a newer toolchain: a row's go fetches neither.
GO_STAYS_OFFLINE = {"GOPROXY": "off", "GOTOOLCHAIN": "local"}
# The editor's trace files, passed to an editor on a terminal when set in the
# machine's environment (CI and developers trace a whole run that way) and not
# set by the row itself.
TRACE_PASS_THROUGH = ("XWPE_UI_TRACE", "XWPE_LSP_TRACE", "XWPE_AI_TRACE",
                      "WPE_TRACE_FILE")
# The terminal size variables would override the window's own size.
NEVER_PASSED = ("LINES", "COLUMNS")
# Names a row may never inherit from the machine, whatever it asks for: the
# display, bus, authority and agent sockets lead a process to the user's own
# session, and HOME is the row's folder.
NEVER_INHERITED = ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET",
                   "XDG_RUNTIME_DIR", "HOME", "XAUTHORITY",
                   "DBUS_SESSION_BUS_ADDRESS", "SSH_AUTH_SOCK", "GPG_AGENT_INFO",
                   engine_guard.REAL_ENGINE_VAR, engine_guard.TOOLS_VAR)
# The machine's PATH as it was when this module was imported, before any row
# changed it: the tool farm of every owner is made from it (engine_guard.py).
MACHINE_TOOLS = engine_guard.MachineTools.from_path(os.environ.get("PATH"))
# What a nested run of the harness needs from the machine: which editor it
# tests and how it scales its waits.
HARNESS_VARS = ("WPE_BIN", "XWPE_BIN", "XWPE_TEST_WAIT_SCALE",
                "XWPE_TEST_SETTLE_MS", "XWPE_TEST_OS")
# The row's folder holds the names (never the values) it inherited.
INHERITED_FILE = "env-inherited.txt"

TERM_NAME = "xterm-256color"
COLS, ROWS = 80, 30
# struct winsize: rows, cols, xpixel, ypixel.
PTY_WINSIZE_FORMAT = "HHHH"
STDIN_FD, STDOUT_FD = 0, 1

# How a launched process's standard streams are wired (see Owner.launch);
# the third way is an int: the slave side of a pty the row reads.
LOG = "log"          # stdout and stderr to <log_dir>/<kind>.log, stdin empty
PIPES = "pipes"      # stdin and stdout pipes for the row, stderr to the log
PIPES_MERGED = "pipes-merged"   # stdin and stdout pipes, stderr written into stdout
PIPES_ALL = "pipes-all"         # stdin, stdout and stderr pipes for the row

# Which step of the child's setup failed, written by the child to a pipe the
# launcher reads, so each failure is reported in its own words.
STAGE_DEATH_SIGNAL = b"d"
STAGE_CONTROLLING_TTY = b"t"

SCREEN = "1024x768x24"
SERVER_START_S = 20.0
# The Xvfb option that keeps the server's state when its last client leaves.
X_SERVER_NORESET = "-noreset"
# Where the owner gives each X server its number (macOS, or a row that sets the
# variable to 1): the numbers it tries, how many starts it makes before it
# gives up, and the folder where a server keeps its socket.
X_NUMBERED_VARIABLE = "XWPE_TEST_X_NUMBERED"
X_NUMBER_FIRST = 100
X_NUMBER_SPAN = 400
X_NUMBER_TRIES = 8
X_SOCKET_DIR = "/tmp/.X11-unix"
# Where a helper that links Xlib finds its header: the system's own folder, then
# the prefixes XQuartz and Homebrew install it in (a job's own, if X11_PREFIX_VARIABLE).
X11_SYSTEM_HEADER = "/usr/include/X11/Xlib.h"
X11_PREFIX_VARIABLE = "XWPE_TEST_X11_PREFIX"
X11_PREFIXES = ("/opt/X11", "/opt/homebrew", "/usr/X11R6", "/usr/local")
COMPOSITOR_START_S = 20.0
# The longest the keyboard layout may take to compile and load into a server,
# and the folder (below the owner's tool folder) it is written to.
KEYMAP_LOAD_S = 30.0
KEYMAP_DIR = "xkb"
# How many bytes the server's display-number pipe is read in.
DISPLAY_LINE_MAX = 64
# Errors of pidfd_open that mean "not here" (an old kernel, a container's
# filter), not "that process is gone".
PIDFD_UNAVAILABLE = (errno.ENOSYS, errno.EPERM, errno.EACCES, errno.EINVAL)
POLL_WATCH_INTERVAL_S = 0.01
# The kinds of process start_service starts in the short tool folder: the
# third-party servers, whose limits (a working directory, a socket path) are
# theirs and not the editor's.
THIRD_PARTY_SERVER_KINDS = ("server", "compositor", "wm")
# How often an editor that is being ended has its terminal read, so what it
# writes on its way out never fills the terminal and blocks it.
TERMINAL_DRAIN_POLL_S = 0.02
TERMINAL_READ_CHUNK = 65536
# After a process has ended, what it wrote last is read for at most this long
# (before the scale).
FINAL_DRAIN_S = 1.0
# A build server the editor starts for a language server or a program (the
# Scala build server, Bloop) is shared with the user's own tools and with the
# next row; it is not what a row leaves behind and the sweep never signals
# it.  It is the process with this command name whose working directory is
# under this folder of the user's real home (Java ignores HOME, so the folder
# is the same whatever HOME a row has).
SHARED_SERVER_COMM = "java"
SHARED_SERVER_FOLDER = os.path.join(".local", "share", "scalacli", "bloop")


# The start of the reason of a recorded incoherence (wpe_driver.incoherence()),
# the text tests/harness/harness.py reads and tests/conftest.py guards.
INCOHERENCE_PREFIX = "INCOHERENCE: "


class OwnerFailure(AssertionError):
    """A failure the test owner found: a timeout, a crash, a leak, a refused
    program.  It is never the failed assertion of a known incoherence, so the
    conftest ends an xfail that one of these caused (a crash must not hide
    behind a recorded gap)."""


class RowOverBudget(BaseException):
    """A row ran past the budget its clock gave it and was ended.

    It is a BaseException on purpose, and not an OwnerFailure: a row that
    waits in a loop with `try: ... except Exception: pass` or `except
    AssertionError` would swallow an AssertionError and go on, and a row that
    hangs would pass.  Nothing a row writes in the ordinary way can catch
    this one, so it always ends the row, and the conftest (tests/conftest.py)
    reads it as a failure even in a row marked as a known gap."""


class OwnerTimeout(OwnerFailure):
    """A named event did not happen within its scaled deadline."""


class OwnerRefused(RuntimeError):
    """The launcher refused to start something it could not own safely."""


class EngineReached(OwnerFailure):
    """A row ran a program the tool farm denies (engine_guard.py)."""


class LeakedProcesses(OwnerFailure):
    """A row ended and left processes behind; the sweep ended them."""


class LeakedFolder(OwnerFailure):
    """An editor that ended in an orderly way left its temporary folder
    behind; the owner removed it."""


def is_account_data(path):
    """True when the realpath of @path is the home folder of the account
    running the tests (what the password file says) or inside it: the user's
    own engine logins are there, whatever link reaches them."""
    own = os.path.realpath(pwd.getpwuid(os.getuid()).pw_dir)
    real = os.path.realpath(path)
    if _SESSION_BASETEMP is not None and _is_inside(real, _SESSION_BASETEMP):
        # The session's own scratch is never the user's login, even when the
        # temporary folder is inside the home; a link from there to the real
        # login resolves outside it and is judged below.
        return False
    return _is_inside(real, own)


def _is_inside(real, folder):
    """True when the realpath @real is the realpath of @folder or below it."""
    folder = os.path.realpath(folder)
    return real == folder or real.startswith(folder.rstrip(os.sep) + os.sep)


# The session's pytest basetemp, noted by note_session_basetemp.
_SESSION_BASETEMP = None


def note_session_basetemp(folder):
    """Note the session's pytest basetemp (the session fixture calls this at
    its start).  It only says which folder is the suite's own scratch, so
    is_account_data and path_scratch_folders can tell a row's stand-in or
    fake login there from the user's.  It places nothing: where the owner's
    folders go is harness_tmp's."""
    global _SESSION_BASETEMP
    _SESSION_BASETEMP = folder


def path_scratch_folders(row_folders):
    """The folders whose PATH entries a row keeps: its own @row_folders (the
    working folder, the HOME), the session's pytest basetemp and the roots of
    this process.

    A row puts its stand-in tools in a folder beside its working folder (a
    sibling of tmp_path) or in a folder harness_tmp made for it.  On a CI
    runner both can be under the real HOME, so without this the guard would
    take such a stand-in for the user's own tool folder and drop it, and the
    editor would run the real program.  The basetemp and the roots are the
    suite's scratch, never the user's folders, so keeping what lies inside
    them keeps the guard's purpose."""
    folders = list(row_folders) + list(harness_tmp.process().root_paths())
    if _SESSION_BASETEMP is not None:
        folders.append(_SESSION_BASETEMP)
    return folders


def session_error(stray_hits, late):
    """The error that fails the session, or None.

    It collects both what the tool farm denied when no row was running
    (@stray_hits, lines) and the processes left at the session's end (@late,
    leaks) before raising either, so one never hides the other.  It is an
    EngineReached when a denied program ran, else LeakedProcesses."""
    problems = []
    if stray_hits:
        problems.append("a program the tool farm denies ran when no row was "
                        "running:\n  %s" % "\n  ".join(stray_hits))
    if late:
        problems.append("left at the session's end, now ended "
                        "(LeakedProcesses):\n  %s"
                        % "\n  ".join(leak.describe() for leak in late))
    if not problems:
        return None
    kind = EngineReached if stray_hits else LeakedProcesses
    return kind("\n".join(problems))


class OutputHandlerFailed(OwnerFailure):
    """A driver's handler for what an editor wrote raised an error while the
    owner was ending the editor; reported at the row's end."""


class EndFailed(OwnerFailure):
    """A process the owner started did not end even after SIGKILL."""


class DisplayProtocolError(OwnerFailure):
    """An editor's log holds a display protocol error or a lost-display line."""


class KeysHoldLeftOpen(OwnerFailure):
    """An editor's trace says a waiting box's hold of the keys typed before it
    was never released ("keys hold left open"): the keys were stranded until a
    reader found them, so the box that made the hold has a path that leaves it
    without its release."""


class WaitOutsideScope(OwnerFailure):
    """An editor's assistant trace says a wait ran outside every family
    ("kept wait outside a scope"): a stretch of the assistant waited for a
    command with no level of the wait owner around it, so it had no box, no
    Esc and no limit of its own."""


class TaskStepUnderWait(OwnerFailure):
    """An editor's assistant trace says a step of a task ran while a wait was
    up ("task step under a kept wait"): the task's driver may not take a step
    under a wait, because the step's frames sit above the wait's."""


class QuestionNotAsked(OwnerFailure):
    """An editor's trace says a box was kept from opening inside a background
    job ("question not asked"): the code that asked it has no place to ask
    from, so the question must move to the user's key or to the turn.  A row
    that provokes one on purpose says so with expect_not_asked."""


# What an editor's own traces must never say, judged when the row ends it:
# (the variable that names the trace, the line, the failure it is).
TRACE_FAULTS = (
    ("XWPE_UI_TRACE", b"keys hold left open", KeysHoldLeftOpen),
    ("XWPE_AI_TRACE", b"kept wait outside a scope", WaitOutsideScope),
    ("XWPE_AI_TRACE", b"task step under a kept wait", TaskStepUnderWait),
    ("XWPE_UI_TRACE", b"question not asked", QuestionNotAsked),
)


class UnexpectedExit(OwnerFailure):
    """An editor ended by itself with a crash signal or a non-zero code."""


class SanitizerReport(OwnerFailure):
    """A sanitizer build of the editor reported a fault: an address it may not
    touch, undefined behaviour, or memory it leaked.  The message holds the
    report."""


SANITIZER_LINES_SHOWN = 40         # lines of a report a failure shows; the file has the rest
SANITIZER_MARK = b"__asan_init"    # the name every program built with -fsanitize=address asks for
SANITIZER_KINDS = ("wpe", "xwpe")  # the editors; a tool of the row keeps its environment
SANITIZER_LOG = re.compile(r'(?:^|[:, ])log_path=(?:"([^"]*)"|([^:, ]*))')


@functools.lru_cache(maxsize=None)
def _holds_the_sanitizer(path, _size, _mtime):
    """Does the program at path ask for AddressSanitizer?  Read once for a
    build: its size and time are part of the question."""
    with open(path, "rb") as fh:
        return SANITIZER_MARK in fh.read()


def is_sanitizer_build(program):
    """Was program built with AddressSanitizer?  False when it cannot be read."""
    try:
        found = os.stat(program)
        return _holds_the_sanitizer(program, found.st_size, found.st_mtime_ns)
    except OSError:
        return False


def sanitizer_report_path(env):
    """Where env sends the reports of a sanitizer build, or None."""
    found = SANITIZER_LOG.search((env or {}).get("ASAN_OPTIONS", ""))
    return (found.group(1) or found.group(2) or None) if found else None


SANITIZER_PATH_ROOM = 3996         # a longer log_path ends a sanitizer build before its first line
_long_reports = itertools.count(1)


def _sanitizer_report_place(log_path, short_folder):
    """The path the reports of an editor with the log @log_path begin with:
    beside that log, or in the folder @short_folder() makes when a row's own
    folder is too deep for the sanitizer."""
    place = os.path.abspath(log_path) + ".sanitizer"
    if len(os.fsencode(place)) <= SANITIZER_PATH_ROOM:
        return place
    return os.path.join(short_folder(), "deep-%d.sanitizer" % next(_long_reports))


def sanitizer_report_env(env, kind, program, log_path, short_folder):
    """env with a place for the reports of a sanitizer build of the editor.

    A report on stderr is painted over by the editor itself.  A row that names
    its own log_path keeps it, and a build with no sanitizer keeps env as it
    is.  Where the row puts a library in front of the editor (LD_PRELOAD), the
    sanitizer is told so: it refuses to start behind another library."""
    if kind not in SANITIZER_KINDS or env is None or not is_sanitizer_build(program):
        return env
    options = [env["ASAN_OPTIONS"]] if env.get("ASAN_OPTIONS") else []
    if env.get("LD_PRELOAD"):
        options.append("verify_asan_link_order=0")
    if not sanitizer_report_path(env):
        options.append('log_path="%s"' % _sanitizer_report_place(log_path, short_folder))
    return dict(env, ASAN_OPTIONS=":".join(options))


class DisplayDied(OwnerFailure):
    """A display server, compositor or window manager that a row's display
    cycle (tests/display_state.py) judges was found dead when the row ended
    it, or between two rows.  The message names the signal or code and the
    last lines of the service's own log."""


# How many lines of a dead service's log its failure message quotes.
SERVICE_LOG_TAIL_LINES = 5


# Lines that say an editor lost its display, as the display libraries and
# the editor itself print them, at the start of a line of the editor's log.
# The libwayland text is pinned to libwayland-client 1.26.0
# (display_handle_error: "%s#%u: error %d: %s", and
# "[destroyed object]: error %d: %s" when the object is gone; the send
# failures "Error sending request for wl_surface.damage_buffer: Broken
# pipe" and "Error marshalling request for ...", which are all a client
# prints when the compositor cut it off mid-request); Xlib's are
# "X connection to %s broken" and "XIO:  fatal IO error"; the last is the
# editor's own line when it ends because the display went away.  Check them
# again when the libwayland major or minor version changes.
DISPLAY_ERROR_LINE = re.compile(
    r"^(?:(?:\S+#\d+|\[destroyed object\]): error \d+: "
    r"|Error (?:sending|marshalling) request for \S+: "
    r"|X connection to .* broken"
    r"|XIO: "
    r"|xwpe: connection to .* lost: )")

# Signals that mean the editor crashed, whoever sent the end.  The editor's
# crash handler catches every one of them, writes its crash file and raises
# the signal again with the default action, so each leaves a core.
CRASH_SIGNALS = (signal.SIGSEGV, signal.SIGABRT, signal.SIGBUS,
                 signal.SIGFPE, signal.SIGILL, signal.SIGQUIT,
                 signal.SIGTRAP, signal.SIGSYS)
# The only signals a row or the user sends to end an editor on purpose; an
# editor found dead by any other signal before the row ended it is flagged.
QUIET_SIGNALS = (signal.SIGTERM, signal.SIGHUP)


def display_errors(text):
    """The lines of an editor's log that report a lost display.

    A graphical row is only honest when its editor never had its display
    taken away by a protocol error or a broken connection: such an editor
    lingers with no window and a row that only checks "still running" or
    "text saved" passes over it.  This reads text, the editor's own log,
    and returns the matching lines in order; a process that only inherited
    the editor's standard error (a clipboard helper) writes into the same
    file and is not told apart, so a row whose child is expected to print
    such a line says so with ``expect_display_loss``.  A line of a log the
    owner keeps for another process is never given to this function.  A row
    whose editor writes to a pty (stdio=<pty>, the XWPE_TEST_PTY rows) has
    an empty log, so nothing is scanned for it."""
    return [line for line in text.splitlines()
            if DISPLAY_ERROR_LINE.match(line)]


def unexpected_exit_text(returncode, by_ladder=False):
    """A phrase naming the exit when a row did not ask for it, else None.

    An editor found dead before the row ended it is flagged for a non-zero
    code and for every signal but SIGTERM and SIGHUP; exit 0 is a normal
    quit.  An editor the owner's ladder ended (by_ladder) is flagged only
    for a crash signal, since SIGKILL is the ladder's own last step."""
    if returncode is None or returncode == 0:
        return None
    if returncode < 0:
        number = -returncode
        name = signal.Signals(number).name
        if by_ladder:
            return "killed by %s" % name if number in CRASH_SIGNALS else None
        if number in QUIET_SIGNALS:
            return None
        return "killed by %s" % name
    if by_ladder:
        return None
    return "exited with code %d" % returncode

# ---------------------------------------------------------------------------
# Waiting by event


def wait_scale():
    """The factor every deadline is stretched by on a slow or loaded host.

    A row run on a sanitizer build or a busy CI runner sets
    XWPE_TEST_WAIT_SCALE instead of each row growing its own margins."""
    text = os.environ.get(WAIT_SCALE_VAR, "") or "1"
    scale = float(text)
    if scale <= 0:
        raise ValueError("%s must be positive, not %r" % (WAIT_SCALE_VAR, text))
    return scale


def scaled(seconds):
    """seconds stretched by the wait scale."""
    return seconds * wait_scale()


def _timeout_message(waited, scale, what, state):
    """The text of an OwnerTimeout: the event, how long, at which scale."""
    return "waited %.1f s (scale %.1f) for %s; last state: %s" % (
        waited, scale, what, state)


def wait_for(event_fn, what, timeout, poll=DEFAULT_POLL_S, state_fn=None):
    """Return event_fn's first true value, polling until timeout * scale.

    A row uses it to wait for the thing it needs (a window, a frame, a log
    line) instead of sleeping, so it goes on as soon as the event happens
    and, when the event never does, fails with a message naming the event,
    the deadline and the scale, plus state_fn's picture of what was there
    instead.

    Ready is true, so an event returns a true value once it happens and a
    false one (None, 0, "") while it has not: an event whose ready value can
    be false must return something else that names it (a display's ":0", not
    the number 0)."""
    scale = wait_scale()
    deadline_s = timeout * scale
    start = time.monotonic()
    ROW_CLOCK.note_wait(what)
    while True:
        ROW_CLOCK.check()
        value = event_fn()
        if value:
            return value
        if time.monotonic() - start >= deadline_s:
            break
        _pass_turn(poll)
    state = state_fn() if state_fn is not None else repr(value)
    raise OwnerTimeout(_timeout_message(deadline_s, scale, what, state))


def holds_within(event_fn, what, timeout, poll=DEFAULT_POLL_S):
    """True once event_fn is true, False when timeout * scale run out.

    For a row that goes on to assert the state itself (with its own message)
    and does not want a timeout to raise first.  It waits as wait_for does,
    so the terminals that asked to be read are read meanwhile."""
    try:
        wait_for(event_fn, what, timeout, poll=poll)
    except OwnerTimeout:
        return False
    return True


def read_for(seconds, what):
    """Let @seconds (stretched by the wait scale) go by while the terminals
    that asked to be read are read; returns nothing.

    For a row that holds a raw pty (Terminal.start with on_output and
    read_in_waits) and wants a quiet window after a key: the editor's
    answer, or the proof that it paints nothing more.  The window is cut into
    turns of at most TURN_READ_S so the row's budget is checked between
    them.  A row whose owner holds no such process is refused: with none the
    window would be a plain sleep, which reads nothing."""
    if not _waited_processes():
        raise OwnerRefused("read_for(%r): the owner holds no process started "
                           "with read_in_waits, so nothing would be read"
                           % what)
    left = scaled(seconds)
    ROW_CLOCK.note_wait(what)
    while left > 0:
        ROW_CLOCK.check()
        turn = min(left, TURN_READ_S)
        _pass_turn(turn)
        left -= turn


def hold_for(seconds, why):
    """Hold the row for @seconds (stretched by the wait scale) of real time.

    For a row that stopped a process on purpose (SIGSTOP) and must keep it
    stopped for a time the product answers to: the stopped time is the
    subject, so no event can end it early.  It is the one sleep a row may
    make; every other wait is for an event.  @why names what is being held
    and why, for the row's budget and its failure text.  The hold is cut
    into turns of at most TURN_READ_S so the row's budget is checked between
    them, and the terminals that asked to be read are read meanwhile."""
    left = scaled(seconds)
    ROW_CLOCK.note_wait(why)
    while left > 0:
        ROW_CLOCK.check()
        turn = min(left, TURN_READ_S)
        _pass_turn(turn)
        left -= turn


def _waited_processes():
    """The owned processes whose terminals are read while a row waits: those
    that asked for it (Terminal.start read_in_waits) and have not ended.

    The owner is read, never made: a wait in a row that owns nothing has
    nothing to read."""
    if _CURRENT is None:
        return []
    return [owned for owned in _CURRENT.ledger.entries()
            if owned.read_in_waits and not owned.ended]


def _pass_turn(seconds):
    """Let @seconds go by in a wait, reading the terminals that asked to be
    read (see _waited_processes).

    With none, a sleep, as a wait for a process that has no terminal.  With
    some, it does what the end's wait does (_wait_ended_reading): read what
    is ready from each, then one select over all their descriptors for what
    is left of @seconds, so an editor that writes more than a terminal holds
    is never blocked in its own write while the row waits for the line it
    writes after.  A row that runs out of its budget while reading is cut at
    the wait's next ROW_CLOCK.check, never inside the read."""
    processes = _waited_processes()
    if not processes:
        time.sleep(seconds)
        return
    deadline = time.monotonic() + seconds
    while True:
        for owned in processes:
            owned._read_waited(deadline)
        left = deadline - time.monotonic()
        if left <= 0:
            return
        fds = [fd for owned in processes for fd in owned._waited_fds()]
        if not fds:
            time.sleep(left)
            return
        try:
            select.select(fds, [], [], left)
        except (OSError, ValueError):
            pass        # a closed descriptor: the next read drops its source


# TIOCGPTN on Linux: the number of the pty a master descriptor holds.  Every
# pty master is /dev/ptmx to fstat, so two masters differ only by this number.
PTY_NUMBER_IOCTL = 0x80045430


def descriptor_identity(fd):
    """What the descriptor number @fd names now: (device, inode, rdev, pty
    number or None), or None when it is not open.

    A drain source is kept by number.  A row that closes an editor's terminal
    itself leaves the number in the owner's list, and the next descriptor the
    row opens may take it; comparing this identity with the one taken when the
    source was added tells the two apart, so the owner never reads another
    pipe into an editor's screen.  Two terminals that are the same pty number
    in turn (the first closed, a second opened at once with the same number)
    are not told apart; no row does that."""
    try:
        info = os.fstat(fd)
    except OSError:
        return None
    try:
        raw = fcntl.ioctl(fd, PTY_NUMBER_IOCTL, b"\0" * 4)
        number = struct.unpack("I", raw)[0]
    except OSError:
        number = None
    return (info.st_dev, info.st_ino, info.st_rdev, number)


def read_waited_sources():
    """Read once, with no wait, what the terminals that asked to be read hold.

    A driver's own wait (wpe_driver.wait_until, ended_within) calls it after
    reading its own session, so a row with two editors that waits on one
    does not leave the other blocked in a write.  The look is bounded by
    TERMINAL_DRAIN_POLL_S, so a flood cannot hold the wait."""
    deadline = time.monotonic() + TERMINAL_DRAIN_POLL_S
    for owned in _waited_processes():
        owned._read_waited(deadline)


def read_trace(path):
    """The text of the trace file at @path (a str or a Path).

    The one place a row opens an editor's trace, so a byte the editor wrote
    that is not UTF-8 reads as a replacement character and never fails the
    row.  Raises OSError when the file is not there."""
    with open(path, encoding="utf-8", errors="replace") as fh:
        return fh.read()


def trace_text(path):
    """The trace's text at @path, "" while the editor has not made the file."""
    try:
        return read_trace(path)
    except OSError:
        return ""


RUN_FOLDER_SAID = "run folder "
RUN_FOLDER_REFUSED = "run folder: "


def run_folder_said(path):
    """The folder the editor's trace at @path says it made (`run folder
    <path>`, the line after any `run folder: TMPDIR refused` or `cannot hold
    it` line), or None while it has said nothing."""
    found = [line[len(RUN_FOLDER_SAID):] for line in trace_text(path).splitlines()
             if line.startswith(RUN_FOLDER_SAID)]
    return found[-1] if found else None


def run_folder_refusal(path):
    """The editor's own `run folder: ...` lines of the trace at @path, one
    text, "" when it said none: why it did not use the TMPDIR it was given."""
    return "\n".join(line for line in trace_text(path).splitlines()
                     if line.startswith(RUN_FOLDER_REFUSED))


def editor_run_folder(path, tmo):
    """The folder the editor says it made for its run, waited for in the
    trace at @path for @tmo seconds (scaled).  A row asks the editor where
    its folder is, never a copy of the editor's rules (a walk of the owners
    of the folders on the way), which can differ from them."""
    wait_for(lambda: run_folder_said(path) is not None,
             "the editor to say where its run folder is", tmo,
             state_fn=lambda: trace_text(path)[-400:])
    return run_folder_said(path)


def trace_line(path, needle):
    """The first line of the trace at @path that holds @needle, or ""."""
    for line in trace_text(path).splitlines():
        if needle in line:
            return line
    return ""


# What the editor's traces say once a question is on the screen and has
# dropped what was typed before it.  A line that only says the box is open
# (`changeset n=`, `box <what> open`) is written before the question settles,
# and a key sent after it but before the settle is dropped, correctly.
REVIEW_SETTLED = "changeset review settled"
# The second of silence a question of the assistant waits for before a plain
# key answers it is the rule of tests/test_ai_net_events.py and of the rows
# beside it, which keep it: they pass KEEP_ANSWER_SILENCE.  Every other row of
# the assistant is about something else and answers at once, as it did, by the
# one seam of the editor that asks for a tick instead of ten.
KEEP_ANSWER_SILENCE = "XWPE_KEEP_ANSWER_SILENCE"
ANSWER_SILENCE_SEAM = "ai-answer-quiet:1"


def answer_silence_seam(extra):
    """@extra (the variables of an editor a row starts) with the seam that lets
    a plain key answer at once, unless the row keeps the second
    (KEEP_ANSWER_SILENCE), the assistant is off, or the row set its own guard."""
    if extra.pop(KEEP_ANSWER_SILENCE, None) is not None:
        return extra
    if extra.get("XWPE_AI_ENABLE") != "1":
        return extra
    if "XWPE_TEST_SEAMS" in extra and extra["XWPE_TEST_SEAMS"] != "1":
        return extra
    faults = [f for f in (extra.get("XWPE_TEST_FAULT") or "").split(",") if f]
    if any(f.startswith("ai-answer-quiet") for f in faults):
        return extra
    extra["XWPE_TEST_FAULT"] = ",".join(faults + [ANSWER_SILENCE_SEAM])
    extra["XWPE_TEST_SEAMS"] = "1"
    return extra


# The assistant's question is on the screen and settled; and, a full second
# later with no key at all, the editor says it takes a plain key as an answer.
QUESTION_SETTLED = "question settled"
QUESTION_QUIET = "question quiet for a second"
# A review that stands where the user asked for something else takes no plain key and counts no second: it reads
# answers once he armed it (Alt-A O, a click).
QUESTION_UNASKED = "question opens unarmed: he asked for something else"
QUESTION_ARMED = "question armed"

# The trace lines that say the review has its answer: a list of changed files,
# or none.  A bare "changeset" is NOT such a line: the review's own waiting box
# writes "changeset round wait open" (and the revert's, "changeset revert wait
# open") as soon as git has taken more than its quiet second, long before the
# review has an answer, and a row that stops at it ends the editor under the
# review.
REVIEW_OPENED = ("changeset n=", "changeset empty")

# The line a revert of all files ends with, whatever it reverted.
REVERT_ALL_DONE = "changeset revert all failed="


def review_opened(trace):
    """True when the trace text @trace holds the line of a review that has its answer."""
    return any(line in trace for line in REVIEW_OPENED)


# The question or the review a run brings while the user is in another window.
QUESTION_WAITS = "question waits for the user"


def go_to_the_review(editor, said, timeout, state_fn=None):
    """The review of a run started from a file waits there: wait for it, go to
    it with Alt-A O as a user does, and wait until it asks for keys.  @editor
    is the graphical editor's fixture, @said reads its assistant trace."""
    wait_for(lambda: QUESTION_WAITS in said(), "the review to wait for its key", timeout, state_fn=state_fn)
    editor.key("alt+a")
    editor.key_now("o")
    wait_for(lambda: REVIEW_SETTLED in said(), "the review, with its question asked", timeout, state_fn=state_fn)


QUIT_ASKS = "endwork ask kinds="          # the UI trace: the quit asks about work that would be lost
QUIT_ASKS_FOR_WORK = QUIT_ASKS + "ai-work"
QUESTION_READS_KEYS = "a second of silence is over"


def leave_and_end_the_work(editor, ui_said, timeout, state_fn=None):
    """He asked to leave while something of the assistant runs, a task or a program it left: wait until the quit's
    question reads keys and press its Quit; Enter would be Cancel.  @ui_said reads the editor's UI trace."""
    wait_for(lambda: QUESTION_READS_KEYS in ui_said().rpartition(QUIT_ASKS_FOR_WORK)[2]
             and QUIT_ASKS_FOR_WORK in ui_said(), "the quit's question to read keys", timeout, state_fn=state_fn)
    editor.key_now("q")


# The waiting box of a family (the editor's one wait, we_ai_wait.c) writes its
# own lines: `<trace> wait open after=N` when the box opens, `<trace> wait
# ignored=N` when it closes, `<trace> wait relaid` when it is laid out again,
# `<trace> wait quiet held` while a test holds the quiet second, and the ui
# line `keys hold <hold> ...` while the keys typed before it are kept.  A row
# whose subject is the box waits for one of these through the functions below,
# never on the family's bare word ("changeset round"): a row that wants the
# review itself waits on REVIEW_OPENED, and one that wants a revert to end on
# REVERT_ALL_DONE.  A family is a BoxFamily of the words the product gives it
# (we_ai_ws.c, WpeAiWaitWords: the trace prefix and the hold's name); the
# static check (tests/check_test_waits.py) fails when one is not a family of
# the product.  The family is not a string, so a row that names one holds no
# literal of a line the box writes.
BoxFamily = collections.namedtuple("BoxFamily", ("trace", "hold"))
ROUND_BOX = BoxFamily("changeset round", "round-wait")
HOOKS_BOX = BoxFamily("changeset hooks", "hooks-wait")
FINISH_BOX = BoxFamily("changeset finish", "finish-wait")
CHECKPOINT_BOX = BoxFamily("checkpoint", "checkpoint-wait")
LOOK_BEFORE_BOX = BoxFamily("look before", "look-before")
LOOK_AFTER_BOX = BoxFamily("look after", "look-after")
LOOK_REPLAY_BOX = BoxFamily("look replay", "look-replay")
WRITE_FACTS_BOX = BoxFamily("write facts", "write-facts-wait")
LEAVING_BOX = BoxFamily("changeset leaving", "leaving-wait")
REVERT_BOX = BoxFamily("changeset revert", "revert-wait")
STAGE_BOX = BoxFamily("changeset stage", "stage-wait")
GIT_VERSION_BOX = BoxFamily("changeset git version", "git-version-wait")
APPLY_BOX = BoxFamily("changeset apply", "apply-wait")
HISTORY_BOX = BoxFamily("changeset history", "history-wait")
COMMIT_FAMILY = BoxFamily("changeset commit family", "commit-family-wait")   # the level the whole commit is in; it opens no box
APPLY_REPLAY_BOX = BoxFamily("apply replay", "apply-replay-wait")
LOOK_LEAVING_BOX = BoxFamily("look leaving", "look-leaving")
DOOR_CHECK_BOX = BoxFamily("door check", "door-check-wait")
LEASE_BOX = BoxFamily("lease wait", "lease-wait")

# The two families a start can have without a box of its own: a waited run
# outside every level ("kept-wait") and a run nobody waits for, the assistant's
# own tool command ("unscoped").  The editor names them in the start line
# (we_ai_wait.c, wpe_ai_wait_start_family); the static check reads them there.
OUTSIDE_FAMILY = "kept-wait"
UNSCOPED_FAMILY = "unscoped"


# ---------------------------------------------------------------------------
# Where the editor is: the lines of a start
#
# Before each command the assistant starts, the editor writes
# `agent tool start n=<serial> family=<hold word>` at the last point before
# the fork, and `agent tool pid=<pid> n=<serial>` when it ran.  A row that
# needs "the round's first git" or "a start after Esc" reads these through
# the functions below and never counts the lines itself: the pairing is by
# the serial, so a look that starts its own git inside another start is
# paired right.  The literals of the two lines live here and in
# tests/git_standin.py only (rule WG of tests/check_test_waits.py).

START_FAMILY_LINE = "agent tool start n="
START_PID_LINE = "agent tool pid="
_START_LINE = re.compile(r"agent tool start n=(\d+) family=(\S+)$")
_PID_LINE = re.compile(r"agent tool pid=(\d+) n=(\d+)$")

ToolStart = collections.namedtuple("ToolStart", ("serial", "family", "pid", "at", "pid_at"))
ToolStart.__doc__ = """One command the assistant started: its serial, the family the editor said it
belongs to, the pid of its leader (None when the start did not run), the index of its start line in the
trace and the index of its pid line (None when it did not run)."""


def start_line(serial, family):
    """The line the editor writes before start @serial of @family (a hold word): for a row that writes a
    trace of its own to feed the readers below."""
    return "%s%d family=%s" % (START_FAMILY_LINE, serial, family)


def pid_line(pid, serial):
    """The line the editor writes when start @serial ran as @pid."""
    return "%s%d n=%d" % (START_PID_LINE, pid, serial)


class StartLinesUnpaired(OwnerFailure):
    """A pid line with no start line of its serial, or two lines of one serial:
    the editor's trace does not pair, so no row may say which start is which."""


def _pair_start_lines(lines):
    """The ToolStart of every start line of @lines (the trace's lines) in trace
    order; raises StartLinesUnpaired for a pid line no start line owns and for
    a serial said twice."""
    starts = {}
    for at, line in enumerate(lines):
        found = _START_LINE.search(line)
        if found is None:
            continue
        serial = int(found.group(1))
        if serial in starts:
            raise StartLinesUnpaired("start n=%d is said twice (lines %d and %d)"
                                     % (serial, starts[serial][2] + 1, at + 1))
        starts[serial] = [serial, found.group(2), at, None, None]
    for at, line in enumerate(lines):
        found = _PID_LINE.search(line)
        if found is None:
            continue
        serial = int(found.group(2))
        if serial not in starts:
            raise StartLinesUnpaired("line %d (%s) has no start line n=%d before it"
                                     % (at + 1, line, serial))
        if starts[serial][2] > at:
            raise StartLinesUnpaired("line %d (%s) comes before its start line (line %d)"
                                     % (at + 1, line, starts[serial][2] + 1))
        if starts[serial][3] is not None:
            raise StartLinesUnpaired("start n=%d has two pid lines (lines %d and %d)"
                                     % (serial, starts[serial][4] + 1, at + 1))
        starts[serial][3] = int(found.group(1))
        starts[serial][4] = at
    return [ToolStart(serial, family, pid, at, pid_at)
            for serial, family, at, pid, pid_at in sorted(starts.values(), key=lambda s: s[2])]


def tool_starts(path):
    """The commands the editor's trace at @path says it started, in trace order.

    A start with no pid line did not run (the fork failed or a refusal came
    first).  Raises StartLinesUnpaired when the lines do not pair."""
    return _pair_start_lines(_trace_lines(path))


def family_starts(path, family):
    """The pids of the starts of @family (a BoxFamily, or OUTSIDE_FAMILY and
    UNSCOPED_FAMILY as words) that ran, in order."""
    hold = getattr(family, "hold", family)
    return [s.pid for s in tool_starts(path) if s.family == hold and s.pid is not None]


_BOUND_LINE = re.compile(r"agent tool bound=(\d+) s n=(\d+)$")


def armed_bounds(path, family):
    """The seconds the deadline of each start of @family (a BoxFamily, or a
    family word such as UNSCOPED_FAMILY) was armed with, in trace order, read
    from the editor's trace at @path.  The bound line carries its start's own
    serial, so a start of another family (the checkpoint's git, which another
    bound holds) is never mixed in; a start that did not arm a deadline has no
    entry."""
    hold = getattr(family, "hold", family)
    lines = _trace_lines(path)
    armed = {}
    for line in lines:
        found = _BOUND_LINE.search(line)
        if found is not None:
            armed[int(found.group(2))] = int(found.group(1))
    return [armed[s.serial] for s in _pair_start_lines(lines)
            if s.family == hold and s.serial in armed]


def starts_after(path, pid):
    """The starts that came after the start whose leader is @pid: what was
    started after the one a row held or stopped.  Raises ValueError when no
    start has that pid."""
    starts = tool_starts(path)
    for i, start in enumerate(starts):
        if start.pid == pid:
            return starts[i + 1:]
    raise ValueError("no start with pid %d in %s" % (pid, path))


def first_start_after(path, needle):
    """The first start whose start line comes after the first trace line that
    holds @needle, or None while there is none."""
    lines = _trace_lines(path)
    seen = next((i for i, line in enumerate(lines) if needle in line), None)
    if seen is None:
        return None
    return next((s for s in _pair_start_lines(lines) if s.at > seen), None)


def command_start(path, nth=1):
    """The start of the @nth command the model asked for, or None while it does not run.

    The trace names a command (`agent tool=run_command`) before the checkpoint
    is taken, and starts it after: a row that takes the name for the start
    acts while the checkpoint's git still reads the folder."""
    starts = [s for s in tool_starts(path) if s.family == UNSCOPED_FAMILY and s.pid is not None]
    return starts[nth - 1] if len(starts) >= nth else None


def after_command_start(path, nth=1):
    """The trace from the start of the @nth command on, or "" while it does not run: a line such as
    `agent tool done` in it is the command's, not the checkpoint's."""
    start = command_start(path, nth)
    return "\n".join(_trace_lines(path)[start.at:]) if start is not None else ""


# ---------------------------------------------------------------------------
# Where the editor is: the lines of a command's end
#
# A command that outlives its limit is ended on the children's ladder, and the
# editor writes the instant of the deadline and of the end it reported on its
# own clock (`at_ms=`, the monotonic milliseconds the hold owner reads the same
# way).  A row that says a command got its grace takes the two apart; it never
# times the ladder with a clock of its own, which a slow or loaded machine
# moves and a sanitizer moves further.

_DEADLINE_LINE = re.compile(r"agent tool deadline after (\d+) s at_ms=(-?\d+)$")
_DONE_LINE = re.compile(r"agent tool done status=(-?\d+) timed_out=(\d+)"
                        r" most_reads=(\d+) at_ms=(-?\d+)$")

ToolDone = collections.namedtuple("ToolDone",
                                  ("status", "timed_out", "most_reads", "at_ms"))
ToolDone.__doc__ = """One command's end as the editor wrote it: its wait status (128 + the signal for one a
signal ended), whether the editor's own limit ended it, the most chunks one wake of the loop read of its
output, and the editor's instant of the report (its monotonic clock in ms)."""

ToolLadder = collections.namedtuple("ToolLadder",
                                    ("deadline_at_ms", "end_at_ms", "grace_s"))
ToolLadder.__doc__ = """One command the editor's own limit ended: the editor's instant of the deadline that
started the ladder, its instant of the end it reported (both its monotonic clock in ms), and the seconds
between them, which is the grace the command was given as the editor measured it."""


def tool_dones(path, after=None):
    """The end lines of the trace at @path, in trace order, as ToolDones.

    With @after, only the lines below the first one that holds it: a row that
    asks about one command starts at a line naming it (its approval), so the
    checkpoint's gits, which ended earlier, are not read as that command's
    end.  A row reads an end here and never pins the line's own text, which
    the editor may add a field to."""
    lines = _trace_lines(path)
    if after is not None:
        at = next((i for i, line in enumerate(lines) if after in line), None)
        if at is None:
            return []
        lines = lines[at + 1:]
    hits = [_DONE_LINE.search(line) for line in lines]
    return [ToolDone(*(int(word) for word in hit.groups()))
            for hit in hits if hit is not None]


def command_end(path, nth=1):
    """The end of the @nth command the model asked for, as a ToolDone, or None while it has none.

    An end line names no serial, and the looks around a command (the watch's git, the record's) write their own.
    A look that starts while the command is open ends before it, so the command's end is the first one below its
    start that no later start took: a row that picks an end by its place in the list reads a look's."""
    start = command_start(path, nth)
    if start is None:
        return None
    running = 0
    for line in _trace_lines(path)[start.at:]:
        if _PID_LINE.search(line) is not None:
            running += 1
        found = _DONE_LINE.search(line)
        if found is not None:
            running -= 1
            if running == 0:
                return ToolDone(*(int(word) for word in found.groups()))
    return None


def tool_end_ladders(path):
    """The commands the editor's limit ended, in trace order, as ToolLadders.

    A deadline is paired with the first end line after it; one whose end is
    not in the trace yet gives no ladder.  Other end lines (a checkpoint's git,
    a command that ended inside its limit) give none either."""
    ladders = []
    deadline = None
    for line in _trace_lines(path):
        found = _DEADLINE_LINE.search(line)
        if found is not None:
            deadline = int(found.group(2))
            continue
        found = _DONE_LINE.search(line)
        if found is not None and deadline is not None:
            end = int(found.group(4))
            ladders.append(ToolLadder(deadline, end, (end - deadline) / MS_PER_S))
            deadline = None
    return ladders


def family_started(path, family, tmo, nth=1):
    """Wait until the @nth command of @family has started (its pid line is in
    the trace) and return its leader's pid.

    The wait is the owner's: stretched by the scale, reading the editor's
    terminal meanwhile, and it fails at the deadline with the tail of the
    trace.  It is the event a row holds or acts at; no row counts starts."""
    hold = getattr(family, "hold", family)

    def started():
        pids = family_starts(path, family)
        return pids[nth - 1] if len(pids) >= nth else 0

    return wait_for(started, "start %d of the %s family" % (nth, hold), tmo,
                    state_fn=lambda: "\n".join(_trace_lines(path)[-20:]))


def box_open_line(family):
    """The trace line that says the box of @family is open: a key sent after it is the box's."""
    return "%s wait open" % family.trace


def box_closed_line(family):
    """The trace line that says the box of @family closed (`ignored=N`: what was typed before it)."""
    return "%s wait ignored=" % family.trace


def box_said_seconds(trace_text, family, seconds):
    """Has the box of @family said @seconds seconds in @trace_text?  Each line is `<trace> wait said <words> (N s)`:
    that many seconds have passed with the box up."""
    prefix = "%s wait said " % family.trace
    return any(l.startswith(prefix) and l.endswith("(%d s)" % seconds) for l in trace_text.splitlines())


def box_stopped_line():
    """The trace line (the end of it, whichever family waits) that says the box read the Esc and stopped the
    wait: a git held by a row is let go after it, never by a fixed time."""
    return " wait stopped by key"


def box_deaf_line(family):
    """The trace line that says the wait of @family stopped listening for keys until its second ends."""
    return "%s wait deaf" % family.trace


def box_refused_line(family):
    """The trace line that says the box of @family did not open (`after=`: the ms since its level began)."""
    return "%s wait refused after=" % family.trace


def box_relaid_line(family):
    """The trace line that says the box of @family was laid out again after a resize."""
    return "%s wait relaid" % family.trace


def box_quiet_held_line(family):
    """The trace line that says the editor holds the quiet second of @family for the test."""
    return "%s wait quiet held" % family.trace


def box_held_line(family):
    """The ui trace line a test's hold of the box of @family writes
    (`hold <name>`, XWPE_UI_HOLD=<name>=<fifo>) when the editor stops at the
    point where the box is drawn, until the test writes to the fifo."""
    return "hold %s" % family.hold


def box_hold_line(family):
    """The start of the ui trace line that says the keys typed before the box of @family are kept."""
    return "keys hold %s" % family.hold


def box_settled(what):
    """The AI trace line of the box @what once it has settled."""
    return "box %s settled" % what


def asked(what):
    """The start of the UI trace line of the question @what once it settled
    (`ask <what> dropped=N pasted=N`)."""
    return "ask %s dropped=" % what


# A name may hold spaces ("error box"): the product names a question by a
# string, some of them taken from data.
_BOX_SETTLED_LINE = re.compile(r"box .+ settled")
_ASKED_LINE = re.compile(r"ask .+ dropped=")


def is_settle_line(line):
    """True when @line is one of the three settle lines: REVIEW_SETTLED,
    box_settled(what) or asked(what)."""
    return (line == REVIEW_SETTLED
            or _BOX_SETTLED_LINE.fullmatch(line) is not None
            or _ASKED_LINE.fullmatch(line) is not None)


def _trace_lines(path):
    """The lines of the trace file at @path, or none while it is not there."""
    return trace_text(path).splitlines()


def trace_order(path, first, then, tmo, count=1):
    """Prove from the editor's trace that @first happened at least @count
    times before the first line holding @then.

    A row that acts inside a bound the product keeps to itself (it sends its
    keys as one burst) cannot read the order from a clock; the trace is an
    ordered record, so the order is read from it.  Waits, stretched by the
    wait scale, until a line holding @then is in the trace; then raises
    AssertionError, naming the positions of both, unless @count lines holding
    @first come before it.  The wait reads the terminals that asked to be
    read (Terminal.start read_in_waits), so a terminal row hands nothing.
    Returns the line numbers (0-based) of the @first lines before @then."""
    def then_is_there():
        return any(then in line for line in _trace_lines(path))

    wait_for(then_is_there, "%r in the trace %s" % (then, path), tmo,
             state_fn=lambda: "\n".join(_trace_lines(path)[-20:]))
    lines = _trace_lines(path)
    at_then = next(i for i, line in enumerate(lines) if then in line)
    before = [i for i, line in enumerate(lines[:at_then]) if first in line]
    after = [i for i, line in enumerate(lines[at_then:], at_then)
             if first in line]
    if len(before) < count:
        raise AssertionError(
            "%r should come %d time(s) before %r (line %d); it comes before "
            "at lines %s and after at lines %s" %
            (first, count, then, at_then, before, after))
    return before


# ---------------------------------------------------------------------------
# The row clock


# How soon a budget that ran out inside a section of the owner is tried
# again, in seconds.
ROW_RETRY_S = 0.2
# The name of the variable that sets one budget, in seconds and not
# stretched, for every row of a run (a user who wants a tighter limit, the
# rows that prove the clock).
ROW_BUDGET_VAR = "XWPE_ROW_BUDGET_S"


ROW_STACK_FRAMES = 12      # frames of the row's stack kept in a cut's message


class RowClock:
    """The budget of the running row: a hung row ends with its name and its
    budget, and the editor it held is ended whole.

    A user who runs the suite gets a row that waits forever cut after a few
    times what it normally takes, instead of a job that is cut after hours
    with no log.  The clock is a one-shot real-time timer armed for the call
    phase of one row.  When it runs out the handler raises RowOverBudget in
    the row, unless the row is inside a section of the owner that must not
    be cut: any frame of this file on the stack (a launch between the
    process and the ledger, the end ladder, the sweep, the farm's charge) or
    a code object registered with defer_in (the driver's session start and
    close).  Then the expiry is only noted and tried again after ROW_RETRY_S;
    the owner's own waits (wait_for, and the driver's wait_until and drain)
    call check() at each turn and raise a noted expiry, so a row that hangs
    inside a wait is still cut."""

    def __init__(self):
        self.row = ""
        self.budget_s = 0.0
        self.armed = False
        self.pending = False
        self.last_wait = ""
        self._shows = None
        self._previous = None
        self._deferring = set()
        self._own_file = None

    def own_file(self, filename):
        """Name the file whose frames never take an expiry (the owner's)."""
        self._own_file = filename

    def defer_in(self, code):
        """Never cut a row inside a call of the function with this code."""
        self._deferring.add(code)

    def note_wait(self, what, shows=None):
        """Remember what the row waits for, for the message of a cut, and
        @shows, which gives the text of what the editor shows at the cut."""
        self.last_wait = what
        self._shows = shows

    def _what_it_shows(self):
        """The editor of the last wait as it stands, "" when none is known.  A
        wait as long as the budget never comes to its own message, so the cut
        says what that would have said.  No fault of it takes the cut's place."""
        if self._shows is None:
            return ""
        try:
            return "\n" + self._shows()
        except Exception as exc:
            return "\nthe editor of the last wait cannot be shown: %r" % exc

    def arm(self, row, budget_s):
        """Start the clock of @row for @budget_s seconds.  Only the main
        thread can take a signal, and only there rows run; elsewhere the row
        has no clock."""
        if threading.current_thread() is not threading.main_thread():
            return
        self.row, self.budget_s, self.pending = row, budget_s, False
        self.note_wait("")
        self._previous = signal.signal(signal.SIGALRM, self._on_alarm)
        signal.setitimer(signal.ITIMER_REAL, budget_s)
        self.armed = True

    def disarm(self):
        """Stop the clock and give the signal back as it was found."""
        if not self.armed:
            return
        signal.setitimer(signal.ITIMER_REAL, 0)
        signal.signal(signal.SIGALRM, self._previous)
        self.armed = False
        self.pending = False

    def check(self):
        """Raise a noted expiry; called by the waits that are safe points.
        It raises unless a section the owner must finish is still open above
        the caller."""
        if not self.pending:
            return
        caller = sys._getframe(1)
        if not self._holds_a_section(caller, caller.f_code):
            self._expire(caller)

    def _holds_a_section(self, frame, skip):
        """True when a frame of the owner's file, or of a registered
        function, other than the code @skip, is on the stack from @frame."""
        while frame is not None:
            code = frame.f_code
            if code is not skip and (code in self._deferring
                                     or code.co_filename == self._own_file):
                return True
            frame = frame.f_back
        return False

    def _on_alarm(self, _signum, frame):
        """The timer ran out: cut the row, or note it and try again."""
        self.pending = True
        if self._holds_a_section(frame, None):
            signal.setitimer(signal.ITIMER_REAL, ROW_RETRY_S)
            return
        self._expire(frame)

    def _expire(self, frame=None):
        """End the row with RowOverBudget, naming it, what it waited for and
        where it stood.

        A row cut while "nothing the owner knows of" was awaited is stuck
        outside any wait (a blocking write, a read, a join).  The message
        carries the row's own stack at the cut, and every thread's stack goes
        to the job's standard error through faulthandler, so a log says which
        call it was in."""
        self.pending = False
        signal.setitimer(signal.ITIMER_REAL, 0)
        waited = self.last_wait or "nothing the owner knows of"
        stack = "".join(traceback.format_stack(frame, limit=ROW_STACK_FRAMES)) if frame else ""
        if sys.__stderr__ is not None:
            try:
                faulthandler.dump_traceback(file=sys.__stderr__, all_threads=True)
            except (OSError, ValueError, RuntimeError):
                pass        # a standard error that cannot take it: the cut still says why
        raise RowOverBudget(
            "RowOverBudget: %s ran past its budget of %.1f s (scale %.1f); "
            "last wait: %s\nthe row stood at:\n%s%s" % (self.row, self.budget_s, wait_scale(),
                                                         waited, stack, self._what_it_shows()))


ROW_CLOCK = RowClock()
ROW_CLOCK.own_file(wait_for.__code__.co_filename)


# ---------------------------------------------------------------------------
# Durations a row hands the product, and the clock of files and elapsed time


# The suffix of a name decides its unit: the editor reads *_MS in
# milliseconds and every other duration in whole seconds.
PRODUCT_MS_SUFFIX = "_MS"
PRODUCT_NAME_SUFFIXES = ("TIMEOUT", "_MS", "_S", "_NOTICE")
# The option names of xwperc that hold a duration, read from we_opt.c
# (AIStallNotice is the seconds of silence before the notice of a long wait;
# KeysNotice is a flag, so the suffix is the whole name and not "Notice").
PRODUCT_OPTION_SUFFIXES = ("Timeout", "AIStallNotice")
_PRODUCT_NAMES = {}


def _scan_names(files, pattern):
    """The distinct names @pattern finds in the text of @files."""
    found = set()
    for path in files:
        with open(path, encoding="utf-8", errors="replace") as fh:
            found.update(re.findall(pattern, fh.read()))
    return found


def product_duration_names():
    """{name: maximum or None}: every environment variable of the editor and
    of the debugger stand-ins that holds a duration, read from the sources
    and not listed by hand (a new one is picked up when it is added).

    The C names are the quoted XWPE_ strings of the *.c and *.h files that
    end in TIMEOUT, _MS or _S; the stand-ins' are the XWPE_STUB_ names of
    tests/stubs that end in _S or _MS.  The editor's own maximum is read where
    the C defines one (E_D_REQ_TIMEOUT_MAX_S)."""
    if _PRODUCT_NAMES:
        return _PRODUCT_NAMES
    sources = [os.path.join(TOP, n) for n in sorted(os.listdir(TOP))
               if n.endswith((".c", ".h"))]
    stubs = []
    for folder, _dirs, files in os.walk(os.path.join(HERE, "stubs")):
        stubs.extend(os.path.join(folder, n) for n in files)
    names = _scan_names(sources, r'"(XWPE_[A-Z0-9_]+)"') | _scan_names(
        stubs, r"\b(XWPE_STUB_[A-Z0-9_]+)\b")
    for name in names:
        if name.endswith(PRODUCT_NAME_SUFFIXES):
            _PRODUCT_NAMES[name] = None
    with open(os.path.join(TOP, "we_debreq.h"), encoding="utf-8") as fh:
        text = fh.read()
    limit = re.search(r"E_D_REQ_TIMEOUT_MAX_S\s+(\d+)", text)
    if limit and "XWPE_DEBUG_ANSWER_TIMEOUT" in _PRODUCT_NAMES:
        _PRODUCT_NAMES["XWPE_DEBUG_ANSWER_TIMEOUT"] = int(limit.group(1))
    return _PRODUCT_NAMES


def product_duration(name, amount):
    """The text of an environment variable that hands the editor a duration,
    stretched by the wait scale.

    A row that tells the product to wait or give up after N seconds means N
    seconds of a machine at scale 1: the same ceiling on a slow runner would
    end the wait the row is looking at.  The unit comes from the name's
    suffix: seconds are rounded up (the editor reads whole digits only),
    milliseconds are rounded.  A name that is not a duration of the product
    is refused, and so is a value above the product's own maximum, so that
    the editor never clamps one in silence.  @amount is in the unit of the
    name, before the scale."""
    known = product_duration_names()
    if name not in known:
        raise ValueError("%s is not a duration the product reads: %s"
                         % (name, ", ".join(sorted(known))))
    value = scaled(amount)
    if name.endswith(PRODUCT_MS_SUFFIX):
        text = int(round(value))
    else:
        text = int(-(-value // 1))
    if known[name] is not None and text > known[name]:
        raise ValueError("%s=%d is above the product's maximum %d"
                         % (name, text, known[name]))
    return str(text)


def product_env(name, amount):
    """{name: text}: the one environment entry that hands the editor a
    duration, for a row that builds the editor's environment as a dict
    (`env = {..., **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 8000)}`).

    The name is written once, as the argument the duration check reads, and
    the value is product_duration's, so the row never spells the name as a
    bare key next to a value it chose by hand."""
    return {name: product_duration(name, amount)}


def beside_row(folder, suffix):
    """A path beside a row's workspace folder that only that row owns: the
    folder's own name plus @suffix, in the folder's parent.

    A row that keeps a trace or a home outside its workspace must not name
    the parent itself (`../ai.trace`): every row of a run shares that parent,
    so a row would read the trace the row before it left there."""
    return os.path.join(os.path.dirname(str(folder)), os.path.basename(str(folder)) + suffix)


def product_option_seconds(name, amount):
    """The whole seconds product_option_line gives the editor for @amount
    seconds of a machine at scale 1.

    A row that reads the editor's words about the limit (`timed out after 6
    s`, `no answer within 9 s`) or bounds its own wait by it asks here, so the
    number it expects is the one the editor was handed and not the unscaled
    amount."""
    if not name.endswith(PRODUCT_OPTION_SUFFIXES):
        raise ValueError("%s is not a duration option (its name ends in %s)"
                         % (name, " or ".join(PRODUCT_OPTION_SUFFIXES)))
    return int(-(-scaled(amount) // 1))


def product_option_line(name, amount):
    """The xwperc line `<name> : <seconds>` for an option that holds a
    duration (AIToolTimeout, AIAnswerTimeout), stretched by the wait scale
    and rounded up to whole seconds, with its newline."""
    return "%s : %d\n" % (name, product_option_seconds(name, amount))


def product_option_malformed(name, text):
    """The xwperc line `<name> : <text>` for a row that gives a duration
    option a value that is not whole seconds (`1m`), to see the editor refuse
    it.  The text is the row's own and is not scaled: it is not a duration.
    The name is checked like product_option_line's."""
    if not name.endswith(PRODUCT_OPTION_SUFFIXES):
        raise ValueError("%s is not a duration option (its name ends in %s)"
                         % (name, " or ".join(PRODUCT_OPTION_SUFFIXES)))
    return "%s : %s\n" % (name, text)


def elapsed_within(start, bound_s, what="the operation"):
    """Assert that the time since @start (a time.monotonic() reading) is
    within @bound_s seconds stretched by the wait scale.  The failure names
    what was measured, the time, the bound and the scale: the bound of a row
    that measures a time is a ceiling and scales like any other."""
    took = time.monotonic() - start
    limit = scaled(bound_s)
    if took > limit:
        raise OwnerTimeout("%s took %.1f s, over %.1f s (%.1f s at scale %.1f)"
                           % (what, took, limit, bound_s, wait_scale()))
    return took


class Stopwatch:
    """The real seconds since it was made, for a row that must say how long
    something took (a floor on a wait the editor makes itself, the CPU it
    used per second).  The clock is the owner's, so the row states the event
    and reads the time here; the time is real and is not stretched."""

    def __init__(self):
        self.mark = time.monotonic()

    def took(self):
        """The seconds gone by since the stopwatch was made."""
        return time.monotonic() - self.mark


class RealDelay:
    """A delay in real seconds that the wait scale must not stretch, for a row
    whose stand-in must act a set time after a mark while the editor's own
    deadline is fixed (a probe that answers late but inside the editor's
    5 s).  Reading the clock is the owner's, so a loaded machine that looks
    less often moves the stand-in's action no later than the time says."""

    def __init__(self, seconds):
        self.seconds = seconds
        self.mark = time.monotonic()

    def passed(self):
        """True once the delay has gone by since it was made."""
        return time.monotonic() - self.mark >= self.seconds


def file_time_from(path, offset_s=0.0):
    """A time @offset_s seconds after the modification time of @path, for a
    row that sets a file's time (os.utime) relative to another file's own
    clock and not to the machine's, so a slow machine cannot reorder them."""
    return os.stat(path).st_mtime + offset_s


# ---------------------------------------------------------------------------
# The editor's own end ladder, read from the C headers


# The C files that define the editor's end ladder, one name leading to the
# next (E_EXIT_CHILDREN_MAX_MS to E_DAP_CLOSE_MAX_MS to the graces).
LADDER_SOURCES = ("we_unix.c", "we_dap.h", "we_child.h")
C_COMMENT = re.compile(r"/\*.*?\*/")


def _define_body(name):
    """The text after `#define name` in the ladder's C files, with its
    continuation lines joined and its comments removed, or None."""
    pattern = re.compile(r"^#define\s+%s\b(.*)$" % re.escape(name))
    for source in LADDER_SOURCES:
        with open(os.path.join(TOP, source), encoding="utf-8",
                  errors="replace") as fh:
            lines = fh.read().splitlines()
        for index, line in enumerate(lines):
            match = pattern.match(line)
            if match is None:
                continue
            body = match.group(1)
            while body.endswith("\\") and index + 1 < len(lines):
                index += 1
                body = body[:-1] + " " + lines[index]
            return C_COMMENT.sub(" ", body).strip()
    return None


def _define_ms(name):
    """The value of `#define name <expr>` in the ladder's C files, where expr
    is a sum of numbers and of other such names (parentheses allowed)."""
    body = _define_body(name)
    if body is None:
        raise RuntimeError("%s is defined in none of %s"
                           % (name, ", ".join(LADDER_SOURCES)))
    total = 0
    for term in body.replace("(", " ").replace(")", " ").split("+"):
        term = term.strip()
        total += int(term) if term.isdigit() else _define_ms(term)
    return total


def editor_end_ladder_s():
    """How long an editor may take to end after SIGTERM, before the scale.

    The editor gives each child its polite signal and grace, then SIGKILL
    and its grace (we_child.h), and waits for its children for at most
    E_EXIT_CHILDREN_MAX_MS (we_unix.c), read from the C files so it cannot
    drift.  A row that ends its editor waits that long before calling the
    end abrupt."""
    grace = _define_ms("WPE_CHILD_END_GRACE_MS")
    kill = _define_ms("WPE_CHILD_END_KILL_MS")
    return (grace + kill + _define_ms("E_EXIT_CHILDREN_MAX_MS")) / MS_PER_S


# ---------------------------------------------------------------------------
# The process table, read only through stat and cwd


def _stat_fields(pid):
    """/proc/<pid>/stat after the command name (state first), or None."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "stat")) as fh:
            text = fh.read()
    except OSError:
        return None
    return text[text.rfind(")") + 2:].split()


# Every Popen this process has made since _note_popens, by pid.  Weak, so a
# Popen the row dropped is not kept alive by the record.
_POPENS = weakref.WeakValueDictionary()
_popens_noted = False
_popens_lock = threading.Lock()
# How many Popen starts are under way on any thread: each may already have a
# child whose pid is not in _POPENS yet.
_popens_starting = 0


def _count_popen_start(step):
    """Add @step (1 when a Popen start begins, -1 when it is over) to the
    count of starts under way."""
    global _popens_starting
    with _popens_lock:
        _popens_starting += step


def _note_popens():
    """Record every Popen this process makes from now on, once.

    The sweep must tell a child a row's own Popen still owes a wait (its
    status is the row's) from an orphan pytest adopted (nobody's): the
    registry is what makes that exact, whichever session the child is in.
    It is installed when this module is imported, so a Popen made before
    any owner began is recorded too; Owner.begin asks again, and a second
    call does nothing.  A start that fails records nothing."""
    global _popens_noted
    with _popens_lock:
        if _popens_noted:
            return
        _popens_noted = True
        original = subprocess.Popen.__init__

        @functools.wraps(original)
        def noting(popen, *args, **kwargs):
            _count_popen_start(1)
            try:
                original(popen, *args, **kwargs)
                _POPENS[popen.pid] = popen
            finally:
                _count_popen_start(-1)

        subprocess.Popen.__init__ = noting


def _owed_a_wait(pid):
    """True while a Popen of this process has started pid and has not read
    its end: that Popen, and nothing else, collects it, and a wait taken by
    anyone else gives it exit status 0 for the real one.  While a Popen
    start is under way on another thread its child may exist before its pid
    is recorded, so every pid counts as owed until that start is over (the
    next sweep takes what this one left)."""
    if _popens_starting:
        return True
    popen = _POPENS.get(pid)
    return popen is not None and popen.returncode is None


def _ended_adoptee(pid, fields):
    """True for an ended child that no Popen here owes a wait and that is
    not in pytest's own session: it came by adoption (a debugger whose
    editor the row killed, a detached upkeep process, a sandbox's first
    process) and, left alone, stays a child of the worker for the rest of
    the run."""
    return (fields[STAT_STATE] == ZOMBIE
            and not _owed_a_wait(pid)
            and int(fields[STAT_SESSION]) != own_session())


_note_popens()


def _stat_comm(pid):
    """The kernel's command name of pid, or None once it is gone."""
    try:
        with open(os.path.join(PROC_ROOT, str(pid), "stat")) as fh:
            text = fh.read()
    except OSError:
        return None
    return text[text.find("(") + 1:text.rfind(")")]


def session_of(pid):
    """The session id of pid, or None once it is gone."""
    if IS_LINUX:
        fields = _stat_fields(pid)
        if fields is None:
            return None
        return int(fields[STAT_SESSION])
    try:
        return os.getsid(pid)
    except OSError:
        return None


def own_session():
    """The session id of this very process, or None when the system says it has
    none.  OpenBSD answers getsid(0) with ESRCH once the session leader of the
    caller has exited, as in a run left in the background after its ssh session
    ended; then there is no session of pytest's to keep out of a sweep."""
    try:
        return os.getsid(0)
    except OSError:
        return None


def start_ticks(pid):
    """When pid started, in clock ticks since boot (Linux), or None.

    The sweep compares it with what its snapshot recorded, so a number the
    kernel handed to a new process since then is never taken for the
    process the snapshot saw."""
    if not IS_LINUX:
        return None
    fields = _stat_fields(pid)
    if fields is None:
        return None
    return int(fields[STAT_STARTTIME])


def _boot_seconds():
    """Seconds since boot on the clock /proc start times count from.

    CLOCK_BOOTTIME where Python has it; /proc/uptime otherwise (the same
    kernel clock, so the two stay comparable)."""
    if hasattr(time, "CLOCK_BOOTTIME"):
        return time.clock_gettime(time.CLOCK_BOOTTIME)
    with open(os.path.join(PROC_ROOT, "uptime")) as uptime:
        return float(uptime.read().split()[0])


def now_ticks():
    """The current time in the clock ticks start_ticks counts in, or None.

    Only Linux has such a pair: /proc start times are ticks since boot, so
    the mark must be read on the boot clock.  Elsewhere start_ticks gives
    None (no process start time is compared), so the mark is None too and
    no other clock is guessed at.  Callers never pick a clock of their own."""
    if not IS_LINUX:
        return None
    return int(_boot_seconds() * os.sysconf("SC_CLK_TCK"))


def group_of(pid):
    """The process group of pid, or None once it is gone."""
    try:
        return os.getpgid(pid)
    except OSError:
        return None


def working_dir(pid):
    """Where pid runs, or None when it is gone or not readable."""
    try:
        return os.readlink(os.path.join(PROC_ROOT, str(pid), "cwd"))
    except OSError:
        return None


def command_name(pid):
    """The command name pid runs under (the kernel's, on Linux)."""
    if IS_LINUX:
        return _stat_comm(pid)
    return procinfo.command_run(pid)


def _read_children_lists(ppid):
    """The pids the kernel lists as children of ppid, from the children file
    of each of its threads (a child is listed under the thread that started
    it).  The sweep reads this instead of the stat of every process, which
    cost every door call about 20 ms.  A thread that ends hands its children
    to another thread, maybe one already read, so the lists are read again
    while a thread ended during the read.  Raises OSError when the kernel
    keeps no such list (no CONFIG_PROC_CHILDREN), ppid is gone, or threads
    kept ending (the caller then scans)."""
    task_dir = os.path.join(PROC_ROOT, str(ppid), "task")
    for _ in range(CHILDREN_READ_ROUNDS):
        threads = os.listdir(task_dir)
        children = _children_of_threads(task_dir, threads)
        if set(threads) <= set(os.listdir(task_dir)):
            return children
    raise OSError(errno.EAGAIN, "threads of %d kept ending while their "
                  "children lists were read" % ppid)


def _children_of_threads(task_dir, threads):
    """The pids in the children file of each thread of @threads (names in
    @task_dir); a thread that has ended since is skipped."""
    children = []
    for tid in threads:
        try:
            with open(os.path.join(task_dir, tid, "children")) as fh:
                children.extend(int(word) for word in fh.read().split())
        except FileNotFoundError:
            if os.path.isdir(os.path.join(task_dir, tid)):
                raise
    return children


def _direct_children_scan(ppid):
    """(pid, fields) of every direct child of ppid, from the stat of every
    process in /proc: the slow way, kept for a kernel with no children
    lists."""
    found = []
    for entry in os.listdir(PROC_ROOT):
        if not entry.isdigit():
            continue
        fields = _stat_fields(int(entry))
        if fields is not None and int(fields[STAT_PPID]) == ppid:
            found.append((int(entry), fields))
    return found


def _direct_children_linux(ppid):
    """(pid, fields) of every direct child of ppid.

    From the kernel's children lists, reading only the stat of each child;
    the full scan when the lists are missing.  The kernel says the list may
    lack a child that is in flux, so a caller that must end every child
    asks again until it is empty (the sweep does)."""
    try:
        pids = _read_children_lists(ppid)
    except OSError:
        return _direct_children_scan(ppid)
    found = []
    for pid in pids:
        fields = _stat_fields(pid)
        if fields is not None and int(fields[STAT_PPID]) == ppid:
            found.append((pid, fields))
    return found


def shared_server_folder():
    """The folder a shared build server runs in: under the home the system
    names for this user, not the HOME of the environment, which a row
    changes."""
    return os.path.join(pwd.getpwuid(os.getuid()).pw_dir, SHARED_SERVER_FOLDER)


def is_shared_server(pid):
    """True when pid is the shared build server, which the sweep leaves
    running.

    An editor that starts the Scala build server leaves it orphaned, and
    the next row (and the user's own scala-cli) uses it again; ending it
    after every row would make each Scala row start it cold and end the
    user's server with the test run.  The programs the server runs for a
    row are not it: their working directory is the row's folder, and the
    driver ends them by that."""
    if command_name(pid) != SHARED_SERVER_COMM:
        return False
    folder = shared_server_folder()
    where = working_dir(pid)
    return where is not None and (where == folder
                                  or where.startswith(folder + os.sep))


# ---------------------------------------------------------------------------
# prctl and the subreaper


def _libc():
    """The C library, for prctl(2); resolved before any fork."""
    return ctypes.CDLL(None, use_errno=True)


_LIBC = _libc() if IS_LINUX else None
_subreaper_lock = threading.Lock()
_subreaper_users = 0


def subreaper_set():
    """True when this process is a child subreaper (Linux), else False.

    A row checks it to prove that importing or collecting the module
    changes nothing about the pytest process."""
    if not IS_LINUX:
        return False
    value = ctypes.c_int(0)
    _LIBC.prctl(PR_GET_CHILD_SUBREAPER, ctypes.byref(value), 0, 0, 0)
    return value.value != 0


def owners_begun():
    """How many owners of this process are begun and not finished.

    The subreaper is set exactly while this is above 0, so a row that runs
    beside a suite whose session owner is live still checks the flag
    against what it should be, not against unset."""
    with _subreaper_lock:
        return _subreaper_users


def _set_subreaper(on):
    """Make this process a child subreaper, or stop being one."""
    if _LIBC.prctl(PR_SET_CHILD_SUBREAPER, 1 if on else 0, 0, 0, 0) != 0:
        raise OSError(ctypes.get_errno(), "prctl(PR_SET_CHILD_SUBREAPER)")


def _acquire_subreaper():
    """Count one more owner that needs orphans to come back to pytest."""
    global _subreaper_users
    if not IS_LINUX:
        return
    with _subreaper_lock:
        if _subreaper_users == 0:
            _set_subreaper(True)
        _subreaper_users += 1


def _release_subreaper():
    """Count one owner less; the last one stops the subreaper."""
    global _subreaper_users
    if not IS_LINUX:
        return
    with _subreaper_lock:
        _subreaper_users -= 1
        if _subreaper_users == 0:
            _set_subreaper(False)


def _note_stage(stage_fd, stage):
    """Tell the launcher which step of the child's setup failed."""
    if stage_fd is None:
        return
    try:
        os.write(stage_fd, stage)
    except OSError:
        pass


def _take_controlling_tty():
    """Make the terminal on stdin (else on stdout) this session's controlling
    terminal, so TIOCSWINSZ on its master reaches the process as SIGWINCH.

    The caller is already a session leader (start_new_session); the pty is
    what the standard streams were set to.  stdout is the fallback for a row
    whose stdin is a pipe (an input that ends)."""
    if not hasattr(termios, "TIOCSCTTY"):
        return
    try:
        fcntl.ioctl(STDIN_FD, termios.TIOCSCTTY, 0)
    except OSError:
        fcntl.ioctl(STDOUT_FD, termios.TIOCSCTTY, 0)


def _uncatchable(number):
    """True for a signal whose disposition no process can change."""
    return number in (signal.SIGKILL, signal.SIGSTOP)


def _restore_ignored_signals():
    """Give every signal this process inherited ignored its default back.

    What the row gains: the editor and its stand-ins start with the signals
    a terminal gives a program it runs, whatever started pytest.  A shell
    without job control starts a command run with `&` with SIGINT and
    SIGQUIT ignored, and nohup ignores SIGHUP; an ignored disposition
    survives exec, so a stand-in that kills itself with SIGQUIT went on
    running and a crash row went green or red by how its job was started.
    A row that wants a signal ignored sets it in its own program, after
    this."""
    for number in signal.valid_signals():
        if _uncatchable(number) or number >= signal.NSIG:
            continue
        if signal.getsignal(number) == signal.SIG_IGN:
            signal.signal(number, signal.SIG_DFL)


def _child_setup(parent_pid, controlling_tty=False, stage_fd=None,
                 core_limit=None):
    """Return the function a new child runs before exec.

    Every child starts with no signal ignored (_restore_ignored_signals).

    With core_limit (a byte count, no_core_limit() for none) the child's core file size
    limit is set to it before exec, and the process and everything it starts
    inherit it: a row that kills its editor with a crash signal on purpose
    gives the machine no core file to keep and no journal record to read.

    On Linux it asks for SIGTERM when pytest's main thread dies, so a
    pytest that was killed takes its displays and editors with it, and it
    gives up at once if pytest died before the request was in place.  When
    the request is refused the launch fails: a process that would outlive a
    killed pytest is never started.  With controlling_tty it then takes the
    terminal on its standard streams as its controlling terminal; a failure
    of either step is written to stage_fd before it is raised."""
    prctl = _LIBC.prctl if IS_LINUX else None

    def setup():
        if prctl is not None \
                and prctl(PR_SET_PDEATHSIG, signal.SIGTERM, 0, 0, 0) != 0:
            _note_stage(stage_fd, STAGE_DEATH_SIGNAL)
            raise OSError(ctypes.get_errno(), "prctl(PR_SET_PDEATHSIG)")
        if os.getppid() != parent_pid:
            os._exit(1)
        _restore_ignored_signals()
        if core_limit is not None:
            resource.setrlimit(resource.RLIMIT_CORE, (core_limit, core_limit))
        if controlling_tty:
            try:
                _take_controlling_tty()
            except OSError:
                _note_stage(stage_fd, STAGE_CONTROLLING_TTY)
                raise
    return setup


def _read_stage(stage_fd):
    """The step the child said failed, or b"" when it said nothing."""
    os.set_blocking(stage_fd, False)
    try:
        return os.read(stage_fd, 1)
    except (BlockingIOError, OSError):
        return b""


def _start_failure_text(kind, label, stage):
    """The launcher's words for a child that could not be set up."""
    if stage == STAGE_CONTROLLING_TTY:
        return ("%s for %s was not started: its terminal could not be made "
                "its controlling terminal (TIOCSCTTY on stdin, then stdout)"
                % (kind, label))
    return ("%s for %s was not started: its death signal "
            "(PR_SET_PDEATHSIG) could not be set" % (kind, label))


def process_running(pid, started=None):
    """True while pid is a live process, False once it has ended.

    A zombie has ended: kill(pid, 0) finds it, which is why a row must ask
    here.  With started (the start time start_ticks(pid) gave when the row
    first saw the process) a pid the kernel has handed to a newer process is
    not taken for the old one, and an ended orphan that pytest adopted (it is
    the subreaper while an owner is begun) is collected by its exact pid;
    without it nothing is collected.  A child a Popen of this process still
    owes a wait is never collected here: its status stays the Popen's.  A
    child the row made without a Popen (os.fork, pty.fork) cannot be told
    from an adopted orphan, so a row never names its own with started."""
    if IS_LINUX:
        fields = _stat_fields(pid)
        if fields is None:
            return False
        if started is not None and int(fields[STAT_STARTTIME]) != started:
            return False
        if fields[STAT_STATE] != ZOMBIE:
            return True
        _collect_adopted_zombie(pid, fields, started)
        return False
    return procinfo.run_state(pid) not in (procinfo.GONE, procinfo.ZOMBIE)


def process_gone(pid):
    """True when nothing of pid is left that a row still has to wait for.

    The process is absent, or it is a zombie that pytest itself adopted: an
    orphan whose parent ended first (the editor killed the server a helper
    belonged to), which pytest, the child subreaper, collects at the next
    sweep (any end of anything the owner started).  A zombie whose parent
    is another process is NOT gone: it is an editor that never waited for a
    child it ended, which is the defect a row
    that asks this is looking for.  Without a subreaper an orphan goes to the
    system's init and is collected at once, so the two cases read the same on
    every system."""
    if IS_LINUX:
        fields = _stat_fields(pid)
        if fields is None:
            return True
        if fields[STAT_STATE] != ZOMBIE:
            return False
        return int(fields[STAT_PPID]) == os.getpid()
    return procinfo.run_state(pid) == procinfo.GONE


def group_running(pgid):
    """True while any member of process group pgid is still running.

    A member that has ended and waits to be collected (a zombie) is not
    running, though kill(-pgid, 0) still finds it: under the subreaper the
    orphans of an ended process group stay zombies of pytest until the row's
    sweep, so a row that asks whether a group is gone asks here.  Off Linux
    the members come from the process table (procinfo.group_member_states),
    so a zombie there is not running either."""
    if not IS_LINUX:
        states = procinfo.group_member_states(pgid)
        return any(state != procinfo.ZOMBIE for state in states)
    for entry in os.listdir(PROC_ROOT):
        if not entry.isdigit():
            continue
        fields = _stat_fields(int(entry))
        if fields is not None and int(fields[STAT_PGRP]) == pgid \
                and fields[STAT_STATE] != ZOMBIE:
            return True
    return False


def _collect_adopted_zombie(pid, fields, started):
    """Reap one zombie that is a child of pytest and is, by start time, the
    process the caller named; never waitpid(-1).

    A child a Popen of this process still owes a wait is never reaped: that
    Popen would read 0 instead of the exit status.  The registry of Popens
    (_owed_a_wait) tells such a child from an adopted orphan, whoever's
    ledger it is on; a child made without a Popen it cannot tell (see
    process_running)."""
    if started is None or int(fields[STAT_PPID]) != os.getpid():
        return
    if _owed_a_wait(pid):
        return
    if _CURRENT is not None and pid in _CURRENT.ledger.pids():
        return
    try:
        os.waitpid(pid, os.WNOHANG)
    except ChildProcessError:
        pass


# ---------------------------------------------------------------------------
# Watching one process: pidfd on Linux, kqueue on macOS


class _PidfdWatch:
    """A pidfd on one process: signals and waits that cannot hit a reused
    pid, and the reap of a process this pytest adopted."""

    def __init__(self, pid):
        self.pid = pid
        self.fd = os.pidfd_open(pid)

    def signal(self, sig):
        """Send sig; a process that has already ended is not an error."""
        try:
            signal.pidfd_send_signal(self.fd, sig)
        except ProcessLookupError:
            pass

    def wait(self, timeout_s):
        """True once the process has ended, waiting at most timeout_s."""
        poller = select.poll()
        poller.register(self.fd, select.POLLIN)
        return bool(poller.poll(max(0, int(timeout_s * MS_PER_S))))

    def reap(self):
        """Collect the ended process's status (only for an adopted one)."""
        try:
            os.waitid(os.P_PIDFD, self.fd, os.WEXITED)
        except ChildProcessError:
            pass

    def close(self):
        """Release the pidfd; calling it again does nothing."""
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None


class _KqueueWatch:
    """A kqueue NOTE_EXIT watch on one process (macOS, the BSDs)."""

    def __init__(self, pid):
        self.pid = pid
        self.kq = select.kqueue()
        self.ended = not self._register_exit(pid)

    def _register_exit(self, pid):
        """Ask the kernel for pid's exit event.  False when the process has
        already ended: OpenBSD and NetBSD refuse the watch with ESRCH for a
        process that exited and is not reaped yet (FreeBSD reports its exit
        at once), so a short program that ends before the watch is asked is
        ended, not an error that stops the session."""
        event = select.kevent(pid, filter=select.KQ_FILTER_PROC,
                              flags=select.KQ_EV_ADD | select.KQ_EV_ONESHOT,
                              fflags=select.KQ_NOTE_EXIT)
        try:
            self.kq.control([event], 0, 0)
        except ProcessLookupError:
            return False
        return True

    def signal(self, sig):
        """Send sig while the watch holds; an ended process is not an error."""
        if self.ended:
            return
        try:
            os.kill(self.pid, sig)
        except ProcessLookupError:
            pass

    def wait(self, timeout_s):
        """True once the process has ended, waiting at most timeout_s."""
        if not self.ended:
            self.ended = bool(self.kq.control(None, 1, max(0.0, timeout_s)))
        return self.ended

    def reap(self):
        """Nothing to collect: without a subreaper launchd adopts orphans."""

    def close(self):
        """Release the kqueue; calling it again does nothing."""
        if self.kq is not None:
            self.kq.close()
            self.kq = None


class _PollWatch:
    """A watch that looks at the process table: for a kernel without
    pidfd_open or a container whose filter refuses it, where nothing better
    is there.  A pid is only trusted while its start time is the one seen
    first, so a number the kernel hands to a new process is never signalled."""

    def __init__(self, pid):
        self.pid = pid
        self.started = start_ticks(pid)
        self.ended = False

    def _same_and_alive(self):
        """True while the process is the one first seen and has not ended."""
        if self.ended:
            return False
        if procinfo.run_state(self.pid) in (procinfo.GONE, procinfo.ZOMBIE) \
                or start_ticks(self.pid) != self.started:
            self.ended = True
        return not self.ended

    def signal(self, sig):
        """Send sig while the process is the one watched; an ended process is
        not an error."""
        if not self._same_and_alive():
            return
        try:
            os.kill(self.pid, sig)
        except ProcessLookupError:
            pass

    def wait(self, timeout_s):
        """True once the process has ended, waiting at most timeout_s."""
        deadline = time.monotonic() + max(0.0, timeout_s)
        while self._same_and_alive():
            if time.monotonic() >= deadline:
                return False
            time.sleep(POLL_WATCH_INTERVAL_S)
        return True

    def reap(self):
        """Collect the ended process's status (only for an adopted one)."""
        try:
            os.waitpid(self.pid, os.WNOHANG)
        except ChildProcessError:
            pass

    def close(self):
        """Nothing is held: calling it again does nothing."""


def _open_pidfd_watch(pid):
    """A pidfd watch, or None where this host does not give pidfds (the
    error says "not here", not "that process is gone")."""
    if not hasattr(os, "pidfd_open"):
        return None
    try:
        return _PidfdWatch(pid)
    except OSError as error:
        if error.errno in PIDFD_UNAVAILABLE:
            return None
        raise


def watch_process(pid):
    """A watch on pid for this platform: pidfd, else kqueue, else a poll of
    the process table (a host that filters pidfd_open), never an error in
    every row."""
    watch = _open_pidfd_watch(pid)
    if watch is not None:
        return watch
    if hasattr(select, "kqueue"):
        return _KqueueWatch(pid)
    return _PollWatch(pid)


# ---------------------------------------------------------------------------
# The ledger


class Ledger:
    """Every process the owner started and has not ended yet.

    The sweep leaves these out (each is ended by its own row or fixture),
    and the session's end ends whatever is still in it, each by its own
    pidfd."""

    def __init__(self):
        self._owned = {}

    def add(self, owned):
        """Record a process the owner has just started."""
        self._owned[owned.pid] = owned

    def forget(self, pid):
        """Drop a process that has ended; an unknown pid is ignored."""
        self._owned.pop(pid, None)

    def pids(self):
        """The pids of everything still owned, a copy the caller may keep."""
        return set(self._owned)

    def entries(self):
        """The owned processes, a copy the caller may end while it loops."""
        return list(self._owned.values())


class Leak:
    """One process a row left behind, as the sweep found it."""

    def __init__(self, pid, comm, cwd, state, label, declared):
        self.pid = pid
        self.comm = comm
        self.cwd = cwd
        self.state = state
        self.label = label
        self.declared = declared

    def describe(self):
        """One line for the leak file and the row's error: who, what it was
        doing and which row left it."""
        note = " (declared daemon)" if self.declared else ""
        return "pid %d comm %s state %s cwd %s left by %s%s" % (
            self.pid, self.comm, self.state, self.cwd, self.label, note)


# ---------------------------------------------------------------------------
# Displays the owner started


class XDisplay:
    """An X display this owner started (its server is in the ledger).

    @typed_layout is true when the owner loaded the typed keyboard layout
    (tests/typed_keymap.py) into its server, which only a server started
    with noreset keeps."""

    def __init__(self, name, server, typed_layout=False):
        self.name = name
        self.server = server
        self.typed_layout = typed_layout


class WaylandDisplay:
    """A compositor socket this owner started, in its private runtime
    folder, with the owner's X display for any fallback to land on."""

    def __init__(self, runtime_dir, socket, compositor, x_display):
        self.runtime_dir = runtime_dir
        self.socket = socket
        self.compositor = compositor
        self.x_display = x_display

    def socket_path(self):
        """The full path of the compositor's socket."""
        return os.path.join(self.runtime_dir, self.socket)


# ---------------------------------------------------------------------------
# The environment


def _base_env(home, runtime_dir):
    """The whitelisted environment every owned process starts from.

    A row then sees the same locale, shell and empty configuration on
    every machine, and nothing of the user's desktop, keys or settings."""
    _check_home(home)
    env = {}
    for name in PASS_THROUGH:
        value = os.environ.get(name)
        if value is not None:
            env[name] = value
    real_home = os.path.expanduser("~")
    # Under the row's HOME the rustup shims would not find a toolchain;
    # point them at the machine's, as the terminal driver does.
    env.setdefault("RUSTUP_HOME", os.path.join(real_home, ".rustup"))
    env.setdefault("CARGO_HOME", os.path.join(real_home, ".cargo"))
    env.update(LC_ALL=UTF8_LOCALE, LANG=UTF8_LOCALE, SHELL=TEST_SHELL,
               HOME=home, XDG_CONFIG_HOME="", XDG_STATE_HOME="", **GO_STAYS_OFFLINE)
    if runtime_dir is not None:
        env["XDG_RUNTIME_DIR"] = runtime_dir
    return env


NO_PASSWD_HOME = "no-passwd-home"
NO_PASSWD_HOME_FAULT = NO_PASSWD_HOME + ":1"
TEST_FAULT_VARIABLE = "XWPE_TEST_FAULT"


def _home_removal_is_safe(extra_env):
    """May this row run with no HOME at all?

    With no HOME the editor asks the password file for the home of the user
    running it, which is the machine's own home folder.  The seam
    XWPE_TEST_FAULT=no-passwd-home:1 makes that step answer "none", so the row
    can never reach the tester's real home; without it a row that removes
    HOME is refused."""
    value = (extra_env or {}).get(TEST_FAULT_VARIABLE) or ""
    return NO_PASSWD_HOME_FAULT in value.split(",")


def _check_home(home, extra_env=None):
    """Refuse the machine's own home folder as a process's HOME.

    With XDG_CONFIG_HOME empty the editor reads its settings and keys from
    HOME, so a row given the real one would run on the user's configuration
    and could change it.  A row that removes HOME (@home is None) is allowed
    only with the password-file seam, named above."""
    if home is None:
        if not _home_removal_is_safe(extra_env):
            raise OwnerRefused("a row that removes HOME must also set %s=%s, "
                               "or the editor resolves this machine's own "
                               "home folder from the password file"
                               % (TEST_FAULT_VARIABLE, NO_PASSWD_HOME_FAULT))
        return
    if os.path.realpath(home) == os.path.realpath(os.path.expanduser("~")):
        raise OwnerRefused("HOME %s is this machine's own home folder" % home)


def _check_extra_displays(owner, extra_env):
    """Refuse a row's variables that would lead a process off the owner's
    displays: an X display it did not start, a runtime folder it did not
    make, a Wayland socket named by a path (which ignores the runtime
    folder) or handed down as an open connection, or the machine's home.
    A bare socket name stays allowed: it resolves inside the owner's
    runtime folder, as a row that names a missing compositor needs.  No
    display at all (None) is a desktop without an X server."""
    extra_env = extra_env or {}
    if "WAYLAND_SOCKET" in extra_env:
        raise OwnerRefused("WAYLAND_SOCKET hands down a compositor connection "
                           "the owner did not open")
    if "HOME" in extra_env:
        _check_home(extra_env["HOME"], extra_env)
    if extra_env.get("DISPLAY") is not None:
        owner.x_display(extra_env["DISPLAY"])
    if "XDG_RUNTIME_DIR" in extra_env \
            and extra_env["XDG_RUNTIME_DIR"] not in owner.runtime_dirs():
        raise OwnerRefused("runtime folder %s was not made by this owner"
                           % extra_env["XDG_RUNTIME_DIR"])
    _check_socket_name(extra_env.get("WAYLAND_DISPLAY", ""))


def _check_socket_name(socket):
    """Refuse a Wayland socket given as a path instead of a name."""
    if "/" in socket:
        raise OwnerRefused("Wayland socket %s is a path, not a name in the "
                           "owner's runtime folder" % socket)


# The variable that makes the editor honour the test fault and crash
# variables, and the one value it takes.
TEST_SEAMS_GUARD_VAR = "XWPE_TEST_SEAMS"
TEST_SEAMS_GUARD_ON = "1"


def contain_face_seams(extra):
    """The variables a row gives xwpe-contain so that it honours a test seam (a place swapped for a link at an
    exact point of the start): the harness's guard, and @extra.  The program reads them as the editor does."""
    env = {TEST_SEAMS_GUARD_VAR: TEST_SEAMS_GUARD_ON}
    env.update(extra)
    return env


def _apply_extra(env, extra_env):
    """The row's own variables last, never the terminal size ones.  A value
    of None removes the variable (a row that asks the first-run question)."""
    for name, value in (extra_env or {}).items():
        if name in NEVER_PASSED:
            continue
        if value is None:
            env.pop(name, None)
        else:
            env[name] = value
    for name in NEVER_PASSED:
        env.pop(name, None)
    return env


def _editor_env(env):
    """What every editor gets on top of the base: the checkout's data, a
    known font size, no eager language server."""
    env.update(XWPE_FONT_SIZE=FONT_SIZE)
    return _common_editor_env(env)


def _common_editor_env(env):
    """What every editor gets, graphical or on a terminal: the checkout's
    data and no eager language server."""
    env.update(XWPE_LIB=TOP, XWPE_LSP_NO_EAGER="1")
    # Every editor a row starts is a test run: the editor honours the fault
    # and crash variables only with this guard (we_testseam.h), so a stray
    # one of the machine's never reaches a row and a row's own does.
    env[TEST_SEAMS_GUARD_VAR] = TEST_SEAMS_GUARD_ON
    # A row starts in an empty HOME, a new profile, which is asked which keys
    # it wants; nobody answers there, so rows run the Borland keys unless the
    # row's own environment names another style (or removes this variable).
    env.setdefault("XWPE_KEYS", "borland")
    # The row's folder is its HOME and its project at once, which no user has.
    # It counts as a project; a row about the home folder sets this to 0.
    env.setdefault("XWPE_TEST_HOME_IS_A_PROJECT", "1")
    return env


def _terminal_env(env):
    """What an editor on a terminal gets on top of the base: the terminal
    type, and no display variable (there is none in the base)."""
    env["TERM"] = TERM_NAME
    return _common_editor_env(env)


def _inherit(owner, env, names, log_dir):
    """Copy the machine's variables a row named, when they are set.

    A row that needs one more variable of the machine (an API key for a live
    row) names it here; the names in NEVER_INHERITED and the terminal size
    are refused.  Only the names are recorded, in the row's folder, never a
    value."""
    taken = []
    for name in names:
        if name in NEVER_INHERITED or name in NEVER_PASSED:
            raise OwnerRefused("%s is never inherited from the machine" % name)
        if name in engine_guard.API_KEY_NAMES and not owner.row_is_live():
            raise OwnerRefused("%s is inherited only by a row of a live file "
                               "(%s) with %s=1 in the environment of the test "
                               "run" % (name, engine_guard.LIVE_FILE_PATTERN,
                                        engine_guard.LIVE_GATE_VAR))
        value = os.environ.get(name)
        if value is not None:
            env[name] = value
            taken.append(name)
    if taken:
        with open(os.path.join(log_dir, INHERITED_FILE), "a",
                  encoding="utf-8") as fh:
            fh.write("\n".join(taken) + "\n")
    return env


def _display_env(owner, env, display):
    """Point env at one display the owner started: an XDisplay gives DISPLAY,
    a WaylandDisplay its socket, runtime folder and the X display behind it."""
    if display is None:
        return env
    if isinstance(display, WaylandDisplay):
        wayland = owner.wayland_display(display)
        env.update(DISPLAY=wayland.x_display.name,
                   WAYLAND_DISPLAY=wayland.socket,
                   XDG_RUNTIME_DIR=wayland.runtime_dir)
        return env
    env["DISPLAY"] = owner.x_display(display).name
    return env


# ---------------------------------------------------------------------------
# The owner


def _sweep_enabled():
    return os.environ.get(SWEEP_VAR, "1") != "0"


class Owner:
    """The session's owner of displays, editors and their lifetimes.

    One per pytest process: the graphical conftests create it in a session
    fixture, so every row's processes are started, watched and ended the
    same way, and what a row leaves behind is found and named.

    It does not choose where its folders go.  The farm, the tool home, the
    runtime folders and the editors' TMPDIRs are made in its group of the
    process's root (tests/harness_tmp.py), which the next session removes if
    this one is killed."""

    def __init__(self, out_dir, machine=None):
        self.out_dir = out_dir
        # What the machine's PATH holds (engine_guard.MachineTools); a test
        # of the guard passes a folder of its own.
        self._machine = machine or MACHINE_TOOLS
        self._farm = None
        self._group = harness_tmp.process().group()
        self._row_node = None
        self._row_file = None
        self._row_log_start = 0
        self._charged = []
        self.stray_engine_hits = []
        self.ledger = Ledger()
        self.leaks = []
        self._x_displays = {}
        self._wayland = {}
        self._runtime_dirs = []
        self._x_runtime_dir = None
        self._ended_trees = []
        self._begun = False
        self._finished = False
        self._tool_home = None
        self._row_env = {}
        self._row_env_node = None
        self._row_leaks = []
        self._row_errors = []
        self._edtmps = []
        self._tool_ends_editors = False
        self.run_folder_notes = []
        self.uncollected_notes = []
        self.sweep_enabled = _sweep_enabled()

    # -- session lifetime ---------------------------------------------------

    def begin(self):
        """Start owning: orphans of this owner's processes come back here."""
        _acquire_subreaper()
        _note_popens()
        self._begun = True

    def finish(self):
        """End what is still owned, sweep once more, write the leak file.

        Returns the leaks found only now, after every row has ended: those
        no row reported, so the session fixture errors on them."""
        if self._finished:
            return []
        self._finished = True
        late = []
        exit_errors = []
        for owned in self.ledger.entries():
            late.extend(owned.end_collect())
            exit_errors.extend(self._leftover_exit_errors(owned))
        late.extend(self._final_sweep())
        farm_error = self._collect_stray_hits_held()
        removal_error = self._remove_everything_made()
        if self._begun:
            self.uncollected_notes = _uncollected_children_notes()
            _release_subreaper()
            self._begun = False
        self.write_leak_file()
        if exit_errors:
            raise exit_errors[0]
        if farm_error is not None:
            raise farm_error
        if removal_error is not None:
            raise removal_error
        return [leak for leak in late if not leak.declared]

    def _leftover_exit_errors(self, owned):
        """The errors for how a process that no row ended came to its end.

        A process still in the ledger when the session ends was left by a
        row that did not end it (a driver built outside a fixture, a
        helper started and forgotten).  Ending it is not the whole job: an
        editor found dead of a crash signal in that state would otherwise
        pass in silence, because the row that could have judged it is gone.
        The error names the process by its label, so the row that left it
        is found.  An empty list for a process that was ended before."""
        error = owned.exit_error()
        if error is None:
            return []
        return [error]

    def _remove_everything_made(self):
        """Run the two removals of the session's end: the editors' TMPDIRs
        are judged first (a folder an editor left is noted), then the whole
        group of folders this owner made goes at once.  A removal that fails
        does not stop the one after it.  Return the first error, or None."""
        removals = (functools.partial(self._remove_editor_tmps, everything=True),
                    self._remove_group)
        first = None
        for remove in removals:
            try:
                remove()
            except OSError as error:
                first = first if first is not None else error
        return first

    def _collect_stray_hits_held(self):
        """Collect the stray hits and return the FarmGone that stopped it, or
        None.  The session's end goes on with its cleanup first and then
        reports it, so a farm removed under the session leaves no process
        or folder of this owner behind."""
        try:
            self._collect_stray_hits()
        except engine_guard.FarmGone as gone:
            return gone
        return None

    def write_leak_file(self):
        """Write tests/harness/out/leaks-<ts>.txt when anything leaked, or an
        editor left its temporary folder behind (the row it belonged to failed
        with LeakedFolder when it ended)."""
        if not (self.leaks or self.run_folder_notes or self.uncollected_notes):
            return None
        os.makedirs(self.out_dir, exist_ok=True)
        path = os.path.join(self.out_dir, "leaks-%s.txt"
                            % time.strftime("%Y%m%dT%H%M%S"))
        with open(path, "w", encoding="utf-8") as fh:
            for leak in self.leaks:
                fh.write(leak.describe() + "\n")
            for note in self.run_folder_notes + self.uncollected_notes:
                fh.write(note + "\n")
        return path

    # -- displays -----------------------------------------------------------

    def register_x_display(self, name, server, typed_layout=False):
        """Accept name as a display for editors, because server (a process
        this owner started) serves it.  @typed_layout records that the
        owner loaded the typed layout into it."""
        self._require_owned(server)
        display = XDisplay(name, server, typed_layout)
        self._x_displays[name] = display
        return display

    def make_runtime_dir(self):
        """A private XDG_RUNTIME_DIR for one compositor (0700), short enough
        for a socket path below it (harness_tmp decides where)."""
        path = self._group.short_folder(RUNTIME_FOLDER)
        self._runtime_dirs.append(path)
        return path

    def runtime_dirs(self):
        """The runtime folders this owner made and has not removed yet."""
        return list(self._runtime_dirs)

    def register_wayland(self, runtime_dir, socket, compositor, x_display):
        """Accept the socket for editors: in a runtime folder this owner
        made, served by a compositor it started, with its own X display
        for a fallback."""
        self._require_owned(compositor)
        _check_socket_name(socket)
        if runtime_dir not in self._runtime_dirs:
            raise OwnerRefused("runtime folder %s was not made by this owner"
                               % runtime_dir)
        display = WaylandDisplay(runtime_dir, socket, compositor,
                                 self.x_display(x_display))
        if len(display.socket_path()) >= SOCKET_PATH_MAX:
            raise OwnerRefused("socket path %s is %d bytes, the limit is %d"
                               % (display.socket_path(),
                                  len(display.socket_path()), SOCKET_PATH_MAX))
        self._wayland[display.socket_path()] = display
        return display

    def drop_wayland(self, display):
        """Forget an ended compositor and remove its runtime folder.

        A compositor born with its row (tests/display_state.py) leaves one
        registration and one folder per row; this drops both when the row's
        compositor has ended, so an ended compositor can never be served
        again and a session of hundreds of rows keeps no folder of the rows
        before.  Refuses a compositor still running or not registered here."""
        self.wayland_display(display)
        if not display.compositor.ended:
            raise OwnerRefused("compositor %s is still running"
                               % display.socket_path())
        del self._wayland[display.socket_path()]
        if display.runtime_dir in self._runtime_dirs:
            self._runtime_dirs.remove(display.runtime_dir)
            self._group.remove_folder(display.runtime_dir)

    def x_display_names(self):
        """The names of the X displays this owner started and holds."""
        return list(self._x_displays)

    def x_display(self, display):
        """The XDisplay this owner started for display (object or name).

        Refuses anything else: the user's own session above all, but also a
        display some other suite or person started, which only looks free."""
        name = display.name if isinstance(display, XDisplay) else display
        if name and name == os.environ.get("DISPLAY"):
            raise OwnerRefused("display %s is this machine's session" % name)
        found = self._x_displays.get(name)
        if found is None or (isinstance(display, XDisplay) and found is not display):
            raise OwnerRefused("display %s was not started by this owner" % name)
        return found

    def wayland_display(self, display):
        """The WaylandDisplay this owner started, or a refusal."""
        if not isinstance(display, WaylandDisplay):
            raise OwnerRefused("%r is not a compositor this owner started"
                               % (display,))
        if display.runtime_dir.startswith(REAL_SESSION_RUNTIME):
            raise OwnerRefused("socket %s is in the machine's runtime folder"
                               % display.socket_path())
        if self._wayland.get(display.socket_path()) is not display:
            raise OwnerRefused("socket %s was not started by this owner"
                               % display.socket_path())
        return display

    # -- launching ----------------------------------------------------------

    def launch(self, argv, env, cwd, log_dir, kind, label, request=None,
               daemons=None, ladder_s=SERVICE_GRACE_S, pass_fds=(),
               detached_from_terminal=False, stdio=LOG, stdin_fd=None,
               controlling_tty=False, core_limit=None, text=False):
        """Start argv as an owned process and return it.

        text reads and writes the pipes as text lines (proc.stdout.readline()
        gives str), for a row that talks to a stand-in in words.

        core_limit sets the process's core file size limit before it runs
        (no_core_limit(): no core file); a row that ends a process with a
        crash signal on purpose passes that so the machine keeps no core of it.

        stdio says where the standard streams go.  LOG (the default): the
        output goes to the process's log and its input is empty.  PIPES:
        stdin and stdout are pipes the row talks to (proc.stdin,
        proc.stdout), stderr goes to the log.  An int: the slave side of a
        pty the row reads, as when it is started from a shell, so the row
        sees every byte it writes there.  stdin_fd replaces the standard
        input alone (a row that feeds a pipe and closes it).  PIPES_MERGED
        writes stderr into the stdout pipe, and PIPES_ALL gives the row a
        stderr pipe of its own (proc.stderr).

        controlling_tty makes the pty the process's controlling terminal,
        as a shell does: the process is a session leader and takes the
        terminal on stdin (else stdout) with TIOCSCTTY, so a size set on the
        pty's master reaches it as SIGWINCH.  It keeps the session basis of
        the sweep, and it excludes detached_from_terminal.

        Every process of a row goes through here: its own process group
        (as a job started from a shell has), the death signal, its log in
        the row's folder, a watch and a ledger entry, and its end
        registered with the row before anything waits on it, so a failed
        start still ends what was started.

        It is NOT a session leader unless detached_from_terminal is true:
        a session leader has no controlling terminal and is the one that
        gets one by opening a terminal, which is how an editor started
        from a desktop launcher behaves, not how one started from a
        terminal does.  What the default loses: the sweep can no longer
        take a leftover by the editor's session id, only by the snapshot
        of its descendants and by the editor's own group, so a child that
        moved to a group of its own and was orphaned between two refreshes
        (or after the last one, before a crash) is not found.  A detached
        editor keeps the session basis.  A double-forked child that made a
        session of its own is found only from a snapshot, either way."""
        if threading.current_thread() is not threading.main_thread():
            raise OwnerRefused("the owner launches only from the main thread: "
                               "the death signal follows the thread that forks")
        if controlling_tty and detached_from_terminal:
            raise OwnerRefused("%s for %s: a process cannot be both detached "
                               "from the terminal and have one as its "
                               "controlling terminal" % (kind, label))
        self._guard_tools(argv, env, cwd, kind, label)
        log_path = _free_log_path(log_dir, kind)
        env = sanitizer_report_env(env, kind, argv[0], log_path, self.tool_home)
        log = open(log_path, "wb")
        stage_read, stage_write = os.pipe()
        new_session = detached_from_terminal or controlling_tty
        try:
            stdin_arg, stdout_arg, stderr_arg = _stream_args(stdio, stdin_fd, log)
            proc = subprocess.Popen(argv, env=env, cwd=cwd, stdin=stdin_arg,
                                    stdout=stdout_arg, stderr=stderr_arg,
                                    start_new_session=new_session,
                                    process_group=None if new_session else 0,
                                    pass_fds=pass_fds, text=text,
                                    preexec_fn=_child_setup(os.getpid(),
                                                            controlling_tty,
                                                            stage_write,
                                                            core_limit))
        except subprocess.SubprocessError as error:
            raise OwnerRefused(_start_failure_text(kind, label,
                                                   _read_stage(stage_read))) from error
        finally:
            log.close()
            os.close(stage_read)
            os.close(stage_write)
        owned = OwnedProcess(self, proc, kind, label, log_path, daemons, ladder_s)
        owned.sanitizer_reports = sanitizer_report_path(env)
        self.ledger.add(owned)
        if request is not None:
            request.addfinalizer(owned.end)
        return owned

    def start_service(self, argv, label, log_dir, home, kind="service",
                      extra_env=None, request=None, pass_fds=(),
                      runtime_dir=None, daemons=None):
        """Start a display server, window manager or compositor.

        daemons names the programs the service starts on purpose and leaves
        running (a window manager's private session bus): they are ended
        with the service and not reported as a leak.

        It gets the same whitelist as an editor without the editor's own
        variables, and a private HOME, so no user configuration (a
        weston.ini, a window manager's rc file) changes what rows see.

        A display server, a window manager and a compositor are third-party
        programs with limits of their own (matchbox reads its working
        directory into a short buffer), so whatever ``home`` the caller
        gives, they start in the owner's short tool folder
        (THIRD_PARTY_SERVER_KINDS); their log stays in ``log_dir``.  Every
        site that starts one, now or later, gets it from here."""
        if kind in THIRD_PARTY_SERVER_KINDS:
            home = self.tool_home()
        _check_extra_displays(self, extra_env)
        if runtime_dir is not None and runtime_dir not in self._runtime_dirs:
            raise OwnerRefused("runtime folder %s was not made by this owner"
                               % runtime_dir)
        env = _apply_extra(_base_env(home, runtime_dir), extra_env)
        return self.launch(argv, env, home, log_dir, kind, label,
                           request=request, pass_fds=pass_fds,
                           daemons=daemons)

    def start_hogs(self, count, log_dir, label):
        """Start count busy processes, each owned and ended by its pid."""
        argv = [sys.executable, "-E", "-s", os.path.abspath(__file__), "--hog"]
        env = _base_env(log_dir, None)
        return [self.launch(argv, env, log_dir, log_dir, "hog", label)
                for _ in range(count)]

    # -- the row's view of the ledger ---------------------------------------

    def running(self, kind):
        """The owned processes of that kind not yet ended by their row.

        A row checks it before it starts its own editor, so one the row
        before left (running, or crashed and never ended) is named instead
        of found by accident."""
        return [owned for owned in self.ledger.entries() if owned.kind == kind]

    def entries_since(self, pids):
        """The owned processes that are not in pids (a set taken from
        ledger.pids() before a row): what the row started, except what the
        session holds (hold_for_session)."""
        return [owned for owned in self.ledger.entries()
                if owned.pid not in pids and not owned.session_held]

    def end_since(self, pids):
        """End every process the row started since pids was taken, and error
        the row, naming them, when any left something behind.

        It is the row's last word for a process started outside a fixture
        (a driver built in the test body): the row's end is registered
        nowhere else.  What a driver's own close left (hold_for_row) is
        reported here too."""
        leaks = self._row_leaks
        self._row_leaks = []
        errors = self._row_errors
        self._row_errors = []
        for owned in self.entries_since(pids):
            found, exit_error = owned.end_and_judge()
            leaks.extend(found)
            if exit_error is not None:
                errors.append(exit_error)
        errors.extend(self._row_errors)
        self._row_errors = []
        _collect_ended_adoptees(self)
        folder_error = None
        try:
            self._remove_editor_tmps()
        except LeakedFolder as error:
            folder_error = error
        self._tool_ends_editors = False
        self._raise_engine_hits()
        if errors:
            raise errors[0]
        if leaks:
            raise LeakedProcesses("the row left %d process(es) behind, now "
                                  "ended:\n  %s" % (len(leaks), "\n  ".join(
                                      leak.describe() for leak in leaks)))
        if folder_error is not None:
            raise folder_error

    # -- the tool farm (engine_guard.py) -------------------------------------

    def begin_row(self, nodeid, path):
        """Say which row (and which file) runs now, before its fixtures start
        a process.  The live opt-out and the inheriting of an API key are
        allowed by the file's name, and the deny log is read from here."""
        self._row_node = nodeid
        self._row_file = str(path)
        self._row_log_start = self._farm.size() if self._farm else 0

    def row_is_live(self):
        """True when the running row is of a live file and the person running
        the suite opened the live gate in the test run's own environment."""
        return engine_guard.live_row_allowed(self._row_file, os.environ)

    def _farm_made(self):
        """The tool farm, made on first use in this owner's group of the
        process's root: it is outside every row's working folder, and it goes
        with the owner or, if the session is killed, with the next sweep."""
        if self._farm is None:
            root = self._group.folder(FARM_FOLDER)
            self._farm = engine_guard.ToolFarm(root, self._machine)
        return self._farm

    # -- the editor's own TMPDIR ----------------------------------------------

    def editor_tmp(self):
        """A new private folder to be one editor's TMPDIR.

        The editor makes its temporary folder (and the rooms, the debugger's
        pipes, the compiler's files) below it, so nothing an editor of a test
        makes lies in the machine's /tmp, even when it is killed.  It is
        <process root>/o<N>/edtmp/<n>: not inside the row's folder, because
        the row's folder is the editor's working folder and its HOME, and a
        folder of the editor's inside it would show in the workspace's
        lists.  It is the same for a session with or without a conftest and
        for a script: the root goes with the process, or with the next
        sweep when the process is killed."""
        return self._group.numbered(EDITOR_TMP_DIR)

    def note_editor_tmp(self, owned, path):
        """Remember that @path is the TMPDIR of the editor @owned, to be
        looked at and removed when the row ends it."""
        self._edtmps.append((owned, path))

    def _remove_editor_tmps(self, everything=False):
        """Judge and remove the TMPDIR of every editor that has ended, or of
        all of them when @everything (the session ends).  It runs after the
        row's processes were ended and swept, never before: a child still
        running could write into the folder being removed.

        A folder an editor left after its own end fails the row (LeakedFolder),
        raised after every folder was removed.  At the session's end
        (@everything) it is a note only: the row that owned the editor was
        judged when it ended."""
        kept = []
        leftovers = []
        for owned, path in self._edtmps:
            if everything or owned.ended:
                leftovers.extend(self._note_leftover_run_folder(owned, path))
                _remove_tree_forced(path)
            else:
                kept.append((owned, path))
        self._edtmps = kept
        if leftovers and not everything:
            raise LeakedFolder("an editor left its temporary folder behind "
                               "after it ended (removed now):\n  %s"
                               % "\n  ".join(leftovers))

    def editors_ended_by_a_tool(self):
        """Say that the editors of the running row are started under a tool
        (a debugger wrapper) that kills them or ends them without the
        editor's own end: their temporary folder is not judged.  Lasts until
        the row ends."""
        self._tool_ends_editors = True

    def _note_leftover_run_folder(self, owned, path):
        """Note, and return, what an editor that ended by its own end left of
        its temporary folder.  Only that folder is looked at: debuggers and
        language servers write their own files in the same TMPDIR.  An
        editor ended by SIGKILL, or one the row made crash, has no end to
        remove it, so it leaves nothing to report."""
        if owned.abrupt or owned.cut_short or owned.crash_declared is not None:
            return []
        if self._tool_ends_editors:
            return []
        if -signal.SIGKILL in (owned.early_returncode, owned.final_returncode):
            return []        # killed (by the row, or by a tool it ran): no end ran
        found = ["%s left its temporary folder %s" % (owned.describe(), name)
                 for name in _run_folders_in(path)]
        self.run_folder_notes.extend(found)
        return found

    def _remove_group(self):
        """Remove everything this owner made (farm, tool home, runtime
        folders; the editors' TMPDIRs were judged before) in one step.  The
        owner forgets the folders first, so a removal that fails leaves no
        record of a folder that may be half gone."""
        if self._farm is not None:
            self._farm.close()
        self._farm = None
        self._tool_home = None
        self._runtime_dirs = []
        self._x_runtime_dir = None
        self._group.remove()

    def _guard_tools(self, argv, env, cwd, kind, label):
        """Give a process the PATH of the farm, in place in @env, or refuse
        the row (engine_guard.py says what is refused and why)."""
        try:
            self._apply_farm(argv, env, cwd)
        except engine_guard.GuardRefused as error:
            raise OwnerRefused("%s for %s: %s" % (kind, label, error)) from None

    def _apply_farm(self, argv, env, cwd):
        """The guard itself; it raises engine_guard.GuardRefused.  A row of a
        live file that sets REAL_ENGINE_VAR keeps the machine's PATH."""
        real_engine = env.pop(engine_guard.REAL_ENGINE_VAR, None)
        extras = engine_guard.take_tools(env)
        if real_engine is not None:
            if not self.row_is_live():
                raise engine_guard.GuardRefused(
                    "%s is allowed only to a row of a live file (%s) with %s=1 "
                    "in the environment of the test run"
                    % (engine_guard.REAL_ENGINE_VAR,
                       engine_guard.LIVE_FILE_PATTERN,
                       engine_guard.LIVE_GATE_VAR))
            return
        engine_guard.check_path_present(env)
        farm = self._farm_made()
        engine_guard.check_farm_outside(farm, cwd)
        scratch = [cwd or os.getcwd()]
        if env.get("HOME"):
            scratch.append(env["HOME"])
        engine_guard.check_host_command(env, farm, scratch)
        engine_guard.check_no_unprovided_program(argv, env, farm, extras)
        env["PATH"] = engine_guard.farm_path(
            env["PATH"], self._machine, farm, extras,
            path_scratch_folders(scratch))

    def _charge_row_hits(self):
        """The lines the deny stubs wrote since the row began; they are
        charged to the row, so the session does not count them again."""
        if self._farm is None:
            return []
        lines, end = self._farm.read(self._row_log_start)
        self._charged.append((self._row_log_start, end))
        self._row_log_start = end
        return lines

    def _raise_engine_hits(self):
        """Fail the row that ran a program the farm denies, naming it."""
        lines = self._charge_row_hits()
        if not lines:
            return
        names = sorted(set(line.split("\t")[0] for line in lines))
        raise EngineReached(
            "row %s ran a program the tool farm denies (%s).  Put a stand-in "
            "first on the row's PATH, or declare the tool with %s.  Lines "
            "written while a module or session fixture's process ran count "
            "against the row running then.\n  %s"
            % (self._row_node, ", ".join(names), engine_guard.TOOLS_VAR,
               "\n  ".join(lines)))

    def _collect_stray_hits(self):
        """Keep the log lines no row was charged with (a stub run between two
        rows, or after the last), for the session fixture to fail on."""
        if self._farm is None:
            return
        for start, line in self._farm.lines_with_offsets():
            if not self._is_charged(start):
                self.stray_engine_hits.append(line)

    def _is_charged(self, offset):
        """True when a row was charged with the log byte at @offset."""
        return any(low <= offset < high for low, high in self._charged)

    def hold_error(self, error):
        """Keep an error found while a process was being ended (a driver's
        output handler raised), so the row's last word reports it; raising
        it where it was found would leave the process running."""
        self._row_errors.append(error)

    def hold_for_row(self, leaks):
        """Keep the leaks a driver found when it ended its editor, so the
        row's last word (end_since) reports them.

        A driver ends its editor inside a `with` block's exit, where a raised
        error would replace the failure the row itself had; it records here
        and the row errors, naming the leaks, when it ends."""
        self._row_leaks.extend(leaks)

    # -- the row's environment ----------------------------------------------

    def row_env(self, request):
        """The variables the row's fixtures give every editor it starts.

        A fixture writes here what it used to put in os.environ (a debugger
        interface, a trace file), and the launchers apply it under the row's
        own extra_env; the dict is emptied when the row ends, so nothing
        reaches the next row or the machine's environment."""
        if self._row_env_node != request.node.nodeid:
            self._row_env.clear()
            self._row_env_node = request.node.nodeid
            request.addfinalizer(self._clear_row_env)
        return self._row_env

    def _clear_row_env(self):
        """Forget the row's variables."""
        self._row_env.clear()
        self._row_env_node = None

    def merged_env(self, extra_env):
        """The row's variables (row_env) with extra_env over them."""
        merged = dict(self._row_env)
        merged.update(extra_env or {})
        return merged

    def tool_home(self):
        """A private folder, made on first use, that is the HOME and the log
        folder of every short tool a row runs."""
        if self._tool_home is None:
            self._tool_home = self._group.folder(TOOL_HOME_FOLDER)
        return self._tool_home

    # -- ending -------------------------------------------------------------

    def _require_owned(self, owned):
        """Refuse a server that is not a live process of this owner."""
        if not isinstance(owned, OwnedProcess) or owned.owner is not self \
                or owned.pid not in self.ledger.pids():
            raise OwnerRefused("%r is not a live process of this owner" % (owned,))

    def x_runtime_dir(self):
        """The private XDG_RUNTIME_DIR every X11 editor of the session uses."""
        if self._x_runtime_dir is None:
            self._x_runtime_dir = self.make_runtime_dir()
        return self._x_runtime_dir

    def note_ended(self, tree, leaks):
        """Keep an ended process's tree for the last sweep, and its leaks."""
        self._ended_trees.append(tree)
        self.leaks.extend(leaks)

    def _final_sweep(self):
        """Sweep every tree an ended row had, once more, at the end."""
        found = []
        for tree in self._ended_trees:
            found.extend(_sweep(self, tree, []))
        _collect_ended_adoptees(self)
        self.leaks.extend(found)
        return found

    def is_begun(self):
        """True between begin and finish: orphans come back to pytest."""
        return self._begun


# The link-safe removals live in tests/harness_tmp.py, the one owner of what
# the harness makes in a temporary folder; the owner's rows call them by
# these names.
_remove_tree = harness_tmp._remove_tree
_remove_tree_forced = harness_tmp._remove_tree_forced
_give_owner_bits = harness_tmp._give_owner_bits


def _run_folders_in(tmp):
    """The temporary folders an editor made directly in @tmp, which is its
    own TMPDIR (nobody else writes the folder's name there)."""
    try:
        names = os.listdir(tmp)
    except OSError:
        return []
    return [name for name in sorted(names)
            if name.startswith(EDITOR_RUN_FOLDER_PREFIX)]


def _stream_args(stdio, stdin_fd, log):
    """(stdin, stdout, stderr) for Popen, from the launcher's stdio."""
    if stdio == PIPES:
        stdin_arg, stdout_arg, stderr_arg = subprocess.PIPE, subprocess.PIPE, log
    elif stdio == PIPES_MERGED:
        stdin_arg, stdout_arg, stderr_arg = (subprocess.PIPE, subprocess.PIPE,
                                             subprocess.STDOUT)
    elif stdio == PIPES_ALL:
        stdin_arg, stdout_arg, stderr_arg = (subprocess.PIPE, subprocess.PIPE,
                                             subprocess.PIPE)
    elif stdio == LOG:
        stdin_arg, stdout_arg, stderr_arg = (subprocess.DEVNULL, log,
                                             subprocess.STDOUT)
    elif isinstance(stdio, int):
        stdin_arg = stdout_arg = stderr_arg = stdio
    else:
        raise OwnerRefused("stdio must be LOG, PIPES or a descriptor, not %r"
                           % (stdio,))
    if stdin_fd is not None:
        stdin_arg = stdin_fd
    return stdin_arg, stdout_arg, stderr_arg


def _free_log_path(log_dir, kind):
    """<log_dir>/<kind>.log, or <kind>-<n>.log when a row starts several."""
    path = os.path.join(log_dir, kind + ".log")
    count = 1
    while os.path.exists(path):
        count += 1
        path = os.path.join(log_dir, "%s-%d.log" % (kind, count))
    return path


# ---------------------------------------------------------------------------
# The tree a process had, and the sweep


class Tree:
    """What a process had under it right before it was ended: the pids of
    its descendants and every session among them (its own included)."""

    def __init__(self, root_pid, label):
        self.label = label
        self.pids = set(procinfo.descendants(root_pid))
        self.sids = set()
        for pid in self.pids | {root_pid}:
            sid = session_of(pid)
            if sid is not None:
                self.sids.add(sid)
        self.groups = {}
        self.started = {}
        for pid in self.pids:
            self.groups[pid] = (group_of(pid), session_of(pid))
            self.started[pid] = start_ticks(pid)
        # pytest's own session is never a candidate's, whatever a tree held.
        self.sids.discard(own_session())
        # The process's own group: an editor started as a terminal starts it
        # shares pytest's session, so a child it left in its group (a script
        # that asks the user something) is found by the group instead.
        self.pgids = set()
        root_group = group_of(root_pid)
        if root_group is not None and root_group != os.getpgid(0):
            self.pgids.add(root_group)
        self.closed_at = None

    def extend(self, pid):
        """Add what pid has under it now, before pid is killed."""
        for child in procinfo.descendants(pid):
            self.pids.add(child)
            self.groups[child] = (group_of(child), session_of(child))
            self.started[child] = start_ticks(child)
            sid = session_of(child)
            if sid is not None and sid != own_session():
                self.sids.add(sid)

    def close(self):
        """Mark the row's own sweep over.

        Nothing the tree left can start after this (its sessions were
        emptied), so a later sweep takes no process younger than the mark:
        such a process got a recorded number or session id only because the
        kernel reused it."""
        if self.closed_at is None:
            self.closed_at = now_ticks()

    def holds(self, pid, fields):
        """True when the process (pid, fields) is one this tree left.

        A recorded pid counts only with the start time the snapshot saw; a
        recorded session or the process's own group only for a process
        that started before the mark
        (the row's own sweep ended every member there was then)."""
        started = int(fields[STAT_STARTTIME])
        if pid in self.pids:
            return self.started.get(pid) == started
        if (int(fields[STAT_SESSION]) not in self.sids
                and int(fields[STAT_PGRP]) not in self.pgids):
            return False
        # Strictly before: a tick is 10 ms, and a process started in the
        # mark's own tick may already be one the kernel gave a reused number.
        return self.closed_at is None or started < self.closed_at


def _is_candidate(owner, tree, pid, fields):
    """A direct child of pytest that this tree left: in the snapshot or in
    one of its sessions, and neither a process the owner itself started nor
    the shared build server.  An ended child that no Popen owes a wait and
    that is outside pytest's session is always one: it came by adoption in a
    session no snapshot saw (a debugger of an editor the row killed, a
    detached upkeep process, a sandbox's first process), and only the sweep
    collects it (a worker that kept them held hundreds by the middle of a
    run, and every listing of its children paid for each)."""
    if pid in owner.ledger.pids():
        return False
    if _ended_adoptee(pid, fields):
        return True
    if not tree.holds(pid, fields):
        return False
    return not is_shared_server(pid)


def _uncollected_children_notes():
    """One line per ended child of pytest that nobody has collected, for the
    leak file: its pid, command name and whether it is in pytest's own
    session.  A note, not an error: it names what the sweep must leave (an
    orphan that never left pytest's session, a Popen a row never waited
    for), so a run that piles them up shows it.  Linux only: elsewhere
    orphans go to launchd or init, and there is no /proc to read."""
    notes = []
    if not IS_LINUX:
        return notes
    for pid, fields in _direct_children_linux(os.getpid()):
        if fields[STAT_STATE] != ZOMBIE:
            continue
        if int(fields[STAT_SESSION]) == own_session():
            where = "pytest's session"
        else:
            where = "own session"
        notes.append("uncollected child pid %d comm %s in %s"
                     % (pid, _stat_comm(pid), where))
    return notes


def _collect_ended_adoptees(owner):
    """Collect every ended child pytest adopted from outside its own session
    that no Popen here owes a wait, with or without a tree that saw it.

    The sweep of an ended tree takes them too, but only when a process the
    owner started ends after them: the servers of a nested run killed
    outright come back to pytest after its last owned end, and stayed ended
    children of the worker until the process exited.  Called at the end of
    every row and of the session, so none outlives the row that caused it."""
    if not (IS_LINUX and owner.is_begun() and owner.sweep_enabled):
        return
    for pid, fields in _direct_children_linux(os.getpid()):
        if pid in owner.ledger.pids() or not _ended_adoptee(pid, fields):
            continue
        try:
            os.waitpid(pid, os.WNOHANG)
        except ChildProcessError:
            pass


def _candidates_linux(owner, tree):
    """The adopted processes a tree left, as (pid, fields)."""
    return [(pid, fields) for pid, fields in _direct_children_linux(os.getpid())
            if _is_candidate(owner, tree, pid, fields)]


def _end_adopted(tree, pid, fields, daemons):
    """SIGKILL one adopted leftover through its pidfd, reap it, describe it.

    A zombie (it ended on its own after it was adopted) is reaped and not
    reported, and so is one that was killed before the sweep came and that
    the kernel is still taking down: what the row ran had ended it.  Anything
    that was still running is reported."""
    comm = _stat_comm(pid)
    cwd = working_dir(pid)
    state = fields[STAT_STATE]
    watch = watch_process(pid)
    try:
        dying = procinfo.death_under_way(pid)
        tree.extend(pid)
        watch.signal(signal.SIGKILL)
        if not watch.wait(scaled(TAKEN_DOWN_WAIT_S if dying else KILL_WAIT_S)):
            raise EndFailed("pid %d (%s) left by %s %s"
                            % (pid, comm, tree.label,
                               "was killed before the sweep and is still there" if dying
                               else "survived SIGKILL"))
        watch.reap()
    finally:
        watch.close()
    if state == ZOMBIE or dying:
        return None
    return Leak(pid, comm, cwd, state, tree.label, comm in daemons)


def _let_leftovers_exit(owner, tree):
    """Give what a tree left a moment to end by itself.

    An editor that has just ended may have told its debugger or a child to
    stop, and that process is still on its way out when the sweep looks: it
    is no leak.  A process that is still running after LEFTOVER_GRACE_S
    (before the scale) is."""
    deadline = time.monotonic() + scaled(LEFTOVER_GRACE_S)
    while time.monotonic() < deadline:
        running = [pid for pid, fields in _candidates_linux(owner, tree)
                   if fields[STAT_STATE] != ZOMBIE]
        if not running:
            return
        time.sleep(DEFAULT_POLL_S)


def _sweep_linux(owner, tree, daemons):
    """End, level by level, everything a tree left with pytest."""
    _let_leftovers_exit(owner, tree)
    found = []
    for _ in range(SWEEP_MAX_ROUNDS):
        candidates = _candidates_linux(owner, tree)
        if not candidates:
            return found
        for pid, fields in candidates:
            leak = _end_adopted(tree, pid, fields, daemons)
            if leak is not None:
                found.append(leak)
    raise EndFailed("the sweep for %s did not converge in %d rounds"
                    % (tree.label, SWEEP_MAX_ROUNDS))


def _still_same(tree, pid):
    """True while pid is the process the snapshot saw (same group and
    session), so a reused pid is never signalled."""
    if procinfo.run_state(pid) in (procinfo.GONE, procinfo.ZOMBIE):
        return False
    return (group_of(pid), session_of(pid)) == tree.groups.get(pid)


def _sweep_end_group(tree, pid):
    """End the group of the snapshot's @pid through the process owner.

    False when the owner refused (the group is not provably this run's); the
    sweep then reports the process as a leak and signals nothing to it, so a
    wrong group number can never end the caller's own tree."""
    pgid = tree.groups[pid][0]
    if pgid is None or pgid == os.getpgid(0):
        return True
    try:
        procinfo.end_group(pgid, why="the sweep of %s" % tree.label, vouched=(pid,))
    except procinfo.RefusedEnd:
        return False
    return True


def _sweep_ppid_walk(owner, tree, daemons):
    """Without a subreaper (macOS): end the snapshot's survivors by group.

    Orphans go to launchd, so they are found from the snapshot taken
    before the end, ended with killpg per group and watched by kqueue;
    launchd reaps them."""
    found = []
    for pid in sorted(tree.pids):
        if pid in owner.ledger.pids() or not _still_same(tree, pid):
            continue
        if is_shared_server(pid):
            continue
        comm = command_name(pid)
        state = procinfo.run_state(pid)
        watch = watch_process(pid)
        try:
            if not _sweep_end_group(tree, pid):
                # the owner refused the group: the process is a leak left alive
                found.append(Leak(pid, comm, None, state, tree.label, comm in daemons))
                continue
            watch.signal(signal.SIGKILL)
            if not watch.wait(scaled(KILL_WAIT_S)):
                raise EndFailed("pid %d (%s) left by %s survived SIGKILL"
                                % (pid, comm, tree.label))
        finally:
            watch.close()
        found.append(Leak(pid, comm, None, state, tree.label, comm in daemons))
    return found


def _sweep(owner, tree, daemons):
    """The sweep for this platform; nothing when it was turned off."""
    if not owner.sweep_enabled:
        return []
    if IS_LINUX and owner.is_begun():
        return _sweep_linux(owner, tree, daemons)
    return _sweep_ppid_walk(owner, tree, daemons)


# ---------------------------------------------------------------------------
# An owned process


class OwnedProcess:
    """A process the owner started, as its ledger entry records it: pid,
    group, session, watch, kind, the row's label, start time and log; and
    how it is ended and swept."""

    def __init__(self, owner, proc, kind, label, log, daemons, ladder_s):
        self.owner = owner
        self.proc = proc
        self.pid = proc.pid
        self.pgid = group_of(proc.pid)
        self.sid = session_of(proc.pid)
        self.kind = kind
        self.label = label
        self.log = log
        self.started = time.time()
        self.watch = watch_process(proc.pid)
        self.daemons = daemons if daemons is not None else []
        self.ladder_s = ladder_s
        self.ended = False
        self.abrupt = False
        self.cut_short = False      # expect_cut_short: a tool of the row ends it in mid work
        self.env = None
        # Where each of the editor's own traces ended when it started (a
        # variable's name -> a size; a trace that was not named is not in
        # it), so the close reads only what this editor wrote.
        self.trace_starts = {}
        self.sanitizer_reports = None      # where a sanitizer build writes, set by the launch
        # What is read while the editor is ended: (fd, callback) pairs, the
        # master side of the terminal an editor runs on first (Terminal.start).
        # The callback gets every chunk, so no byte is thrown away.
        self.drain_sources = []
        # True for a terminal whose driver asked (Terminal.start) to have its
        # sources read while a row waits through the owner, not only while
        # the process ends.
        self.read_in_waits = False
        self.tree = Tree(self.pid, label)
        self.display_loss_expected = False
        # A display service whose exit the display cycle judges (see
        # judge_service_exit), and the X server it dies with, if any.
        self.service_judged = False
        self.service_server = None
        # True for a service that lives as long as the session, not the row
        # (see hold_for_session).
        self.session_held = False
        self.exit_declared = False
        self.exit_code_declared = None
        self.crash_declared = None
        self.early_returncode = None
        self.final_returncode = None
        # What a graphical editor adds (Editor.start): its backend, the end
        # of its display socket a held editor's queue is read from, and the
        # reader of its state dump (StateDump), none for a row that did not
        # ask for it.
        self.backend = None
        self.display_peer = None
        self.state = None

    def expect_display_loss(self):
        """Declare that this row ends the editor's display on purpose.

        A row that stops its compositor or X server to see the editor save
        and exit has a display-loss line in the log by design; without this
        the log rule would fail it."""
        self.display_loss_expected = True

    def expect_exit(self, code=None):
        """Declare that this editor ends by itself with a non-zero exit.

        With code the exit must be exactly that code; without it any
        non-zero exit code is accepted.  A signal is never accepted, so a
        declared row still fails when the editor crashes.  A row that has an editor leave on its own with a
        failure code (a lost display, a refused save) says so here, so
        that a crash or an exit nobody asked for still fails the row."""
        self.exit_declared = True
        self.exit_code_declared = code

    def expect_cut_short(self, code):
        """Declare that a tool of the row (a preloaded library) ends this
        editor with exit @code in the middle of its work.

        The editor's own end never runs, as after SIGKILL, so the temporary
        folder it leaves is not judged; the other editors of the row are."""
        self.expect_exit(code)
        self.cut_short = True

    def judge_service_exit(self, server=None):
        """Have this display service's exit judged when the row ends it.

        Only the services the display cycle (tests/display_state.py) starts
        are marked: a server, compositor or window manager that a row starts
        and ends on purpose (a row about a lost display) is never judged.
        A judged service found dead before the owner ended it errors the
        row with DisplayDied, naming the signal and the end of its log, so
        the row that lost the display is the one that is named.  @server is
        the X server this service lives on: when the owner ended that first
        the service dies with it by design and is not judged."""
        self.service_judged = True
        self.service_server = server

    def hold_for_session(self):
        """Mark this process as one the session keeps across rows (the
        display cycle's X server and window manager).

        The row that happens to start it, because it found the one before
        dead, must not end it with its own processes: the rows after it
        would find a dead server again and every one would error.  The
        owner ends it when the session ends."""
        self.session_held = True

    def expect_not_asked(self):
        """Declare that the row has a background job ask a question, so this
        editor's trace says "question not asked" by design.  Without this the
        trace rule fails the row."""
        self.not_asked_expected = True

    def expect_crash(self, sig):
        """Declare that this editor is made to die of the signal sig.

        The row passes only when the editor was found dead of exactly that
        signal before the row ended it; an editor still running, or one that
        ended any other way, fails the row, so a crash a row provokes is
        proven to have happened.  The declaration must be made at start
        (Terminal.start, Editor.start: expect_crash=) so the editor is also
        started with no core file allowed."""
        self.crash_declared = signal.Signals(sig)

    def refresh_tree(self):
        """Note what the process has started so far, while it runs.

        An editor that crashes takes its own list of children with it, and
        one that moved a child to a session of its own is no longer found
        through the editor's session: a row calls this after each input it
        sends, so the sweep still knows that child when the editor is
        gone.  It does nothing once the process has ended."""
        if not self.ended and not self.watch.wait(0):
            self.tree.extend(self.pid)

    def reap_zombies(self):
        """Reap the ended processes of this editor that pytest adopted.

        pytest is the child subreaper, so a program the editor started and
        left orphaned comes to pytest, which must collect it when it ends:
        left alone it stays a zombie and a row that asks whether it is
        still there is told yes.  Only a zombie that is a direct child of
        pytest and is, by pid and start time, in this process's snapshot is
        collected, by its exact pid; nothing else is, and never with
        waitpid(-1), which would take the children of the row's own
        Popen.  Returns the pids reaped."""
        reaped = []
        if not (IS_LINUX and self.owner.is_begun()):
            return reaped
        for pid in sorted(self.tree.pids):
            if self._is_adopted_zombie(pid):
                try:
                    os.waitpid(pid, os.WNOHANG)
                except ChildProcessError:
                    continue
                reaped.append(pid)
        return reaped

    def _is_adopted_zombie(self, pid):
        """True when pid is a zombie child of pytest from this snapshot."""
        fields = _stat_fields(pid)
        if fields is None or fields[STAT_STATE] != ZOMBIE:
            return False
        if int(fields[STAT_PPID]) != os.getpid():
            return False
        return self.tree.started.get(pid) == int(fields[STAT_STARTTIME])

    def describe(self):
        """One line naming the process for a failure message."""
        return "%s pid %d started %s for %s, log %s" % (
            self.kind, self.pid,
            time.strftime("%H:%M:%S", time.localtime(self.started)),
            self.label, self.log)

    def running(self):
        """True until the process has ended.

        It looks through the watch and leaves an ended process unreaped, so
        its session id is still there when the row ends it: an editor that
        crashed is still known by the children it left in its session."""
        return not self.ended and not self.watch.wait(0)

    def log_text(self):
        """What the process has written to its log so far."""
        with open(self.log, "rb") as fh:
            return fh.read().decode("utf-8", "replace")

    def add_drain_source(self, fd, on_output=None):
        """Have fd read, and each chunk handed to on_output (when given),
        while the process is ended and while a row waits (read_in_waits).

        The source is the descriptor as it is now (descriptor_identity): a
        row that closes the editor's terminal itself, and then opens
        another descriptor that gets the same number, is not read as if it
        were the editor's terminal."""
        self.drain_sources.append([fd, on_output, descriptor_identity(fd)])

    def _stop_sinks(self):
        """Tell each sink that can be stopped (a ScreenFeeder) the process is
        ending.  The owner keeps reading while it ends the editor, so a
        full terminal never blocks it, but what the editor writes while
        leaving must not reach a screen the row inspects after the end."""
        for source in self.drain_sources:
            stop = getattr(source[1], "stop", None)
            if stop is not None:
                stop()

    def _hand_over(self, source, data):
        """Give a chunk to the source's callback.  A callback that raises is
        not called again, and its first error is held for the row's end
        (Owner.hold_error): the ladder, the sweep and the ledger must still
        finish, and an error here must not leave the editor running."""
        if source[1] is None:
            return
        try:
            source[1](data)
        except Exception as error:      # held, reported by the row's end
            source[1] = None
            self.owner.hold_error(OutputHandlerFailed(
                "the output handler for %s raised %s: %s"
                % (self.describe(), type(error).__name__, error)))

    def _drain_source(self, source, deadline, to_end=False):
        """Read the source until the deadline; True while it can still be
        read.  By default it stops when nothing is ready.  With to_end it
        waits for more, up to the deadline, until the end of the stream
        (EOF, or EIO on a terminal whose last writer left), so data still on
        its way from the writer to the reader is not missed."""
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return True
            if descriptor_identity(source[0]) != source[2]:
                return False        # closed, or the number is another one's now
            try:
                ready = select.select([source[0]], [], [],
                                      left if to_end else 0)[0]
                data = os.read(source[0], TERMINAL_READ_CHUNK) if ready else None
            except (OSError, ValueError):
                return False
            if data is None:
                return True
            if not data:
                return False
            self._hand_over(source, data)

    def _drain_terminal(self, deadline, to_end=False):
        """Read what the editor has written to its terminal (and any other
        source the row named), handing every byte to its owner.

        An editor ending writes (it releases the screen, reports an
        emergency save), and a terminal nobody reads holds only so much: on
        a system whose terminals hold little the editor then blocks in that
        write and never reaches its end, and the ladder kills a healthy
        editor.  Reading while it ends lets it finish.  A source that
        cannot be read any more is dropped.  The reading stops at the
        ladder's deadline, so a flood cannot hold the ladder."""
        self.drain_sources = [
            source for source in self.drain_sources
            if self._drain_source(source, deadline, to_end)]

    def _read_waited(self, deadline):
        """Read what the sources that have a sink hold, until the deadline.

        The reading of a wait the row passes through the owner (_pass_turn,
        read_waited_sources): a source with no sink is left alone, because
        its bytes would be thrown away.  A source that cannot be read any
        more is dropped, as _drain_terminal drops it."""
        self.drain_sources = [
            source for source in self.drain_sources
            if source[1] is None or self._drain_source(source, deadline)]

    def _waited_fds(self):
        """The descriptors a wait reads for this process: its sources that
        have a sink."""
        return [source[0] for source in self.drain_sources
                if source[1] is not None]

    def _drain_last(self):
        """Read each source once more, now that the process has ended.

        What an editor writes just before it exits (the escape that leaves
        the alternate screen, the last dump) is still in the terminal or the
        pipe when the process is seen to end; this takes it, until the end
        of the stream or a short deadline (a grandchild that still holds the
        terminal costs that deadline and no more), so the driver that keeps
        the screen has all of it."""
        deadline = time.monotonic() + scaled(FINAL_DRAIN_S)
        self._drain_terminal(deadline)      # everything ready, from every source
        self._drain_terminal(deadline, to_end=True)

    def _wait_ended(self, timeout_s):
        """True when the process ended within timeout_s, its terminal read
        meanwhile (see _drain_terminal) and once more after it ended."""
        ended = self._wait_ended_reading(timeout_s)
        if ended:
            self._drain_last()
        return ended

    def _wait_ended_reading(self, timeout_s):
        """The wait itself: True once the process ended, its sources read
        every TERMINAL_DRAIN_POLL_S."""
        if not self.drain_sources:
            return self.watch.wait(timeout_s)
        deadline = time.monotonic() + timeout_s
        while True:
            self._drain_terminal(deadline)
            left = deadline - time.monotonic()
            if left <= 0:
                return self.watch.wait(0)
            if self.watch.wait(min(left, TERMINAL_DRAIN_POLL_S)):
                return True

    def _ladder(self):
        """SIGTERM, the grace, then SIGKILL; True when SIGKILL was needed.

        An editor a row left stopped (held) is continued first: a stopped
        process acts on no signal but SIGKILL, so SIGTERM would wait out the
        grace and every end would be called abrupt."""
        self.watch.signal(signal.SIGCONT)
        self.watch.signal(signal.SIGTERM)
        if self._wait_ended(scaled(self.ladder_s)):
            return False
        self.watch.signal(signal.SIGKILL)
        if not self.watch.wait(scaled(KILL_WAIT_S)):
            raise EndFailed("%s did not end after SIGKILL" % self.describe())
        self._drain_last()
        return True

    def end_collect(self):
        """End the process and sweep what it left; return the leaks.

        The snapshot of the tree is taken right before SIGTERM, so a child
        the process started in its own session is still known after the
        process is gone."""
        if self.ended:
            return []
        self.ended = True
        self._stop_sinks()
        tree = self.tree
        tree.extend(self.pid)
        try:
            if self.watch.wait(0):
                self.early_returncode = self.proc.wait()
            self.abrupt = self._ladder()
            self.final_returncode = self.proc.wait()
        finally:
            self.watch.close()
            self.owner.ledger.forget(self.pid)
            self._close_state()
        self.reap_zombies()
        leaks = _sweep(self.owner, tree, self.daemons)
        tree.close()
        self.owner.note_ended(tree, leaks)
        return leaks

    def _close_state(self):
        """End the state dump reader, if the editor has one, and hold what it
        found (dropped bytes, a reader that did not stop) for the row's end,
        so the ladder, the sweep and the ledger still finish.  A row that
        never read its dump again still fails for it."""
        if self.state is None:
            return
        for error in self.state.close():
            self.owner.hold_error(error)

    def end(self):
        """End the process and error the row when it left anything.

        Registered as the row's finalizer by the launcher, so it runs even
        when the row failed before its first wait was over.  Calling it a
        second time does nothing."""
        first = not self.ended
        leaks, error = self.end_and_judge()
        if leaks:
            raise LeakedProcesses("%s left %d process(es) behind, now ended:\n  %s"
                                  % (self.label, len(leaks),
                                     "\n  ".join(l.describe() for l in leaks)))
        if first and self.kind == "xwpe":
            self._check_display_log()
        if error is not None:
            raise error

    def end_for_row(self):
        """End the process and leave what it left to the row's own end.

        For a driver that ends its editor where an error would hide the
        row's own failure (the exit of a `with` block): the leaks are kept
        (Owner.hold_for_row) and a bad exit is kept too (Owner.hold_error),
        and the row errors, naming them, when it ends.  Returns the leaks."""
        leaks, error = self.end_and_judge()
        self.owner.hold_for_row(leaks)
        if error is not None:
            self.owner.hold_error(error)
        return leaks

    def end_and_judge(self):
        """End the process once; return (undeclared leaks, exit error or None).

        The one place an end is judged, for every way a row ends an editor
        (end, end_for_row, Owner.end_since): the exit is read only on the
        first end, so a second call returns nothing to report."""
        first = not self.ended
        leaks = [leak for leak in self.end_collect() if not leak.declared]
        error = self.exit_error() if first else None
        if first and error is None:
            error = self.trace_fault_error()
        if first and self.crash_declared is None and not self.exit_declared:
            error = self.sanitizer_error() or error
        return leaks, error

    def sanitizer_error(self):
        """The error when a sanitizer wrote a report about this editor, with
        the report's own words, else None.

        It stands before the exit's error, which only says "exited with code
        1": who reads the row learns what the editor did wrong and where."""
        if not self.sanitizer_reports:
            return None
        texts = []
        for path in sorted(glob.glob(glob.escape(self.sanitizer_reports) + ".*")):
            try:
                with open(path, encoding="utf-8", errors="replace") as fh:
                    texts.append("%s:\n%s" % (path, "".join(fh.readlines()[:SANITIZER_LINES_SHOWN])))
            except OSError:
                continue
        if not texts:
            return None
        return SanitizerReport("%s: a sanitizer reported:\n%s" % (self.label, "\n".join(texts)))

    def note_trace_start(self):
        """Remember where each of the editor's traces ends now, so the close
        reads only the lines this editor wrote.  Called once, right after the
        start."""
        for name in {name for name, _line, _kind in TRACE_FAULTS}:
            path = (self.env or {}).get(name)
            if not path:
                continue
            try:
                self.trace_starts[name] = os.path.getsize(path)
            except OSError:
                self.trace_starts[name] = 0

    def trace_fault_error(self):
        """The error when an editor's trace says something it must never say
        (TRACE_FAULTS: a hold of the keys left open, a wait outside every
        family, a task step under a wait), else None.  Judged on an absolute
        trace path only: a relative one is the editor's own folder's."""
        for name, line, kind in TRACE_FAULTS:
            path = (self.env or {}).get(name)
            if not path or name not in self.trace_starts or not os.path.isabs(path):
                continue
            if kind is QuestionNotAsked and getattr(self, "not_asked_expected", False):
                continue
            try:
                with open(path, "rb") as fh:
                    fh.seek(self.trace_starts[name])
                    left = fh.read().count(line)
            except OSError:
                continue
            if left:
                return kind("%s: the trace says \"%s\" %d time(s) (trace %s)"
                            % (self.label, line.decode(), left, path))
        return None

    def exit_error(self):
        """The error for how this editor ended, or None when it ended well.

        A declared crash (expect_crash) is judged by that alone: the editor
        must have been found dead of exactly that signal.  Otherwise a
        graphical editor (kind xwpe) fails for a crash signal, a failure
        code nobody declared, or any signal but SIGTERM and SIGHUP while it
        was found already dead.  A terminal editor (kind wpe) fails for a
        crash signal, whether it died by itself or while the owner's ladder
        ended it, and, found already dead before the row ended it, for a
        failure code or a signal nobody declared (expect_exit); the owner's
        own SIGKILL at the end is not judged.  A process of any other kind
        is not judged, unless
        a display cycle asked for it (judge_service_exit)."""
        if self.crash_declared is not None:
            return self._declared_crash_error()
        if self.service_judged:
            return self._service_exit_error()
        if self.kind == "xwpe":
            return self._graphical_exit_error()
        if self.kind == "wpe":
            return self._terminal_exit_error()
        return None

    def _declared_crash_error(self):
        """The error when the editor did not die of the declared signal
        before the row ended it, else None."""
        wanted = self.crash_declared
        if self.early_returncode == -wanted:
            return None
        if self.early_returncode is None:
            what = "was still running when the row ended it"
        else:
            what = unexpected_exit_text(self.early_returncode) or "exited by itself"
        return UnexpectedExit("%s: expected %s, the editor %s (log %s)"
                              % (self.label, wanted.name, what, self.log))

    def _service_exit_error(self):
        """The error when a judged display service was found dead before the
        owner ended it, else None.  A declared exit (expect_exit) and a
        service whose X server the owner ended first are not judged."""
        if self.early_returncode is None or self.exit_declared:
            return None
        server = self.service_server
        if server is not None and server.ended:
            return None
        return DisplayDied("%s: %s before the owner ended it (log %s)\n%s"
                           % (self.label, self.death_phrase(),
                              self.log, self.log_tail()))

    def death_phrase(self):
        """How the process was found dead, for a failure message: the signal
        or the exit code.  A process the owner has not ended yet is asked
        for its status now (poll), which collects it."""
        code = self.early_returncode
        if code is None:
            code = self.proc.poll()
        if code is None:
            return "is still running"
        if code < 0:
            return "killed by %s" % signal.Signals(-code).name
        return "exited with code %d" % code

    def log_tail(self):
        """The last lines of the log, for a failure message."""
        try:
            lines = self.log_text().splitlines()
        except OSError:
            return "(log unreadable)"
        return "\n".join("  " + line for line in lines[-SERVICE_LOG_TAIL_LINES:])

    def _terminal_exit_error(self):
        """The error when a terminal editor died of a crash signal, or was
        found ended by itself before the row ended it with a failure code or
        a signal the row did not declare (expect_exit); a quiet exit 0 or a
        SIGTERM or SIGHUP the row sent is how rows end it."""
        for code in (self.early_returncode, self.final_returncode):
            if code is not None and code < 0 and -code in CRASH_SIGNALS:
                return UnexpectedExit("%s: the editor killed by %s (log %s)"
                                      % (self.label,
                                         signal.Signals(-code).name, self.log))
        if self.early_returncode is not None:
            return self._early_exit_error()
        return None

    def _graphical_exit_error(self):
        """The error when a graphical editor ended by itself and badly.

        An editor found already ended before the row ended it crashed or
        left with a failure code unless the row declared that exit (a
        declaration accepts a non-zero code, never a signal); a quiet exit
        0 or a SIGTERM the row sent is how rows end it.  An editor the
        owner's ladder ended is flagged only when it died of a crash
        signal."""
        if self.early_returncode is not None:
            return self._early_exit_error()
        what = unexpected_exit_text(self.final_returncode, by_ladder=True)
        if what is None:
            return None
        return UnexpectedExit("%s: the editor %s while the owner "
                              "ended it (log %s)" % (self.label, what, self.log))

    def _check_display_log(self):
        """Error the row when the editor's log reports a lost display.

        It protects a row from passing over an editor whose compositor or
        X server cut it off: that editor has no window and a row that only
        looks at the file or at "still running" would be green."""
        if self.display_loss_expected:
            return
        try:
            lines = display_errors(self.log_text())
        except OSError:
            return
        if lines:
            raise DisplayProtocolError(
                "%s: the editor's log reports a lost display:\n  %s\n(log %s)"
                % (self.label, "\n  ".join(lines), self.log))

    def _early_exit_error(self):
        """The rule for an editor that was already dead when the row ended it."""
        code = self.early_returncode
        what = unexpected_exit_text(code)
        if what is None:
            return None
        if self.exit_declared and code > 0 and self.exit_code_declared in (
                None, code):
            return None
        return UnexpectedExit("%s: the editor %s before the row ended it "
                              "(log %s)" % (self.label, what, self.log))


# ---------------------------------------------------------------------------
# The launchers rows call


SELF_CRASH_VAR = "XWPE_TEST_CRASH"
NO_CORE_BYTES = 1 if IS_LINUX else 0


def no_core_limit():
    """The core file limit of a process that dies on purpose: no file, and no
    wait for a crash collector.

    A Linux that hands crashes to a program (systemd-coredump) does so with a
    limit of 0 too, and the dying process waits until that program has read
    it: seconds on a machine with many crashes, in which the row finds it
    still running.  A limit of 1 is the kernel's word for "do not ask it".  A
    machine whose hard limit is 0 already cannot be given 1."""
    _soft, hard = resource.getrlimit(resource.RLIMIT_CORE)
    return NO_CORE_BYTES if hard != 0 else 0


def _core_limit_for(expect_crash):
    """The core file limit an editor starts with: none when the row makes
    it crash on purpose, else the machine's own."""
    return no_core_limit() if expect_crash is not None else None


def _declare_crash(owned, expect_crash):
    """Record on the owned editor the crash its row declared, if any."""
    if expect_crash is not None:
        owned.expect_crash(expect_crash)


def _refuse_undeclared_self_crash(env, expect_crash, kind, label):
    """Refuse to start an editor told to crash itself by a row that did not
    declare the crash, so a self-crash can never leave a core nobody
    expected.  The editor crashes only when the test guard is set too, so a
    row that sets the variable without the guard (it checks that a stray one
    does nothing) is let through."""
    armed = (env.get(SELF_CRASH_VAR)
             and env.get(TEST_SEAMS_GUARD_VAR) == TEST_SEAMS_GUARD_ON)
    if armed and expect_crash is None:
        raise OwnerRefused("%s for %s: %s makes the editor crash itself; "
                           "the row must start it with expect_crash="
                           % (kind, label, SELF_CRASH_VAR))


class Editor:
    """The one way a graphical row starts xwpe."""

    @staticmethod
    def start(owner, binary, args, backend, display, cwd, home, log_dir=None,
              extra_env=None, label="", request=None, daemons=None, dump=None,
              detached_from_terminal=False, stdio=LOG, inherit=(),
              expect_crash=None, state_dump=False, state_pipe_bytes=None):
        """Start the editor on a display this owner started.

        With state_dump the editor's state dump (we_testdump.c) is handed
        a pipe the owner reads (OwnedProcess.state, a StateDump): the row
        then knows from the editor's own word how many keys it has taken and
        what its text is (seed_text, keys_taken) and never waits a time for
        a typed text to arrive.  A reader thread of the owner takes every
        byte the editor writes the moment it is written, so the editor is
        never held in a dump write, whatever the row does between its calls
        (StateDump).  The row's own view changes only when it calls the seed
        helpers (seed_text, wait_text, keys_taken) or StateDump.pump.  The
        pipe has the size the host gives; state_pipe_bytes asks for a
        smaller one (a row that proves the editor is never held), and the
        size it has is `owned.state.pipe_bytes`, which the seed failure line
        says.

        expect_crash (a signal) declares that the row makes the editor die
        of it; the editor is then started with no core file allowed, and the
        row fails unless it died of exactly that signal (see
        OwnedProcess.expect_crash).  The variable that makes the editor
        crash itself (XWPE_TEST_CRASH) is refused without it.

        With stdio an int (the slave side of a pty, see Owner.launch) the
        editor's standard streams are that terminal, so a row can read what
        a graphical editor writes to the terminal it was started from.

        With detached_from_terminal the editor is a session leader with no
        controlling terminal, as when a desktop launcher starts it; by
        default it is started as a terminal would start it.  The backend is pinned (x11 or wayland), the display and the
        fallback display are the owner's, the environment is the whitelist
        plus extra_env, and the editor's end ladder is waited for before
        it is called abrupt.  A row benefits by never opening on the
        user's desktop and never leaving a process behind unnoticed."""
        if backend not in BACKENDS:
            raise OwnerRefused("backend must be one of %s, not %r"
                               % (", ".join(BACKENDS), backend))
        extra_env = owner.merged_env(extra_env)
        _check_extra_displays(owner, extra_env)
        log_dir = log_dir or home
        if dump is False and backend != "x11":
            raise OwnerRefused("a Wayland editor needs its frame dump")
        env = _editor_env(_backend_env(owner, backend, display, home))
        if dump is not False:
            _add_dump(env, backend, dump or os.path.join(log_dir, "frame.ppm"))
        _inherit(owner, env, inherit, log_dir)
        edtmp = owner.editor_tmp()
        env["TMPDIR"] = edtmp
        _apply_extra(env, extra_env)
        env["XWPE_BACKEND"] = backend
        _refuse_undeclared_self_crash(env, expect_crash, "xwpe", label)
        state_pipe = _open_state_pipe(state_pipe_bytes) if state_dump else None
        if state_pipe is not None:
            env[STATE_DUMP_VAR] = str(state_pipe[1])
        try:
            owned = owner.launch([binary] + list(args), env, cwd, log_dir,
                                 "xwpe", label, request=request,
                                 daemons=daemons,
                                 ladder_s=editor_end_ladder_s(),
                                 pass_fds=() if state_pipe is None else (state_pipe[1],),
                                 detached_from_terminal=detached_from_terminal,
                                 stdio=stdio,
                                 core_limit=_core_limit_for(expect_crash))
        except BaseException:
            _close_state_pipe(state_pipe, both=True)
            raise
        _close_state_pipe(state_pipe, both=False)
        owner.note_editor_tmp(owned, edtmp)
        _declare_crash(owned, expect_crash)
        owned.env = env
        owned.note_trace_start()
        owned.backend = backend
        owned.display_peer = _display_peer(owner, backend, display)
        if state_pipe is not None:
            owned.state = StateDump(state_pipe[0])
            owned.state.start_drain()
        return owned


# ---------------------------------------------------------------------------
# What the editor says it has taken, and an editor held still

STATE_DUMP_VAR = "XWPE_TEST_DUMP_FD"
F_SETPIPE_SZ = getattr(fcntl, "F_SETPIPE_SZ", 1031)
F_GETPIPE_SZ = getattr(fcntl, "F_GETPIPE_SZ", 1032)
# The reader of the dump pipe (StateDump) keeps this much that a row has not
# taken yet.  The largest burst a row sends with no call that takes the dump
# is a 300-key seed (about 64 KB of dumps) and 400 cursor keys (about 130 KB):
# this is more than 200 times that.  Past it the reader goes on reading and
# keeps nothing, and the row fails with a line that says so.
DRAIN_BUFFER_MAX = 64 << 20
DRAIN_THREAD_NAME = "xwpe-dump-drain"
# How long the end of a row waits for the reader to stop once it was told to.
DRAIN_JOIN_S = 5.0
SEED_WAIT_S = 20.0
# How many keys the typer of a seed (seed_text) sends ahead of the editor
# before it waits for it.  The editor paints and writes a whole dump for
# every key it reads, so a key costs it more than it costs the sender, and
# with no bound the whole tail of a long seed is left to the one wait at its
# end: whether that wait fits its deadline then depends on the length of the
# seed and not on the editor's pace alone.  At this bound every wait of a
# seed covers this many keys, and the reader keeps this many dumps.
SEED_AHEAD_KEYS = 64
HOLD_QUEUE_WAIT_S = 10.0
# What one typed key puts on the editor's display socket, measured: Wayland
# sends the press and the release, 24 bytes each; X sends the press only (32
# bytes), because the editor does not ask for key releases.
KEY_BYTES = {"wayland": 2 * 24, "x11": 32}
# pidfd_getfd(2): the same number on every architecture with pidfd_open.
SYS_PIDFD_GETFD = 438
# What a host answers when it forbids a call for the whole process: not a
# descriptor that went away.
HOST_REFUSES_ERRNOS = (errno.EPERM, errno.EACCES, errno.ENOSYS)
# The kernel's socket diagnosis (linux/sock_diag.h, linux/unix_diag.h,
# linux/sock_diag.h's SK_MEMINFO_*): which socket, what to show, and where the
# answer's parts are.
NETLINK_SOCK_DIAG = 4
SOCK_DIAG_BY_FAMILY = 20
NLM_F_REQUEST = 1
NLMSG_HEADER_BYTES = 16
UNIX_DIAG_MSG_BYTES = 16
RTA_HEADER_BYTES = 4
RTA_ALIGN = 4
DIAG_REPLY_MAX = 8192
UDIAG_ALL_STATES = 0xFFFFFFFF
UDIAG_NO_COOKIE = 0xFFFFFFFF
UDIAG_SHOW_PEER = 0x04
UDIAG_SHOW_MEMINFO = 0x20
UNIX_DIAG_PEER = 2
UNIX_DIAG_MEMINFO = 5
SK_MEMINFO_WMEM_ALLOC = 2
SK_MEMINFO_SNDBUF = 3
LINE_END_HARD = "H"
# The editor ends the last line of a window with a line break, which is the
# one a saved file gets: typed text "a\nb" is the window text "a\nb\n".
LAST_LINE_BREAK = "\n"
SHOWN_BYTES = 60

# The records of a dump that a seed reads (the format is in we_testdump.h).
_DUMP_START, _DUMP_LINE, _DUMP_END = b"S ", b"L ", b"E "
_DUMP_WINDOW = b"W "
# The fields of a window's W line a row reads: the cursor's text row and the
# window's frame (view=cursor row, cursor column, top, left, bottom, right).
_DUMP_ROW = re.compile(r" y=(-?\d+) x=(-?\d+) ")
_DUMP_VIEW = re.compile(r" view=(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+) ")


class WindowView:
    """What the dump says of the top window's place: the text row the cursor
    is on (`row`) and the cells of its frame (`top`, `left`, `bottom`,
    `right`), so a row can aim at the window's own scroll arrows by cell: the
    down arrow is the cell above the bottom frame at `right`, the up arrow the
    cell under the top frame."""

    def __init__(self, row, top, left, bottom, right):
        self.row, self.top, self.left = row, top, left
        self.bottom, self.right = bottom, right

    @property
    def down_arrow(self):
        return (self.right, self.bottom - 1)

    @property
    def up_arrow(self):
        return (self.right, self.top + 1)


def _open_state_pipe(size=None):
    """(read end, write end) of the pipe the editor's dump goes to, with the
    size the host gives a new pipe, or with @size bytes when a row asks for a
    small one (_shrink_state_pipe).  The size it has is StateDump.pipe_bytes.

    What the row gains: the pipe is the same on every host, and a row that
    wants to prove the editor is never held in a dump write asks for the
    smallest pipe there is."""
    read_fd, write_fd = os.pipe()
    if size is not None:
        _shrink_state_pipe(read_fd, write_fd, size)
    return read_fd, write_fd


def _shrink_state_pipe(read_fd, write_fd, size):
    """Make the pipe of the two descriptors hold @size bytes.  Only a pipe
    smaller than the one the host gives is allowed: the kernel never refuses
    a smaller pipe for a user's pipe budget, so the row gets the size it
    asked for on every host.  A host with no way to set the size, or a size
    above the default, is refused in words (OwnerRefused) and both
    descriptors are closed."""
    try:
        default = fcntl.fcntl(write_fd, F_GETPIPE_SZ)
        if size > default:
            raise OwnerRefused("a state dump pipe of %d bytes was asked for; "
                               "only a size up to the host's default, %d "
                               "bytes, is allowed" % (size, default))
        fcntl.fcntl(write_fd, F_SETPIPE_SZ, size)
    except OSError as error:
        os.close(read_fd)
        os.close(write_fd)
        raise OwnerRefused("this host cannot set the size of a pipe "
                           "(F_SETPIPE_SZ): %s" % error) from error
    except OwnerRefused:
        os.close(read_fd)
        os.close(write_fd)
        raise


def _close_state_pipe(pipe, both):
    """Close the editor's end of @pipe once it was started (and the owner's
    too when the start failed)."""
    if pipe is None:
        return
    os.close(pipe[1])
    if both:
        os.close(pipe[0])


def _display_peer(owner, backend, display):
    """The end of the path the editor's display socket is connected to: what
    a held editor's socket is found by."""
    if backend == "wayland":
        return "/" + owner.wayland_display(display).socket
    return "/.X11-unix/X" + owner.x_display(display).name.lstrip(":")


def _unescape(text):
    """The bytes a dump field stands for (\\xHH back to the byte)."""
    out = bytearray()
    raw = text
    at = 0
    while at < len(raw):
        if raw[at:at + 2] == b"\\x" and at + 4 <= len(raw):
            out.append(int(raw[at + 2:at + 4], 16))
            at += 4
        else:
            out.append(raw[at])
            at += 1
    return bytes(out)


def write_source(path, source):
    """Write the program a row starts the editor on: text as UTF-8, bytes
    as they are (a Latin-1 file, a file with CR LF ends, a file with a byte
    no text can hold), with no end-of-line translation either way.

    What the row gains: the seed of a file class is what the editor reads
    from disk, byte for byte.  The folders above the file are made when they
    are not there, so a row can start the editor on a deep path."""
    if isinstance(source, str):
        source = source.encode("utf-8")
    os.makedirs(os.path.dirname(os.fspath(path)), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(source)


def write_xwperc(home, text):
    """Write @text as the options file the editor reads at start
    ($HOME/.config/xwpe/xwperc).  The folder exists even for no text: an
    editor with a configuration folder is an existing profile, and a new
    profile is asked which keys it wants, which no row is there to answer."""
    folder = os.path.join(str(home), ".config", "xwpe")
    os.makedirs(folder, exist_ok=True)
    if text is not None:
        with open(os.path.join(folder, "xwperc"), "w", encoding="utf-8") as fh:
            fh.write(text)


def _window_text(lines):
    """The text a window of the dump holds: each line, and its line break
    where the dump says it ends hard."""
    out = bytearray()
    for end, data in lines:
        out += data
        if end == LINE_END_HARD:
            out += b"\n"
    return bytes(out)


def _start_thread_with_signals_blocked(thread):
    """Start @thread with every signal blocked in it, and give the calling
    thread its own mask back whatever happens.

    What the row gains: a signal the row clock or a child's end raises is
    always taken by the main thread's own call (a wait, a sleep, a
    communicate), never by a helper thread that cannot run the handler.  A
    thread started with the mask blocked inherits it; a failed start never
    leaves the worker's main thread with its signals blocked."""
    saved = signal.pthread_sigmask(signal.SIG_BLOCK, signal.valid_signals())
    try:
        thread.start()
    finally:
        signal.pthread_sigmask(signal.SIG_SETMASK, saved)


def _last_record_index(lines, marker, stop):
    """The index of the last line of @lines[:stop] that begins a record of
    @marker, or -1 when none does.  Searched from the end: the record wanted
    is the newest, and the lines before it are what a cut drops."""
    for index in range(stop - 1, -1, -1):
        if lines[index].startswith(marker):
            return index
    return -1


def _count_dump_ends(lines):
    """How many of @lines end a whole dump, counted over the joined bytes so
    that a thousand dropped dumps cost one search and not a thousand."""
    joined = b"\n".join(lines)
    ends = joined.count(b"\n" + _DUMP_END)
    if joined.startswith(_DUMP_END):
        ends += 1
    return ends


class StateDump:
    """The reader of the editor's state dump (we_testdump.c).

    The editor writes, each time it is about to read a key, how many keys it
    has taken and the text of its windows.  This keeps the newest whole dump:
    `keys` (how many keys the editor has taken since it started), `dumps`
    (how many whole dumps came) and `text` (the bytes of the top window, or
    None while there is none).  A row that asks the editor whether it has
    taken what the row typed reads it here and waits for no time.

    The editor blocks in its dump write when the pipe is full, so after
    start_drain one thread per editor (named DRAIN_THREAD_NAME) reads the
    pipe the moment the editor writes, and does nothing else: it keeps the
    bytes.  pump() takes them and parses them on the row's own thread, so
    what a row sees changes only when the row calls it: a reader that keeps
    every dump (keep_whole) parses every line, and one that does not parses
    the newest whole dump and counts the ones before it.  The editor is never
    held in a write, whatever the row does between two calls."""

    def __init__(self, read_fd):
        self.fd = read_fd
        os.set_blocking(read_fd, False)
        try:
            self.pipe_bytes = fcntl.fcntl(read_fd, F_GETPIPE_SZ)
        except OSError:
            self.pipe_bytes = 0
        self._lock = threading.Lock()
        self._buffer = bytearray()
        self._dropped = 0
        self._reader_error = None
        self._thread = None
        self._stop_read = self._stop_write = None
        self._stopped = False
        self._saw_end = False
        self._closed = False
        # Bytes the reader has read, for failure lines.
        self.drained_bytes = 0
        # The signals the reader thread has blocked, recorded as it starts
        # (None until it has).
        self.reader_signal_mask = None
        self.pending = b""
        self.keys = 0
        self.dumps = 0
        self.text = None
        self.window = None            # the top window's WindowView, or None
        self._seq = 0
        self._top = None
        self._windows = {}
        self._views = {}
        # A dump has begun and not ended: its lines belong to the state being
        # read, so none of it may be cut away (feed).
        self._open = False
        # None: the whole dumps are not kept.  keep_whole() makes it a list
        # that takes each finished dump as its lines (text, latin-1), for a
        # reader that wants every field (tests/edit_model/gui_session.py).
        self.whole = None
        self._raw = None

    def keep_whole(self):
        """Keep every whole dump from now on in `whole`, oldest first; the
        caller takes them out as it reads them."""
        if self.whole is None:
            self.whole = []

    def feed(self, data):
        """Take the bytes of the pipe: each whole dump updates the newest.

        With no reader keeping every dump, only the newest whole one is
        parsed and the dumps before it are counted and dropped: a dump says
        the whole state, so the one before it has nothing left to say.  A
        seed of a thousand keys makes the editor write a thousand dumps of
        every line it holds, and the row that waits for the last of them
        reads one instead of a thousand, which leaves the processor the
        editor needs for the keys themselves."""
        self.pending += data
        *lines, self.pending = self.pending.split(b"\n")
        if self.whole is None and not self._open:
            lines = self._newest_whole_dump(lines)
        for line in lines:
            self._keep_line(line)
            self._record(line)

    def _newest_whole_dump(self, lines):
        """The lines of the newest whole dump in @lines, the dumps before it
        counted and left out.

        Called only between two dumps (feed), so what is left out is whole
        and what is kept begins a dump: the state read from it needs nothing
        from the lines before.  With no whole dump in @lines every line is
        kept, as is a dump whose start came in an earlier call."""
        end = _last_record_index(lines, _DUMP_END, len(lines))
        if end < 0:
            return lines
        start = _last_record_index(lines, _DUMP_START, end)
        if start < 0:
            return lines
        self.dumps += _count_dump_ends(lines[:start])
        return lines[start:]

    def _keep_line(self, line):
        """Add @line to the dump being read when whole dumps are kept."""
        if self.whole is None:
            return
        text = line.decode("latin-1")
        if line.startswith(_DUMP_START):
            self._raw = [text]
        elif self._raw is not None:
            self._raw.append(text)
            if line.startswith(_DUMP_END):
                self.whole.append(self._raw)
                self._raw = None

    def _record(self, line):
        """One line of a dump."""
        if line.startswith(_DUMP_START):
            head = line.decode("latin-1").split(" ")
            self._seq = int(head[1])
            fields = dict(f.split("=", 1) for f in head[2:] if "=" in f)
            self._top = int(fields.get("top", "-1"))
            self._windows = {}
            self._views = {}
            self._open = True
        elif line.startswith(_DUMP_WINDOW):
            self._record_window(line)
        elif line.startswith(_DUMP_LINE):
            number, rest = line[2:].split(b" ", 1)
            self._windows.setdefault(int(number), []).append(
                (chr(rest[0]), _unescape(rest[2:])))
        elif line.startswith(_DUMP_END):
            self.keys = self._seq
            self.dumps += 1
            self._open = False
            lines = self._windows.get(self._top)
            self.text = None if lines is None else _window_text(lines)
            self.window = self._views.get(self._top)

    def _record_window(self, line):
        """The W line of a window: its cursor row and the cells of its frame."""
        text = line.decode("latin-1")
        number = int(text[2:].split(" ", 1)[0])
        row = _DUMP_ROW.search(text)
        view = _DUMP_VIEW.search(text)
        if row is None or view is None:
            return
        _cursor_row, _cursor_col, top, left, bottom, right = (
            int(v) for v in view.groups())
        self._views[number] = WindowView(int(row.group(1)), top, left, bottom, right)

    def start_drain(self):
        """Start the reader thread of the pipe, once.

        What the row gains: from here on the editor is never held in a dump
        write, whatever the row does.  Dumps written before the call wait in
        the pipe, and the first ones are small."""
        if self._thread is not None:
            raise OwnerRefused("the state dump reader is already started")
        self._stop_read, self._stop_write = socket.socketpair()
        thread = threading.Thread(
            target=self._drain_thread_main, name=DRAIN_THREAD_NAME, daemon=True)
        try:
            _start_thread_with_signals_blocked(thread)
        except BaseException:
            self._stop_read.close()
            self._stop_write.close()
            self._stop_read = self._stop_write = None
            raise
        self._thread = thread

    def _drain_thread_main(self):
        """The reader thread's body: the loop, and any error it dies of kept
        for the row (_raise_if_broken) instead of lost with the thread."""
        self.reader_signal_mask = frozenset(
            signal.pthread_sigmask(signal.SIG_BLOCK, []))
        try:
            self._drain_loop()
        except Exception as error:      # kept, raised by the next pump
            self._keep_reader_error(error)

    def _drain_loop(self):
        """Read the pipe until the editor's end closes or the stop byte
        comes, and keep what it reads.  It waits in poll with no timeout, so
        it adds no wait of its own and takes the bytes as they are written."""
        poller = select.poll()
        poller.register(self.fd, select.POLLIN)
        poller.register(self._stop_read.fileno(), select.POLLIN)
        while True:
            ready = {fd for fd, _ in poller.poll()}
            if self._stop_read.fileno() in ready:
                return
            try:
                data = os.read(self.fd, TERMINAL_READ_CHUNK)
            except (BlockingIOError, InterruptedError):
                continue
            except OSError as error:
                self._keep_reader_error(error)
                return
            if not data:
                self._saw_end = True
                return
            self._keep(data)

    def _keep_reader_error(self, error):
        """Remember the first error that ended the reader."""
        with self._lock:
            if self._reader_error is None:
                self._reader_error = error

    def _keep(self, data):
        """Add what the reader read to the bytes the row has not taken.  Past
        DRAIN_BUFFER_MAX it keeps none from then on and counts them, so the
        order is never broken and the row is told (_raise_if_broken)."""
        with self._lock:
            self.drained_bytes += len(data)
            if self._dropped or len(self._buffer) + len(data) > DRAIN_BUFFER_MAX:
                self._dropped += len(data)
            else:
                self._buffer += data

    def _take_drained(self):
        """The bytes the reader kept since the last call, emptied."""
        with self._lock:
            data = bytes(self._buffer)
            self._buffer.clear()
            return data

    def _problems(self):
        """The errors of the reader so far, as OwnerFailure objects: bytes it
        had to drop, an error that ended it, and an end with no reason."""
        errors = []
        with self._lock:
            dropped, failed = self._dropped, self._reader_error
            kept = self.drained_bytes - dropped
        if dropped:
            errors.append(OwnerFailure(
                "the state dump was not taken: %d bytes kept, %d dropped, "
                "limit %d (an editor that spins, or a row that never reads "
                "its dump)" % (kept, dropped, DRAIN_BUFFER_MAX)))
        if failed is not None:
            errors.append(OwnerFailure(
                "the state dump reader thread failed with %s: %s"
                % (type(failed).__name__, failed)))
        elif self._reader_died_unasked():
            errors.append(OwnerFailure(
                "the state dump reader thread ended with no stop and no end "
                "of the pipe"))
        return errors

    def _reader_died_unasked(self):
        """True when the started reader is gone and was neither told to stop
        nor saw the end of the pipe."""
        return (self._thread is not None and not self._thread.is_alive()
                and not self._stopped and not self._saw_end)

    def _raise_if_broken(self):
        """Raise the first problem of the reader, if any."""
        errors = self._problems()
        if errors:
            raise errors[0]

    def pump(self):
        """Take what the reader has read and parse it, without waiting.

        Raises OwnerFailure when the reader dropped bytes, failed, or died:
        a row that cannot trust its dump must fail, not wait."""
        data = self._take_drained()
        if data:
            self.feed(data)
        self._raise_if_broken()

    def pipe_waiting(self):
        """The bytes the editor wrote that the reader has not read yet, or -1
        when the host will not say.

        What a failure line gains: the pipe's own answer to whether the
        editor was held in a dump write.  `pipe_bytes` is the size the pipe
        was made with, which says nothing about one wait or another; bytes
        waiting in it are bytes the reader has not caught up with, and an
        empty pipe leaves the editor's own pace as the reason a key is
        missing."""
        if self.fd is None:
            return -1
        try:
            raw = fcntl.ioctl(self.fd, termios.FIONREAD, struct.pack("i", 0))
        except OSError:
            return -1
        return struct.unpack("i", raw)[0]

    def _read_rest(self):
        """Read what is left in the pipe, without waiting, after the reader
        has stopped: the dump an editor wrote while it was ending."""
        while True:
            try:
                data = os.read(self.fd, TERMINAL_READ_CHUNK)
            except (BlockingIOError, InterruptedError):
                return
            except OSError:
                return
            if not data:
                return
            self._keep(data)

    def _stop_reader(self):
        """Tell the reader to stop and wait for it, bounded.  True when it
        has ended (or was never started)."""
        if self._thread is None:
            return True
        self._stopped = True
        try:
            self._stop_write.send(b"x")
        except OSError:
            pass
        self._thread.join(scaled(DRAIN_JOIN_S))
        return not self._thread.is_alive()

    def _close_descriptors(self):
        """Close the pipe and both ends of the stop channel."""
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None
        for end in (self._stop_read, self._stop_write):
            if end is not None:
                end.close()

    def close(self):
        """End the reader, take the last dump the editor wrote, and release
        the pipe; calling it again does nothing.

        It never raises: it returns the errors it found (a reader that did
        not stop, bytes dropped, an error of the reader) for the owner to
        hold for the row's end, so the end of the editor goes on.  A pipe is
        never closed under a reader that is still running."""
        if self._closed:
            return []
        self._closed = True
        errors = []
        if not self._stop_reader():
            errors.append(EndFailed("the state dump reader thread did not stop"))
            return errors + self._problems()
        if self._thread is not None:
            self._read_rest()
        try:
            self.feed(self._take_drained())
        except Exception as error:      # a dump that is not one
            errors.append(OwnerFailure(
                "the last state dump could not be read: %s: %s"
                % (type(error).__name__, error)))
        errors += self._problems()
        self._close_descriptors()
        return errors


def _state_of(editor):
    """The StateDump of @editor's owned process, or a refusal that names the
    way to ask for one."""
    state = getattr(getattr(editor, "owned", None), "state", None)
    if state is None:
        raise OwnerRefused("the editor was started without its state dump: "
                           "ask for it (the XWPE_TEST_STATE_DUMP parameter of "
                           "the xwpe fixture, or state_dump=True)")
    return state


def _cut(data):
    """@data for a failure line: cut, and as text."""
    shown = data[:SHOWN_BYTES].decode("utf-8", "replace")
    return repr(shown + ("..." if len(data) > SHOWN_BYTES else ""))


def first_difference(got, want):
    """Where the text @got first differs from @want, in words for a failure
    line: the line number and both lines."""
    got_lines, want_lines = got.split(b"\n"), want.split(b"\n")
    for number, (one, two) in enumerate(zip(got_lines, want_lines), 1):
        if one != two:
            return "line %d is %s, wanted %s" % (number, _cut(one), _cut(two))
    return "the editor has %d line(s), wanted %d" % (len(got_lines), len(want_lines))


def _seed_pipe_words(state):
    """The dump pipe for a seed's failure line: what waits in it against the
    size it was made with.

    What the reader of the line gains: the pipe's own answer to whether the
    editor was held in a dump write.  The size alone says nothing about one
    wait or another, and reads as a full pipe when the pipe is empty."""
    waiting = state.pipe_waiting()
    if waiting < 0:
        return "; dump pipe of %d bytes" % state.pipe_bytes
    return "; dump pipe %d of %d bytes waiting" % (waiting, state.pipe_bytes)


def _seed_report(state, want, sent):
    """The state of a seed that has not arrived: the editor's count against
    the keys sent, and where its text differs.  The count says whose fault
    it is: short of the keys sent, the editor did not take them; all taken,
    the row's seed is not what the editor holds."""
    state.pump()
    pipe = _seed_pipe_words(state)
    if state.text is None:
        return ("no dump with a text window yet; the editor counted %d keys of "
                "the %d sent%s" % (state.keys, sent, pipe))
    return "the editor counted %d keys of the %d sent; %s%s" % (
        state.keys, sent, first_difference(state.text, want), pipe)


def _seed_catch_up(state, sent, want, timeout):
    """Wait until the editor is no more than SEED_AHEAD_KEYS behind the @sent
    keys of a seed, for the seed's typer (_type_lines).

    What the row gains: the editor takes its keys while the seed is typed
    instead of after it, so the wait at the end of a seed covers one stretch
    of keys and not the whole of them, and a deadline that fits the editor's
    pace fits a seed of any length.  The seed costs no more time: the sender
    is held only while the editor is behind, and both waits measure the
    editor's own pace.  @want is the text the seed ends with, for the failure
    line, and @timeout the seed's own deadline."""
    state.pump()
    if sent - state.keys <= SEED_AHEAD_KEYS:
        return
    needed = sent - SEED_AHEAD_KEYS

    def taken():
        state.pump()
        return state.keys >= needed

    wait_for(taken, "the editor to take %d of the %d keys typed"
             % (needed, sent), timeout,
             state_fn=lambda: _seed_report(state, want, sent))


def _type_lines(editor, text, state, want, timeout):
    """Type @text a line at a time through the session's own calls (a Return
    key for each line end: xdotool's type gives the editor no Return for a
    newline), waiting for the editor each time it falls SEED_AHEAD_KEYS behind
    the keys sent (_seed_catch_up).  A line longer than that is typed in
    pieces of that size: a compositor that is not read for a few hundred
    key events ends the client's connection (weston: "Data too big for
    buffer"), so a 300 key line sent whole left an editor busy at its start
    with the connection lost.  Returns how many keys were sent.

    The editor's dump is read by the state dump's own reader thread, so no
    line is long enough to hold the editor in a write.  @state is that dump,
    @want the text the seed ends with and @timeout the seed's deadline, for
    the waits."""
    lines = text.split("\n")
    sent = 0
    for number, line in enumerate(lines):
        for start in range(0, len(line), SEED_AHEAD_KEYS):
            piece = line[start:start + SEED_AHEAD_KEYS]
            editor.type_now(piece)
            sent += len(piece)
            _seed_catch_up(state, sent, want, timeout)
        if number < len(lines) - 1:
            editor.key_now("Return")
            sent += 1
        _seed_catch_up(state, sent, want, timeout)
    return sent


def seed_text(editor, text, what="the seed", expected=None, timeout=SEED_WAIT_S):
    """Type @text into the editor and return once the editor shows it.

    What the row gains: it goes on when the editor has taken the last key and
    its window holds the text, however loaded the machine is, and it never
    sleeps a guessed time.  The event is the editor's own state dump (see
    Editor.start, state_dump): the top window's text equals @text and the
    last line break the editor ends its last line with (LAST_LINE_BREAK),
    which is what it saves; @expected names another text for a window that
    held a text before.  The window must start empty.  The keys go no further
    ahead of the editor than SEED_AHEAD_KEYS, so an editor that takes a key
    slowly is waited for while the row types and the last wait covers that
    many keys, not the whole seed.  On the deadline the error says how many
    keys the editor counted against how many were sent and the first line
    that differs: an editor that took fewer keys lost them, one that took
    them all shows a text the row did not expect.
    Returns the number of keys the editor has taken."""
    state = _state_of(editor)
    want = (text + LAST_LINE_BREAK) if expected is None else expected
    sent = _type_lines(editor, text, state, want.encode("utf-8"), timeout)
    return wait_text(editor, want, what, sent, timeout)


def wait_text(editor, text, what="the text", sent=0, timeout=SEED_WAIT_S):
    """Return once the editor's top window holds exactly @text, by the
    editor's own state dump: for a row that has sent its keys another way
    (a burst typed while the editor was held) and waits for the editor to
    take them.  @sent (keys sent) only goes into the failure line.  Returns
    the number of keys the editor has taken."""
    state = _state_of(editor)
    want = text.encode("utf-8")

    def shown():
        state.pump()
        return state.text == want

    wait_for(shown, "the editor to show %s" % what, timeout,
             state_fn=lambda: _seed_report(state, want, sent))
    return state.keys


# The line the editor traces when the loop that serves a program it runs takes
# the keys (we_paint.c, wpe_paint_loop_enter; the loop's name is we_prog.c's).
RUN_LOOP_ENTERED = "modal enter depth=1 the program's run"


def wait_run_loop_has_keys(editor, what="the editor to take the keys for the program it runs",
                           timeout=SEED_WAIT_S):
    """Return once the editor says its run loop took the keys.

    What the row gains: a row that started a program and must type for it
    goes on when the editor reads keys for that program, not after a
    guessed half second.  The editor must have been asked for its trace
    (the xwpe fixture's XWPE_TEST_UI_TRACE parameter)."""
    path = getattr(editor, "ui_trace", None)
    if path is None:
        raise OwnerRefused("the editor was started without its trace: ask for it "
                           "(the XWPE_TEST_UI_TRACE parameter of the xwpe fixture)")
    wait_for(lambda: RUN_LOOP_ENTERED in trace_text(path), what, timeout,
             state_fn=lambda: "the trace holds: %s" % trace_text(path)[-300:])


def keys_taken(editor, count, what="the keys", timeout=SEED_WAIT_S):
    """Return once the editor says it has taken @count keys since it started
    (the count of its newest dump), for a seed that is not text, such as a
    run of cursor keys.  Returns the count the editor reports."""
    state = _state_of(editor)

    def taken():
        state.pump()
        return state.dumps > 0 and state.keys >= count

    wait_for(taken, "the editor to take %s (%d keys)" % (what, count), timeout,
             state_fn=lambda: "the editor counted %d keys in %d dumps"
             % (state.keys, state.dumps))
    return state.keys


def send_keys_paced(editor, key, count, taken_before, what="the keys",
                    timeout=SEED_WAIT_S):
    """Send @count presses of @key and return once the editor has taken them
    all (@taken_before: its count of keys before the first), never more than
    SEED_AHEAD_KEYS ahead of it.

    What the row gains: a run of cursor keys is not left to pile up in a
    compositor whose client is busy; a compositor that is not read for about
    85 key events ends the client's connection.  Returns the editor's count."""
    sent = 0
    while sent < count:
        editor.key_now(key)
        sent += 1
        if sent % SEED_AHEAD_KEYS == 0:
            keys_taken(editor, taken_before + sent - SEED_AHEAD_KEYS, what,
                       timeout)
    return keys_taken(editor, taken_before + count, what, timeout)


def _pidfd_getfd(pidfd, target_fd):
    """A copy of descriptor @target_fd of the process @pidfd names, or None
    for a descriptor that is gone.  A host that forbids the call (ptrace
    access: the yama scope, a seccomp profile, an old kernel) is refused in
    words, so a row that needs it skips with the reason (skipping_when_refused)
    and does not fail for a socket it could not look at."""
    ctypes.set_errno(0)
    copy = _LIBC.syscall(ctypes.c_long(SYS_PIDFD_GETFD), ctypes.c_int(pidfd),
                         ctypes.c_int(target_fd), ctypes.c_uint(0))
    if copy >= 0:
        return copy
    code = ctypes.get_errno()
    if code in HOST_REFUSES_ERRNOS:
        raise OwnerRefused("pidfd_getfd was refused by this host: %s (%s); the "
                           "editor's descriptors cannot be read (ptrace access: "
                           "yama scope, seccomp, kernel)"
                           % (errno.errorcode.get(code, code), os.strerror(code)))
    return None


@contextlib.contextmanager
def skipping_when_refused():
    """Skip the running row, with the host's reason, when the body is
    refused by the host (OwnerRefused from the held editor's socket reads),
    as host_tools.require skips for a missing tool."""
    try:
        yield
    except OwnerRefused as error:
        pytest.skip(str(error))


def _is_peer(fd, suffix):
    """True when @fd is a Unix socket connected to a path that ends in
    @suffix."""
    try:
        with socket.fromfd(fd, socket.AF_UNIX, socket.SOCK_STREAM) as sock:
            peer = sock.getpeername()
    except OSError:
        return False
    if isinstance(peer, bytes):
        peer = peer.decode("latin-1").lstrip("\0")
    return isinstance(peer, str) and peer.endswith(suffix)


def _copy_display_socket(owned):
    """A copy of the editor's socket to its display, or a refusal.  Found
    among the editor's own descriptors by where each socket is connected."""
    if not IS_LINUX or not isinstance(owned.watch, _PidfdWatch):
        raise OwnerRefused("holding an editor reads its display socket through "
                           "pidfd_getfd, which this host does not give")
    folder = "%s/%d/fd" % (PROC_ROOT, owned.pid)
    for name in os.listdir(folder):
        try:
            if not os.readlink("%s/%s" % (folder, name)).startswith("socket:"):
                continue
        except OSError:
            continue
        copy = _pidfd_getfd(owned.watch.fd, int(name))
        if copy is None:
            continue
        if _is_peer(copy, owned.display_peer):
            return copy
        os.close(copy)
    raise OwnerFailure("no socket of %s is connected to its display (%s)"
                       % (owned.describe(), owned.display_peer))


def _unix_diag(inode):
    """{attribute type: payload} the kernel's socket diagnosis (sock_diag)
    gives for the Unix socket with inode number @inode: its peer's inode and
    its memory use.  Empty when there is no such socket."""
    request = struct.pack("=BBHIIIII", socket.AF_UNIX, 0, 0, UDIAG_ALL_STATES,
                          inode, UDIAG_SHOW_PEER | UDIAG_SHOW_MEMINFO,
                          UDIAG_NO_COOKIE, UDIAG_NO_COOKIE)
    header = struct.pack("=IHHII", NLMSG_HEADER_BYTES + len(request),
                         SOCK_DIAG_BY_FAMILY, NLM_F_REQUEST, 1, 0)
    try:
        with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW,
                           NETLINK_SOCK_DIAG) as nl:
            nl.send(header + request)
            data = nl.recv(DIAG_REPLY_MAX)
    except OSError as error:
        raise OwnerRefused("the netlink socket for sock_diag was refused by this "
                           "host: %s (%s)" % (errno.errorcode.get(error.errno,
                                                                  error.errno),
                                              error.strerror)) from error
    length, kind = struct.unpack_from("=IH", data, 0)
    if kind != SOCK_DIAG_BY_FAMILY:
        return {}
    attributes = {}
    at = NLMSG_HEADER_BYTES + UNIX_DIAG_MSG_BYTES
    while at + RTA_HEADER_BYTES <= length:
        size, number = struct.unpack_from("=HH", data, at)
        attributes[number] = data[at + RTA_HEADER_BYTES:at + size]
        at += (size + RTA_ALIGN - 1) & ~(RTA_ALIGN - 1)
    return attributes


class Hold:
    """An editor held still: reads the bytes its display has queued for it.

    A held editor reads nothing, so the compositor's or server's events for
    the keys a row types wait in the socket.  What is queued is the event a
    row needs before it lets the editor go: a release too early splits the
    burst the row means to send as one."""

    def __init__(self, owned):
        self.owned = owned
        self.fd = None

    def _socket(self):
        if self.fd is None:
            self.fd = _copy_display_socket(self.owned)
        return self.fd

    def queued_bytes(self):
        """How many bytes wait unread on the editor's display socket."""
        answer = fcntl.ioctl(self._socket(), termios.FIONREAD, struct.pack("i", 0))
        return struct.unpack("i", answer)[0]

    def sender_is_full(self):
        """True when the other end of the editor's display socket cannot
        send more: its memory for sent bytes the editor has not read is used
        up (the compositor then keeps the rest in its own buffer and sends it
        as the editor reads).  Read from the kernel's own count of that
        socket (sock_diag), never from a time."""
        mine = _unix_diag(os.fstat(self._socket()).st_ino)
        peer = struct.unpack("=I", mine[UNIX_DIAG_PEER])[0]
        memory = _unix_diag(peer).get(UNIX_DIAG_MEMINFO, b"")
        counts = struct.unpack("=%dI" % (len(memory) // 4), memory)
        return counts[SK_MEMINFO_WMEM_ALLOC] >= counts[SK_MEMINFO_SNDBUF]

    def wait_queued(self, keys, timeout=HOLD_QUEUE_WAIT_S):
        """Wait until the socket holds the events of @keys keys at least (the
        bytes a key puts on the backend's socket, measured: KEY_BYTES), or
        until the sender cannot send more: a compositor's socket to a client
        that reads nothing holds about 140 typed keys, the rest waits in the
        compositor and is sent as the client reads, in order."""
        want = keys * KEY_BYTES[self.owned.backend]
        wait_for(lambda: self.queued_bytes() >= want or self.sender_is_full(),
                 "the held editor's display socket to hold %d bytes (%d keys) "
                 "or its sender to be full" % (want, keys), timeout,
                 state_fn=lambda: "%d bytes queued" % self.queued_bytes())

    def close(self):
        """Release the copy of the socket."""
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None


@contextlib.contextmanager
def held(editor, keys=None):
    """The editor stopped for the body, and continued however the body ends.

    What the row gains: it can type a burst while the editor reads nothing
    and be sure the editor comes back to all of it.  The stop and the
    continue go through the owner's watch on the editor's exact process.
    With @keys the editor is not continued until its display socket holds the
    events of that many keys (an event, not a time).  The body gets a Hold,
    which says how many bytes are queued."""
    owned = editor.owned
    owned.watch.signal(signal.SIGSTOP)
    hold = Hold(owned)
    try:
        yield hold
        if keys is not None:
            hold.wait_queued(keys)
    finally:
        owned.watch.signal(signal.SIGCONT)
        hold.close()


class Client:
    """The one way a graphical row starts a helper client (xlogo, a probe)."""

    @staticmethod
    def start(owner, argv, display, cwd, home, log_dir=None, extra_env=None,
              label="", request=None, backend="x11"):
        """Start a client on a display this owner started, with the same
        whitelist as an editor but none of the editor's own variables."""
        _check_extra_displays(owner, extra_env)
        env = _apply_extra(_backend_env(owner, backend, display, home), extra_env)
        owned = owner.launch(list(argv), env, cwd, log_dir or home, "client",
                             label, request=request)
        owned.env = env
        return owned

    @staticmethod
    def wait_for(clients, event_fn, what, timeout):
        """wait_for() for an event the started programs @clients bring about.

        What the row gains: a program that ended with a failure (a missing
        module, a refused display) fails the row at once with its own words,
        instead of a wait to the deadline that blames the editor.  At the
        deadline the state of every program and its last words are shown."""
        def event_or_failure():
            value = event_fn()
            if not value:
                Client._refuse_failed(clients, what)
            return value

        return wait_for(event_or_failure, what, timeout,
                        state_fn=lambda: "\n".join(map(Client._state, clients)))

    @staticmethod
    def _refuse_failed(clients, what):
        """Raise UnexpectedExit for the first of @clients that ended with a failure."""
        for client in clients:
            if client.proc.poll():
                raise UnexpectedExit("waiting for %s: the program %s" % (what, Client._state(client)))

    @staticmethod
    def _state(client):
        """How @client stands, with the last lines it wrote."""
        return "%s %s (log %s)\n%s" % (client.label, client.death_phrase(), client.log, client.log_tail())


def _backend_env(owner, backend, display, home):
    """The base environment pinned to one of the owner's displays."""
    if backend == "x11":
        x_display = owner.x_display(display)
        env = _base_env(home, owner.x_runtime_dir())
        env["DISPLAY"] = x_display.name
        return env
    wayland = owner.wayland_display(display)
    env = _base_env(home, wayland.runtime_dir)
    env["WAYLAND_DISPLAY"] = wayland.socket
    env["DISPLAY"] = wayland.x_display.name
    return env


def _add_dump(env, backend, dump):
    """Where the editor mirrors its frames, and the Wayland window size."""
    if backend == "wayland":
        env.update(XWPE_WL_WIDTH=WL_WIDTH, XWPE_WL_HEIGHT=WL_HEIGHT,
                   XWPE_WL_DUMP=dump)
    else:
        env["XWPE_X_DUMP"] = dump


# ---------------------------------------------------------------------------
# The editor on a terminal, and the short tools


def set_pty_size(master_fd, cols, rows):
    """Set the window size of the pty behind master_fd (TIOCSWINSZ), so a
    process started on it afterwards inherits that size.  The terminal's own
    ioctl number is used: they differ by architecture."""
    winsize = struct.pack(PTY_WINSIZE_FORMAT, rows, cols, 0, 0)
    fcntl.ioctl(master_fd, termios.TIOCSWINSZ, winsize)


def _terminal_editor_env(owner, home, log_dir, extra_env, inherit, tmp):
    """The environment of an editor with no display: the whitelist, the
    terminal's own variables, what the row inherited, the editor's own TMPDIR
    (@tmp, never the machine's), then the row's own."""
    merged = owner.merged_env(extra_env)
    _check_extra_displays(owner, merged)
    env = _terminal_env(_base_env(home, owner.x_runtime_dir()))
    _inherit(owner, env, inherit, log_dir)
    env["TMPDIR"] = tmp
    _pass_traces(env, merged)
    return _apply_extra(env, merged)


def _pass_traces(env, merged):
    """Give the editor the trace files the machine's environment names, for
    a developer or a CI step that asks for a trace of a whole run; a trace
    the row sets itself (row_env or extra_env) wins."""
    for name in TRACE_PASS_THROUGH:
        value = os.environ.get(name)
        if value is not None and name not in merged:
            env[name] = value


class ScreenFeeder:
    """The sink that paints a terminal's reads on a pyte stream.

    The owner hands each read as it came, and a read can end inside a
    multi-byte character; the feeder keeps the cut half until the rest
    arrives, so a row that checks accented text or box glyphs never sees a
    torn one.  The owner calls stop() when it ends the editor (end_collect):
    what the editor writes on its way out (it clears the screen) must not
    reach a screen the row still has to inspect, and no row has to remember
    to stop the feed itself.  @after, when given, runs after each painted
    chunk (a row that answers a box the moment it is on the screen)."""

    def __init__(self, stream, after=None):
        self.stream = stream
        self.after = after
        self.decoder = codecs.getincrementaldecoder("utf-8")("replace")
        self.painting = True

    def __call__(self, data):
        if not self.painting:
            return
        self.stream.feed(self.decoder.decode(data))
        if self.after is not None:
            self.after()

    def stop(self):
        """Paint nothing more; called by the owner when the editor ends."""
        self.painting = False


def screen_feeder(stream, after=None):
    """The on_output sink for a row that keeps its screen in a pyte stream:
    a ScreenFeeder, stopped by the owner when the editor ends."""
    return ScreenFeeder(stream, after)


class Terminal:
    """The one way a test starts the editor on a terminal."""

    @staticmethod
    def start(owner, binary, args, cwd, home, master_fd, slave_fd,
              size=(COLS, ROWS), stdin_fd=None, extra_env=None, inherit=(),
              label="", request=None, daemons=None, log_dir=None,
              pass_fds=(), on_output=None, extra_drains=(),
              expect_crash=None, read_in_waits=False):
        """Start the editor on the pty (master_fd, slave_fd) and return the
        owned process; its .proc is the Popen a driver exposes.

        read_in_waits makes every wait the row passes through the owner
        (wait_for, a driver's wait_until) read the sources that have a sink,
        as a user's terminal is always read: an editor that writes more than
        a terminal holds is not left blocked in its own write while the row
        sleeps.  It needs on_output, because a source with no sink would have
        its bytes thrown away.

        expect_crash (a signal) declares that the row makes the editor die
        of it: the editor is started with no core file allowed (the machine
        keeps no dump of a crash the row provoked), and the row fails unless
        the editor died of exactly that signal before the row ended it.
        Without it the row fails when the editor dies of any crash signal,
        and the variable that makes the editor crash itself (XWPE_TEST_CRASH)
        is refused.

        While the editor is ended the owner reads the pty's master, and each
        (fd, callback) of extra_drains, so a full terminal or pipe never
        blocks an editor that is leaving; on_output gets every chunk read
        from the master, so a driver that keeps the screen or the raw bytes
        loses none of them.

        The pty gets its size before the start so the editor inherits it
        (a row never sizes a terminal by LINES or COLUMNS), the slave side
        is the editor's standard streams and its controlling terminal (a
        later resize reaches it as SIGWINCH), and the environment is the
        whitelist plus TERM, the checkout's data and the row's own variables.
        There is no display variable, so nothing the editor starts (a
        debugger, a shell, a terminal window) can reach the user's session.
        A row that needs one more variable of the machine names it in
        inherit."""
        if read_in_waits and on_output is None:
            raise OwnerRefused("a terminal read in waits needs on_output: "
                               "its bytes would be thrown away")
        log_dir = log_dir or home
        edtmp = owner.editor_tmp()
        env = _terminal_editor_env(owner, home, log_dir, extra_env, inherit,
                                   edtmp)
        set_pty_size(master_fd, *size)
        _refuse_undeclared_self_crash(env, expect_crash, "wpe", label)
        owned = owner.launch([binary] + list(args), env, cwd, log_dir, "wpe",
                             label, request=request, daemons=daemons,
                             ladder_s=editor_end_ladder_s(), pass_fds=pass_fds,
                             stdio=slave_fd, stdin_fd=stdin_fd,
                             controlling_tty=True,
                             core_limit=_core_limit_for(expect_crash))
        owner.note_editor_tmp(owned, edtmp)
        _declare_crash(owned, expect_crash)
        owned.env = env
        owned.note_trace_start()
        owned.add_drain_source(master_fd, on_output)
        for fd, callback in extra_drains:
            owned.add_drain_source(fd, callback)
        owned.read_in_waits = read_in_waits
        return owned

    @staticmethod
    def run(owner, binary, args, timeout, extra_env=None, inherit=(),
            cwd=None, home=None, label="", input=None):
        """Run the editor to completion (a `--version`, a batch mode) with
        the editor's environment and no terminal; return a CompletedProcess
        whose stderr is what the editor wrote to its log.  A run that
        outlives its deadline is ended and the row fails naming it."""
        home = home or owner.tool_home()
        edtmp = owner.editor_tmp()
        env = _terminal_editor_env(owner, home, home, extra_env, inherit,
                                   edtmp)
        return _run_bounded(owner, [binary] + list(args), env, cwd, home,
                            "wpe-run", label or os.path.basename(binary),
                            timeout, input, False, edtmp=edtmp)


def tool_env(display=None, inherit=(), home=None, extra_env=None):
    """The environment of a short tool a row runs to completion.

    The whitelist with the locale, HOME the owner's private tool folder
    (or the home given) and, for a display the owner started, DISPLAY (and
    for a Wayland one its socket and runtime folder).  Never a copy of
    os.environ: a row that needs one more variable of the machine names it
    in inherit."""
    owner = current()
    home = home or owner.tool_home()
    merged = dict(extra_env or {})
    _check_extra_displays(owner, merged)
    env = _display_env(owner, _base_env(home, None), display)
    _inherit(owner, env, inherit, home)
    return _apply_extra(env, merged)


def _run_bounded(owner, argv, env, cwd, log_dir, kind, label, timeout, input,
                 check, edtmp=None):
    """Start argv as an owned process, wait for it at most timeout (scaled),
    end it and return what it printed.  A tool that outlives its deadline is
    ended and the row fails naming the tool and the deadline; one that left
    a process behind errors the row, as an editor does.  @edtmp is the
    TMPDIR of an editor run: it is removed when the row ends, after the
    row's process sweep, so a child of the run that outlives it never writes
    into a folder that is being removed."""
    owned = owner.launch(argv, env, cwd, log_dir, kind, label, stdio=PIPES)
    if edtmp is not None:
        owner.note_editor_tmp(owned, edtmp)
    deadline = scaled(timeout)
    try:
        out, _ = owned.proc.communicate(input=input, timeout=deadline)
    except subprocess.TimeoutExpired:
        owned.end_collect()
        _close_pipes(owned.proc)
        raise OwnerTimeout("%s ran past its deadline of %.1f s (scale %.1f)"
                           % (label, deadline, wait_scale())) from None
    except BaseException:
        owned.end_collect()
        _close_pipes(owned.proc)
        raise
    owned.end()
    return _finish_run(argv, owned, out, check)


def _close_pipes(proc):
    """Close the row's ends of a process's pipes."""
    for pipe in (proc.stdin, proc.stdout):
        if pipe is not None:
            pipe.close()


def _finish_run(argv, owned, out, check):
    """The CompletedProcess of an ended tool; its log (stderr) is kept only
    when it holds something."""
    code = owned.proc.returncode
    with open(owned.log, "rb") as fh:
        errors = fh.read()
    if not errors:
        os.unlink(owned.log)
    if check and code != 0:
        raise subprocess.CalledProcessError(code, argv, out, errors)
    return subprocess.CompletedProcess(argv, code, out, errors)


def run_tool(argv, timeout, display=None, input=None, cwd=None, inherit=(),
             check=False, home=None, extra_env=None):
    """Run a short tool (xdotool, xwd, git, a probe) to completion.

    The one door for tools: the tool is on the owner's ledger, bounded by
    timeout (scaled), its environment comes from tool_env (home= and
    extra_env= for a probe that sets HOME or PATH for a canary), stdout is
    returned and stderr goes to the row's log.  A row benefits by never
    hanging on a tool and by never leaking the machine's session to one."""
    owner = current()
    env = tool_env(display, inherit, home, extra_env)
    return _run_bounded(owner, list(argv), env, cwd, owner.tool_home(), "tool",
                        os.path.basename(str(argv[0])), timeout, input, check)


def run_nested(argv, timeout, input=None, cwd=None, check=False,
               extra_env=None):
    """Run another python or pytest of the harness to completion: like
    run_tool, with the names of HARNESS_VARS passed from the machine, which
    the inner run needs to find the editor and scale its waits."""
    return run_tool(argv, timeout, input=input, cwd=cwd, check=check,
                    inherit=HARNESS_VARS, extra_env=extra_env)


# ---------------------------------------------------------------------------
# Cutting a nested run once a row of it has started

# The variable that names the FIFO a cut run (tests/harness/job_cut.py) takes
# its deadline from, and the byte that is the deadline arriving now.
CUT_NOW_VARIABLE = "XWPE_JOB_CUT_NOW"
CUT_NOW_BYTE = b"x"
# The tool's own deadline is this many seconds longer than the stretched wait
# for the mark, so a host that stretches the wait still cuts at the mark and
# not at the deadline.
CUT_DEADLINE_MARGIN_S = 5


def cut_deadline_s(mark_wait_s):
    """The seconds a cut run's own deadline gets.

    That deadline is a net for a run that never reaches the row that leaves
    the mark; it is never the cut, so it outlives the stretched wait for the
    mark by the margin."""
    return int(scaled(mark_wait_s)) + CUT_DEADLINE_MARGIN_S


def make_cut_now_fifo(owner):
    """Make the FIFO a cut run is told its deadline arrived through, in a
    folder of its own under the owner's tool folder; returns (the folder, the
    FIFO's path, a descriptor open on it for writing).

    Opened for reading and writing, so the write never waits for the tool to
    open its end and never meets one that has closed."""
    folder = tempfile.mkdtemp(prefix="cut-now.", dir=owner.tool_home())
    path = os.path.join(folder, "cut-now")
    os.mkfifo(path)
    return folder, path, os.open(path, os.O_RDWR | os.O_NONBLOCK)


def remove_cut_now_fifo(folder, path, fd):
    """Close and remove what make_cut_now_fifo made."""
    os.close(fd)
    os.unlink(path)
    os.rmdir(folder)


def run_nested_cut_on_mark(argv, timeout, mark, mark_wait, cwd=None,
                           extra_env=None):
    """Run a nested command of the harness and cut it once @mark is there.

    @argv is a command that runs its work under tests/harness/job_cut.py (the
    job's own cut: tests/ci-shard.sh does, a row's own command line does), and
    the tool's deadline is a net (cut_deadline_s), never the cut.  The cut is
    the mark: the nested run leaves that file when the row that hangs has
    started, this waits for it with wait_for and then writes one byte to the
    FIFO the tool reads its deadline from (XWPE_JOB_CUT_NOW), so the tool does
    what it does in the job: it sends the interrupt to the run, keeps its grace
    for it, and ends with the 124 a cut job ends with.

    A deadline of its own cannot be the cut: on a loaded runner it arrives
    before the row that hangs has started, and the junit would be that of a run
    that never got there.

    Returns the CompletedProcess of the ended run, as run_nested does; its
    stdout is what the run wrote to its log."""
    owner = current()
    folder, fifo, fd = make_cut_now_fifo(owner)
    env = tool_env(inherit=HARNESS_VARS,
                   extra_env=dict(extra_env or {}, **{CUT_NOW_VARIABLE: fifo}))
    owned = owner.launch(list(argv), env, cwd, owner.tool_home(), "tool",
                         os.path.basename(str(argv[0])), stdio=LOG)
    try:
        wait_for(lambda: os.path.exists(mark),
                 "the row that hangs to leave its mark (%s)" % mark,
                 mark_wait, state_fn=owned.log_text)
        os.write(fd, CUT_NOW_BYTE)
        if not owned.watch.wait(scaled(timeout)):
            raise OwnerTimeout(
                "%s was cut at its mark and did not end within %.1f s "
                "(scale %.1f)" % (owned.describe(), scaled(timeout),
                                  wait_scale()))
    except BaseException:
        owned.end_collect()
        raise
    finally:
        remove_cut_now_fifo(folder, fifo, fd)
    owned.end()
    with open(owned.log, "rb") as fh:
        out = fh.read()
    return subprocess.CompletedProcess(list(argv), owned.proc.returncode,
                                       out, b"")


# ---------------------------------------------------------------------------
# The display servers, moved here from the graphical conftests


def _display_name(fd, chunks):
    """The display the server named on fd, once its line is whole: ":0" for
    the display 0.

    The name and not the number, because this is a wait_for event and the
    number 0 is false: a server that took the display 0 never looked ready
    and the wait ran to its deadline."""
    if not select.select([fd], [], [], 0)[0]:
        return None
    data = os.read(fd, DISPLAY_LINE_MAX)
    chunks.append(data)
    text = b"".join(chunks)
    if not data or not text.endswith(b"\n"):
        return None
    return ":%d" % int(text.strip())


def start_x_server(owner, request, log_dir, screen=SCREEN, noreset=True):
    """Start Xvfb on the display number it picks; return the owner's record
    of that display.

    The server writes its number to the pipe once it is listening, so the
    read is the ready event: no fixed number, no lock file looked at or
    removed, and two runs at once never meet on one display.

    The server keeps the pointer, the buttons and the keys it holds when its
    last client leaves, as a session server must between two rows
    (tests/display_state.py).  Without noreset Xvfb regenerates itself then:
    every call between two rows costs a reset, and an editor that connects at
    that moment is refused, which a look for its window (a client that comes
    and goes) brings about.  Only a row about such a server passes False."""
    reset_args = [X_SERVER_NORESET] if noreset else []
    server, name = start_xvfb(owner, request, log_dir, "Xvfb of the test run",
                              ["-screen", "0", screen, "-nolisten", "tcp"] + reset_args)
    if noreset:
        load_keyboard_layout(owner, name)
    return owner.register_x_display(name, server, typed_layout=noreset)


def x11_build_flags():
    """The compiler words that link a test helper against Xlib.

    Where the system's own include folder has X11/Xlib.h (Linux), "-lX11".
    Elsewhere (XQuartz keeps it in /opt/X11, Homebrew in its own prefix) the
    include and library folders of the first prefix that holds the header, and
    a run path to its library, so the helper finds libX11 when it runs.
    X11_PREFIX_VARIABLE names a prefix a job installed it in."""
    if os.path.exists(X11_SYSTEM_HEADER):
        return ["-lX11"]
    given = os.environ.get(X11_PREFIX_VARIABLE)
    for prefix in ([given] if given else []) + list(X11_PREFIXES):
        if os.path.exists(os.path.join(prefix, "include", "X11", "Xlib.h")):
            lib = os.path.join(prefix, "lib")
            return ["-I" + os.path.join(prefix, "include"), "-L" + lib,
                    "-Wl,-rpath," + lib, "-lX11"]
    return ["-lX11"]


def x_servers_are_numbered():
    """Does the owner give each Xvfb its display number, instead of asking it
    for one?

    On macOS it does: XQuartz's Xvfb answers ":0" to -displayfd whatever other
    servers hold, so every server of a run took the display 0, and the end of
    the second one removed the first one's socket (443 of 464 rows of the
    session of 2026-12-11).  A Linux Xvfb picks a free number itself, so there
    the owner asks.  A row sets X_NUMBERED_VARIABLE to 1 to run the numbered
    start on any host."""
    return sys.platform == "darwin" or os.environ.get(X_NUMBERED_VARIABLE) == "1"


def free_display_number(taken, skip=0):
    """A display number no server holds: no socket and no lock of its own
    under /tmp, and not in @taken (the names this owner started).

    The search starts at a place that depends on the process, and on @skip,
    so two runs on one machine rarely ask for the same number at once; when
    they do, the server that came second ends and the caller asks again."""
    for step in range(X_NUMBER_SPAN):
        number = X_NUMBER_FIRST + (os.getpid() + skip + step) % X_NUMBER_SPAN
        if ":%d" % number in taken:
            continue
        if os.path.exists(os.path.join(X_SOCKET_DIR, "X%d" % number)):
            continue
        if os.path.exists("/tmp/.X%d-lock" % number):
            continue
        return number
    raise OwnerRefused("no free display number from %d to %d" % (
        X_NUMBER_FIRST, X_NUMBER_FIRST + X_NUMBER_SPAN - 1))


def _numbered_server_ready(server, read_fd, chunks, name):
    """"ready" once the server has said it listens (any number: the number it
    names is not believed), "gone" when it ended instead, else None."""
    if _display_name(read_fd, chunks) is not None:
        return "ready"
    if os.path.exists(os.path.join(X_SOCKET_DIR, "X%s" % name[1:])):
        return "ready"
    if not server.running():
        return "gone"
    return None


def start_xvfb(owner, request, log_dir, label, args):
    """Start one Xvfb with @args after its display argument; return the owned
    process and the display name it serves.

    Where the owner asks the server for a number (Linux), the server names it
    on the pipe once it listens.  Where the owner gives the number
    (x_servers_are_numbered), the server is started on it and the answer is
    only the signal that it listens, so a server that answers ":0" to every
    call is never taken for two at one display.  A server that cannot take
    its number (another run took it first) is replaced by one on the next."""
    if not x_servers_are_numbered():
        return _start_xvfb_asked(owner, request, log_dir, label, args, None)
    for skip in range(X_NUMBER_TRIES):
        number = free_display_number(owner.x_display_names(), skip)
        server, name = _start_xvfb_asked(owner, request, log_dir, label, args, number)
        if name is not None:
            return server, name
    raise OwnerRefused("no Xvfb took a display number in %d tries" % X_NUMBER_TRIES)


def _start_xvfb_asked(owner, request, log_dir, label, args, number):
    """One start of Xvfb, on @number or, when it is None, on the number the
    server picks.  Return (server, name), or (server, None) when a numbered
    server ended before it listened."""
    read_fd, write_fd = os.pipe()
    argv = ["Xvfb"] + ([":%d" % number] if number is not None else []) + \
           ["-displayfd", str(write_fd)] + args
    try:
        server = owner.start_service(argv, label, log_dir, log_dir, kind="server",
                                     request=request, pass_fds=(write_fd,))
    finally:
        os.close(write_fd)
    chunks = []
    try:
        if number is None:
            name = wait_for(lambda: _display_name(read_fd, chunks),
                            "Xvfb to print its display number", SERVER_START_S,
                            state_fn=server.log_text)
            return server, name
        name = ":%d" % number
        state = wait_for(lambda: _numbered_server_ready(server, read_fd, chunks, name),
                         "Xvfb to listen on %s" % name, SERVER_START_S,
                         state_fn=server.log_text)
    finally:
        os.close(read_fd)
    if state == "gone":
        return server, None
    return server, name


def keyboard_layout_folder(owner):
    """The folder of the layout every test display starts with (the keys of
    tests/typed_keymap.py), written on first use below the owner's tool
    folder, which the owner removes.  A row benefits by typing a character
    outside ASCII without the display changing its keymap under the editor."""
    folder = os.path.join(owner.tool_home(), KEYMAP_DIR)
    if not os.path.isdir(folder):
        typed_keymap.write_folder(folder)
    return folder


def load_keyboard_layout(owner, display_name):
    """Compile the test layout and load it into the X server @display_name.

    It lasts only on a server started with noreset: one that resets when its
    last client leaves goes back to its own layout."""
    home = owner.tool_home()
    env = _apply_extra(_base_env(home, None), {"DISPLAY": display_name})
    for argv in (typed_keymap.compile_argv(keyboard_layout_folder(owner),
                                           display_name),
                 typed_keymap.names_argv()):
        _run_bounded(owner, argv, env, None, home, "tool", argv[0],
                     KEYMAP_LOAD_S, None, True)


def _compositor_env(owner, x_display):
    """The variables of a compositor: the X display it draws on, and the
    keymap of tests/typed_keymap.py, which weston takes from the default
    names of libxkbcommon."""
    env = {"DISPLAY": x_display.name}
    env.update(typed_keymap.weston_env(keyboard_layout_folder(owner)))
    return env


def start_compositor(owner, request, x_display, log_dir, width, height):
    """Start weston on x_display (the owner's X server) in a runtime folder
    of its own, and return the registered WaylandDisplay once its socket is
    there.

    weston's x11 backend takes its keyboard and pointer from the X server,
    so a synthetic key sent to that server reaches the editor as a wl_keyboard
    event.  kiosk-shell fullscreens the single client at the output's (0,0)
    with no panel, so the editor's surface origin is the weston window's
    origin and a click relative to that window lands on the matching cell
    (the default desktop shell centres the surface and breaks that).  The
    socket is named after this process, in a short folder the owner removes.

    It renders with pixman: weston 16's GL renderer could read past a
    client's buffer after the window shrank and end with signal 11."""
    runtime = owner.make_runtime_dir()
    socket = "wl-%d" % os.getpid()
    compositor = owner.start_service(
        ["weston", "--backend=x11-backend.so", "--renderer=pixman",
         "--shell=kiosk-shell.so", "--width=%d" % width, "--height=%d" % height, "--socket=" + socket,
         "--idle-time=0"],
        "weston of the test run", log_dir, log_dir, kind="compositor",
        extra_env=_compositor_env(owner, x_display), request=request,
        runtime_dir=runtime)
    path = os.path.join(runtime, socket)
    wait_for(lambda: os.path.exists(path),
             "weston's socket %s to appear" % path, COMPOSITOR_START_S,
             state_fn=compositor.log_text)
    return owner.register_wayland(runtime, socket, compositor, x_display)


# ---------------------------------------------------------------------------
# The process's owner, for code that is not a fixture

_CURRENT = None


class PreviousRowLeft(OwnerFailure):
    """A row started while the one before it had left something behind."""


def install(owner):
    """Make owner the one current() returns (the session fixture does it);
    None puts nothing there, so the next current() begins a new owner."""
    global _CURRENT
    _CURRENT = owner


def _finish_at_exit(owner):
    """End what a lazily made owner still owns when the process ends."""
    late = owner.finish()
    if late:
        sys.stderr.write("left at the end, now ended:\n  %s\n"
                         % "\n  ".join(leak.describe() for leak in late))


def current():
    """The process's owner: the one a session fixture installed, or, outside
    pytest (a script, the standalone smoke), one made and begun now and
    finished when the process ends.  A driver built in a test body uses it,
    so the files that build one themselves need no fixture."""
    if _CURRENT is None:
        owner = Owner(OUT_DIR)
        owner.begin()
        atexit.register(_finish_at_exit, owner)
        install(owner)
    return _CURRENT


# ---------------------------------------------------------------------------
# Fixtures and the configure helper


OUT_DIR = os.path.join(HERE, "harness", "out")


@pytest.fixture(scope="session")
def gui_owner():
    """The session's owner; errors the session on leaks no row reported.

    It is the owner current() returns while the session runs; when another
    fixture already installed one, that one is used and left to its maker."""
    if _CURRENT is not None:
        yield _CURRENT
        return
    owner = Owner(OUT_DIR)
    owner.begin()
    install(owner)
    yield owner
    install(None)
    late = owner.finish()
    if late:
        raise LeakedProcesses("left at the session's end, now ended:\n  %s"
                              % "\n  ".join(l.describe() for l in late))


@pytest.fixture
def owner_daemons():
    """The command names a row expects to leave running (a build server).

    A row appends to it; its editor's sweep then ends those without an
    error, and still errors on anything else."""
    return []


def load_count():
    """How many busy processes XWPE_TEST_LOAD asks for (0 when unset)."""
    text = os.environ.get(LOAD_VAR, "") or "0"
    return int(text)


@pytest.fixture
def load(gui_owner, tmp_path):
    """XWPE_TEST_LOAD=<n> busy processes for the row's duration.

    A row that has failed only on a loaded host is run with it to fail
    the same way here, and again after its fix to show it holds."""
    hogs = gui_owner.start_hogs(load_count(), str(tmp_path), "load")
    yield hogs
    for hog in hogs:
        hog.end()


def reject_reruns(config):
    """Refuse a run that would rerun failed rows.

    A graphical conftest calls it from pytest_configure: a rerun turns a
    row that fails under load into a pass, which hides the very failure
    the owner exists to name."""
    if (config.getoption("reruns", 0) or 0) > 0:
        raise pytest.UsageError("--reruns is refused: a failing graphical row "
                                "must fail, not be retried")


# ---------------------------------------------------------------------------
# Running the module itself


def _busy_loop():
    """Spin until killed: one CPU's worth of load."""
    while True:
        pass


def _report_subreaper():
    """Print the subreaper flag after import, after begin, after finish."""
    after_import = subreaper_set()
    owner = Owner(tempfile.gettempdir())
    owner.begin()
    after_begin = subreaper_set()
    owner.finish()
    print("import %d begin %d finish %d"
          % (after_import, after_begin, subreaper_set()))


def _report_current():
    """Print whether current() made a begun owner outside pytest and gives
    the same one again; the owner is finished when the process ends."""
    first = current()
    print("current begun %d same %d" % (first.is_begun(), current() is first))


if __name__ == "__main__":
    if sys.argv[1:] == ["--hog"]:
        _busy_loop()
    elif sys.argv[1:] == ["--report-subreaper"]:
        _report_subreaper()
    elif sys.argv[1:] == ["--report-current"]:
        _report_current()
    else:
        sys.stderr.write("usage: gui_owner.py --hog | --report-subreaper "
                         "| --report-current\n")
        sys.exit(2)
