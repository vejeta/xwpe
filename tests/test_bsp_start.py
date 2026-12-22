"""The Scala build server's start never holds the editor.

A Scala debug session reaches its adapter through the build server: five
requests (initialize, the targets, a compile, the main classes, the debug
session) that take tens of seconds on a cold project.  They run on the
editor's loop: the editor takes keys meanwhile, the status row names the
request waited for after a quiet second, and Esc ends the build server and
starts nothing.

A stand-in build server plays Bloop: the project's `.bsp` connection file
names it, and it holds `build/initialize` until the test writes to its
release pipe.  A stand-in `scala-cli` on PATH only has to exist.  The
stand-in writes its PID and a log of what it read.
"""
import json
import os
import signal
import stat
import sys
import time

import procinfo
from wpe_driver import WpeSession, WAIT_SCALE, wait_until, write_user_store

CTRL_G = "\x07"
ESC = "\033"
ALT_1 = "\0331"                   # window 1, the source (Messages came up)
POLL_S = 0.2
ASKED_S = 20                      # the start's first request reaches the stub
SAID_S = 10
GONE_S = 8                        # the owner's grace, the kill grace, slack
STUB_PID = "bsp-stub.pid"
STUB_LOG = "bsp-stub.log"
STUB_RELEASE = "bsp-stub.release"
STUB_STARTS = "bsp-stub.starts"
RELEASE_LINE = b"go\n"
# The status row keeps the end of a line too long for it, so the check is on
# the part that names the server and the request.
WAITING = "build server to answer `build/initialize`"
CANCELLED = "Scala build server start cancelled."
TYPED = "zq"
SEED = ("object P:\n"
        "  def main(args: Array[String]): Unit =\n"
        "    println(1)\n")

FAKE_BSP = r'''#!%(python)s -I
import json, os, select, sys
here = %(dir)r
inp, out = sys.stdin.buffer, sys.stdout.buffer

def note(text):
    with open(os.path.join(here, %(log)r), "a") as fh:
        fh.write(text + "\n")

count_path = os.path.join(here, %(count)r)
try:
    with open(count_path) as fh:
        count = int(fh.read() or 0)
except OSError:
    count = 0
count += 1
with open(count_path, "w") as fh:
    fh.write(str(count))
note("START " + str(count))
if count <= %(ends)d:
    sys.stderr.write(%(words)r + "\n")
    sys.stderr.flush()
    sys.exit(1)
with open(os.path.join(here, %(pid)r), "w") as fh:
    fh.write(str(os.getpid()))
release_path = os.path.join(here, %(release)r)
os.mkfifo(release_path)
release = os.open(release_path, os.O_RDWR | os.O_NONBLOCK)

# Messages are split from raw reads, so select() never waits while one sits
# in a read buffer.
pending = b""

def messages():
    """Every whole message read so far."""
    global pending
    out = []
    while True:
        head, sep, rest = pending.partition(b"\r\n\r\n")
        if not sep:
            return out
        length = 0
        for line in head.split(b"\r\n"):
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        if len(rest) < length:
            return out
        out.append(json.loads(rest[:length]))
        pending = rest[length:]

while True:
    ready, _, _ = select.select([0, release], [], [])
    if release in ready:
        os.read(release, 64)
        note("RELEASE")
        continue
    data = os.read(0, 65536)
    if not data:
        note("EOF")
        break
    pending += data
    for msg in messages():
        note("REQ %%s" %% msg.get("method"))
'''

FAKE_SCALA_CLI = "#!/bin/sh\nexit 0\n"


def _write_executable(path, text):
    with open(path, "w") as fh:
        fh.write(text)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)


def _screen(w):
    return "\n".join(w.display(drain=0))


def _wait_for(w, predicate, timeout):
    """Read the editor until predicate() holds or the scaled timeout ends."""
    return wait_until(w, predicate, timeout) or predicate()


def _read(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _stub_log(tmp_path):
    return _read(str(tmp_path / STUB_LOG))


def _stub_pid(tmp_path):
    try:
        return int(_read(str(tmp_path / STUB_PID)).strip() or 0)
    except ValueError:
        return 0


def _project(tmp_path, ends=0, words=""):
    """The stand-ins and the project's `.bsp` file; the editor's PATH.  The
    build server ends at once, saying @words on its error stream, its first
    @ends starts."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    server = str(bindir / "fake-bsp")
    _write_executable(server, FAKE_BSP % {"python": sys.executable,
                                          "dir": str(tmp_path),
                                          "log": STUB_LOG, "pid": STUB_PID,
                                          "release": STUB_RELEASE,
                                          "count": STUB_STARTS, "ends": ends,
                                          "words": words})
    _write_executable(str(bindir / "scala-cli"), FAKE_SCALA_CLI)
    bsp = tmp_path / ".bsp"
    bsp.mkdir()
    with open(str(bsp / "stub.json"), "w") as fh:
        json.dump({"name": "stub", "argv": [server], "version": "1",
                   "bspVersion": "2.1.1", "languages": ["scala"]}, fh)
    # The user already said Run it for this folder's build server (the
    # session's HOME is tmp_path): a .bsp file that came with a folder is
    # asked about first (tests/test_startcmd.py), these rows test the start.
    # The answer is kept for the server's start plan, as the store writes
    # it: the plan's effect (its working folder and its command), its lines
    # escaped onto one.
    real = os.path.realpath(str(tmp_path))
    store = tmp_path / ".local" / "state" / "xwpe" / "start-commands"
    write_user_store(store, "xwpe-start-commands 2\nyes\tbsp/stub.json\t%s\t"
                     "xwpe-start 2\\nkind bsp\\ncwd %s\\nargv %s\n"
                     % (real, real, server))
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}


def _release_the_stub(tmp_path):
    try:
        fd = os.open(str(tmp_path / STUB_RELEASE), os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return
    try:
        os.write(fd, RELEASE_LINE)
    finally:
        os.close(fd)


def _end_the_stub(tmp_path):
    pid = _stub_pid(tmp_path)
    if pid <= 0:
        return
    try:
        os.kill(pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


# @scenario SC-debug-93
def test_scala_debug_start_keeps_keys_while_the_build_server_answers(tmp_path):
    """Ctrl-G R on a Scala file while the build server holds its answer to
    `build/initialize`: keys typed meanwhile edit the file, the status row
    names the request waited for, and Esc ends the build server and says
    the start was cancelled."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "REQ build/initialize"
                             in _stub_log(tmp_path), ASKED_S), \
                "Ctrl-G R should start the build server:\n%s" % _screen(w)
            pid = _stub_pid(tmp_path)
            w.key(ALT_1, delay=0.4)
            w.key(TYPED, delay=0.6)
            assert _wait_for(w, lambda: (TYPED + "object P") in _screen(w),
                             SAID_S), \
                "keys typed while the build server answers should edit the " \
                "file:\n%s" % _screen(w)
            assert _wait_for(w, lambda: WAITING in _screen(w), SAID_S), \
                "the status row should name the request waited for:\n%s" \
                % _screen(w)
            w.key(ESC, delay=0.6)
            assert _wait_for(w, lambda: CANCELLED in _screen(w), SAID_S), \
                "Esc should cancel the start and say so:\n%s" % _screen(w)
            assert _wait_for(w, lambda: procinfo.run_state(pid) == procinfo.GONE,
                             GONE_S), \
                "the build server (pid %d) should be ended: %s" \
                % (pid, procinfo.run_state(pid))
            assert "buildTargets" not in _stub_log(tmp_path), \
                "nothing more should be asked after Esc"
            assert w.alive(), "the editor ended"
    finally:
        _release_the_stub(tmp_path)
        _end_the_stub(tmp_path)


RESTARTED = "The build server ended before it answered; starting it once more."
LAUNCHER_WORDS = "launcher says: no coursier cache"
GIVEN_UP = "The build server ended before it answered: " + LAUNCHER_WORDS


def _starts(tmp_path):
    return _stub_log(tmp_path).count("START ")


# @scenario SC-debug-93
def test_a_launcher_that_ends_before_its_first_answer_is_started_once_more(
        tmp_path):
    """The launcher ends at once the first time (scala-cli while another
    editor held its lock, say): the editor starts it once more by itself and
    says so in Messages, and the second one gets the start going."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, ends=1,
                                           words=LAUNCHER_WORDS)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "REQ build/initialize"
                             in _stub_log(tmp_path), ASKED_S), \
                "the second start should be asked its first request " \
                "(log %r):\n%s" % (_stub_log(tmp_path), _screen(w))
            assert _starts(tmp_path) == 2, _stub_log(tmp_path)
            assert _wait_for(w, lambda: RESTARTED in _screen(w), SAID_S), \
                "Messages should say the launcher is started once more:\n%s" \
                % _screen(w)
            assert w.alive(), "the editor ended"
    finally:
        _release_the_stub(tmp_path)
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
def test_a_launcher_that_ends_twice_fails_with_its_own_words(tmp_path):
    """The launcher ends before its first answer both times: the second end
    is the failure, the box gives the launcher's own words, and the editor
    started it no third time."""
    with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                    env_extra=_project(tmp_path, ends=9,
                                       words=LAUNCHER_WORDS)) as w:
        w.key(CTRL_G, "r", delay=0.8)
        assert _wait_for(w, lambda: LAUNCHER_WORDS in _screen(w), ASKED_S), \
            "the box should give the launcher's words:\n%s" % _screen(w)
        assert _starts(tmp_path) == 2, _stub_log(tmp_path)
        assert w.alive(), "the editor ended"
