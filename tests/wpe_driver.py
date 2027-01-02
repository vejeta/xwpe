"""Shared pyte driver for the per-menu-section wpe (ncurses) test suite.

Each menu section gets a `tests/test_menu_<section>.py` that drives wpe
through pyte, performs menu operations, saves, and asserts on the file
written to disk -- ground truth (the on-screen render can be captured
mid-repaint; the saved file cannot).

Usage:
    from wpe_driver import WpeSession, ALT, incoherence

    def test_xxx(tmp_path):
        with WpeSession(str(tmp_path), "AAA\\nBBB\\n") as w:
            w.menu(ALT.BLOCK, "o")     # Block -> Mark WhOle
            w.menu(ALT.EDIT, "c")      # Edit  -> Copy
            w.save()
            assert w.alive(), "wpe died"
            assert w.text().count("AAA") == 2

Incoherence flagging:
    @incoherence("Undo does not revert an XBuffer paste")
    def test_yyy(tmp_path): ...
    -> recorded as xfail; `pytest -rxX` lists every INCOHERENCE for a later
       manual review (turns green/XPASS when the behaviour is fixed).
"""
import base64
import codecs
import collections
import ctypes
import errno
import functools
import locale
import os
import pty
import re
import select
import shutil
import signal
import subprocess
import sys
import time
import tty
import unicodedata

import pytest
import pyte

import build_config
import gui_owner
import host_tools
import procinfo
from test_utf8_border import SafeScreen

# How many of the last lines of the editor's trace a failure message shows.
TRACE_TAIL_LINES = 20


def ui_trace_tail(path):
    """The last TRACE_TAIL_LINES lines of the trace file at @path, as text
    for a failure message; says so when there is no trace to read."""
    if not path:
        return "ui trace: the session writes none (XWPE_UI_TRACE is not set)"
    try:
        lines = gui_owner.read_trace(path).splitlines()
    except OSError as exc:
        return "ui trace: %s cannot be read (%s)" % (path, exc.strerror)
    return "ui trace (last %d lines of %s):\n%s" % (
        TRACE_TAIL_LINES, path, "\n".join(lines[-TRACE_TAIL_LINES:]))


RUN_FOLDER_TRACE_WORDS = "run folder "
RUN_FOLDER_PREFIX = "xwpe_"


def run_folder_from_trace(path):
    """The temporary folder the editor says it made, from the trace file at
    @path ("run folder <path>"), or None when it has said nothing."""
    if not path:
        return None
    return gui_owner.run_folder_said(path)


def run_folder_in_tmpdir(tmpdir):
    """The one temporary folder in @tmpdir, the editor's own TMPDIR that
    nobody else writes to, or None when there is none or more than one."""
    if not tmpdir or not os.path.isdir(tmpdir):
        return None
    found = [os.path.join(tmpdir, name) for name in sorted(os.listdir(tmpdir))
             if name.startswith(RUN_FOLDER_PREFIX)]
    return found[0] if len(found) == 1 else None


def sweep_cuts(one, last_cut, whole="whole"):
    """Run @one(n) for the cuts n = 1, 2, ... up to @last_cut, one after
    another, and stop after the first cut whose outcome is @whole.
    Return: {cut: outcome}.

    A fault sweep cuts the editor's memory at the n-th allocation of one
    action, for each n in turn.  What it proves: the action has a first
    allocation, a last allocation, and nothing in between that it can fail
    on halfway.  Every cut before the last allocation must leave the text
    as it was (the caller asserts that on the returned outcomes), and the
    first cut after it must let the action through whole, so the first
    "whole" is the action's own allocation count and nothing past it needs
    a run.

    The cuts run on the calling thread, never from a pool: the process
    owner (gui_owner) refuses a launch off the main thread, because the
    death signal of an editor follows the thread that forked it and a pool
    thread that ends would take the editor down with it."""
    outcomes = {}
    for cut in range(1, last_cut + 1):
        outcomes[cut] = one(cut)
        if outcomes[cut] == whole:
            break
    assert list(outcomes) == list(range(1, len(outcomes) + 1)), \
        "a sweep must run the cuts 1..n in order, got %s" % list(outcomes)
    return outcomes


if build_config.plain_editor_named(os.environ):       # a script that uses the driver; pytest says it in conftest.py
    raise SystemExit(build_config.plain_editor_named(os.environ))
WPE_BIN = os.environ.get("WPE_BIN") or os.path.join(os.path.dirname(__file__), "..", "wpe")

# The data files xwpe loads at runtime (the in-app help, syntax_def) live under
# $XWPE_LIB when set, else the compiled-in install prefix. Point it at the
# checkout so the in-tree help.xwpe_eng is found via the editor's "_eng"
# fallback: the help/manual scenarios then pass from a plain build tree on any
# OS, instead of silently depending on a system-installed copy that happens to
# exist on the Linux dev box but not on a fresh macOS runner.
XWPE_LIB_DIR = os.path.dirname(os.path.abspath(WPE_BIN))

# A session on one of these files runs its program under a build server the
# editor does not own (scala-cli's Bloop): close() ends that program, found
# by the JVM it runs as and this session's folder.
SERVER_PROGRAM_SUFFIXES = (".scala", ".sc")
# The files of the claude login that real_login links into a row's HOME.
LOGIN_NAMES = (".claude", ".claude.json")
SERVER_TRACE_NAME = ".ui-trace"  # the editor's trace in the session's folder
SERVER_JDK_KEY = "scala jdk"     # the trace line naming the java it chose
SERVER_PROGRAM_GONE_S = 10      # the server reaps a killed program well within this
SERVER_PROGRAM_POLL_S = 0.1

# A loaded CI runner is 3-5x slower than a dev box, so the fixed wait/timeout
# budgets that pass in-tree flake under autopkgtest. XWPE_TEST_WAIT_SCALE
# stretches every wait without slowing the local run (default 1.0; the Debian
# autopkgtest sets it to 3). All waits funnel through _drain(), so scaling there
# scales the startup wait AND every per-key delay.  The variable is read by
# gui_owner.wait_scale(), the one reader of it (tests/check-test-waits.sh).
WAIT_SCALE = gui_owner.wait_scale()

# Waiting for the screen to settle instead of sleeping the whole delay.  With
# XWPE_TEST_SETTLE_MS set (milliseconds), a drain returns once the editor has
# written something and then stayed silent for that long; the delay a test
# passes stays the ceiling.  A key that makes the editor write nothing still
# waits the whole delay, so a test that waits on purpose for something late
# (a mock reply, a timer) keeps its wait unless the editor paints in between.
# Unset or 0: the old behaviour, every drain sleeps its full delay.
SETTLE_S = float(os.environ.get("XWPE_TEST_SETTLE_MS", "0") or 0) / 1000.0
DRAIN_POLL_S = 0.1
COLS, ROWS = 80, 30

# The box the editor shows before a language server that runs the folder's
# build code starts, and its Run it key (see WpeSession answer_server_start).
SERVER_START_HEADING = "Opening this file starts its language server:"
SERVER_START_RUN_IT = "\033r"
# The editor's trace of that box: it is asked about, and it has dropped the
# keys typed before it was drawn, so the next key is an answer.
SERVER_START_ASKED = "startcmd ask lsp/"
SERVER_START_READS = gui_owner.asked("Command from this folder")


def server_start_reads_keys(ui_trace):
    """True once the start box on the screen takes a key as its answer.

    Its heading reaches the terminal before that: the editor drops what was
    typed before the whole box was drawn, so an answer sent on the sight of
    the heading is lost where the terminal hands the box over in pieces.  The
    trace at @ui_trace says when; a session without one is taken at its
    screen."""
    if not ui_trace:
        return True
    _, asked, since = gui_owner.trace_text(ui_trace).rpartition(SERVER_START_ASKED)
    return bool(asked) and SERVER_START_READS in since


# Pasting more than a pty holds.  The text goes in chunks, each written only
# when the editor's terminal takes it, so a blocked editor blocks the paste
# instead of the test.  The paste is "stalled" once the editor has taken
# nothing for PASTE_STALL_S: the editor is waiting on something (a program
# that is not reading); the caller is told, once, so it can unblock it.
PASTE_CHUNK = 256
PASTE_STALL_S = 2.0
PASTE_TIMEOUT_S = 120
PASTE_POLL_S = 0.05
PASTE_ALL_BLOCK = 16384
PASTE_ALL_TIMEOUT_S = 3000    # a paste of 10 MB takes the editor close to an hour
# Lines of a paste, and their length with the Enter that ends each.  Twice
# what a pty buffers on Linux and the BSDs (about 20 KB), so a key the
# editor drops instead of waiting for the program cannot hide.
PASTE_LINES = 800
PASTE_LINE_TEXT = "a" * 59
PASTE_BYTES_PER_LINE = len(PASTE_LINE_TEXT) + 1
PASTE_END_LINE = "END"


def paste_text():
    """The text a paste row types: PASTE_LINES lines then PASTE_END_LINE,
    each ended by Enter as a terminal sends it."""
    return (PASTE_LINE_TEXT + "\r") * PASTE_LINES + PASTE_END_LINE + "\r"


def paste_end_text():
    """The line that ends the count, typed once more after the paste.
    When the editor dropped keys it may have dropped the first one, or the
    Enter before it, so this one starts with its own Enter; the program
    then prints what it got instead of waiting for ever.  When nothing was
    dropped the program has ended and these keys go to the editor,
    changing no count."""
    return "\r" + PASTE_END_LINE + "\r"


# How often the end line is typed again while the count has not appeared.
PASTE_END_RETRY_S = 5


def end_paste_until(session, counted, timeout):
    """Type paste_end_text() until ``counted()`` holds or ``timeout``
    seconds (scaled) run out; return ``counted()``.  An editor that drops
    keys may drop each end line too, while the program is still busy with
    what came before it; one that drops nothing is done after the first.
    Extra end lines follow the first in the program's input, so they never
    change its count."""
    deadline = time.time() + timeout * WAIT_SCALE
    while time.time() < deadline:
        if counted():
            return True
        session.paste(paste_end_text(), lambda: None)
        session._drain(PASTE_END_RETRY_S)
    return counted()


def late_reader_c_program(go_path):
    """A C program that prints READY, reads nothing until ``go_path``
    exists, then counts the bytes of every line up to PASTE_END_LINE and
    prints COUNT:<n>.  Keys typed for it before it reads must wait in the
    pty (or in the editor), never be dropped.  The marker is printed with
    a format so the source the editor shows never contains it."""
    return (
        "#include <stdio.h>\n"
        "#include <string.h>\n"
        "#include <unistd.h>\n"
        "int main(void)\n"
        "{\n"
        "  char line[256];\n"
        "  long count = 0;\n"
        "  printf(\"RE%%sDY\\n\", \"A\");\n"
        "  fflush(stdout);\n"
        "  while (access(\"%s\", F_OK) != 0)\n"
        "    usleep(50000);\n"
        "  while (fgets(line, sizeof line, stdin)) {\n"
        "    if (strcmp(line, \"%s\\n\") == 0) break;\n"
        "    count += (long)strlen(line);\n"
        "  }\n"
        "  printf(\"CO%%sNT:%%ld\\n\", \"U\", count);\n"
        "  return 0;\n"
        "}\n" % (go_path, PASTE_END_LINE))

# How the editor learns its screen size, and what the owner does for it
# (gui_owner.Terminal.start; the one place a test starts the editor):
#
# * ncurses reads the pty size with TIOCGWINSZ on stdout, both at initscr()
#   and again on every SIGWINCH (resizeterm -> KEY_RESIZE).  A fresh pty is
#   0x0, so the owner sets the size on the master BEFORE spawning; the slave
#   shares it.
# * The kernel raises SIGWINCH from TIOCSWINSZ only towards the foreground
#   process group of the pty's CONTROLLING terminal, so the owner makes the
#   pty the editor's controlling terminal (TIOCSCTTY); resize() below then
#   needs no signal of its own.
# * LINES / COLUMNS in the environment override the pty size inside ncurses
#   for the initial size AND every relayout: with them set, a resize
#   re-lays-out to the OLD size.  The owner never passes them, whatever a
#   row's env_extra holds.
# The ioctl numbers of the terminal differ by architecture, which is why the
# owner uses termios.TIOCSWINSZ and not a constant.


def server_program(workdir, ui_trace=None, path=None):
    """The Program the build server's JVM runs as for the session in
    @workdir, as the editor chose it, or None when the editor has not said.

    The editor picks the JDK the Scala tools run on (it leaves a too-new
    default aside), so a test that must find or end the program's JVM reads
    that choice from the trace line the editor writes, never repeating the
    rule.  @ui_trace is the trace the session was given, else the one the
    driver gave a Scala session in its folder."""
    if ui_trace is None:
        ui_trace = os.path.join(workdir, SERVER_TRACE_NAME)
    return procinfo.program_from_trace(ui_trace, SERVER_JDK_KEY, path)


CONTAIN_FORCE_VARIABLE = "XWPE_TEST_CONTAIN_FORCE"     # the suite's word for the editor's XWPE_AI_CONTAIN_FORCE seam


def session_env_extra(env_extra):
    """The variables a session passes to its editor on top of the owner's
    allow-list: the data files of this checkout (not a system-installed copy
    that happens to exist on the dev box), then the row's own ``env_extra``,
    which wins.  A value of None removes the variable (a row of the first-run
    question removes XWPE_KEYS; a locale row removes LC_ALL)."""
    extra = {"XWPE_LIB": XWPE_LIB_DIR}
    force = os.environ.get(CONTAIN_FORCE_VARIABLE)
    if force:                                   # a run of the suite as on a system with no sandbox (no-bwrap)
        extra["XWPE_AI_CONTAIN_FORCE"] = force
    extra.update(env_extra or {})
    return gui_owner.answer_silence_seam(extra)


SLOW_SEAM = "-slow"      # how every seam that makes the editor pause in its work ends (we_testseam.h)


def slowed_on_purpose(env):
    """True when XWPE_TEST_FAULT of @env has a seam that makes the editor
    pause in its work (key-slow:300, save-slow:300)."""
    faults = (env.get(gui_owner.TEST_FAULT_VARIABLE) or "").split(",")
    return any(fault.split(":")[0].endswith(SLOW_SEAM) for fault in faults)


# The variables of an environment that decide its locale: LC_ALL, LANG,
# every LC_<category> (setlocale(LC_ALL, "") fails as a whole, and leaves
# the C locale, when any one category names a locale that is not there),
# and LOCPATH, where the C library looks the locales up.
LOCALE_VARIABLE_PREFIX = "LC_"
LOCALE_VARIABLES = ("LANG", "LOCPATH")
# Run with the environment's locale variables and nothing else, so the
# interpreter neither coerces a C locale nor reads a PYTHON* variable.  It
# goes back to the C locale a program starts in (the interpreter set its
# LC_CTYPE already, and a failed call keeps what was set), makes the call the
# editor makes at its start (setlocale(LC_ALL, "") in we_unix.c) and prints
# the codeset it lands in.
CODESET_PROBE = (
    "import ctypes, locale\n"
    "libc = ctypes.CDLL(None)\n"
    "libc.nl_langinfo.restype = ctypes.c_char_p\n"
    "libc.setlocale(locale.LC_ALL, b'C')\n"
    "libc.setlocale(locale.LC_ALL, b'')\n"
    "print(libc.nl_langinfo(locale.CODESET).decode('ascii'))\n")
CODESET_PROBE_ENV = {"PYTHONCOERCECLOCALE": "0"}
CODESET_PROBE_TIMEOUT_S = 30
# What the editor takes as plain ASCII (C, POSIX): it reads typed text as
# UTF-8 there, so the driver sends UTF-8 too.
ASCII_CODEC_NAMES = ("ascii", "us-ascii", "ansi_x3.4-1968")
# Every byte value, to tell a one-byte codeset from a multi-byte one.
EVERY_BYTE = bytes(range(256))


class TypedTextError(AssertionError):
    """A row typed a character its session's locale has no byte for, or
    named a codeset the driver cannot type in."""


def locale_env(env):
    """The variables of the environment @env that decide its locale."""
    return {name: value for name, value in env.items()
            if name.startswith(LOCALE_VARIABLE_PREFIX)
            or name in LOCALE_VARIABLES}


@functools.lru_cache(maxsize=None)
def _probed_codeset(locale_items):
    """The codeset the C library lands in under the locale variables
    @locale_items (a sorted tuple of pairs)."""
    env = dict(locale_items)
    env.update(CODESET_PROBE_ENV)
    done = subprocess.run([sys.executable, "-S", "-c", CODESET_PROBE],
                          env=env, cwd="/", capture_output=True, text=True,
                          timeout=CODESET_PROBE_TIMEOUT_S, check=True)
    return done.stdout.strip()


def editor_codeset(env):
    """The codeset the editor reads its keyboard in when it runs with the
    environment @env: what nl_langinfo(CODESET) says after the editor's own
    setlocale(LC_ALL, ""), asked of the C library itself, so a locale named
    without its codeset (de_DE), one the machine does not have, or a failed
    category all land where they land for the editor."""
    return _probed_codeset(tuple(sorted(locale_env(env).items())))


# Whether the editor's own setlocale(LC_ALL, "") takes the environment: the C
# library says so by what it returns, with no codeset name to compare.
LOCALE_RESOLVES_PROBE = (
    "import ctypes, locale\n"
    "libc = ctypes.CDLL(None)\n"
    "libc.setlocale.restype = ctypes.c_char_p\n"
    "libc.setlocale(locale.LC_ALL, b'C')\n"
    "print(1 if libc.setlocale(locale.LC_ALL, b'') is not None else 0)\n")
LOCALE_LIST_TIMEOUT_S = 30
# Locale names a row passes through as they are: they exist on every system
# or are the one name no system has.
LOCALES_AS_NAMED = ("", "C", "POSIX")


class LocaleNotHere(Exception):
    """No locale of this system has the codeset a row asks for; the text names
    the language and the codeset, for the row's skip."""


@functools.lru_cache(maxsize=None)
def _locale_resolves(locale_items):
    env = dict(locale_items)
    env.update(CODESET_PROBE_ENV)
    done = subprocess.run([sys.executable, "-S", "-c", LOCALE_RESOLVES_PROBE],
                          env=env, cwd="/", capture_output=True, text=True,
                          timeout=CODESET_PROBE_TIMEOUT_S, check=True)
    return done.stdout.strip() == "1"


def editor_locale_resolves(env):
    """Does the editor's setlocale(LC_ALL, "") take the environment @env?  False
    when a locale it names is not on this system, whatever codeset name the C
    locale of that system reports."""
    return _locale_resolves(tuple(sorted(locale_env(env).items())))


@functools.lru_cache(maxsize=None)
def _system_locale_names():
    """The names `locale -a` lists on this system, asked once."""
    try:
        done = subprocess.run(["locale", "-a"], capture_output=True, text=True,
                              timeout=LOCALE_LIST_TIMEOUT_S, check=True)
    except (OSError, subprocess.SubprocessError) as err:
        raise LocaleLookupBroken("`locale -a` did not run: %s" % err)
    return tuple(done.stdout.split())


class LocaleLookupBroken(RuntimeError):
    """The system's own locale tools did not answer.  Not a missing locale: a
    row that meets it is an error, never a skip, so a broken lookup cannot
    pass for a host that lacks the locale."""


def _system_charmap(name):
    """The codeset the system's own `locale charmap` gives the locale @name,
    judged by the system and not by the driver's editor_codeset, which the rows
    test."""
    try:
        done = gui_owner.run_tool(["locale", "charmap"], LOCALE_LIST_TIMEOUT_S,
                                  check=True, extra_env={"LC_ALL": name})
    except (OSError, subprocess.SubprocessError, gui_owner.OwnerTimeout) as err:
        raise LocaleLookupBroken("`locale charmap` did not run for %s: %s" % (name, err))
    return done.stdout.decode().strip()


def _codec_name(codeset):
    """Python's name for a codeset spelled as a system spells it, None when
    Python does not know it.  glibc's locale names run the family and the
    number together (iso885915, koi8r), which Python's lookup does not take, so
    the spellings with the dash put back are tried as well."""
    spelled = [codeset,
               re.sub(r"^(iso)-?(8859)-?(\d+)$", r"\1-\2-\3", codeset, flags=re.I),
               re.sub(r"^(koi8|tis)-?(\w)$", r"\1-\2", codeset, flags=re.I)]
    for name in spelled:
        try:
            return codecs.lookup(name).name
        except LookupError:
            continue
    return None


def _locale_has_codec(name, codec):
    """Does the locale @name exist here with the codeset whose Python name is
    @codec?"""
    return (editor_locale_resolves({"LC_ALL": name})
            and _codec_name(_system_charmap(name)) == codec)


def locale_with_codec(name, codec):
    """The spelling this system gives the locale of @name's language and
    territory with the codeset @codec (a Python codec name), None when it has
    none.  A row names a locale as glibc spells it (de_DE, en_US.iso885915,
    ru_RU.koi8r); macOS spells the same locales de_DE.ISO8859-1,
    en_US.ISO8859-15 and ru_RU.KOI8-R and has no bare de_DE, so the system
    is asked which name has the codeset and the row types in that one."""
    if _locale_has_codec(name, codec):
        return name
    language = name.split(".")[0].split("@")[0]
    for candidate in _system_locale_names():
        if candidate.split(".")[0].split("@")[0] == language \
                and _locale_has_codec(candidate, codec):
            return candidate
    return None


def system_locale_env(env, bare_codec=None, missing=()):
    """The environment @env with every locale a row names in glibc spelling
    replaced by the name this system has for it.  The codeset a name asks for
    is the one it spells after the dot ("iso885915", "koi8r", "UTF-8"), else
    @bare_codec for a name with none (de_DE).  C, POSIX and the names in
    @missing, which no system has, stay as they are.  Raises LocaleNotHere
    when this system has no locale of that language with that codeset."""
    result = dict(env)
    for key, value in env.items():
        if not (key.startswith(LOCALE_VARIABLE_PREFIX) or key in LOCALE_VARIABLES):
            continue
        if value in LOCALES_AS_NAMED or value in missing:
            continue
        suffix = value.split(".", 1)[1].split("@")[0] if "." in value else None
        codec = _codec_name(suffix) if suffix else bare_codec
        if codec is None:
            raise LocaleNotHere("%s: no codeset to look for" % value)
        spelled = locale_with_codec(value, codec)
        if spelled is None:
            raise LocaleNotHere("no locale of %s with codeset %s on this system"
                                % (value.split(".")[0], codec))
        result[key] = spelled
    return result


def typing_codec(env):
    """The codec a terminal in the locale of the editor's environment @env
    sends typed text in: "utf-8" for a UTF-8 locale and for C or POSIX (the
    editor reads UTF-8 there), the codeset's own name for a one-byte
    codeset (Latin-1, KOI8, TIS-620), where one letter is one byte.  A
    codeset of several bytes per letter is refused, as the driver does not
    know its keys."""
    codeset = editor_codeset(env)
    try:
        codec = codecs.lookup(codeset)
    except LookupError:
        raise TypedTextError("the locale %r has the codeset %s, which Python "
                             "does not know: the driver cannot type in it"
                             % (locale_env(env), codeset))
    if codec.name == "utf-8" or codec.name in ASCII_CODEC_NAMES:
        return "utf-8"
    if len(EVERY_BYTE.decode(codec.name, "replace")) != len(EVERY_BYTE):
        raise TypedTextError("the codeset %s has several bytes to a letter: "
                             "the driver types only in one-byte codesets"
                             % codec.name)
    return codec.name


def typed_bytes(text, codec):
    """The bytes a terminal in a locale of @codec sends for @text.  A letter
    the codeset cannot hold is a fault of the row, never sent as UTF-8."""
    try:
        return text.encode(codec)
    except UnicodeEncodeError as fault:
        raise TypedTextError(
            "the row types %r, which the %s locale of its session has no "
            "byte for: a terminal there cannot send it, so seed the text in "
            "the file or choose a letter the codeset holds"
            % (text[fault.start:fault.end], codec))


def send_reading(fd, data, drain):
    """Write all of @data to the terminal @fd; @drain(seconds) reads what the
    editor writes meanwhile.

    All that is left is written at once, as one write when the terminal takes
    it (an escape sequence and a character are never cut), and the editor's
    output is read only when the terminal is full: a blocking write of more
    than its input queue holds (macOS keeps about 1 KB, Linux about 20) waits
    for an editor that waits for its own output to be read, and the row hangs
    past its budget."""
    done = 0
    deadline = time.time() + PASTE_TIMEOUT_S * WAIT_SCALE
    os.set_blocking(fd, False)
    try:
        while done < len(data) and time.time() < deadline:
            try:
                done += os.write(fd, data[done:])
            except BlockingIOError:
                select.select([], [fd], [], PASTE_POLL_S)
                drain(PASTE_POLL_S)
    finally:
        os.set_blocking(fd, True)
    if done < len(data):
        raise TypedTextError("the terminal took %d of the %d bytes of a key "
                             "within %d s" % (done, len(data), PASTE_TIMEOUT_S))


# The end of the name of a HOME made beside a row's workspace: the
# workspace's own name and this, so each row's is its own and it goes with
# the row's folders.
HOME_BESIDE_SUFFIX = "-home"


def home_beside(workdir):
    """A new, empty folder beside @workdir (in the same parent, never inside
    it), for a row that gives its editor a HOME of its own and runs the
    assistant's commands.  The sandbox refuses a workspace that holds the
    user's home, so every contained start of an editor whose HOME lies inside
    its workspace is refused (the hook, a tool, a git question all end "could
    not run command")."""
    workdir = os.path.abspath(str(workdir))
    home = workdir + HOME_BESIDE_SUFFIX
    os.mkdir(home, 0o700)
    return home


class _RepStream(pyte.Stream):
    """A pyte Stream that also handles REP (CSI Pn b), SU (CSI Pn S) and
    SD (CSI Pn T).

    ncurses emits REP to compress long identical runs (window borders) on a
    non-UTF-8 terminal; without it pyte drops the repeats and a full-width
    border looks short.  It emits SU/SD inside a scrolling region when every
    line of a window moved by the same count (the AI pane after a few lines
    were appended above its pinned input row, or paged with PgUp) and then
    rewrites only the rows that are new; without them the rows that should
    have scrolled keep their old text.  Extending the class-level ``csi`` map
    is the version-stable way to add a control: the parser binds its CSI
    dispatcher from ``csi`` when the Stream is constructed, so no private
    re-init is needed.  (Older pyte exposed ``_initialize_parser`` for this;
    newer pyte -- the one in Debian -- removed it, which broke the previous
    approach.)
    """
    csi = {**pyte.Stream.csi, "b": "repeat_last",
           "S": "scroll_up", "T": "scroll_down"}

    # The editor asks the terminal for unambiguous key reports and gives them
    # back with private-marked sequences that end in u or m: "CSI > 4 ; 2 m",
    # "CSI > 5 u", "CSI < u", "CSI ? u".  pyte skips a '>' marker and runs
    # the rest (the first as SGR 4;2, underline), and takes '<' for a final
    # byte and draws the 'u'; a real terminal does neither.  They are
    # consumed here, before pyte sees them.  The private modes that do mean
    # something to a screen (CSI ? 25 l, CSI ? 2004 h) end in h or l and are
    # left alone.  A sequence cut by the end of a read is kept for the next.
    _KEY_PROTOCOL_SEQ = re.compile(r"\x1b\[[<=>?][0-9;:]*[um]")
    _CUT_SEQ_AT_END = re.compile(r"\x1b(\[[<=>?0-9;:]*)?\Z")
    _held = ""

    def feed(self, chars):
        chars = self._held + chars
        self._held = ""
        cut = self._CUT_SEQ_AT_END.search(chars)
        if cut:
            self._held = chars[cut.start():]
            chars = chars[:cut.start()]
        super().feed(self._KEY_PROTOCOL_SEQ.sub("", chars))


class ALT:
    """Alt-<key> sequences that open each top-level menu."""
    SYSTEM = "\033#"
    FILE = "\033f"
    EDIT = "\033e"
    SEARCH = "\033s"
    BLOCK = "\033b"
    RUN = "\033r"
    DEBUG = "\033d"
    PROJECT = "\033p"
    OPTIONS = "\033o"
    WINDOW = "\033w"
    HELP = "\033h"
    AI = "\033a"        # Alt-A: the AI assistant prefix (not a menu)


# The start of the reason of an incoherence: the text the harness reads
# (tests/harness/harness.py, KNOWN_XFAIL_PREFIX) to tell a recorded
# incoherence from any other xfail.
INCOHERENCE_PREFIX = gui_owner.INCOHERENCE_PREFIX


def incoherence(reason, strict=False):
    """Mark a test that asserts behaviour we believe SHOULD hold but which
    currently does not (an incoherence found during coverage).  Recorded as
    xfail so CI stays green; `pytest -rxX` prints the review queue.

    Only a failed assertion is the known incoherence.  A crash, a timeout
    or a refusal inside the row is a different failure and must fail the
    run, not hide behind the marker, so the xfail names AssertionError.

    With @strict a row that starts to pass fails the run: the pass that
    fixes the behaviour must take the marker off, so a fix is never silent.
    The default stays as it was for the rows that do not ask for it."""
    return pytest.mark.xfail(reason=INCOHERENCE_PREFIX + reason, strict=strict,
                             raises=AssertionError)


_CONTAIN_WORD = []


def contain_word(engine=False):
    """The word the assistant's pane header ends with on this machine.

    The header says how far the assistant's commands are held: "contained" on
    a machine that can give a sandbox (bubblewrap with a user namespace),
    "UNCONTAINED" on one that cannot, and what the engine has behind "contained"
    for a backend that starts an engine of its own.  A row about the header's other words
    reads what the machine will say here instead of pinning one machine.
    The answer is the editor's own question put the same way (the system's
    bwrap, run once with the namespaces the editor asks for)."""
    if not _CONTAIN_WORD:
        import host_tools
        _CONTAIN_WORD.append("contained" if host_tools.fact_holds("namespaces")
                             else "UNCONTAINED")
    word = _CONTAIN_WORD[0]
    if engine and word == "contained":
        import host_tools
        return ("contained" if host_tools.fact_holds("open-network")
                else "contained (engine: as in your terminal)")
    return word


def web_word():
    """The word the pane header gives the web switch on this machine.

    "web", except where commands get the open network and the system lists no IPv4 name server to
    forward names to: there it is "web(addresses)" (numeric addresses only).  Read from the declared
    facts, never a literal that a machine without an IPv4 resolver would break."""
    import host_tools
    if (contain_word() == "contained" and host_tools.fact_holds("open-network")
            and host_tools.fact("resolver") == "none"):
        return "web(addresses)"
    return "web"


def _wait_deadline(tmo):
    """The clock time a wait of ``tmo`` seconds ends at, stretched by the
    wait scale (XWPE_TEST_WAIT_SCALE).

    A row that waits for a trace line or a file with a loop of its own takes
    its end from here, so its wait is stretched like the mock reply it waits
    for: a reply delayed by 5000 * scale ms is not waited for 10 s flat.  A
    caller passes the seconds it needs on an idle machine and never
    multiplies them itself."""
    return time.time() + gui_owner.scaled(tmo)


def wait_screen(session, needle, tmo=12):
    """Poll the screen for ``needle`` until ``tmo`` seconds run out.

    ``tmo`` is the time the wait takes on an idle machine; the owner stretches
    it by the wait scale (_wait_deadline), so a caller never passes a time it
    has already multiplied.

    One turn of this loop costs 0.4 s, because `display(drain=0)` reads the
    screen as it stands instead of draining for another 0.6 s first.  That
    matters for anything that is on screen only while work is in flight: a
    waiting line lives exactly as long as the backend takes, and a loop that
    costs a full second per turn cannot look until it has gone.  A box that
    stays up is found either way.

    Fourteen test files grew their own copy of this, ten of them with the
    coarse grid, and one of those missed a 1.5 s spinner for a whole release.
    Every test uses this one; a file that needs another needle shape (a
    trace line) asks wait_until with its own reading.

    The needle is looked for on one row of the screen, so words that are
    broken over two rows are not found, and a row about a break stays red.
    Where the break is the pane's own wrap, wait_pane_words reads over it; a
    wait that ran out for that reason says so in the row's output."""
    def needle_is_shown():
        return needle in "\n".join(session.display(drain=0))
    if wait_until(session, needle_is_shown, tmo, what="%r on the screen" % needle):
        return True
    _say_words_are_wrapped(session.display(drain=0), needle)
    return False


def file_question_shown(disp, name):
    """Does the review ask "@name ?  y = keep  n = revert" on the screen @disp: on one row, or, in a Messages too
    narrow for that, with each answer on a row of its own?"""
    for at, row in enumerate(disp):
        _, asked, rest = row.partition(name + " ?")
        if asked and rest.startswith("  y = keep  n = revert"):
            return True
        if (asked and not rest.split("x")[0].strip("^▮a ")
                and [r[1:].split("  ")[0].strip() for r in disp[at + 1:at + 3]] == ["y = keep", "n = revert"]):
            return True
    return False


def wait_file_question(session, name, tmo=20):
    """Wait until the review asks about the file @name; False when @tmo seconds run out."""
    return wait_until(session, lambda: file_question_shown(session.display(drain=0), name), tmo,
                      what="the question about %r" % name)


# The windows whose lines the editor wraps to the window's width.
WRAPPING_WINDOWS = ("AI", "Messages")


def _say_words_are_wrapped(disp, needle):
    """Print where a needle nobody found on one row stands over two: pytest shows it with the failure."""
    for name in WRAPPING_WINDOWS:
        if pane_words_shown(disp, needle, name):
            print("wait_screen: %r is on no row of the screen, but the window %s has it broken over its rows: where "
                  "the break falls depends on what stands before it (a path, a port).  wait_pane_words reads over it."
                  % (needle, name))


def pane_words_shown(disp, words, name=None):
    """Does a line of the pane @name hold @words on the screen @disp, on one row or wrapped over several?  False
    while the pane is not open or its frame is half drawn."""
    rows = pane_rows_if_drawn(disp, name or PANE_NAME)
    return rows is not None and any(words in line for line in pane_logical_lines(rows))


def wait_pane_words(session, words, tmo=12, name=None):
    """Wait until a line of the pane holds @words, wherever the pane broke it; False when @tmo seconds
    (stretched by the wait scale) run out.  @name: the window, the assistant's pane when none is given.

    For words that stand behind something whose length is the machine's or the row's folder's (a path, a user's
    name): the pane wraps the line where that length puts it, so in one folder the words are on one row and in
    another on two (four of thirty-six lengths, measured).  For words that must stand unbroken on the screen, in a
    box or on the status row, the reader is wait_screen."""
    def words_are_shown():
        return pane_words_shown(session.display(drain=0), words, name)
    return wait_until(session, words_are_shown, tmo, what="%r in the window %s" % (words, name or PANE_NAME))


ENDS_WITH_WINDOW = "closing it ends the work"      # the question when he closes a window the assistant works from


def close_window_and_its_work(session, delay=0.5):
    """He closes the window a task was started from, and says that the task is to end with it."""
    session.key("\x17", delay=0.3)
    assert wait_screen(session, ENDS_WITH_WINDOW), "Ctrl-W did not ask about the work:\n" + "\n".join(session.display())
    session.key("e", delay=delay)


# One look at the screen: how long wait_until reads before it asks again.
# Not scaled: the scale stretches the ceiling of a wait, never the grain.
TURN_S = 0.4

# The save key (F2) and how long a row waits for the editor to finish writing
# the file it saved (seconds, stretched by the wait scale in wait_until).
F2_KEY = "\033OQ"
SAVE_LANDS_S = 12


def file_identity(path):
    """The (inode, mtime_ns, size) of @path, or None when it does not exist.

    A save the editor finished changes it: the editor rewrites the file in
    place (it cuts it, then writes the rows), so even identical bytes get a
    new mtime."""
    try:
        st = os.stat(path)
    except OSError:
        return None
    return (st.st_ino, st.st_mtime_ns, st.st_size)


def editor_holds_open(pid, path):
    """True while the editor @pid has @path open for its write.

    The editor cuts the file and then writes it through one descriptor that
    it closes only when the text is out and synced, so a file whose identity
    changed but is still held is a save half done.  Read from the editor's
    own descriptor table (its pid, nothing of another process): /proc on
    Linux, lsof(8) on macOS.  A system with neither answers False: there the
    identity alone is the signal.  An lsof that said nothing about the living
    editor has not said that the file is closed: True, and the wait looks again."""
    try:
        held = procinfo.descriptor_targets(pid)
    except procinfo.ToolSilent:
        return True
    except procinfo.Unanswerable:
        return False
    return os.path.realpath(path) in (held or [])


def save_is_done(pid, before, path):
    """True when @path is no longer what @before recorded (a
    file_identity) and the editor @pid has let go of it: the write started
    and finished."""
    return file_identity(path) != before and not editor_holds_open(pid, path)


def await_rewrite_gui(pid, before, path, settle, state_fn):
    """Wait, scaled, until the graphical editor @pid has rewritten @path: it
    is no longer what @before recorded (file_identity) and the editor has let
    go of it (save_is_done).  The one wait of the X11 and Wayland drivers'
    save(): their input path is asynchronous, so a read right after the keys
    can still see the file from before the save.  @state_fn says what the
    file and the editor were when the time ran out."""
    return gui_owner.wait_for(lambda: save_is_done(pid, before, path),
                              "the save to rewrite %s" % path, settle,
                              state_fn=state_fn)


def _checked_turn(turn_s):
    """@turn_s when it is a grain a wait may look at, else a ValueError.

    A wait may look more often than TURN_S, never less often (a coarser look
    is a weaker assertion), and never faster than the owner's poll (a row
    must not spin on its own look hundreds of times a second)."""
    if not gui_owner.DEFAULT_POLL_S <= turn_s <= TURN_S:
        raise ValueError("turn_s %r must be between %s and %s seconds"
                         % (turn_s, gui_owner.DEFAULT_POLL_S, TURN_S))
    return turn_s


def _rest_of_turn(session, started, turn_s=TURN_S):
    """Let what is left of a turn go by when the session's terminal can be
    read no more.

    A session whose terminal is closed (the editor ended, or closed its
    side) answers a read at once, so a wait that only looks again would spin
    for its whole length, looking hundreds of thousands of times.  The state
    a row waits for (a file, a trace) can still come from elsewhere, so the
    wait goes on, one turn at a time.  A session with no terminal of its own
    (a stand-in that only keeps a clock) has no such end."""
    if not getattr(session, "master_closed", False):
        return
    left = turn_s - (time.time() - started)
    if left > 0:
        time.sleep(left)


RELEASE_BYTE = b"r"        # what lets a held editor go on
HOLD_READ_WAIT_S = 20


def release_fifo_hold(fifo, tmo=HOLD_READ_WAIT_S, state_fn=None):
    """Let an editor held on @fifo (XWPE_AI_MOCK_HOLD, XWPE_UI_HOLD) go on.

    The editor opens the fifo for reading and writing and waits for a byte
    (we_testseam.c, wpe_test_hold_on_fifo), so the one way to release it is
    here: wait for it to have the fifo open (a writer's open fails with ENXIO
    until a reader has it), write a byte, close.  Every row that holds an
    editor on a fifo releases it by this."""
    def open_writer():
        try:
            return os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
        except OSError as err:
            if err.errno == errno.ENXIO:
                return None
            raise
    fd = gui_owner.wait_for(open_writer, "the held editor to read its fifo", tmo,
                            state_fn=state_fn)
    try:
        os.write(fd, RELEASE_BYTE)
    finally:
        os.close(fd)


def _shown_at_a_cut(session):
    """What a row cut by its clock says of @session: the end of each trace it
    writes, and its screen where it is a terminal's.  Reads nothing more from
    the editor."""
    env = getattr(getattr(session, "owned", None), "env", None) or {}
    said = ui_trace_tail(env.get("XWPE_UI_TRACE"))
    if env.get("XWPE_AI_TRACE"):
        said += "\n" + ui_trace_tail(env["XWPE_AI_TRACE"])
    screen = getattr(session, "screen", None)
    if isinstance(screen, pyte.Screen):
        said += "\nthe screen:\n" + "\n".join(screen.display)
    return said


def wait_until(session, ready, tmo=12, what="the awaited state",
               turn_s=TURN_S):
    """Drain the editor, one turn at a time (0.4 s unless @turn_s is
    smaller), until ``ready()`` is true; False when ``tmo`` seconds
    (stretched by the wait scale) run out.

    For a row that waits for something other than a needle on the screen: the
    pane's words across wrapped rows, a line of the trace, a file on disk.
    The row writes only what "ready" means; how long it waits is decided
    here, with wait_screen's.

    ``ready`` may type to answer what it finds (a permission box, the next
    chunk of a paste) and then report whether the wait is over; the wait's
    deadline bounds the whole.  A row that must see a state shorter than 0.4 s
    passes a smaller @turn_s (never below the owner's poll, never above
    TURN_S, else a ValueError): the grain is never stretched by the scale."""
    turn_s = _checked_turn(turn_s)
    end = _wait_deadline(tmo)
    gui_owner.ROW_CLOCK.note_wait(what, lambda: _shown_at_a_cut(session))
    while time.time() < end:
        gui_owner.ROW_CLOCK.check()
        started = time.time()
        session._read_for(turn_s, SETTLE_S * WAIT_SCALE)
        gui_owner.read_waited_sources()
        done = ready()
        go = getattr(session, "go_to_a_waiting_question", None)   # a terminal session's user; the graphical ones say it in the row
        if go:
            go(typed_on=False)            # who waits for the assistant is not typing; the row's next key may be the answer
        if done:
            return True
        _rest_of_turn(session, started, turn_s)
    return False


def watch_for(session, seconds, look, turn_s=TURN_S):
    """Read the editor for @seconds (stretched by the wait scale) and call
    ``look()`` after each turn; returns nothing.

    For a window that samples: a row that checks an invariant on every frame
    for a while (the editor never shows the broken state, never
    draws over a box).  It is not a wait for an event: it always runs the
    whole window, so a row that waits for something uses wait_until.  The
    turn is as wait_until's (@turn_s, 0.4 s at most), and the row's own
    budget is checked on every turn."""
    turn_s = _checked_turn(turn_s)
    end = _wait_deadline(seconds)
    gui_owner.ROW_CLOCK.note_wait("a window of %s s to watch" % seconds, lambda: _shown_at_a_cut(session))
    while time.time() < end:
        gui_owner.ROW_CLOCK.check()
        started = time.time()
        session._read_for(turn_s, SETTLE_S * WAIT_SCALE)
        gui_owner.read_waited_sources()
        look()
        _rest_of_turn(session, started, turn_s)


def expect_until(session, ready, tmo=12, what="the awaited state"):
    """wait_until for a row that needs the event: when ``tmo`` seconds
    (stretched by the wait scale) run out it fails, naming what it waited for
    and showing the screen, and returns nothing, so the row cannot go on as
    if the event had happened."""
    if not wait_until(session, ready, tmo, what):
        raise AssertionError("%s never came; the screen:\n%s"
                             % (what, "\n".join(session.display(drain=0))))


def expect_screen(session, needle, tmo=12):
    """expect_until for a needle on the screen."""
    expect_until(session, lambda: needle in "\n".join(session.display(drain=0)), tmo,
                 what="%r on the screen" % needle)


def expect_trace(session, path, needle, tmo=12, count=1):
    """expect_until for a trace line: ``needle`` ``count`` times in the trace at
    ``path``; the failure shows the end of the trace and the screen."""
    if not wait_trace(session, path, needle, tmo, count):
        raise AssertionError("%r never came in the trace; its end:\n%s\nthe screen:\n%s"
                             % (needle, gui_owner.trace_text(path)[-1500:],
                                "\n".join(session.display(drain=0))))


def wait_settled(session, ready, tmo=12, what="the screen to settle"):
    """Let the editor settle until ``ready()`` or ``tmo`` seconds (stretched by
    the wait scale), and return nothing: the row goes on either way and reads
    what is there.

    For a row whose subject is what the editor does with the screen as it is
    when a time has passed (a question that may or may not have been asked
    whole, a screen read for what it shows), so a wait that runs out is no
    failure of the row.  It reads the editor as wait_until does.  The value is
    not returned, so no row can drop one by mistake; a row that needs the
    event asserts wait_until / wait_screen / wait_trace instead."""
    if wait_until(session, ready, tmo, what):
        return


# The keys of a question that asks to run a command: a line of the pane for a command it shows in
# its own rows, or the border of the box that shows a command whole.
QUESTION_KEYS_IN_PANE = "y = allow"
QUESTION_KEYS_IN_BOX = "y allow  n / Esc deny"


def question_keys_shown(screen_text):
    """True when the keys of a command's question are on the screen, in either place it draws them."""
    return QUESTION_KEYS_IN_PANE in screen_text or QUESTION_KEYS_IN_BOX in screen_text


def wait_question_keys(session, tmo=12):
    """Wait until the keys of a command's question are on the screen (question_keys_shown); True
    when they are, False when ``tmo`` seconds (stretched by the wait scale) run out."""
    return wait_until(session, lambda: question_keys_shown("\n".join(session.display(drain=0))),
                      tmo, what="the keys of the question")


def wait_settled_screen(session, needle, tmo=12):
    """wait_settled for a needle on the screen; returns nothing."""
    wait_settled(session, lambda: needle in "\n".join(session.display(drain=0)), tmo,
                 what="%r on the screen" % needle)


WAITING_QUESTION ="a question waits for you"
WAITING_REVIEW = "the review waits for you"
ASKS_ROW = "The assistant asks: "        # the bottom row while a question waits
REVIEW_ROW = "The review waits: "        # and while what a run changed waits to be seen
REVIEW_AWAY_ROW = "Review waits: "       # its short form, where a box or a list has to be left first


def open_the_waiting_question(session, tmo=6):
    """Open the assistant's question that waits for a user who typed on.

    A question of the assistant opens by itself only when no key was pressed
    since the request or the answer before it.  A row that pressed keys while
    the run worked waits for its line on the screen, then presses the opening
    key (Alt-A O).  A row that calls it says a question waits: when none
    does, it raises, with the screen, and presses nothing.
    """
    def line_is_up():
        shown = "\n".join(session.display(drain=0.2))
        return (session.went_to_question or WAITING_QUESTION in shown or WAITING_REVIEW in shown
                or "to answer" in shown or REVIEW_ROW in shown)

    if not wait_until(session, line_is_up, tmo, what="the line of a waiting question"):
        raise AssertionError("no question waits for the user:\n" + "\n".join(session.display(drain=0)))
    if not session.went_to_question:
        session.open_question_by_key()


SANDBOX_CHECKING = "checking the sandbox..."


def wait_sandbox_line(session, tmo=30):
    """Wait until the sandbox line of Options > AI says what the machine can hold.

    The dialog opens at once and the line says "checking the sandbox..." until the
    editor's probe ends; a row that reads the line waits for the editor's own change
    of it, not for a time.  Returns the rows then."""
    assert wait_until(session, lambda: SANDBOX_CHECKING not in "\n".join(session.display(drain=0)), tmo,
                      what="the sandbox line to be written"), "the sandbox line never left 'checking'"
    return session.display()


def arm_the_open_question(session):
    """Press the arming key of a question that opened while the user typed.

    Harmless on a question that is armed: the box ignores Alt-A and its letter."""
    session.key(ALT.AI)
    session.key("o", delay=0.8)


def wait_trace(session, path, needle, tmo=12, count=1):
    """True once the editor's trace at @path holds @needle @count times,
    False when @tmo seconds (stretched by the wait scale) run out.

    @count counts occurrences of @needle in the trace's text, not lines.

    The editor is read on every turn, as wait_until does: a terminal nobody
    reads fills, and the editor then waits on its own write before the line
    the row waits for.  A user's terminal is always read, so a wait that
    sleeps instead of reading proves a stall no user would see."""
    def needle_is_there():
        return gui_owner.trace_text(path).count(needle) >= count
    return wait_until(session, needle_is_there, tmo,
                      what="%r in the trace" % needle)


def wait_command(session, path, tmo=60, nth=1):
    """True once the @nth command the model asked for runs (gui_owner.command_start), False when @tmo seconds run out."""
    return wait_until(session, lambda: gui_owner.command_start(path, nth) is not None, tmo, what="the run's command to start")


APPROVE_OPEN = "approve question open"
NO_SANDBOX_ASK = "no sandbox holds the command asked about"      # the editor's line before the question it asks for that
QUESTION_SLEEPS = "question opens unarmed"                       # it opened behind the window the user types in


def no_sandbox_here():
    """Whether the editor may say that it has no sandbox: this host gives it none, or the run takes it away
    (CONTAIN_FORCE_VARIABLE).  Anywhere else the words are a fault of the editor, and no row answers their question."""
    return bool(os.environ.get(CONTAIN_FORCE_VARIABLE)) or not host_tools.fact_holds("namespaces")


def wait_answering_asks(session, path, predicate, tmo, key="y", what="the end", engine=False):
    """wait_until(@predicate), answering @key to each question the assistant asks of the user meanwhile.

    A system with no sandbox (macOS) cannot close the network of a command, so after the assistant read
    something every command asks (the taint rule, "no sandbox"), even at the policy auto: the question is the
    editor's rule and a row that is about something else answers it.  The trace at @path says each time a
    question opened; one @key is sent for each, but only for a question the editor said is that one (the line
    NO_SANDBOX_ASK before it), and only where there is no sandbox (no_sandbox_here).  Any other question fails the
    row with the trace: where a sandbox holds the command no question may open, and a fault of the consent rule, or
    of the editor's look for its sandbox, must stay red.  Where a sandbox holds the command and
    none opens, this is wait_until, except that a wait that runs out raises with the trace's tail and does not
    return False: a row that forgets to read the answer cannot go on.  A second wait of the same session goes on
    after the questions the first one answered.

    @key is pressed once the question has settled and takes the keys (_takes_his_answer): a key sent as it opens was
    typed before it, and the editor drops it.

    @engine: the run is a hosted engine's.  Where no sandbox can be made the engine is not held, and where the system
    still has Landlock the editor asks about its command after a read text without the words of a system with no
    sandbox: that question is answered too, only where there is no sandbox."""
    answered = _asks_answered(session, path)

    def ready():
        text = gui_owner.trace_text(path)
        kinds = questions_opened(text)
        if len(kinds) > answered[0]:
            engines = engine and "taint asks command after " in text.split(APPROVE_OPEN)[answered[0]]
            if not kinds[answered[0]] and not (engines and no_sandbox_here()):
                raise AssertionError(
                    "a question opened that is not the one of a system with no sandbox (the trace has no %r "
                    "before it): the row is not about it and does not answer it:\n%s"
                    % (NO_SANDBOX_ASK, trace_tail_lines(text)))
            if not no_sandbox_here():
                raise AssertionError("the editor says no sandbox holds the command, and this host gives it one:\n"
                                     + trace_tail_lines(text))
            if not _takes_his_answer(session, text, answered[0]):
                return False
            answered[0] += 1
            session.key(key, delay=0.3)
        return len(kinds) == answered[0] and predicate()
    if not wait_until(session, ready, tmo, what=what):
        raise AssertionError("%s did not come within %s s:\n%s"
                             % (what, tmo, trace_tail_lines(gui_owner.trace_text(path))))
    return True


def _takes_his_answer(session, trace_text, nth):
    """Whether the question number @nth (from 0) of the trace has settled and takes the user's keys.  One that opened
    while they were in their file sleeps until they go to it: the session goes, once, and the next look answers."""
    said = trace_text.split(APPROVE_OPEN)
    before, after = said[nth], said[nth + 1]
    if gui_owner.QUESTION_SETTLED not in after:
        return False
    if QUESTION_SLEEPS in before and gui_owner.QUESTION_ARMED not in after:
        session.open_question_by_key()
        return False
    return True


def _asks_answered(session, path):
    """The session's own count, in a list of one, of the questions of the trace at @path a wait has answered."""
    if not hasattr(session, "asks_answered"):
        session.asks_answered = {}
    return session.asks_answered.setdefault(str(path), [0])


def wait_command_answering(session, path, tmo=60, nth=1):
    """wait_command for a run whose @nth command is asked about where no sandbox can hold it (wait_answering_asks)."""
    return wait_answering_asks(session, path, lambda: gui_owner.command_start(path, nth) is not None, tmo,
                               what="the run's command to start")


def questions_opened(trace_text):
    """For each question of approval the trace says opened, whether the editor said just before it that
    nothing holds the command on this system (the words of ai_taint_command_ask, in the trace)."""
    kinds = []
    said = False
    for line in trace_text.splitlines():
        if line.startswith(NO_SANDBOX_ASK):
            said = True
        elif line.startswith(APPROVE_OPEN):
            kinds.append(said)
            said = False
    return kinds


def wait_box_keys(session, path, line, tmo=60, count=1, he_opens_it=False):
    """Wait until the box reads keys: the trace at @path holds the settle
    @line @count times.  Raises AssertionError, with the trace's tail, when it
    does not.

    @line is one of the three settle lines of gui_owner (REVIEW_SETTLED,
    box_settled(what), asked(what)); any other line, the open line
    `changeset n=` among them, raises ValueError.  The open line is written
    before the question settles, and a key sent between the two is dropped,
    correctly, because it was typed before the question; a row that answers
    the box waits here and not on the open line.  A wait that fails raises
    instead of returning False, so a row that forgets to read the answer
    cannot send its key anyway.

    @he_opens_it: the user opens the review with Alt-A O before he answers it.  A
    review that came by itself takes no plain key, and a row that answers one
    must say so here."""
    if not gui_owner.is_settle_line(line):
        raise ValueError("%r is not a settle line (REVIEW_SETTLED, "
                         "box_settled(what), asked(what))" % line)
    if not wait_trace(session, path, line, tmo, count):
        raise AssertionError("%r never came %d time(s):\n%s"
                             % (line, count, trace_tail_lines(gui_owner.trace_text(path))))
    wait_question_readable(session, path, tmo)
    _he_opens_the_review(session, path, tmo, he_opens_it)


def review_he_did_not_ask_for(text):
    """Is the question the trace @text last settled a review in the place of what the user asked for, not armed yet?
    It takes no plain key and counts no second of silence."""
    at = text.rfind(gui_owner.QUESTION_SETTLED)
    opened = text.rfind("question opens", 0, at) if at >= 0 else -1
    return opened >= 0 and text.startswith(gui_owner.QUESTION_UNASKED, opened) and gui_owner.QUESTION_ARMED not in text[at:]


def _he_opens_the_review(session, path, tmo, he_opens_it):
    """A row that will answer a review its user did not ask for says that he opens it; no key of the driver's own
    ever does, or a letter that answers such a review by itself would not be seen."""
    if not review_he_did_not_ask_for(gui_owner.trace_text(path)):
        return
    if he_opens_it:
        session.open_question_by_key()
        assert wait_trace(session, path, gui_owner.QUESTION_ARMED, tmo), trace_tail_lines(gui_owner.trace_text(path))
    elif getattr(session, "goes_to_questions", False):
        raise AssertionError("this review came by itself and takes no plain key: a row that answers it says that the "
                             "user opens it (he_opens_it=True)")


def wait_question_readable(session, path, tmo=60):
    """Wait until the question the trace at @path last settled has been quiet
    for the full second after which a plain key answers it (the editor's own
    line, not a clock: a busy machine counts no silence).  Nothing is waited
    for when the trace has no question that settled."""
    def readable():
        text = gui_owner.trace_text(path)
        at = text.rfind(gui_owner.QUESTION_SETTLED)
        if at < 0 or gui_owner.QUESTION_QUIET in text[at:]:
            return True
        return review_he_did_not_ask_for(text)
    if not wait_until(session, readable, tmo, what="the question to be quiet for a second"):
        raise AssertionError("the question never counted its second:\n%s"
                             % trace_tail_lines(gui_owner.trace_text(path)))


QUESTION_SETTLE_LINES = (gui_owner.QUESTION_SETTLED, "box approve settled")   # the pane's question, the box's
ANSWER_YES_KEYS = "yY"      # the same key twice within a second is a held key, so the answers alternate


def answer_yes_to_questions(session, path, needle, expected, tmo=30):
    """Answer y to each of @expected questions, the n-th being the one whose line @needle is
    the n-th time in the trace at @path, once it is on the screen and takes a plain key.

    The wait is for the editor's own lines (the question put, settled, quiet for a second),
    never a sleep.  A question that does not come raises AssertionError, with the trace's tail."""
    def settled(n):
        text = gui_owner.trace_text(path)
        return sum(text.count(w) for w in QUESTION_SETTLE_LINES) >= n

    for n in range(1, expected + 1):
        if not wait_trace(session, path, needle, tmo, count=n):
            raise AssertionError("question %d (%r) was not put:\n%s"
                                 % (n, needle, trace_tail_lines(gui_owner.trace_text(path))))
        if not wait_until(session, lambda: settled(n), tmo, what="question %d settled" % n):
            raise AssertionError("question %d did not open:\n%s"
                                 % (n, trace_tail_lines(gui_owner.trace_text(path))))
        wait_question_readable(session, path, tmo)
        session.key(ANSWER_YES_KEYS[(n - 1) % len(ANSWER_YES_KEYS)], delay=1.0)


# The lines of the trace a failed wait shows, and the longest folder name
# shown whole: a deep workspace's 200-byte folders would otherwise fill the
# tail with one path and hide the lines that say what the editor did.
TRACE_TAIL_LINES = 40
TRACE_TAIL_NAME_BYTES = 24
_LONG_NAME = re.compile(r"[^/\s]{%d,}" % (TRACE_TAIL_NAME_BYTES + 1))


def _short_name(match):
    name = match.group(0)
    return "%s...(%d)" % (name[:TRACE_TAIL_NAME_BYTES], len(name))


def trace_tail_lines(text):
    """The last TRACE_TAIL_LINES lines of a trace, each long folder name cut
    to its first bytes and its length, for the message of a wait that failed."""
    lines = text.splitlines()[-TRACE_TAIL_LINES:]
    return "\n".join(_LONG_NAME.sub(_short_name, line) for line in lines)


def wait_review_answerable(session, path, tmo=30, he_opens_it=False):
    """Wait until the review of an assistant run can be answered: its answer
    is in the trace at @path (a list of changes, or the empty line) and, when
    it lists changes, its question has settled.  Raises AssertionError, with
    the trace's tail, at the deadline.

    A key typed after the list is painted but before the question settles is
    dropped, correctly, because it was typed before the question; an empty
    review asks nothing, so it has no settle.  A bare "changeset" would also
    be satisfied by the line of the waiting box of a slow git.

    @he_opens_it: as wait_box_keys has it."""
    if not wait_until(session, lambda: gui_owner.review_opened(gui_owner.trace_text(path)), tmo,
                      what="the review (a list or the empty line)"):
        raise AssertionError("the review never opened:\n%s" % gui_owner.trace_text(path)[-500:])
    if gui_owner.REVIEW_OPENED[0] in gui_owner.trace_text(path):
        wait_box_keys(session, path, gui_owner.REVIEW_SETTLED, tmo, he_opens_it=he_opens_it)


# The bytes the editor writes in one go while it paints (the
# `write(1, buf, 69)` a stalled editor was found in): what pty_holds offers
# at a time by default, so a row measures the pty the way the editor fills it.
EDITOR_WRITE_BYTES = 69


def pty_holds(write_bytes=EDITOR_WRITE_BYTES):
    """How many bytes a pty takes from a writer that nobody reads, written
    @write_bytes at a time, measured on this system.

    Opens a pty, sets the slave raw and non-blocking, writes until the
    kernel answers EAGAIN, closes both ends and returns the bytes taken.  A
    row that needs the editor to write more than the terminal holds measures
    it here instead of assuming a size: it differs between kernels and
    systems."""
    master, slave = pty.openpty()
    try:
        tty.setraw(slave)
        os.set_blocking(slave, False)
        taken = 0
        chunk = b"x" * write_bytes
        while True:
            try:
                taken += os.write(slave, chunk)
            except BlockingIOError:
                return taken
    finally:
        os.close(master)
        os.close(slave)


# Turns the editor is read after a held answer is released, before the row
# says the stop has not been drawn over the notice that is up.
STOP_BEHIND_NOTICE_TURNS = 3


def stop_waits_behind_notice(session, notice, line, tmo=12):
    """After a held answer is released with a notice window on top, check that
    the stop is kept behind the notice and shown once it closes.

    The editor is read for a few turns (a drain, not a sleep).  The notice
    must still be on the screen and no stop mark may be shown: a stop drawn
    over the notice, or one that closed it, fails here.  Enter then closes
    the notice, and the mark must come on ``line``, else the row fails here
    with the screen.  Returns the mark's line."""
    assert wait_screen(session, notice, tmo), \
        "the notice %r should be up:\n%s" % (notice, "\n".join(session.display()))
    for _ in range(STOP_BEHIND_NOTICE_TURNS):
        session._read_for(TURN_S, SETTLE_S * WAIT_SCALE)
    shown = "\n".join(session.display(drain=0))
    assert notice in shown, \
        "the stop must wait behind the notice, which is gone:\n%s" % shown
    assert session.mark_line() is None, \
        "the stop was drawn while the notice was up (mark on %s):\n%s" \
        % (session.mark_line(), shown)
    session.key("\r", delay=0.5)
    assert wait_until(session, lambda: session.mark_line() == line, tmo,
                      what="the stop marked on line %d" % line), \
        "the stop never came on line %d once the notice closed (mark on %s):\n%s" \
        % (line, session.mark_line(), "\n".join(session.display()))
    return session.mark_line()


def row_with(session, needle):
    """The first screen row containing ``needle``, or "" if none does.  For
    reading one widget's row (a field, a radio line) without pinning where
    the dialog landed."""
    return next((r for r in session.display() if needle in r), "")


def without_own_paths(text, tmp_path):
    """``text`` with the run's own folder prefix taken out, for an absence check.

    A trace line or a pane row names files by absolute path, and the folder
    pytest made for the run is named by whoever started it (``--basetemp``,
    a scratch folder called after the feature under test).  A check that a word
    does NOT appear then fails on the folder's name, not on the editor's
    behaviour.  Only the prefix ``tmp_path.parent`` (the folder the run's
    workspace, trace and state folders all sit in), in its given and resolved
    spelling, is removed; everything the editor wrote after it is kept, so the
    check still sees every word the editor produced."""
    prefixes = {str(tmp_path.parent), os.path.realpath(str(tmp_path.parent))}
    for prefix in sorted(prefixes, key=len, reverse=True):
        text = text.replace(prefix, "")
    return text


def title_pos(session, title):
    """(row, col) of ``title`` on the screen, or None.  A dialog's title sits
    on its top border, so this is where the box IS; compare two readings to
    assert a move, a re-centre or that a box stayed put."""
    for i, row in enumerate(session.display()):
        c = row.find(title)
        if c >= 0:
            return (i, c)
    return None


def checkbox_mark(session, label):
    """The "[ ]" / "[X]" glyph drawn in front of a checkbox ``label``.

    Reads the mark, not the whole row, so the comparison survives the row
    shifting (a moved or re-centred dialog) and still catches a toggle."""
    row = row_with(session, label)
    assert label in row, "no %r checkbox on screen:\n%s" % (label, "\n".join(session.display()))
    at = row.index(label)
    return row[at - 4:at - 1]


STATE_DIR_MODE = 0o700      # the editor keeps its state folder the user's alone
STATE_FILE_MODE = 0o600     # and each store in it


def write_user_store(path, text):
    """Write one of the editor's stores (start-commands, built-records) in
    the user's state folder, as the editor itself writes it: the folder and
    the file the user's alone, whatever the umask.  The editor never believes
    a store that group or others could write, so a test that wrote it with
    the umask (0664 under Debian's 002) would test a refused store instead
    of the answer it planted."""
    folder = os.path.dirname(str(path))
    os.makedirs(folder, exist_ok=True)
    os.chmod(folder, STATE_DIR_MODE)
    with open(str(path), "w") as fh:
        fh.write(text)
    os.chmod(str(path), STATE_FILE_MODE)


# -- reading the AI pane ------------------------------------------------------
#
# The pane is an ordinary framed window whose transcript is word-wrapped to the
# pane's present width before every paint (ai_pane_reflow in we_ai_ui.c).  A
# test that asserts a phrase the pane wrote must therefore read the pane's
# LOGICAL lines, not screen rows: once Messages shares the bottom strip the
# pane is half as wide and a line written at 76 columns spans two rows.
#
# The frame as pyte sees it: ncurses draws the borders in the alternate
# character set, so the horizontal line is "q", the top corners "l" / "k" and
# the bottom corners "m" / "j".
FRAME_HLINE_RUN = "qqq"
FRAME_TOP_LEFT = "l"
FRAME_TOP_RIGHT = "k"
FRAME_BOTTOM_LEFT = "m"
FRAME_SIDE = "x"


def rows_without_a_side(disp, top, inside, rows):
    """The rows of @rows where the box whose top border is row @top of @disp lacks its left or its right
    side.  @inside is a column between the box's corners."""
    left = disp[top].rfind(FRAME_TOP_LEFT + "q", 0, inside + 1)
    right = disp[top].find("q" + FRAME_TOP_RIGHT, inside) + 1
    assert 0 <= left < right, "no box's top border at row %d:\n%s" % (top, "\n".join(disp))
    return [y for y in rows if disp[y][left] != FRAME_SIDE or disp[y][right] != FRAME_SIDE]

# The debugger's own background colours, named here once.  Four test files
# used to carry a private copy of the mark search and three of them matched any
# greenish background instead of this exact colour, which can paint a green
# where the debugger never stopped.
CURRENT_LINE_BG = "brightgreen"
BREAKPOINT_BG = "red"
# A breakpoint the debugger has not confirmed is drawn as the outline of the
# red bar: the bar's red as the text colour, on the editor's own background.
UNCONFIRMED_BREAKPOINT_FG = "red"

PANE_NAME = "AI"
# ai_pane_width() wraps one column short of the interior (e.x - a.x - 2: the
# caret's column after the input text) and never wider than AI_PANE_MAX_COLS.
PANE_CARET_COLUMNS = 1
PANE_WRAP_MAX_COLS = 80
# The most pages pane_rows_with_history reads back: a guard against a pane
# that never reports its top, not a budget a row tunes.  Where a click lands
# to focus the pane is the second interior column of the first transcript row.
PANE_HISTORY_CEILING = 400
PANE_KEPT_ROWS = 1              # rows a PgUp keeps of the page below (WPE_PAGE_KEEP_ROWS)
PANE_TOP_CONFIRMATIONS = 2      # PgUp returning the same page this often is the top
PANE_CLICK_COLUMN = 2
PANE_CLICK_ROW = 2
KEY_PGUP = "\033[5~"
KEY_PGDN = "\033[6~"


def title_row(disp, name):
    """The screen row of window ``name``'s title bar, or -1 when it is not
    open.  The name must sit on a row of the frame's horizontal line, so a
    mention of the name inside a file or the pane's own text does not pass
    for the window."""
    for y, r in enumerate(disp):
        if " %s " % name in r and FRAME_HLINE_RUN in r:
            return y
    return -1


class PaneFrameNotWhole(AssertionError):
    """The title row of the window is on the screen but not whole: no corner
    of its own left of the title (the nearest one closes the window beside
    it), or none right of it.  Columns read from such a row would cut the
    window's rows through its neighbour or past its border."""


def pane_corners(title, name):
    """(left corner column, right corner column) of the window ``name`` on
    its title row ``title``, -1 for a corner that is not its own.  The left
    corner is the nearest one before the title with no other window's right
    corner between them, the right corner the first one after the title."""
    at = title.index(" %s " % name)
    x0 = title.rfind(FRAME_TOP_LEFT, 0, at)
    if x0 < 0 or FRAME_TOP_RIGHT in title[x0 + 1:at]:
        x0 = -1
    return x0, title.find(FRAME_TOP_RIGHT, at)


def pane_frame(disp, name=PANE_NAME):
    """(title row, left border column, right border column) of the pane
    ``name``; fails with the screen when the pane is not open, and raises
    PaneFrameNotWhole with the screen when its title row lacks a corner of
    its own.  The columns are found from the corners nearest the title, so
    the pane is read correctly whether it spans the terminal or shares the
    strip with Messages."""
    y = title_row(disp, name)
    assert y >= 0, "the %s pane is not open:\n%s" % (name, "\n".join(disp))
    x0, x1 = pane_corners(disp[y], name)
    if x0 < 0 or x1 < 0:
        raise PaneFrameNotWhole("the title row of %s has no corner of its own "
                                "on each side:\n%s" % (name, "\n".join(disp)))
    return y, x0, x1


def pane_frame_drawn(disp, name=PANE_NAME):
    """True once the pane ``name`` is open and its title row is drawn whole:
    its own corner left of the title and one right of it.  A row that reads
    the pane (pane_frame, pane_rows, pane_text_with_history) right after a
    wait for some text in it can catch the frame half painted; waiting for
    this first reads it whole."""
    y = title_row(disp, name)
    if y < 0:
        return False
    x0, x1 = pane_corners(disp[y], name)
    return x0 >= 0 and x1 >= 0


# How long a read of the pane waits for its frame to be drawn whole, on an
# idle machine (stretched by the wait scale): the rest of one repaint.
PANE_FRAME_WAIT_S = 10


def screen_with_frame_drawn(session, name=PANE_NAME):
    """The screen as the session shows it, once the frame of the window or
    box ``name`` is drawn whole.  A read that comes between two writes of
    one repaint finds the title row half drawn; the screen is then read on,
    as the editor writes the rest, until the frame is whole, and a frame
    that never becomes whole fails with the screen (PaneFrameNotWhole).  A
    screen that is whole at once is read without a wait."""
    disp = session.display()
    if pane_frame_drawn(disp, name):
        return disp
    drawn = wait_until(session, lambda: pane_frame_drawn(session.display(drain=0), name),
                       PANE_FRAME_WAIT_S, what="the %s frame drawn whole" % name)
    disp = session.display(drain=0)
    if not drawn:
        raise PaneFrameNotWhole("the title row of %s has no corner of its own on "
                                "each side after %s s of reading:\n%s"
                                % (name, PANE_FRAME_WAIT_S, "\n".join(disp)))
    return disp


def _whole_or_fail(picture, name):
    """@picture, which a row took earlier and asks again later (the screen
    before a revert against the one after it), once its frame of @name is whole;
    PaneFrameNotWhole with the picture otherwise.  A row that compares two
    pictures cannot read a fresh one, but it must not cut rows out of a
    picture that was half painted when it was taken."""
    if not pane_frame_drawn(picture, name):
        raise PaneFrameNotWhole("the picture has no whole frame of %s:\n%s"
                                % (name, "\n".join(picture)))
    return picture


def picture_pane_rows(picture, name=PANE_NAME):
    """The rows of pane @name in a picture taken earlier (see _whole_or_fail);
    the reader of a row that compares moments, in place of pane_rows (P6)."""
    return pane_rows(_whole_or_fail(picture, name), name)


def picture_pane_frame(picture, name=PANE_NAME):
    """(row, left column, right column) of pane @name in a picture taken
    earlier (see _whole_or_fail), in place of pane_frame (P6)."""
    return pane_frame(_whole_or_fail(picture, name), name)


def picture_box_text(picture, title):
    """The text of box @title in a picture taken earlier (see _whole_or_fail),
    in place of box_text (P6)."""
    return box_text(_whole_or_fail(picture, title), title)


def pane_rows_drawn(session, name=PANE_NAME):
    """The pane's rows as the session shows them, once its frame is drawn
    whole (see screen_with_frame_drawn)."""
    return pane_rows(screen_with_frame_drawn(session, name), name)


def read_box(session, title):
    """The text of the box titled ``title`` as the session shows it, once
    the box's frame is drawn whole (see screen_with_frame_drawn); the reader
    a row uses instead of cutting a box out of a display it read itself
    (rule P6).  Fails with the screen when no box has that title."""
    return box_text(screen_with_frame_drawn(session, title), title)


def pane_rows_if_drawn(disp, name=PANE_NAME):
    """The rows of the window ``name`` on the screen ``disp``, or None while
    it is not open or its frame is not drawn whole.  For the predicate of a
    wait: None is "not yet", so the wait goes on until the editor has drawn
    the frame, and the row never reads half a repaint."""
    if not pane_frame_drawn(disp, name):
        return None
    return pane_rows(disp, name)


def box_text_if_drawn(disp, title):
    """The text of the box ``title`` on ``disp`` (see box_text), or "" while
    the box is not open or its frame is not drawn whole: the predicate of a
    wait that looks for words in a box."""
    if not pane_frame_drawn(disp, title):
        return ""
    return box_text(disp, title)


def read_pane(session, name=PANE_NAME):
    """The pane's rows as the session shows them now, read once its frame is
    drawn whole: the reader a row uses instead of cutting rows out of a
    display it read itself (rule P6), which may be half painted.  A frame
    that never becomes whole fails with the screen (PaneFrameNotWhole)."""
    return pane_rows_drawn(session, name)


def pane_rows(disp, name=PANE_NAME):
    """The interior text of every row of the pane, top to bottom, down to
    its bottom border.  Trailing blanks are KEPT: every row is exactly as
    wide as the pane's interior, which is how pane_logical_lines learns the
    width the wrapper cut at.  rstrip() a row to compare it as text."""
    y, x0, x1 = pane_frame(disp, name)
    rows = []
    for r in disp[y + 1:]:
        if r[x0:x0 + 1] == FRAME_BOTTOM_LEFT:
            break
        rows.append("".join(screen_cells(r)[x0 + 1:x1]))
    return rows


def screen_cells(row):
    """A screen row as a list with one item for each column.  Pyte's row string gives a wide character, which
    takes two columns, one character, and a combining mark, which takes none, one more: what stands to the right
    of either would be counted in the wrong column."""
    cells = []
    for c in row:
        if cells and unicodedata.combining(c):
            cells[-1] += c
            continue
        cells.append(c)
        if unicodedata.east_asian_width(c) in "WF":
            cells.append("")
    return cells


def cell_width(row):
    """The columns a row of a screen takes."""
    return len(screen_cells(row))


def pane_wrap_width(rows):
    """The columns the pane wrapped its text to, from the interior width of
    its rows (see PANE_CARET_COLUMNS / PANE_WRAP_MAX_COLS)."""
    if not rows:
        return 0
    width = cell_width(rows[0]) - PANE_CARET_COLUMNS
    if width > PANE_WRAP_MAX_COLS:
        width = PANE_WRAP_MAX_COLS
    return width


ROW_MARK = "| "      # what the pane paints at the head of a row that goes on a line (WPE_AI_PANE_LEAD_GLYPH, a blank)


def strip_row_mark(row):
    """The row without the mark the pane paints at the head of a row that goes on a line."""
    if row.startswith(ROW_MARK):
        return row[len(ROW_MARK):]
    return row


def first_word(row):
    """The first word of a row, "" for a blank one."""
    words = row.split()
    if words:
        return words[0]
    return ""


def row_continues(row, next_row, width):
    """Does ``next_row`` carry on the line ``row`` began, by the wrapper's
    rule (ai_wrap_cut in we_ai_ui.c)?

    The wrapper cuts a row "up to and including the last space that fits
    (the space stays on the row, so the rows joined again read exactly as
    written), or a hard cut at the width inside a word longer than the
    row".  The break space cannot be told from the row's padding on the
    screen (the fill has the same attributes), so the same rule is read the
    way the user reads it: the row is full to the wrap width (a hanging
    break space or a hard cut), or the next row's first word would not have
    fitted after this row's last one -- which is exactly why the wrapper
    broke there.  A line that merely ends long, followed by a line opening
    with a long word, reads as one line too; that only ever merges two
    neighbours, it never loses or reorders text, so a phrase searched with
    ``in`` and an order of lines both hold."""
    text = row.rstrip()
    following = first_word(strip_row_mark(next_row))
    if not text or not following:
        return False
    if cell_width(text) >= width:
        return True
    return cell_width(text) + 1 + cell_width(following) > width


def row_is_hard_cut(row, width):
    """Was ``row`` cut inside one word longer than the pane (no space the
    wrapper could break after)?  Its continuation then glues on without a
    space, as the wrapper took none away."""
    text = strip_row_mark(row.rstrip())
    return cell_width(row.rstrip()) >= width and " " not in text.strip()


# A join the screen cannot tell: a row filled by one word was either cut inside
# it, or the word ends there and its space hangs past the margin.
EITHER_JOIN = "\0"


def settle_joins(line, phrases):
    """``line`` with each EITHER_JOIN decided: a space where one of ``phrases``
    reads with one there, else nothing (the word was cut)."""
    for phrase in phrases:
        if phrase in line.replace(EITHER_JOIN, ""):
            continue
        pieces = []
        for char in phrase:
            if char == " ":
                pieces.append("(?:%s? %s?|%s)" % (EITHER_JOIN, EITHER_JOIN, EITHER_JOIN))
            else:
                pieces.append(re.escape(char))
        found = re.search((EITHER_JOIN + "?").join(pieces), line)
        if found:
            line = line[:found.start()] + phrase + line[found.end():]
    return line.replace(EITHER_JOIN, "")


def pane_logical_lines(rows, phrases=()):
    """The rows of the pane joined back into the lines the pane wrote, each
    normalised to single spaces so a phrase can be searched with ``in``
    whatever width the pane had when it was painted.  Rows come from
    pane_rows (trailing blanks kept); a blank row is an empty line.
    ``phrases`` are the ones the caller looks for (see settle_joins)."""
    width = pane_wrap_width(rows)
    lines = []
    current = ""
    open_line = False
    hard = False
    for i, row in enumerate(rows):
        text = row.rstrip()
        if open_line:
            text = strip_row_mark(text)
        if open_line and hard:
            current = current + EITHER_JOIN + text
        elif open_line:
            current = current + " " + text
        else:
            current = text
        next_row = ""
        if i + 1 < len(rows):
            next_row = rows[i + 1]
        open_line = row_continues(row, next_row, width)
        hard = open_line and row_is_hard_cut(row, width)
        if not open_line:
            lines.append(settle_joins(" ".join(current.split()), phrases))
    return lines


def pane_says(pane, words):
    """Whether the text of the pane says @words, blanks aside.

    For a phrase beside a path: the length of the path moves the wrap, and a
    row that a path fills to its last cell is joined to the next one without
    the blank that stood there (the pane shows no difference between a word
    cut in two and a blank at the edge)."""
    return "".join(words.split()) in "".join(pane.split())


def box_text(disp, name):
    """The text of the box titled ``name``: the rows inside its frame, each
    with its blanks squeezed, joined by single spaces.  A phrase the box
    wrapped over two rows ("Save" at the end of one, "As" at the start of the
    next) is then found whole, wherever the wrap fell, which is what a long
    path above the sentence moves.  Fails with the screen when no box has that
    title."""
    y = title_row(disp, name)
    assert y >= 0, "no box titled %s:\n%s" % (name, "\n".join(disp))
    title = disp[y]
    at = title.index(" %s " % name)
    x0 = title.rfind(FRAME_TOP_LEFT, 0, at)
    x1 = title.find(FRAME_TOP_RIGHT, at + len(name) + 2)     # past the title, whose own letters may look like one
    if x0 < 0 or x1 < 0:
        raise PaneFrameNotWhole("the title row of the box %s has no corner of "
                                "its own on each side:\n%s"
                                % (name, "\n".join(disp)))
    lines = []
    for row in disp[y + 1:]:
        if row[x0:x0 + 1] == FRAME_BOTTOM_LEFT:
            break
        lines.append(" ".join(row[x0 + 1:x1].split()))
    return " ".join(line for line in lines if line)


def box_says(disp, name, phrase):
    """Whether the box titled ``name`` on screen ``disp`` contains ``phrase``
    once all whitespace is removed from both.  Returns False when no box
    titled ``name`` is open (uses title_row).  A row benefits from this when
    the test folder's name makes the path inside the box long enough to wrap
    a word at the box edge (e.g. 'b.prj' split as 'b.pr' / 'j was not opened.');
    the flat screen string then never has the whole phrase."""
    y = title_row(disp, name)
    if y < 0:
        return False
    text = box_text(disp, name)
    # Remove all whitespace from both the box text and the phrase
    text_compact = re.sub(r'\s+', '', text)
    phrase_compact = re.sub(r'\s+', '', phrase)
    return phrase_compact in text_compact


def click_into_pane(session, name=PANE_NAME):
    """Give the pane the focus with a mouse click (SGR 1006 press and
    release, 1-based cells) on its first transcript row, so PgUp/PgDn reach
    it.  The focus stays in the pane afterwards: a test that goes on to use
    its file window presses Esc, which leaves the pane the way the user
    does."""
    disp = session.display(drain=0)
    y, x0, _ = pane_frame(disp, name)
    col = x0 + PANE_CLICK_COLUMN
    row = y + PANE_CLICK_ROW
    session.key("\033[<0;%d;%dM" % (col, row), delay=0.2)
    session.key("\033[<0;%d;%dm" % (col, row), delay=0.3)


def missing_from_pane(rows, needles):
    """The needles (words or phrases) no logical line of ``rows`` holds."""
    text = "\n".join(pane_logical_lines(rows))
    return [n for n in needles if n not in text]


def pane_overlap(page, seen):
    """How many rows the bottom of ``page`` (an older view of the transcript)
    shares with the top of ``seen``: the longest k, 1 to len(page) - 1, with
    page[-k:] == seen[:k] and not all blank.  The pane keeps WPE_PAGE_KEEP_ROWS
    rows of the page below when PgUp moves a page (we_page.h), and a PgUp
    stopped by the top of the transcript moves less, so the rows two reads
    share are read off the rows and not assumed.  0 when they share none.

    The pane's own contract is tried first: when the last row of ``page`` is
    the first row of ``seen`` the overlap is that one row, not more.  A long
    path of one repeated letter makes several identical rows, and the longest
    match would take rows of the path for rows read twice.

    What the rows cannot settle: a page that was stopped by the top of the
    transcript and moved less than a page can share more rows than one with
    the page below, and when its last row also equals the first row below, the
    one row is taken and the rest are read twice (a path of identical rows
    across the top edge).  Only the pane's scroll position would tell the two
    apart, and the pane does not show it."""
    if page and seen and page[-1] == seen[0] and seen[0].strip():
        return PANE_KEPT_ROWS
    for k in range(min(len(page) - 1, len(seen)), 0, -1):
        if page[-k:] == seen[:k] and any(row.strip() for row in seen[:k]):
            return k
    return 0


def rows_above(page, seen):
    """``seen`` with the rows of the older ``page`` put above it, the rows
    they share counted once.  A long wrapped line that crosses a page edge
    is then read back as it was written, not with a row of it twice."""
    return page[:len(page) - pane_overlap(pane_still(page), pane_still(seen))] + seen


def needs_older_rows(rows, needle_words):
    """Must the pane be read further back for ``needle_words``?  Yes when a
    needle is missing, and also when a needle lies only in the logical line
    that begins on the first row read: that row may be the middle of a
    longer line whose start is above the view, and the phrase the row asserts
    would be cut there."""
    lines = pane_logical_lines(rows, needle_words)
    text = "\n".join(lines)
    below_the_first = "\n".join(lines[1:])
    first = lines[0] if lines else ""
    for needle in needle_words:
        if needle not in text:
            return True
        if needle in first and needle not in below_the_first:
            return True
    return False


class PaneHistoryCut(AssertionError):
    """The reader gave up before the top of the transcript: the pane never
    repeated a page within PANE_HISTORY_CEILING pages and a needle is still
    missing, so the transcript it holds is not whole."""


class PaneHistoryGap(AssertionError):
    """A PgUp moved the pane by more than a window: the page above shares no
    row with the view below it, so the rows between were never on screen and
    the transcript cannot be read whole.  The editor's paging contract (a page
    step keeps the row at the edge) is broken, which is a defect of the editor
    and not of the row reading it."""


class PaneNeverStill(AssertionError):
    """Rows kept arriving in the pane each time the reader went back to its
    bottom to read it again: the transcript was never at rest long enough to
    be read whole.  A run that is still going is waited for first."""


PANE_GROWTH_REREADS = 3         # times the pane is read again after rows arrived between two pages

# The live part of the status line a run keeps rewriting while nothing else moves: the editor writes
# "%s %c  %ds%s  (Esc cancels)", a label, a spinner glyph, two blanks and the seconds ("working /  4s").
# Only that shape is blanked: a row of the transcript that says "tests - 12s" is its own text.
PANE_LIVE_TICK = re.compile(r"(?<=[a-z)] )[|/\\-]  \d+s\b")


def pane_still(rows):
    """``rows`` with the live tick of a status line blanked, cell for cell,
    to compare two reads of a pane that did not move though the line that
    counts seconds was rewritten between them.  Only for comparing: what a
    row is given is the rows as they were drawn."""
    return [PANE_LIVE_TICK.sub(lambda m: " " * len(m.group()), row) for row in rows]


def pane_same_view(a, b):
    """Are the rows ``a`` and ``b`` one view of the pane, the live tick aside?"""
    return pane_still(a) == pane_still(b)


def pane_view(session, name=PANE_NAME):
    """The pane's rows as the history reader reads them: drawn whole."""
    return pane_rows_drawn(session, name)


class PaneLaidOutAgain(AssertionError):
    """The pane took another width each time the reader went back to its
    bottom to read it again: it never held still long enough to be read."""


PANE_RELAYOUT_REREADS = 2       # times the pane is read again after a new layout


def pane_same_width(page, seen):
    """Are ``page`` and ``seen`` rows of the same layout of the pane?  A pane
    laid out again (a turn ended and the chat took its narrower place) has
    rows of another width, which cannot be compared with the old ones."""
    return bool(page) and bool(seen) and cell_width(page[0]) == cell_width(seen[0])


def pages_share_no_row(page, seen):
    """Do ``page`` (an older view) and ``seen`` (the rows read below it) share
    no row?  A page step keeps the row at the edge, so the bottom rows of the
    page are the top rows of ``seen``, blank or not: a blank kept row is blank
    on both sides.  Only when no bottom of the page is a top of ``seen`` were
    rows passed over.  Rows of another width are not compared (the reader
    reads such a pane again, see pane_same_width), so they are not called a
    gap here."""
    if not pane_same_width(page, seen):
        return False
    page, seen = pane_still(page), pane_still(seen)
    for k in range(1, min(len(page), len(seen)) + 1):
        if page[-k:] == seen[:k]:
            return False
    return True


PANE_VIEW_LINE = re.compile(r"pane view top=(\d+) bottom=(\d+)")
PANE_VIEW_WAIT_S = 20     # the pane says where its view is within this of a paging key


def pane_views(session):
    """The (top, bottom) of every `pane view` line the session's own UI trace
    holds, in order: where the pane said its view was after each paging key
    (top 0 is the top of the transcript; top at or past bottom pins the
    input).  Empty for a session whose trace is not its own."""
    if not getattr(session, "ui_trace_is_own", False) or not session.ui_trace:
        return []
    return [(int(m.group(1)), int(m.group(2)))
            for m in PANE_VIEW_LINE.finditer(gui_owner.trace_text(session.ui_trace))]


EDITOR_PAGE_LINE = re.compile(r"binding context=\S.* action=Page (?:up|down)")


def pane_pages_by_editor(session):
    """How many page keys the editor's own table took, by the session's own UI
    trace: what moves a pane that holds a report and no conversation."""
    return len(EDITOR_PAGE_LINE.findall(gui_owner.trace_text(session.ui_trace)))


def pane_page_after(session, key, last_page, name=PANE_NAME):
    """The pane rows after ``key`` (PgUp or PgDn).  A session with a trace of
    its own waits for the pane's next `pane view` line, which the editor writes
    after the paint was asked, and reads the page then: no guess about a
    repaint still to come.  Without one, when the rows are still
    ``last_page``, the end of the transcript or a repaint still to come on a
    loaded machine, the screen is read again without another key (which
    would move a second page and lose the one between); the end is believed
    when it still shows the page it showed.  So is a pane that holds a report
    and no conversation: the editor's own paging moves it, and the trace names
    that action (`action=Page`) in place of a view."""
    if getattr(session, "ui_trace_is_own", False) and session.ui_trace:
        said, moved = len(pane_views(session)), pane_pages_by_editor(session)
        session.key(key, delay=0.0)
        gui_owner.wait_for(lambda: len(pane_views(session)) > said
                           or pane_pages_by_editor(session) > moved,
                           "the pane to say where its view is", PANE_VIEW_WAIT_S)
        if len(pane_views(session)) > said:
            return pane_view(session, name)
    else:
        session.key(key, delay=0.4)
    page = pane_view(session, name)
    rereads = 1
    while pane_same_view(page, last_page) and rereads < PANE_TOP_CONFIRMATIONS:
        page = pane_view(session, name)
        rereads += 1
    return page


def pane_to_bottom(session, name=PANE_NAME):
    """PgDn until the pane shows the same page twice, and the rows of that
    page: the bottom of the transcript, where a read starts again after the
    pane was laid out at another width."""
    page = pane_view(session, name)
    for _ in range(PANE_HISTORY_CEILING):
        below = pane_page_after(session, KEY_PGDN, page, name)
        views = pane_views(session)
        if pane_same_view(below, page) or (views and views[-1][0] >= views[-1][1]):
            return below        # the same page, or the pane said it is pinned to its input
        page = below
    raise PaneHistoryCut("the pane reported no bottom within %d pages"
                         % PANE_HISTORY_CEILING)


def pane_read_up(session, needle_words, rows, name=PANE_NAME):
    """``rows`` (the view the pane shows now) and the pages PgUp brings above
    them until no needle is missing or the top is reached; None when a page
    comes back at another width, so the caller reads the new layout again.
    Raises PaneHistoryGap for a step that passed over rows and
    PaneHistoryCut when the pane never reports a top."""
    seen = list(rows)
    last_page = list(rows)
    for _ in range(PANE_HISTORY_CEILING):
        page = pane_page_after(session, KEY_PGUP, last_page, name)
        if pane_same_view(page, last_page):
            return seen
        if not pane_same_width(page, seen):
            return None
        if pages_share_no_row(page, seen):
            raise PaneHistoryGap(
                "PgUp moved the pane by more than a window: the page above "
                "and the view below share no row, so the rows between were "
                "never on screen.\nabove:\n%s\nbelow:\n%s"
                % ("\n".join(page), "\n".join(seen)))
        seen = rows_above(page, seen)
        last_page = page
        if not needs_older_rows(seen, needle_words):
            return seen
        views = pane_views(session)
        if views and views[-1][0] == 0:
            return seen         # the pane said its view is at the top
    raise PaneHistoryCut(
        "the pane reported no top within %d pages and these needles are "
        "still missing: %s" % (PANE_HISTORY_CEILING,
                               missing_from_pane(seen, needle_words)))


def pane_rows_with_history(session, needle_words, *, name=PANE_NAME):
    """Every pane row now on screen plus, when needles are missing from
    them (or lie only on the first row's line, see needs_older_rows), the
    rows PgUp brings back into the view, up to the top of the transcript:
    the way the transcript is read once it is longer than the pane, however
    long the folder a row runs in makes its lines.  Each older page is
    merged by the rows it shares with what was read (rows_above), and paging
    stops at the top, where PgUp returns the page it returned before.  A
    needle asserted absent therefore reads the whole transcript.  When the
    pane never reports a top, PaneHistoryCut names the ceiling and the
    missing needles; a partial transcript is never returned in silence, and
    a PgUp whose page shares no row with the rows below raises
    PaneHistoryGap instead of gluing the two over a hole.  A page that comes
    back at another width (the pane was laid out again between two reads)
    drops the rows of the old layout: the pane is paged to its bottom and
    read again from there, PANE_RELAYOUT_REREADS times at most
    (PaneLaidOutAgain after).  Rows that arrived between two pages (a gap
    that is gone when the pane is read again from its bottom) are read again
    from the new bottom, PANE_GROWTH_REREADS times at most (PaneNeverStill
    after); a gap that is still there with the pane at rest, or that fewer
    rows than a page could not make, is the editor's and stays PaneHistoryGap.
    What a row is given is the rows as they were drawn.  The live tick of a status line ("working /  4s")
    is not a change of the page (pane_still).  The needles are the phrases the
    row asserts.
    The pane is clicked into first; see click_into_pane for the focus
    after."""
    rows = pane_rows_drawn(session, name)
    if not needs_older_rows(rows, needle_words):
        return rows
    click_into_pane(session, name)
    # The click gives the pane the focus, which can lay it out again (another
    # width beside a neighbour, the view pinned to its input row): the pages
    # PgUp brings are merged with the rows as they are after it.
    rows = pane_view(session, name)
    relayouts = grown = 0
    while True:
        try:
            seen = pane_read_up(session, needle_words, rows, name)
        except PaneHistoryGap:
            bottom = pane_to_bottom(session, name)
            if pane_same_view(bottom, rows) or not pages_share_no_row(rows, bottom):
                # The pane stood still, or fewer rows than a page arrived (some of the rows read
                # before are still on the bottom page): the rows were passed over by the editor.
                raise
            grown += 1          # rows arrived between two pages: read from the new bottom
            if grown > PANE_GROWTH_REREADS:
                raise PaneNeverStill(
                    "rows arrived in the pane each of the %d times it was read again from its "
                    "bottom:\n%s" % (PANE_GROWTH_REREADS + 1, "\n".join(bottom)))
            rows = bottom
            if not needs_older_rows(rows, needle_words):
                return rows
            continue
        if seen is not None:
            return seen
        relayouts += 1
        if relayouts > PANE_RELAYOUT_REREADS:
            raise PaneLaidOutAgain(
                "the pane was laid out at another width each of the %d times it was "
                "read again from its bottom" % (PANE_RELAYOUT_REREADS + 1))
        rows = pane_to_bottom(session, name)
        if not needs_older_rows(rows, needle_words):
            return rows


def pane_text_with_history(session, needle_words, *, name=PANE_NAME):
    """The pane's logical lines now visible plus the pages PgUp brings back
    while any of ``needle_words`` is still missing (see
    pane_rows_with_history), joined by pane_logical_lines: a phrase the pane
    wrote is found whether the pane wrapped it over two rows or it scrolled
    above the view.

    ``needle_words`` must be every phrase the row asserts on the result, each
    whole: a needle shorter than the asserted phrase can be found while the
    rest of the phrase is still above the view.  tests/check-test-paths.sh
    (rule P1) fails a row whose asserted phrase is not one of its needles."""
    rows = pane_rows_with_history(session, needle_words, name=name)
    return pane_logical_lines(rows, needle_words)


# The title row of a window, as pyte sees it: the corner "l", a run of the
# frame's horizontal line "q", the title between spaces (centred, or cut at
# its head with "..." when it does not fit: we_wind.c e_std_rahmen), the run
# again, the window number, and the zoom and close buttons, then "qk".
WINDOW_BUTTONS = "□ ✕"      # the zoom and close buttons of a window
WINDOW_BUTTONS_FROM_NUMBER = 3        # cells from the window number to them
TITLE_CUT_MARK = "..."
FRAME_FILL = "q"
ASCII_LAST = 0x7F
FRAME_CORNER_CHARS = "kjlmnqtuvwx"    # what may stand just left of a corner


class WindowTitle(collections.namedtuple("WindowTitle", "text elided")):
    """The title of the active window: ``text`` as the editor wrote it and
    ``elided`` when the editor cut it (it ends with TITLE_CUT_MARK), so a row
    that expects a whole name says that the editor, not the row, lost it."""
    __slots__ = ()


def window_buttons_on(row):
    """Does this screen row carry the zoom and close buttons of a window?
    True on the title row of the active window and of no other."""
    return WINDOW_BUTTONS in row


def _title_corner_at(row, buttons_at, after_frame_only):
    """The column of the first "l" before ``buttons_at`` that opens a run of
    the frame's line followed by the title, and (when ``after_frame_only``)
    that is at the row's start or follows a frame character; -1 when none."""
    for x in range(buttons_at):
        if row[x] != "l":
            continue
        if after_frame_only and x > 0 and row[x - 1] not in FRAME_CORNER_CHARS:
            continue
        rest = row[x + 1:buttons_at]
        run = len(rest) - len(rest.lstrip(FRAME_FILL))
        if 0 < run < len(rest):
            return x
    return -1


def _title_corner(row, buttons_at):
    """The column of the left corner of the window whose buttons start at
    ``buttons_at``: a window beside another has the other's edge (a scroll
    arrow, not a frame letter) before its corner, so the strict reading is
    tried first and the loose one second.  A letter "l" of a file name follows
    a space, not a frame letter, so the strict reading skips it."""
    corner = _title_corner_at(row, buttons_at, True)
    if corner < 0:
        corner = _title_corner_at(row, buttons_at, False)
    return corner


def _without_kind_mark(after_corner):
    """The row after the corner without the glyph that marks a window that is
    not a plain file (the padlock of a locked file, the wrench of a tool
    window such as Messages): it stands in the second cell, a wide character
    between the frame's line, and is not part of the title."""
    if after_corner.startswith(FRAME_FILL):
        rest = after_corner[len(FRAME_FILL):]
        if rest and ord(rest[0]) > ASCII_LAST:
            return rest[1:]
    return after_corner


def active_window_title(disp):
    """The WindowTitle of the active window on screen ``disp`` (the rows of
    session.display()), read by column: the corner of the row that carries
    the buttons, the frame's run after it, the title, the run and the window
    number before the buttons.  Never by a pattern on the frame letters: a
    file name with a "q" in it, or a long title the editor cut, has no
    pattern.  Fails with the screen when no window is active."""
    for row in disp:
        at = row.find(WINDOW_BUTTONS)
        if at < 0:
            continue
        corner = _title_corner(row, at)
        if corner < 0:
            continue
        number_at = at - WINDOW_BUTTONS_FROM_NUMBER
        middle = _without_kind_mark(row[corner + 1:number_at]).lstrip(FRAME_FILL)
        text = middle.rstrip(FRAME_FILL).strip()
        return WindowTitle(text, text.endswith(TITLE_CUT_MARK))
    raise AssertionError("no active window on screen:\n" + "\n".join(disp))


# A compiler's row names the file by its whole path: the screen has to hold
# that path and what the compiler says after it.  cols_for gives the width.
COMPILER_LINE_TAIL = 80    # ":3:13: error: 'undef_q' undeclared (first use ..."
SCREEN_ROW_MARGIN = 6      # frame, scrollbar and the cells the editor keeps


def cols_for(*texts, tail=0, at_least=COLS):
    """The screen width for a row that waits for ``texts`` on one screen
    row: ``at_least`` (COLS by default) when they fit, else the longest of
    them plus the ``tail`` the row adds after it (COMPILER_LINE_TAIL for a
    compiler's row) and the frame's margin.  The width follows the path the
    row waits for, not a constant that held while the test's folder was
    short."""
    longest = max([len(text) for text in texts] or [0])
    return max(at_least, longest + tail + SCREEN_ROW_MARGIN)


# The second of silence a question waits for is the editor's own (WPE_PAINT_QUIET_TICKS ticks of
# WPE_PAINT_QUIET_TICK_MS): it lasts the same on a slow machine, whatever the scale of the waits.
QUIET_SECOND_S = 1.0


class HisPace:
    """The one door for keys pressed at the user's own pace, for the terminal, X11 and Wayland sessions alike.

    The delay of key() is a wait: the scale stretches it, so that a slow machine has the time to paint.  A row
    about the editor's own second must not have it stretched: at scale 5 "a y 0.3 s after the question" came
    after 1.5 s, and the editor took it for an answer, as it should.  Here the pause is in real seconds, as a
    user's fingers are.  What the row then waits for it asks of an owner wait, which is stretched.

    A session gives _press_alone(key), which sends one key and waits for nothing."""

    def key_at_his_pace(self, *keys, pace=0.3):
        """Press each of @keys and let @pace real seconds go by after it."""
        for k in keys:
            self._press_alone(k)
            self.pause_at_his_pace(pace)
        return self

    def pause_at_his_pace(self, pace):
        """Let @pace real seconds go by: less than the editor's second, for a longer one is a wait."""
        if not 0 <= pace < QUIET_SECOND_S:
            raise ValueError("a pace of %s s: from %s s on it is a wait, which the scale stretches (key, wait_until)"
                             % (pace, QUIET_SECOND_S))
        self._real_time(pace)

    def _real_time(self, seconds):
        """Let @seconds go by as they are; a session that reads its editor meanwhile has its own."""
        time.sleep(seconds)


class WpeSession(HisPace, procinfo.ChildAsker):
    """A live wpe instance under a pyte-backed pty, with helpers to send
    keys, drive menus, save, and read back the file or the screen.

    ``running(name)`` is the one way a row finds a child of the editor by
    the program it is (a list of pids); it is not ``owned.running()``, the
    owner's bool for whether a process is alive.  ``exec_path`` is the PATH
    the editor was started with and ``asked`` the Program the last
    ``running(name)`` looked for, which ``process_report()`` prints.

    ``real_login=True`` is for the one kind of test that talks to a real
    `claude` CLI: it links the machine's ``~/.claude`` and ``~/.claude.json``
    into the session's HOME so that CLI finds its login.  Off by default,
    because the session's HOME is also the editor's workspace: with the link
    in place every process a test starts can read and write the user's
    credentials, settings and transcripts.  A test with a stub CLI never needs
    it."""

    goes_to_questions = False   # a session made without a start has no editor to go to

    # Set once a read of the terminal found its end (the editor left, or
    # closed its side); a wait then lets its turn go by (_rest_of_turn).
    master_closed = False
    # The driver's own copy of the terminal's slave side, kept open while the
    # editor may still have something to say (see _release_slave); None once
    # let go, and for a session that never had one.
    slave_fd = None
    # What the terminal master's number named when the session took it
    # (_note_master_identity); reads compare it with what the number names
    # now, as the owner's waited sources do.
    _master_identity = None
    # True when the row slows the editor down with a seam (slowed_on_purpose):
    # a pause of its output says nothing then, and a read lasts its whole time.
    _pauses_on_purpose = False

    @staticmethod
    def _refuse_account_login(login_home):
        """Refuse to link a login file that is, by its realpath, in this
        account's own home folder, unless the row is a live file's with the
        live gate open.  It is decided per file (``.claude``,
        ``.claude.json``) and not by the folder HOME names: a HOME in a
        scratch folder whose ``.claude`` is a link into the account's home
        still reaches the user's real login.  A row whose logins are files
        of its own (a fake login in its scratch) is testing the link, not
        the engine, and passes."""
        for name in LOGIN_NAMES:
            src = os.path.join(login_home, name)
            if os.path.lexists(src) and gui_owner.is_account_data(src) \
                    and not gui_owner.current().row_is_live():
                raise gui_owner.OwnerRefused(
                    "real_login=True would link %s, which is this account's "
                    "own login: allowed only to a row of a live file with "
                    "XWPE_TEST_LIVE=1 in the environment of the test run"
                    % src)

    @staticmethod
    def _link_real_login(real_home, workdir):
        """Link the machine's claude login into ``workdir`` (see real_login)."""
        for name in LOGIN_NAMES:
            src = os.path.join(real_home, name)
            dst = os.path.join(workdir, name)
            if os.path.exists(src) and not os.path.exists(dst):
                try:
                    os.symlink(src, dst)
                except OSError:
                    pass

    def __init__(self, workdir, seed, filename="t.c", cols=COLS, rows=ROWS,
                 wait=1.3, env_extra=None, real_login=False,
                 stdin_is_terminal=True, answer_server_start=False,
                 args=(), new_profile=False, inherit=(), expect_crash=None):
        """``args`` are command-line options put before the file name.
        ``expect_crash`` is the signal a row that crashes its editor on
        purpose names (``signal.SIGSEGV``): the editor starts with no core
        file allowed and the row fails unless it died of exactly that
        signal.  It must be given here, at start, so the limit is in place.
        A row that does not give it fails when its editor dies of a crash
        signal.
        ``inherit`` names the variables of the machine this row's editor may
        have on top of the owner's allow-list (an API key for a live row);
        everything else of the machine's environment stays out.
        ``new_profile=True`` leaves the session's HOME with nothing in it
        (the driver otherwise drops a syntax_def under ~/.xwpe, which makes
        it an existing profile), as the rows of the first-run question need.

        ``stdin_is_terminal=False`` feeds the editor's keys through a
        pipe while its screen stays on the pty, as under a desktop
        launcher: the editor's input is then not a terminal, so it has no
        terminal of its own to name.

        ``answer_server_start=True`` is for the rows that test what a real
        language server does (rust-analyzer, Metals): such a server runs the
        folder's build code, so the editor asks once per folder before it
        starts it, and these rows answer that box with Run it, as the user
        would once.  The box itself is tested by test_startplan_run.py."""
        self.answer_server_start = answer_server_start
        # The user of most rows waits for the assistant: when it asks in a
        # window he is not in, he goes to the question with the key the status
        # row names (go_to_a_waiting_question).  A row about the waiting
        # itself sets this to False.
        self.goes_to_questions = True
        self._pressed_since_act = False
        self._answer_is_next = False
        self.went_to_question = False       # his last key was the one that goes to a question
        self._going_to_question = False
        self._last_key = ""
        self._fds_closed = False
        self.workdir = workdir
        self.path = os.path.join(workdir, filename)
        # A bytes seed is written as it is (a row about line endings or a
        # NUL must say which bytes the editor opens); a str is text, as ever.
        if isinstance(seed, bytes):
            with open(self.path, "wb") as fh:
                fh.write(seed)
        else:
            with open(self.path, "w") as fh:
                fh.write(seed)
        self._make_screen(cols, rows)
        self.raw = bytearray()                  # every byte wpe emits, pre-parse
                                                # (pyte swallows OSC 52, so the
                                                # clipboard test scans this)
        self.master_fd, slave_fd = pty.openpty()
        self._note_master_identity()
        # The claude CLI backend reads its credentials from $HOME/.claude/ +
        # $HOME/.claude.json, so under HOME=workdir a real login is invisible
        # and a turn against the real CLI comes back "Not logged in".  Only a
        # test that asks for it (real_login) gets the machine's ones linked in;
        # if they do not exist (CI, no login) nothing is linked and that test
        # self-skips.  Every other test keeps a HOME with nothing of the
        # user's in it.  ~/.xwpe stays isolated either way.
        if real_login:
            login_home = os.path.expanduser("~")
            self._refuse_account_login(login_home)
            self._link_real_login(login_home, workdir)
        # Make the editor under test use THIS repo's syntax_def, not whatever
        # stale copy is installed on the machine: it reads $HOME/.xwpe/syntax_def
        # first and we set HOME=workdir, so drop the build-tree copy there.
        _synt = os.path.join(os.path.dirname(os.path.abspath(WPE_BIN)), "syntax_def")
        if os.path.exists(_synt) and not new_profile:
            _xd = os.path.join(workdir, ".xwpe")
            os.makedirs(_xd, exist_ok=True)
            shutil.copyfile(_synt, os.path.join(_xd, "syntax_def"))
        self._widen_rows_for_a_gate(workdir, env_extra)
        extra_env = session_env_extra(env_extra)
        self._pauses_on_purpose = slowed_on_purpose(extra_env)
        owner = gui_owner.current()
        if (answer_server_start or filename.endswith(SERVER_PROGRAM_SUFFIXES)) \
                and "XWPE_UI_TRACE" not in owner.merged_env(extra_env):
            # The editor says in its trace which java it chose and when the
            # start box takes a key; a session on a Scala file and one that
            # answers that box always have a trace, unless the row names its
            # own (in its extra_env or in its row_env).
            extra_env["XWPE_UI_TRACE"] = os.path.join(workdir,
                                                      SERVER_TRACE_NAME)
        self.input_fd = self.master_fd
        stdin_arg = None           # the pty: the editor's input is a terminal
        if not stdin_is_terminal:
            stdin_arg, self.input_fd = os.pipe()
        # The owner starts the editor: the pty is sized before the start and
        # is its controlling terminal, the environment is the owner's
        # allow-list (no display, no key of the machine's) and the row's own
        # extra_env, and the editor is ended, and what it left found, when
        # the session closes or the row ends.
        self.owned = gui_owner.Terminal.start(
            owner, WPE_BIN, list(args) + [filename], workdir, workdir,
            self.master_fd, slave_fd, (cols, rows), stdin_fd=stdin_arg,
            extra_env=extra_env, inherit=inherit,
            label="%s %s" % (os.path.basename(workdir), filename),
            on_output=self._take_output, expect_crash=expect_crash,
            read_in_waits=True)
        self.proc = self.owned.proc
        # Typed text goes in the codeset of the environment the editor was
        # really given (the owner's pinned locale under the row's own).
        self.typing_codec = typing_codec(self.owned.env)
        # The trace the editor was given (the row's, else the machine's);
        # None: there is no trace to read.
        self.ui_trace = self.owned.env.get("XWPE_UI_TRACE")
        # A trace the row named is this editor's alone; the machine's (a CI
        # shard's) is shared by every editor of the run.
        self.ui_trace_is_own = "XWPE_UI_TRACE" in owner.merged_env(extra_env)
        # The PATH the editor's execvp searches (None: the row removed it),
        # which running(name) looks a program up on.
        self.exec_path = self.owned.env.get("PATH")
        # The slave stays open here, for now: on macOS the last close of the
        # slave throws away what is still unread in the terminal, so an
        # editor that says its last words and leaves at once (a refused
        # start) would be heard by nobody.  _release_slave lets it go once
        # the editor has ended and its terminal has been read to the end.
        self.slave_fd = slave_fd
        if not stdin_is_terminal:
            os.close(stdin_arg)
        self._drain(wait)

    def _widen_rows_for_a_gate(self, workdir, env_extra=None):
        """Give a session that holds a program gate a Max. Columns that fits
        the gate's line.

        The gate's line (tests/program_gate.py) holds the gate's folder and
        its code on ONE line of the file, often hundreds of characters.  The
        editor cuts a line at Max. Columns into rows, and a row is not a
        line of the file: with the line wrapped, "line N" of a row is not
        the file's line N, the editor sends row + 1 to the debugger, and a
        breakpoint on a continuation row goes to its line's first row.  The
        rows that use a gate are about other things, so their editor is given
        a row wide enough to hold the line whole, in this one place.  A row
        that wrote an xwperc of its own keeps what it wrote: the width is
        added to the file unless the row set one."""
        import program_gate
        here = os.path.abspath(workdir)

        def related(gate_dir):
            """The gate is in the session's folder, or the session's folder
            is a folder the row made inside the gate's own (the row's
            workspace)."""
            home = os.path.dirname(os.path.abspath(gate_dir))
            return (home + os.sep).startswith(here + os.sep) \
                or (here + os.sep).startswith(home + os.sep)

        if not any(related(g.dir) for g in program_gate.ProgramGate.live):
            return
        # The editor reads its options from its HOME: the workdir, or the
        # HOME the row gave its session.
        program_gate.widen_options((env_extra or {}).get("HOME", workdir))

    def _make_screen(self, cols, rows):
        """Give the session its screen of @cols x @rows and what paints the
        editor's reads on it.  The owner's feeder paints them, so a character
        cut between two reads reaches the screen whole.  The owner never stops
        this feeder: it is handed _take_output, which keeps painting what the
        editor says as it leaves."""
        self.screen = SafeScreen(cols, rows)
        self.stream = _RepStream(self.screen)   # Stream + REP (CSI Pn b) handler
        self._paint = gui_owner.screen_feeder(self.stream)

    def _take_output(self, data):
        """Keep what the editor wrote: the raw bytes and the screen.  The
        session's own reads and the owner's, while the editor is ended, both
        come here, so nothing the editor says on its way out is lost.  A read
        that ends inside a character leaves its first bytes with the feeder
        until the rest comes: decoded alone they were replacement marks that
        pushed the rest of the row right, and the editor, which redraws only
        what changed, left the row that way."""
        self.raw.extend(data)
        self._paint(data)

    def _answer_server_box(self):
        """Run it, when the language server's start box is up and this
        session was made to answer it (see answer_server_start).  Called
        from _drain at every look, so a key sent with a long delay (a
        server's cold start) is answered at once, not after the delay."""
        if not getattr(self, "answer_server_start", False):
            return
        if SERVER_START_HEADING not in "\n".join(self.screen.display):
            self._server_box_answered = False
            return
        if (not getattr(self, "_server_box_answered", False)
                and server_start_reads_keys(getattr(self, "ui_trace", None))):
            self._server_box_answered = True     # once per box, until it closes
            os.write(self.input_fd, SERVER_START_RUN_IT.encode())

    # -- context manager -----------------------------------------------------
    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # -- internals -----------------------------------------------------------
    def _drain(self, timeout):
        """Read what the editor writes for up to ``timeout`` seconds (scaled).

        With SETTLE_S set, return early once output has arrived and the
        editor has then been silent for SETTLE_S: the screen has settled.
        """
        # A slower machine pauses longer between two paints, so the quiet
        # window stretches with the same factor as every other wait.
        self._read_for(timeout * WAIT_SCALE, SETTLE_S * WAIT_SCALE)

    def _note_master_identity(self):
        """Remember what the terminal master's number names now, so a read
        can tell the editor's terminal from another descriptor that later
        takes the number (see gui_owner.descriptor_identity).  The session
        notes it once, when it takes the terminal."""
        self._master_identity = gui_owner.descriptor_identity(self.master_fd)

    def _master_is_the_editors_terminal(self):
        """True while the master's number still names the terminal this
        session took.  A row that closes the master itself leaves the number
        free, and the next descriptor the row opens may take it; reading the
        number alone would paint that descriptor's bytes onto the editor's
        screen."""
        return gui_owner.descriptor_identity(self.master_fd) == self._master_identity

    def _read_for(self, seconds, settle):
        """Read what the editor writes for @seconds, as they are (no scale),
        returning early once output has arrived and @settle seconds of quiet
        have followed.

        The scale is for ceilings.  The grain of looking (TURN_S in
        wait_until) is read through here unscaled, so that a state shown for
        a second is not missed between two looks on a slow machine.  An
        editor slowed on purpose is silent in the middle of its work: its
        quiet ends no read."""
        if self._pauses_on_purpose:
            settle = 0
        deadline = time.time() + seconds
        last_output = None
        while time.time() < deadline:
            gui_owner.ROW_CLOCK.check()
            self._answer_server_box()
            # Asked BEFORE the look at the terminal: whatever the editor
            # wrote has reached the terminal by the time it has ended, so a
            # look that then finds nothing has found all of it.
            ended = self._editor_has_ended()
            # A turn shorter than the poll is honoured: never select past
            # the end of the read.
            poll = min(DRAIN_POLL_S, max(deadline - time.time(), 0))
            if settle and last_output is not None:
                quiet_left = last_output + settle - time.time()
                if quiet_left <= 0:
                    return
                poll = min(poll, quiet_left)
            if self.master_closed or not self._master_is_the_editors_terminal():
                self.master_closed = True
                return          # the terminal is gone: nothing to read
            r, _, _ = select.select([self.master_fd], [], [], poll)
            if r:
                try:
                    data = os.read(self.master_fd, 65536)
                except OSError:
                    data = b""
                if not data:
                    self.master_closed = True
                    if ended:
                        self._release_slave()
                    break
                self._take_output(data)
                last_output = time.time()
            elif ended:
                self._release_slave()

    def _editor_has_ended(self):
        """True once the editor process is known to have ended.

        A session that keeps the clock of a terminal and has no editor (the
        stand-ins of the wait rows) has nothing that can end, so a wait on
        it never takes the end of an editor for the end of what is to be
        read."""
        proc = getattr(self, "proc", None)
        return proc is not None and proc.poll() is not None

    def _release_slave(self):
        """Let go of the driver's copy of the terminal's slave side, once the
        editor has ended and a look at its terminal found nothing more.

        A row that checks what a refused or crashing editor said as it left
        (the one line of a refused start, the last paint before a crash)
        reads it all on a system whose terminals drop unread bytes at the
        last close of the slave: the driver's copy keeps the slave open
        until then.  After it, a read of the master reports the end of the
        terminal as it always did (master_closed), so a wait lets its turns
        go by instead of looking again at once."""
        if self.slave_fd is None:
            return
        fd, self.slave_fd = self.slave_fd, None
        try:
            os.close(fd)
        except OSError:
            pass

    def osc52_payload(self):
        """Decode the most recent OSC 52 "set clipboard" sequence wpe emitted
        (ESC ] 52 ; c ; <base64> BEL), or None. Used to assert that a plain
        Copy pushed the selection to the OS clipboard."""
        raw = bytes(self.raw)
        marker = b"\033]52;c;"
        i = raw.rfind(marker)
        if i < 0:
            return None
        j = raw.find(b"\a", i)
        if j < 0:
            return None
        try:
            return base64.b64decode(raw[i + len(marker):j]).decode("utf-8", "replace")
        except Exception:
            return None

    # -- input ---------------------------------------------------------------
    def _note_pressed(self, k):
        """Keep whether he has pressed keys since his last act (the Enter or
        Alt-S that sent a request, a key of the assistant's menu, the answer
        to a question), as the editor counts them."""
        act = k in ("\r", "\033s", ALT.AI) or self._last_key == ALT.AI or self._answer_is_next
        self._pressed_since_act = not act
        self._answer_is_next = False
        self.went_to_question = False
        self._last_key = k

    def open_question_by_key(self):
        """Alt-A O: go to the assistant's question that waits.  The next key
        answers it."""
        self._going_to_question = True
        try:
            self.key(ALT.AI, delay=0.3)
            self.key("o", delay=0.8)
        finally:
            self._going_to_question = False
        self._pressed_since_act = False
        self._answer_is_next = True
        self.went_to_question = True

    def go_to_a_waiting_question(self, typed_on=None):
        """What a user who waits for the assistant does when the status row
        says that it asks: he goes to the question with the key it names.

        A question whose window is not in front never takes a key typed in
        his file, so a row that starts a run from a file and answers its
        questions needs this step; it is made here, once, by the words on the
        screen.  Nothing is pressed for a user who has typed on since his last
        act, until the row waits for something (@typed_on, by default what his
        keys say)."""
        if typed_on is None:
            typed_on = self._pressed_since_act
        if not self.goes_to_questions or self._going_to_question or typed_on:
            return
        row = self.screen.display[-1]
        # A review that stands where he asked for something else has words of its own there and is never opened
        # here: the row says that the user opens it (wait_box_keys, he_opens_it).
        for starts, ends in ((ASKS_ROW, " to answer"), (REVIEW_ROW, " to open it")):
            if row.strip().startswith(starts) and row.rstrip().endswith(ends):
                self.open_question_by_key()
                return

    def key(self, *keys, delay=0.45):
        """Send raw key strings, draining wpe output after each. Every key is
        written to the pty as given: no keyboard layer lies between the
        harness and the editor, on any system."""
        for k in keys:
            self._press_alone(k)
            self._drain(delay)
            self.go_to_a_waiting_question()
        return self

    def _press_alone(self, k):
        """Send the one key @k and wait for nothing."""
        self._note_pressed(k)
        send_reading(self.input_fd, typed_bytes(k, self.typing_codec), self._drain)

    def _real_time(self, seconds):
        """Read what the editor writes for @seconds, as they are and to their end."""
        self._read_for(seconds, 0)

    def burst(self, *keys, delay=0.45):
        """Send every key in ONE write, with no drain between them, then
        drain for @delay.

        For a row that must act inside a time the product bounds by itself
        (an adapter's disconnect, an end grace): the keys land together
        whatever the speed of the host, so the row never races the bound, and
        the row reads the order of what happened from the editor's trace
        instead of from a clock.

        A burst never crosses a question: the keys are taken as typed ahead,
        so one that would answer a dialog the burst itself opens would be
        eaten by it.  Use it only for keys the editor takes as a menu or an
        edit, never for the answer to a question.

        A lone Esc that is not the last key is refused: with the escape delay
        the editor reads Esc and the next byte in the same write as Alt plus
        that byte, so the row would send something it did not mean."""
        for position, k in enumerate(keys):
            if k == "\033" and position != len(keys) - 1:
                raise ValueError("a lone Esc may only end a burst: with the "
                                 "next key in the same write it reads as Alt")
        for k in keys:
            self._note_pressed(k)
        os.write(self.input_fd, typed_bytes("".join(keys), self.typing_codec))
        self._drain(delay)
        self.go_to_a_waiting_question()
        return self

    def paste(self, text, when_stalled):
        """Type ``text`` as fast as the editor takes it, draining its
        output meanwhile.  ``when_stalled()`` is called once, when the
        editor has taken nothing for PASTE_STALL_S or the whole text is
        written, whichever comes first.  Returns the bytes written."""
        data = typed_bytes(text, self.typing_codec)
        done = 0
        told = False
        last_progress = time.time()
        deadline = time.time() + PASTE_TIMEOUT_S * WAIT_SCALE
        os.set_blocking(self.input_fd, False)
        try:
            while done < len(data) and time.time() < deadline:
                _, writable, _ = select.select([], [self.input_fd], [],
                                               PASTE_POLL_S)
                if writable:
                    try:
                        done += os.write(self.input_fd,
                                         data[done:done + PASTE_CHUNK])
                        last_progress = time.time()
                    except BlockingIOError:
                        pass
                if not told and time.time() - last_progress > PASTE_STALL_S:
                    when_stalled()
                    told = True
                self._drain(PASTE_POLL_S)
        finally:
            os.set_blocking(self.input_fd, True)
        if not told:
            when_stalled()
        return done

    def paste_all(self, text):
        """Type ``text`` as one write as fast as the editor takes it, reading
        and dropping what it paints meanwhile so it never blocks on its
        output.  For a paste of megabytes, which ``paste`` (a chunk every
        poll, the screen kept) would take an hour to write.  The screen the
        session keeps is not updated: follow it with a key that repaints, or
        a save."""
        data = typed_bytes(text, self.typing_codec)
        done = 0
        os.set_blocking(self.input_fd, False)
        deadline = time.time() + PASTE_ALL_TIMEOUT_S * WAIT_SCALE
        try:
            while done < len(data) and time.time() < deadline:
                readable, writable, _ = select.select(
                    [self.master_fd], [self.input_fd], [], PASTE_POLL_S)
                if readable:
                    try:
                        os.read(self.master_fd, PASTE_ALL_BLOCK)
                    except BlockingIOError:
                        pass
                if writable:
                    try:
                        done += os.write(self.input_fd,
                                         data[done:done + PASTE_ALL_BLOCK])
                    except BlockingIOError:
                        pass
        finally:
            os.set_blocking(self.input_fd, True)
        assert done == len(data), "the editor took %d of %d bytes" % (done, len(data))

    def resize(self, cols, rows, delay=0.6):
        """Resize the terminal: set the pty window size (the kernel sends
        SIGWINCH to wpe, which is its controlling terminal) and the pyte
        screen to match, then drain the repaint.  This is the one sanctioned
        way to drive the ncurses KEY_RESIZE -> resizeterm ->
        e_relayout_windows path, the terminal peer of an X11 ConfigureNotify /
        a Wayland xdg configure; do not kill(SIGWINCH) on top of it, a second
        KEY_RESIZE can double the relayout and hide ordering bugs."""
        gui_owner.set_pty_size(self.master_fd, cols, rows)
        try:
            self.screen.resize(rows, cols)
        except Exception:
            pass
        self._drain(delay)
        return self

    def menu(self, alt_seq, item, delay=0.45):
        """Open a top-level menu (ALT.<X>) and pick an item by its letter."""
        return self.key(alt_seq, item, delay=delay)

    def _file_identity(self, path=None):
        """file_identity of @path, the edited file when None."""
        return file_identity(path or self.path)

    def _save_is_done(self, before, path):
        """save_is_done for this session's editor."""
        return save_is_done(self.proc.pid, before, path)

    def _await_rewrite(self, before, path=None):
        """Wait, on the owner's scaled deadline, until the file at @path (the
        edited file when None) is no longer what @before recorded and the
        editor has finished writing it; assert it, naming the file."""
        path = path or self.path
        landed = wait_until(self, lambda: self._save_is_done(before, path),
                            tmo=SAVE_LANDS_S,
                            what="the editor to rewrite %s" % path)
        assert landed, ("the save did not rewrite %s within %s s (scaled): "
                        "the row would read the text from before the save; a "
                        "row that expects no write passes lands=False"
                        % (path, SAVE_LANDS_S))

    def saved_text(self, key=F2_KEY, lands=True, delay=0.45, path=None):
        """Press the save key and return the file once the editor has
        written it.

        For a row that reads what it just saved.  The editor fsyncs, so on a
        loaded host the write lands later than any fixed pause after the
        key; this records the file's identity, sends @key, waits (scaled, by
        wait_until) until the identity changed and the editor let go of the
        file (it rewrites in place, so a changed identity alone can be a
        half-written file) and only then reads.  A save
        that never lands fails the row naming the file, instead of handing
        back the text from before the save.

        @path names the file the key saves when it is not the session's
        own (another window's file); it is the file waited for and read.

        @lands=False sends the key without the wait, for a row that expects
        the editor NOT to write (a refusal, an unmodified buffer) and so has
        no change to wait for; it then reads the file as it is."""
        path = path or self.path
        before = self._file_identity(path)
        self.key(key, delay=delay)
        if lands:
            self._await_rewrite(before, path)
        return self._read_file(path)

    def save(self, lands=True, path=None):
        """File -> Save, returning once the editor has written the file.

        Waits for the write like saved_text, so a row that reads the file
        straight after (text() or disk()) never sees the text from before
        the save.  @path names the file the Save writes when it is not the
        session's own (the front window's file).  @lands=False is the raw
        key for a row that expects no write (a refusal, a save that asks a
        question, an unmodified buffer); that row reads the file as it is."""
        path = path or self.path
        before = self._file_identity(path)
        self.key(ALT.FILE, "s", delay=0.5)
        if lands:
            self._await_rewrite(before, path)
        return self

    @staticmethod
    def _read_file(path):
        """@path's text, newlines untranslated (see text())."""
        with open(path, newline="") as fh:
            return fh.read()

    # -- output --------------------------------------------------------------
    def text(self):
        """The file as written to disk (call save() or saved_text() first,
        never a bare save key: see tests/check_saved_text.py).  Newlines are
        not translated (newline=""), so a CR LF the editor wrote comes
        back as CR LF and a lone CR stays a lone CR; a file that really
        holds LF compares as before."""
        with open(self.path, newline="") as fh:
            return fh.read()

    def disk(self):
        """The file's bytes as written to disk (call save() first), for a
        test that needs the raw bytes rather than decoded text."""
        with open(self.path, "rb") as fh:
            return fh.read()

    def display(self, drain=0.6):
        """The current pyte screen as a list of row strings.

        Drains pending pty bytes for up to ``drain`` seconds first so a caller
        that did `time.sleep(N)` after a key (instead of `key()`'s built-in
        drain) still sees output that arrived during the sleep.  Without this
        the slower-to-compile/run macOS pipeline left the run's "XQZ42",
        "End output" and "Return-Code" lines stuck in the kernel pty buffer
        and the display showed the pre-run snapshot."""
        if drain > 0:
            self._drain(drain)
            self.go_to_a_waiting_question()
        return self.screen.display

    def cell_bg(self, y, x):
        """Background colour name of the cell at row y, col x (pyte parses the
        SGR colour the terminal emitted, e.g. 'red').  'default' if unstyled."""
        return self.screen.buffer[y][x].bg

    def row_has_bg(self, y, bg):
        """True if any cell on row y has background colour `bg` -- used to find
        an inline mark without pinning the exact column."""
        row = self.screen.buffer[y]
        return any(row[x].bg == bg for x in range(self.screen.columns))

    def source_rows(self, drain=0.0):
        """Screen rows of the text area of the source window in front: between
        its top border and its bottom border below it, so Messages and Watches
        are left out.  The row of source line N as drawn is the Nth of them.

        The first window starts on row 1, column 0, or lower and further in
        where the windows before it were closed.  A window cascaded over it
        starts one row down and one column in, its title row drawn right after
        the side of the one behind; the last such border drawn is the window
        in front."""
        disp = self.display(drain=drain)
        top, left = self._first_window_corner(disp)
        while top + 1 < len(disp):
            row = disp[top + 1][left:]
            if not (row.startswith(FRAME_SIDE + FRAME_TOP_LEFT)
                    and _without_kind_mark(row[2:]).lstrip().startswith(FRAME_FILL * 2)):
                break
            top, left = top + 1, left + 1
        last = len(disp) - 1
        for y in range(top + 1, len(disp)):
            if disp[y][left:].startswith(FRAME_BOTTOM_LEFT):
                last = y
                break
        return range(top + 1, last)

    @staticmethod
    def _first_window_corner(disp):
        """Row and column of the top left corner of the rearmost window drawn
        in @disp: below the menu bar and the rows no window covers."""
        for top in range(1, len(disp)):
            row = disp[top].lstrip()
            if row.startswith(FRAME_TOP_LEFT):
                return top, len(disp[top]) - len(row)
            if row:
                break
        return 1, 0

    def rows_with_bg(self, bg, drain=0.0):
        """Screen rows of the source window carrying background colour `bg`.

        The border columns are skipped: they hold the box drawing, not text."""
        rows = []
        for y in self.source_rows(drain=drain):
            row = self.screen.buffer[y]
            if any(row[x].bg == bg for x in range(1, self.screen.columns - 1)):
                rows.append(y)
        return rows

    def rows_with_fg(self, fg, drain=0.0):
        """Screen rows of the source window carrying text of foreground colour
        `fg`, as rows_with_bg does for a background.

        The border columns are skipped: they hold the box drawing, not text."""
        rows = []
        for y in self.source_rows(drain=drain):
            row = self.screen.buffer[y]
            if any(row[x].fg == fg and row[x].data.strip()
                   for x in range(1, self.screen.columns - 1)):
                rows.append(y)
        return rows

    def unconfirmed_breakpoint_lines(self, fg=UNCONFIRMED_BREAKPOINT_FG,
                                     drain=0.0):
        """The source lines drawn as an unconfirmed breakpoint: the bar's red
        (or `fg`, when the colour file sets another) as the text colour, on
        the editor's background rather than on red."""
        lines = []
        for y in self.rows_with_fg(fg, drain=drain):
            row = self.screen.buffer[y]
            if not any(row[x].bg == BREAKPOINT_BG
                       for x in range(1, self.screen.columns - 1)):
                lines.append(self.source_line_of(y))
        return lines

    def mark_line(self, drain=0.0):
        """The source line carrying the debugger's current-line mark, or None.

        This is where a stop is visible to the user.  The status row cannot
        answer that on its own, because it also shows the line the cursor was
        already on before Run."""
        rows = self.rows_with_bg(CURRENT_LINE_BG, drain=drain)
        if not rows:
            return None
        return self.source_line_of(rows[0])

    def breakpoint_lines(self, drain=0.0):
        """The source lines the margin marks as breakpoints."""
        return [self.source_line_of(y)
                for y in self.rows_with_bg(BREAKPOINT_BG, drain=drain)]

    def source_line_of(self, y):
        """The source line drawn on screen row @y of the source window in
        front, counted from the first line the window shows."""
        return y - self.source_rows().start + 1

    def row_of_source_line(self, line):
        """The screen row source line @line is drawn on: source_line_of, back."""
        return self.source_rows().start + line - 1

    def hang_up(self):
        """Close the terminal's master side, as a closed terminal window does.

        The editor's side then gets a hangup.  Later waits read nothing from
        the terminal (master_closed) and still look at the row clock and the
        waited sources; close() does not close the number a second time."""
        if self.master_closed:
            return
        self.master_closed = True
        self._close_terminal_fds()

    def alive(self):
        """True while wpe is still running healthily."""
        return self.proc.poll() is None

    def kill_editor(self, sig=signal.SIGKILL):
        """Kill the editor with @sig on purpose, declaring it first: the row
        passes only when the editor is found dead of exactly that signal,
        and an editor that dies of anything else still fails it."""
        self.owned.expect_crash(sig)
        os.kill(self.proc.pid, sig)

    def ended_within(self, tmo, what="the editor to end"):
        """Wait for the editor to end, up to @tmo seconds (stretched by the
        wait scale), and return its exit code.  A row that asserts the editor
        closed after a key reads this and not alive(): one read right after
        the key sees the editor still on its way out on a loaded machine.
        The failure names what was waited for and the scale.  A row that
        waits for the editor to end by itself declares that it may end with
        a failure code (expect_exit); a signal is never accepted."""
        self.owned.expect_exit()
        end = _wait_deadline(tmo)
        while self.proc.poll() is None:
            if time.time() >= end:
                raise gui_owner.OwnerTimeout(
                    "waited %.1f s (scale %.1f) for %s; the editor is still running: %s"
                    % (tmo * WAIT_SCALE, WAIT_SCALE, what, procinfo.where_it_stands(self.proc.pid)))
            started = time.time()
            self._read_for(TURN_S, SETTLE_S * WAIT_SCALE)
            gui_owner.read_waited_sources()
            _rest_of_turn(self, started)
        # It may have ended after the turn's last look: its last words are
        # still in the terminal, and the row reads the screen next.
        self._read_for(TURN_S, SETTLE_S * WAIT_SCALE)
        return self.proc.returncode

    def process_report(self):
        """What to add to the message of a check that looked for a child of
        the editor and did not find it: the processes below the editor as
        the helpers and the system's table describe them, and the last lines
        of the editor's own trace (when the session writes one, the file
        XWPE_UI_TRACE names), where a program that could not be started says
        which step failed and why."""
        return "%s\n%s" % (procinfo.describe_children(self.proc.pid,
                                                       self.asked),
                           ui_trace_tail(self.ui_trace))

    def exit_code(self):
        return self.proc.poll()

    def run_folder(self):
        """The temporary folder this editor made for its run, as it said it in
        its own trace when the session writes one, else the one folder in the
        editor's own TMPDIR.  None before the editor has made it.

        A trace shared with other editors (the machine's, one file for a whole
        shard) is never read: its last line may be another row's editor."""
        if self.ui_trace_is_own:
            found = run_folder_from_trace(self.ui_trace)
            if found:
                return found
        return run_folder_in_tmpdir(self.owned.env.get("TMPDIR"))

    def close(self):
        """End the editor through the owner and return its exit status as it
        was before (None while it ran).

        The owner ends it (SIGTERM, the editor's own ladder, SIGKILL), reading
        its terminal meanwhile, then finds and ends what it left.  What it
        left errors the row when the row ends, not here: close() runs in the
        exit of a ``with`` block, where an error would replace the failure
        the row itself had."""
        code = self.proc.poll()
        # Before the owner ends the editor: its final read of the terminal
        # waits for the terminal's end, which a slave kept open here would
        # push out to the end of that read's deadline.
        self._release_slave()
        self.owned.end_for_row()
        self._close_terminal_fds()
        self._end_programs_left_under_a_server()
        return code

    def _close_terminal_fds(self):
        """Close the terminal's master side and the keys' pipe, once: a
        second close() must not close a number the process has since been
        given for something else.  A session that let its terminal go reads
        nothing more (master_closed), so a later descriptor that takes the
        number is never read as the editor."""
        if self._fds_closed:
            return
        self._fds_closed = True
        self.master_closed = True
        for fd in {self.master_fd, self.input_fd}:
            try:
                os.close(fd)
            except OSError:
                pass

    def server_program(self):
        """The Program the build server's JVM runs as for this session, as
        the editor chose it (None before it has said)."""
        path = self.exec_path or procinfo.EXECVP_DEFAULT_PATH
        return server_program(self.workdir, self.ui_trace, path)

    def _end_programs_left_under_a_server(self):
        """End the program a shared build server ran for this session.

        A Scala session's program is started by the build server (Bloop),
        which other editors share and which is outside the editor's
        process group, so the group kill above never reaches it; and a
        program the editor was killed beside, held at a breakpoint, stays
        suspended for as long as the server runs.  Only a JVM whose
        working directory is this session's own folder is ended, never the
        server and never another session's program."""
        if not self.path.endswith(SERVER_PROGRAM_SUFFIXES):
            return
        if not procinfo.has_procfs():
            return
        jvm = self.server_program()
        if jvm is None:
            return                  # the editor never chose a JDK: no program
        for pid in procinfo.processes_running(jvm, self.workdir):
            try:
                os.kill(pid, 9)
            except ProcessLookupError:
                pass
        deadline = time.time() + SERVER_PROGRAM_GONE_S
        while (procinfo.processes_running(jvm, self.workdir)
               and time.time() < deadline):
            time.sleep(SERVER_PROGRAM_POLL_S)


# --- The fit oracle ----------------------------------------------------
#
# What a text that does not fit its cells becomes, in Python, for the rows
# that read the screen.  It is the same rule as the C owner (we_fit.c); the
# case table tests/data/path-fit-cases.tsv is read by both, so a change to
# one copy alone turns tests/test_fit.c or tests/test_fit_oracle.py red.
# `WindowTitle.elided` stays a diagnostic: a name may hold "..." itself, so a
# row asserts equality with this oracle, never "holds the mark".

FIT_MARK = b"..."
FIT_MARK_CELLS = 3
FIT_MARK_SLASH = 4            # ".../"
FIT_GLUE = 5                  # "/.../"
FIT_MIDDLE_MIN = 8
FIT_MIDDLE_PARTS = 3
FIT_NO_MARK_MAX = 3
FIT_GIVER_FLOOR = 4
FIT_C1_FIRST, FIT_C1_LAST = 0x80, 0x9F
FIT_DEL = 0x7F
FIT_BLANK = 0x20
FIT_ASCII_END = 0x80
FIT_CTRL_FLIP = 0x40
FIT_LAST_CODEPOINT = 0x10FFFF
FIT_SURROGATES = (0xD800, 0xDFFF)
FIT_MIN_FOR_BYTES = {2: 0x80, 3: 0x800, 4: 0x10000}
FIT_UTF8_LOCALES = ("C.UTF-8", "en_US.UTF-8")
FIT_WIDE_PROBE = 0x65E5       # a CJK character: two cells in a UTF-8 locale

FIT_KEEP, FIT_PATH, FIT_START, FIT_END = "K", "P", "S", "E"

FitResult = collections.namedtuple("FitResult", "text cells cut")
"""A fitted text (str), the cells it takes and whether something was left out."""

_fit_home = b""
_fit_wcwidth = None


class OwnWaySession(WpeSession):
    """The session of a row about the assistant's questions themselves: no
    step goes to a question for it (WpeSession.go_to_a_waiting_question)."""

    def __init__(self, *args, **kw):
        super().__init__(*args, **kw)
        self.goes_to_questions = False


def go_to_the_pane(session):
    """Alt-A A: the user works in the assistant's pane, so a question shown
    there opens by itself for him."""
    session.key(ALT.AI, delay=0.3)
    session.key("a", delay=0.8)


def go_to_messages(session):
    """A build (F9) opens Messages and he goes there with F6, so a review
    shown there opens by itself for him."""
    def there():
        return any("✕" in row and "Messages" in row for row in session.display(drain=0))

    def one_window_on():
        if not there():
            session.key("\033[17~", delay=0.4)
        return there()

    session.key("\033[20~", delay=1.0)
    expect_screen(session, "Messages", 30)
    expect_until(session, one_window_on, 15, what="Messages in front")


def _fit_libc_wcwidth():
    """The C library's wcwidth under a UTF-8 character type.

    The editor's glyph reader (e_utf8_glyph_at) asks this function, so the
    oracle asks it too: a width table of Python's own disagrees with it on
    thousands of characters (regional indicators, new emoji), and the oracle
    would then fit a title other than the one the editor draws."""
    global _fit_wcwidth
    if _fit_wcwidth is not None:
        return _fit_wcwidth
    width = ctypes.CDLL(None).wcwidth
    width.argtypes = [ctypes.c_int32]
    width.restype = ctypes.c_int
    for name in FIT_UTF8_LOCALES:
        if width(FIT_WIDE_PROBE) == 2:
            break
        try:
            locale.setlocale(locale.LC_CTYPE, name)
        except locale.Error:
            continue
    if width(FIT_WIDE_PROBE) != 2:
        raise RuntimeError("no UTF-8 locale: the fit oracle cannot count a "
                           "wide character as the editor does")
    _fit_wcwidth = width
    return width


def fit_set_home(home):
    """The home folder the oracle writes as ~ (None, empty, "/" or a relative
    path: no home), as ``wpe_fit_set_home``."""
    global _fit_home
    _fit_home = b""
    if home is None:
        return
    home = _fit_bytes(home)
    if not home.startswith(b"/"):
        return
    home = home.rstrip(b"/")
    _fit_home = home


def _fit_bytes(text):
    if isinstance(text, bytes):
        return text
    return text.encode("utf-8", "surrogateescape")


def _fit_is_format_char(cp):
    """The bidi embeddings, overrides, isolates and marks, and the BOM.
    The zero-width joiner and non-joiner stay raw (we_shown.h)."""
    return (0x202A <= cp <= 0x202E or 0x2066 <= cp <= 0x2069
            or cp in (0x200E, 0x200F, 0x061C, 0xFEFF))


def _fit_is_invisible_char(cp):
    """The characters of no column that join nothing: a zero-width space, the
    word joiner and its neighbours, the Mongolian selectors, the Hangul
    fillers, the shorthand and musical controls and the language tag
    (wpe_shown_is_invisible_char, we_shown.h)."""
    return (cp == 0x200B or 0x2060 <= cp <= 0x206F
            or 0x180B <= cp <= 0x180E
            or cp in (0x3164, 0xFFA0)
            or 0x1BCA0 <= cp <= 0x1BCA3
            or 0x1D173 <= cp <= 0x1D17A
            or cp == 0xE0001)


def _fit_is_mark(cp):
    """A mark: a character the locale gives no column that belongs to the
    letter before it (e_utf8_is_mark, we_utf8.h)."""
    if cp < FIT_BLANK or FIT_DEL <= cp <= FIT_C1_LAST:
        return False
    if _fit_is_format_char(cp) or _fit_is_invisible_char(cp):
        return False
    return _fit_libc_wcwidth()(cp) == 0


def _fit_mark_len(data, i, end):
    """The bytes of the mark at data[i], or 0 when what is there is none."""
    n = _fit_charlen(data[i])
    if n < 2 or n > end - i:
        return 0
    if any(data[i + k] & 0xC0 != 0x80 for k in range(1, n)):
        return 0
    cp = _fit_codepoint(data[i:i + n])
    if not _fit_scalar_is_valid(cp, n) or not _fit_is_mark(cp):
        return 0
    return n


def _fit_scalar_is_valid(cp, n):
    if cp < FIT_MIN_FOR_BYTES[n]:
        return False
    if FIT_SURROGATES[0] <= cp <= FIT_SURROGATES[1]:
        return False
    return cp <= FIT_LAST_CODEPOINT


def _fit_charlen(c):
    if c < 0x80:
        return 1
    if c & 0xE0 == 0xC0:
        return 2
    if c & 0xF0 == 0xE0:
        return 3
    if c & 0xF8 == 0xF0:
        return 4
    return 1


def _fit_codepoint(raw):
    """The code point of a 2 to 4 byte sequence, by its bits."""
    lead_bits = {2: 0x1F, 3: 0x0F, 4: 0x07}[len(raw)]
    cp = raw[0] & lead_bits
    for byte in raw[1:]:
        cp = (cp << 6) | (byte & 0x3F)
    return cp


def _fit_hex(raw):
    return b"".join(b"\\x%02x" % c for c in raw)


def _fit_marks_after(data, i, end, used):
    """The bytes of the unit at data[i] once the marks after it are taken:
    a letter and its marks are one unit (e_utf8_cluster_at, we_utf8.h)."""
    while i + used < end:
        n = _fit_mark_len(data, i + used, end)
        if not n:
            break
        used += n
    return used


def _fit_unit(data, i, end):
    """(bytes used, cells, shown text) of the unit at data[i]."""
    c = data[i]
    if c < FIT_BLANK or c == FIT_DEL:
        flip = b"?" if c == FIT_DEL else bytes([c + FIT_CTRL_FLIP])
        return 1, 2, b"^" + flip
    if c < FIT_ASCII_END:
        used = _fit_marks_after(data, i, end, 1)
        return used, 1, data[i:i + used]
    n = _fit_charlen(c)
    if n > end - i or any(data[i + k] & 0xC0 != 0x80 for k in range(1, n)):
        n = 1
    if n < 2:
        return 1, 4, _fit_hex(data[i:i + 1])
    raw = data[i:i + n]
    cp = _fit_codepoint(raw)
    if not _fit_scalar_is_valid(cp, n):
        return 1, 4, _fit_hex(data[i:i + 1])
    if FIT_C1_FIRST <= cp <= FIT_C1_LAST:
        shown = _fit_hex(raw)
        return n, len(shown), shown
    if _fit_is_format_char(cp):
        return n, 6, b"\\u%04x" % cp
    width = _fit_libc_wcwidth()(cp)
    # A letter and the marks typed after it are one unit, in the cells of the
    # letter; marks with no letter before them are one unit on a blank.
    cells = 1 if _fit_is_mark(cp) else (width if width > 1 else 1)
    used = _fit_marks_after(data, i, end, n)
    return used, cells, data[i:i + used]


def _fit_cells(data, start=0, end=None):
    end = len(data) if end is None else end
    cells, i = 0, start
    while i < end:
        used, width, _shown = _fit_unit(data, i, end)
        cells += width
        i += used
    return cells


def _fit_prefix_end(data, start, end, room):
    cells, i = 0, start
    while i < end:
        used, width, _shown = _fit_unit(data, i, end)
        if cells + width > room:
            break
        cells += width
        i += used
    return i


def _fit_suffix_start(data, start, end, room):
    left, i = _fit_cells(data, start, end), start
    while i < end and left > room:
        used, width, _shown = _fit_unit(data, i, end)
        left -= width
        i += used
    return i


class _FitOut:
    def __init__(self):
        self.parts = []
        self.cells = 0

    def span(self, data, start, end):
        i = start
        while i < end:
            used, width, shown = _fit_unit(data, i, end)
            self.parts.append(shown)
            self.cells += width
            i += used

    def raw(self, text, cells):
        self.parts.append(text)
        self.cells += cells

    def mark(self):
        self.raw(FIT_MARK, FIT_MARK_CELLS)

    def slash(self):
        self.raw(b"/", 1)

    def result(self, cut):
        return FitResult(b"".join(self.parts).decode("utf-8"), self.cells,
                         1 if cut else 0)


def _fit_start_into(out, data, room):
    if _fit_cells(data) <= room:
        out.span(data, 0, len(data))
        return 0
    if room <= FIT_NO_MARK_MAX:
        out.span(data, 0, _fit_prefix_end(data, 0, len(data), room))
        return 1
    out.span(data, 0, _fit_prefix_end(data, 0, len(data), room - FIT_MARK_CELLS))
    out.mark()
    return 1


def _fit_end_into(out, data, room):
    if _fit_cells(data) <= room:
        out.span(data, 0, len(data))
        return 0
    if room <= FIT_NO_MARK_MAX:
        out.span(data, _fit_suffix_start(data, 0, len(data), room), len(data))
        return 1
    start = _fit_suffix_start(data, 0, len(data), room - FIT_MARK_CELLS)
    out.mark()
    out.span(data, start, len(data))
    return 1


def _fit_leaf_start(data):
    p = len(data) - 1 if data.endswith(b"/") else len(data)
    while p > 0 and data[p - 1:p] != b"/":
        p -= 1
    return p


def _fit_prev_boundary(data, p):
    r = p - 1
    while r > 0 and data[r - 1:r] != b"/":
        r -= 1
    return r


def _fit_seg_start(data, k):
    cur, count = _fit_leaf_start(data), 1
    while count < k and cur > 0:
        cur = _fit_prev_boundary(data, cur)
        count += 1
    return cur


def _fit_tail_start(data, leaf, room):
    s = leaf
    while s > 0:
        p = _fit_prev_boundary(data, s)
        if p == 0 or FIT_MARK_SLASH + _fit_cells(data, p) > room:
            break
        s = p
    return s


def _fit_head_end(data, tail, room):
    best, q = 0, 1
    while q + 1 < tail:
        if data[q:q + 1] == b"/":
            if _fit_cells(data, 0, q) + 1 > room:
                break
            best = q
        q += 1
    return best


def _fit_try_beside_leaf(out, data, sk, e, room):
    """keep_tail 2: the folder next to the leaf and the leaf, no mark."""
    if e == sk:
        return False
    if _fit_cells(data, sk) > room:
        return False
    out.span(data, sk, len(data))
    return True


def _fit_try_apart(out, data, leaf, room, keep_tail):
    sk = _fit_seg_start(data, keep_tail)
    if sk >= leaf or FIT_MARK_SLASH + _fit_cells(data, sk) <= room:
        return False
    e = sk
    while e < leaf and data[e:e + 1] != b"/":
        e += 1
    if e + 1 >= leaf:
        return _fit_try_beside_leaf(out, data, sk, e, room)
    body = _fit_cells(data, sk, e) + FIT_GLUE + _fit_cells(data, leaf)
    if sk > 0 and body + FIT_MARK_SLASH <= room:
        out.mark()
        out.slash()
    elif body > room:
        return False
    out.span(data, sk, e)
    out.slash()
    out.mark()
    out.slash()
    out.span(data, leaf, len(data))
    return True


def _fit_leaf_cut(out, data, leaf, room):
    end = len(data)
    if room >= FIT_MIDDLE_MIN:
        tail_cells = (room - FIT_MARK_CELLS) // FIT_MIDDLE_PARTS
        stop = _fit_prefix_end(data, leaf, end, room - FIT_MARK_CELLS - tail_cells)
        out.span(data, leaf, stop)
        out.mark()
        out.span(data, _fit_suffix_start(data, leaf, end, tail_cells), end)
    elif room > FIT_NO_MARK_MAX:
        out.span(data, leaf, _fit_prefix_end(data, leaf, end, room - FIT_MARK_CELLS))
        out.mark()
    else:
        out.span(data, leaf, _fit_prefix_end(data, leaf, end, room))


def _fit_path_cut(out, data, room, keep_tail):
    leaf = _fit_leaf_start(data)
    leaf_cells = _fit_cells(data, leaf)
    if keep_tail > 1 and _fit_try_apart(out, data, leaf, room, keep_tail):
        return
    if leaf_cells + FIT_MARK_SLASH > room:
        if leaf_cells <= room:
            out.span(data, leaf, len(data))
        else:
            _fit_leaf_cut(out, data, leaf, room)
        return
    tail = _fit_tail_start(data, leaf, room)
    head = _fit_head_end(data, tail, room - FIT_MARK_SLASH - _fit_cells(data, tail))
    if head > 0:
        out.span(data, 0, head)
        out.slash()
    out.mark()
    out.slash()
    out.span(data, tail, len(data))


def _fit_home_form(data):
    home = _fit_home
    if not home or not data.startswith(home):
        return None
    if len(data) > len(home) and data[len(home):len(home) + 1] != b"/":
        return None
    return b"~" + data[len(home):]


def _fit_path_into(out, data, room, keep_tail):
    if _fit_cells(data) <= room:
        out.span(data, 0, len(data))
        return 0
    form = _fit_home_form(data)
    if form is None:
        _fit_path_cut(out, data, room, keep_tail)
        return 1
    if _fit_cells(form) <= room:
        out.span(form, 0, len(form))
        return 0
    _fit_path_cut(out, form, room, keep_tail)
    return 1


def _fit_refuse(data):
    return FitResult("", 0, 0 if not data else 1)


def fit_path(path, cells, keep_tail=0):
    """A path in ``cells`` cells: the file name, the nearest folders, the
    start; ``~`` for the home folder first.  Returns a FitResult."""
    data = _fit_bytes(path)
    if cells <= 0:
        return _fit_refuse(data)
    out = _FitOut()
    return out.result(_fit_path_into(out, data, cells, keep_tail))


def fit_start(text, cells):
    """Words or a name: whole, else the start and the mark."""
    data = _fit_bytes(text)
    if cells <= 0:
        return _fit_refuse(data)
    out = _FitOut()
    return out.result(_fit_start_into(out, data, cells))


def fit_end(text, cells):
    """A text whose end matters: whole, else the mark and the end."""
    data = _fit_bytes(text)
    if cells <= 0:
        return _fit_refuse(data)
    out = _FitOut()
    return out.result(_fit_end_into(out, data, cells))


def _fit_giver(out, how, data, room, keep_tail):
    if _fit_cells(data) <= room:
        out.span(data, 0, len(data))
        return 0
    if room < FIT_GIVER_FLOOR:
        if room >= FIT_MARK_CELLS:
            out.mark()
        return 1
    if how == FIT_PATH:
        return _fit_path_into(out, data, room, keep_tail)
    if how == FIT_END:
        return _fit_end_into(out, data, room)
    return _fit_start_into(out, data, room)


def fit_line(cells, parts):
    """A line of ``parts`` (how, text, keep_tail) joined with nothing between
    them: the K parts survive, the one that gives way gets what they leave."""
    segs = [(how, _fit_bytes(text), keep) for how, text, keep in parts]
    if cells <= 0:
        return _fit_refuse(b"".join(data for _how, data, _keep in segs))
    keep_cells = sum(_fit_cells(data) for how, data, _keep in segs
                     if how == FIT_KEEP)
    out = _FitOut()
    room = cells - keep_cells
    if room < 0:
        _fit_start_into(out, b"".join(data for _how, data, _keep in segs), cells)
        return out.result(1)
    cut = 0
    for how, data, keep in segs:
        if how == FIT_KEEP:
            out.span(data, 0, len(data))
            continue
        before = out.cells
        cut |= _fit_giver(out, how, data, room, keep)
        room -= out.cells - before
    return out.result(cut)


def fit_around(cells, sentence, path):
    """A finished sentence that holds ``path``: the path gives way, the words
    around it stay.  A sentence without it is cut by the start rule."""
    data, needle = _fit_bytes(sentence), _fit_bytes(path)
    at = data.find(needle) if needle else -1
    if at < 0:
        return fit_start(sentence, cells)
    return fit_line(cells, [(FIT_KEEP, data[:at], 0), (FIT_PATH, needle, 0),
                            (FIT_KEEP, data[at + len(needle):], 0)])


# The row clock (gui_owner.ROW_CLOCK) never cuts a row while its editor is
# being started or ended: a cut half way would leave the editor to the sweep
# instead of ending it whole.
gui_owner.ROW_CLOCK.defer_in(WpeSession.__init__.__code__)
gui_owner.ROW_CLOCK.defer_in(WpeSession.close.__code__)
