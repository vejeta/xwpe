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

import pytest

import gui_owner
import procinfo
from host_tools import needs
from wpe_driver import WpeSession, WAIT_SCALE, wait_until, write_user_store

CTRL_G = "\x07"
ESC = "\033"
RUN_IT = "\033r"                  # Alt-R: Run it
USE_MINE = "\033u"                # Alt-U: Use mine
ALT_1 = "\0331"                   # window 1, the source (Messages came up)
POLL_S = 0.2
ASKED_S = 20                      # the start's first request reaches the stub
SAID_S = 10
GONE_S = 8                        # the owner's grace, the kill grace, slack
STUB_PID = "bsp-stub.pid"
STUB_LOG = "bsp-stub.log"
STUB_RELEASE = "bsp-stub.release"
STUB_STARTS = "bsp-stub.starts"
LAUNCH_S = 2          # seconds the editor waits for the debug launch (scaled)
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
    if %(gives_up_after)r:     # it waits for a server somebody else starts
        import time
        time.sleep(%(gives_up_after)r)
    sys.stderr.write(%(words)r + "\n")
    sys.stderr.flush()
    if %(late_exit)d:          # its streams close now, its end is reported later
        import signal, time
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        os.close(1)
        os.close(2)
        time.sleep(%(late_exit)d)
        note("LATE EXIT")
    sys.exit(1)
if %(closes)d:                 # a launcher that closes its error stream and lives
    os.close(2)
if %(noise)d:                  # more than the error pipe holds, before any answer
    sys.stderr.write("e" * (%(noise)d * 1024))
    sys.stderr.flush()
with open(os.path.join(here, %(pid)r), "w") as fh:
    fh.write(str(os.getpid()))
release_path = os.path.join(here, %(release)r)
try:
    os.mkfifo(release_path)
except FileExistsError:
    pass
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

TARGET = {"uri": "file:///stub/t"}
RESULTS = {
    "build/initialize": {"displayName": "stub", "version": "1",
                         "bspVersion": "2.1.1", "capabilities": {}},
    "workspace/buildTargets": {"targets": [{"id": TARGET, "tags": [],
                                            "languageIds": ["scala"]}]},
    "buildTarget/compile": {"statusCode": 1},
    "buildTarget/scalaMainClasses": {"items": [{"target": TARGET, "classes": [
        {"class": "P", "arguments": [], "jvmOptions": []}]}]},
    "debugSession/start": {"uri": "tcp://127.0.0.1:1"},
}

def dap_server():
    """A debug adapter that answers initialize and then says nothing more:
    the editor connects to the port debugSession/start names."""
    import socket
    import threading
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)

    def run():
        conn, _ = srv.accept()
        buf = b""
        while True:
            data = conn.recv(65536)
            if not data:
                return
            buf += data
            while True:
                head, sep, rest = buf.partition(b"\r\n\r\n")
                if not sep:
                    break
                length = 0
                for line in head.split(b"\r\n"):
                    if line.lower().startswith(b"content-length:"):
                        length = int(line.split(b":")[1])
                if len(rest) < length:
                    break
                req = json.loads(rest[:length])
                buf = rest[length:]
                note("DAP " + str(req.get("command")))
                if req.get("command") == "initialize":
                    body = json.dumps({"seq": 1, "type": "response",
                                       "request_seq": req["seq"],
                                       "success": True,
                                       "command": "initialize",
                                       "body": {}}).encode()
                    conn.sendall(b"Content-Length: " + str(len(body)).encode()
                                 + b"\r\n\r\n" + body)

    threading.Thread(target=run, daemon=True).start()
    return srv.getsockname()[1]

owed = {"msg": None, "left": 0, "chatter": False}

def say_word():
    if %(on_stderr)d:                    # a launcher reporting a download
        os.write(2, b"Downloading scala3-compiler\n")
        return
    word = json.dumps({"jsonrpc": "2.0", "method": "build/logMessage",
                       "params": {"type": 3, "message": "busy"}}).encode()
    out.write(b"Content-Length: " + str(len(word)).encode()
              + b"\r\n\r\n" + word)
    out.flush()

def answer(msg):
    result = RESULTS.get(msg.get("method"), {})
    if msg.get("method") == "debugSession/start" and %(dap)d:
        result = {"uri": "tcp://127.0.0.1:" + str(dap_server())}
    body = json.dumps({"jsonrpc": "2.0", "id": msg["id"],
                       "result": result}).encode()
    out.write(b"Content-Length: " + str(len(body)).encode()
              + b"\r\n\r\n" + body)
    out.flush()

def reply(msg):
    """Answer a request as a build server does, but the debug launch only
    from start number %(launch_from)d on, and the compile never (mode 1) or
    after eight words (mode 2).  A word is a log line the test asks for by a
    write to the release pipe: the stand-in keeps no clock of its own."""
    method = msg.get("method")
    if method == "debugSession/start":
        note("ARGS " + json.dumps(msg["params"]["data"]["arguments"]))
    if method == "buildTarget/compile" and %(compile)d == 1:
        return                                # silent for good
    if method == "buildTarget/compile" and %(compile)d == 2:
        owed["msg"], owed["left"] = msg, 8    # busy, then done
        return
    if method == "debugSession/start" and count < %(launch_from)d:
        owed["msg"], owed["left"], owed["chatter"] = None, %(chatter)d, True
        return                                # busy, then silent
    answer(msg)

def release_words(data):
    """The test wrote @data to the release pipe: one word for each line."""
    for _ in range(len(data) // len(b"go\n") or 1):
        if not owed["left"]:
            return
        say_word()
        owed["left"] -= 1
        note("WORD")
        if not owed["left"]:
            if owed["msg"] is not None:
                answer(owed["msg"])
                owed["msg"] = None
            if owed["chatter"]:
                note("CHATTER END")

while True:
    ready, _, _ = select.select([0, release], [], [])
    if release in ready:
        data = os.read(release, 64)
        note("RELEASE")
        release_words(data)
        continue
    data = os.read(0, 65536)
    if not data:
        note("EOF")
        break
    pending += data
    for msg in messages():
        note("REQ %%s" %% msg.get("method"))
        if %(answers)d and msg.get("id") is not None:
            reply(msg)
'''

FAKE_SCALA_CLI = "#!/bin/sh\nexit 0\n"

# A launcher that is gone at once, the first time, with its words; the second
# time it is the stand-in build server.  No interpreter starts before it ends.
FAKE_INSTANT = """#!/bin/sh
if [ ! -e %(done)s ]; then
  : > %(done)s
  echo "START 1" >> %(log)s
  echo '%(words)s' >&2
  exit 1
fi
exec %(real)s
"""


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


def _project(tmp_path, ends=0, words="", answers=0, launch_from=1,
             launch_s=0, chatter=0, dap=0, compile_mode=0, noise=0,
             instant=False, on_stderr=False, closes=False, late_exit=0,
             gives_up_after=0):
    """The stand-ins and the project's `.bsp` file; the editor's PATH.  The
    build server ends at once, saying @words on its error stream, its first
    @ends starts.  With @answers it answers every request, the debug launch
    only from its start number @launch_from on; before that it says a log
    line a second for @chatter seconds after the request and then goes
    silent.  @compile_mode 1: the compile is never answered, 2: it is
    answered after eight seconds of log lines.  @noise: kilobytes the launcher
    writes on its error stream before anything else.  @on_stderr: its words
    are download lines on its error stream, not log lines.  @closes: it
    closes its error stream and keeps running.  @gives_up_after: the starts
    that end do so after that many seconds without a word, as scala-cli does
    while the shared build server is being started for another session; they
    are stretched by the wait scale like @launch_s, whose share tells the
    editor a launcher that waited from one that failed."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    server = str(bindir / "fake-bsp")
    _write_executable(server, FAKE_BSP % {"python": sys.executable,
                                          "dir": str(tmp_path),
                                          "log": STUB_LOG, "pid": STUB_PID,
                                          "release": STUB_RELEASE,
                                          "count": STUB_STARTS, "ends": ends,
                                          "words": words, "answers": answers,
                                          "launch_from": launch_from,
                                          "chatter": chatter, "dap": dap,
                                          "compile": compile_mode,
                                          "noise": noise,
                                          "on_stderr": int(on_stderr),
                                          "closes": int(closes),
                                          "late_exit": late_exit,
                                          "gives_up_after": gui_owner.scaled(gives_up_after)})
    _write_executable(str(bindir / "scala-cli"), FAKE_SCALA_CLI)
    if instant:
        # The launcher is gone before the editor has written its first
        # request: a shell that says its words and ends.
        first = str(tmp_path / "instant.done")
        _write_executable(str(bindir / "instant-bsp"), FAKE_INSTANT % {
            "done": first, "words": words, "log": str(tmp_path / STUB_LOG),
            "real": server})
        server = str(bindir / "instant-bsp")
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
    env = {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    if launch_s:
        env.update(gui_owner.product_env("XWPE_BSP_LAUNCH_S", launch_s))
    return env


def _say_words(w, tmp_path, n, never):
    """Ask the stand-in for @n log lines, one a second, and require that
    @never is not on the screen while it speaks: a server that keeps talking
    is not silent, however long it takes."""
    for i in range(n):
        _release_the_stub(tmp_path)
        assert _wait_for(w, lambda: _stub_log(tmp_path).count("WORD") > i,
                         SAID_S), _stub_log(tmp_path)
        w._drain(1)
        assert never not in _screen(w), \
            "acted while the server still spoke:\n%s" % _screen(w)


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


@pytest.mark.parametrize("whose", ["user", "folder"])
def test_scala_debug_session_is_asked_for_with_the_arguments(tmp_path, whose):
    """The program debugged gets the Arguments: the user's own as the shell
    reads them, a folder's cut at the blanks and only after its question,
    though the build server itself was agreed to before."""
    env = _project(tmp_path, answers=1)
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    where = cfg if whose == "user" else tmp_path
    (where / "xwperc").write_text("[Programming]\nArguments : 'one two' -v\n")
    want = ["one two", "-v"] if whose == "user" else ["'one", "two'", "-v"]
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=env) as w:
            w.key(CTRL_G, "r", delay=0.8)
            if whose == "folder":
                assert _wait_for(w, lambda: "Arguments = 'one two' -v" in _screen(w),
                                 SAID_S), _screen(w)
                assert "ARGS" not in _stub_log(tmp_path)
                w.key(RUN_IT, delay=0.5)
            asked = _wait_for(w, lambda: "ARGS" in _stub_log(tmp_path), ASKED_S)
            assert asked, _screen(w)
            assert "Command from" not in _screen(w), _screen(w)
    finally:
        _release_the_stub(tmp_path)
    assert "ARGS " + json.dumps(want) in _stub_log(tmp_path), _stub_log(tmp_path)


def _folder_arguments(tmp_path, mine):
    """A folder that sets Arguments, over the user's own @mine."""
    if mine:
        cfg = tmp_path / ".config" / "xwpe"
        cfg.mkdir(parents=True, exist_ok=True)
        (cfg / "xwperc").write_text("[Programming]\nArguments : %s\n" % mine)
    (tmp_path / "xwperc").write_text("[Programming]\nArguments : theirs\n")


@pytest.mark.parametrize("mine", ["mine", ""])
def test_scala_use_mine_leaves_the_folders_arguments_out(tmp_path, mine):
    """The question about a folder's Arguments offers Use mine at a Scala
    start too: the same server is started, with the user's own Arguments."""
    env = _project(tmp_path, answers=1)
    _folder_arguments(tmp_path, mine)
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=env) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "Use mine" in _screen(w), SAID_S), _screen(w)
            w.key(USE_MINE, delay=0.5)
            asked = _wait_for(w, lambda: "ARGS" in _stub_log(tmp_path), ASKED_S)
            w._drain(1.0)
            screen = _screen(w)
    finally:
        _release_the_stub(tmp_path)
    log = _stub_log(tmp_path)
    assert "theirs" not in log, log
    want = [mine] if mine else []
    assert asked and "ARGS " + json.dumps(want) in log, "%s\n%s" % (log, screen)
    assert "was not run" not in screen, screen


def test_scala_use_mine_is_not_offered_for_a_server_never_agreed_to(tmp_path):
    """Use mine starts the project's build server: it is offered only once
    that server was said yes to."""
    env = _project(tmp_path, answers=1)
    (tmp_path / ".local" / "state" / "xwpe" / "start-commands").unlink()
    _folder_arguments(tmp_path, "mine")
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=env) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "Arguments = theirs" in _screen(w),
                             SAID_S), _screen(w)
            assert "Use mine" not in _screen(w), _screen(w)
            w.key(ESC, delay=0.8)
    finally:
        _release_the_stub(tmp_path)
    assert not _stub_log(tmp_path), _stub_log(tmp_path)


def test_scala_debug_runs_the_users_command_once_after_the_answer(tmp_path):
    """A $(command) in the user's own Arguments runs once at a Scala start."""
    env = _project(tmp_path, answers=1)
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    count = tmp_path / "count"
    (cfg / "xwperc").write_text(
        "[Programming]\nArguments : $(echo x >> %s; echo mine)\n" % count)
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=env) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "ARGS" in _stub_log(tmp_path), ASKED_S), \
                _screen(w)
            w._drain(1.0)
    finally:
        _release_the_stub(tmp_path)
    assert 'ARGS ["mine"]' in _stub_log(tmp_path), _stub_log(tmp_path)
    assert count.read_text() == "x\n", "his command ran %r" % count.read_text()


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


SHARED_LAUNCH_S = 9               # two seconds alive are a wait, 18 the most in all
GIVES_UP_S = 3
WAITS_FOR_ANOTHER = "The build server is not up yet; another start may hold it."


# @scenario SC-debug-93
def test_a_start_that_waits_for_another_editors_server_goes_on_until_it_is_up(
        tmp_path):
    """Two editors start a Scala debug session at once and share one build
    server.  The launcher of the second waits for it and gives up, twice: the
    editor says what it waits for and asks again, and the third one starts."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, ends=2, words=LAUNCHER_WORDS,
                                           gives_up_after=GIVES_UP_S,
                                           launch_s=SHARED_LAUNCH_S)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "REQ build/initialize"
                             in _stub_log(tmp_path), ASKED_S + 2 * GIVES_UP_S), \
                "the third start should be asked its first request " \
                "(log %r):\n%s" % (_stub_log(tmp_path), _screen(w))
            assert _starts(tmp_path) == 3, _stub_log(tmp_path)
            assert _wait_for(w, lambda: WAITS_FOR_ANOTHER in _screen(w), SAID_S), \
                "Messages should say what is waited for:\n%s" % _screen(w)
            assert LAUNCHER_WORDS not in _screen(w), \
                "no failure should be said:\n%s" % _screen(w)
    finally:
        _release_the_stub(tmp_path)
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
def test_a_server_that_never_comes_up_ends_the_start_with_the_launchers_words(
        tmp_path):
    """Every launcher waits and gives up: the editor does not ask for ever,
    and the box says the launcher's own words."""
    with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                    env_extra=_project(tmp_path, ends=99, words=LAUNCHER_WORDS,
                                       gives_up_after=GIVES_UP_S,
                                       launch_s=SHARED_LAUNCH_S)) as w:
        w.key(CTRL_G, "r", delay=0.8)
        assert _wait_for(w, lambda: "Error" in _screen(w)
                         and LAUNCHER_WORDS in _screen(w),
                         2 * SHARED_LAUNCH_S + ASKED_S), \
            "the start should end in a box:\n%s" % _screen(w)
        assert _starts(tmp_path) > 2, _stub_log(tmp_path)
        assert w.alive(), "the editor ended"


LONG_WORDS = "launcher says: " + "w" * 200
ENDED = "The build server ended before it answered"


# @scenario SC-debug-93
def test_a_long_reason_is_cut_at_its_end_and_the_sentence_stays_whole(tmp_path):
    """The launcher's last line is two hundred letters wide: the box shows the
    sentence whole and the start of the reason, cut at its end with the mark,
    and all of it is in Messages."""
    with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                    env_extra=_project(tmp_path, ends=9,
                                       words=LONG_WORDS)) as w:
        w.key(CTRL_G, "r", delay=0.8)
        assert _wait_for(w, lambda: "Error" in _screen(w), ASKED_S), \
            "the second end should be said in a box:\n%s" % _screen(w)
        screen = _screen(w)
        assert ENDED + ": launcher says: www" in screen, \
            "the sentence and the start of the reason should be read:\n%s" \
            % screen
        assert "..." in screen, "the cut line should end in the mark:\n%s" % screen
        assert w.alive(), "the editor ended"


# @scenario SC-debug-93
def test_a_launcher_gone_before_it_is_written_to_is_started_once_more(
        tmp_path):
    """The launcher says its words and ends before the editor has written
    its first request: that is an early end like the others, and the editor
    starts it once more instead of failing with a send error.  The seam holds
    the first write back until the launcher has ended, so the write meets a
    gone launcher every time and not by luck of timing."""
    env = _project(tmp_path, instant=True, words=LAUNCHER_WORDS)
    env["XWPE_TEST_FAULT"] = "bsp-write-after-launcher-ends:1"
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=env) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "REQ build/initialize"
                             in _stub_log(tmp_path), ASKED_S), \
                "the second start should be asked its first request:\n%s" \
                % _screen(w)
            assert "BSP send failed" not in _screen(w), _screen(w)
            assert _starts(tmp_path) == 2, _stub_log(tmp_path)
    finally:
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
def test_the_first_launchers_late_end_does_not_end_the_second_start(tmp_path):
    """The first launcher closes its streams (the editor sees its output end
    and starts it once more) and is reported ended only seconds later.  The
    second start is still waiting for its first answer then: the status row
    still names the request, and no third launcher was started."""
    late_s = 1
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, ends=1, words=LAUNCHER_WORDS,
                                           late_exit=late_s)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "REQ build/initialize"
                             in _stub_log(tmp_path), ASKED_S), _screen(w)
            assert _starts(tmp_path) == 2, _stub_log(tmp_path)
            assert _wait_for(w, lambda: "LATE EXIT" in _stub_log(tmp_path),
                             late_s + SAID_S), _stub_log(tmp_path)
            w._drain(1.0)                             # its end is reported to the editor
            assert w.alive(), "the editor ended"
            assert _wait_for(w, lambda: WAITING in _screen(w), SAID_S), \
                "the second start was ended by the first launcher's end:\n" + _screen(w)
            assert _starts(tmp_path) == 2, _stub_log(tmp_path)
    finally:
        _release_the_stub(tmp_path)
        _end_the_stub(tmp_path)


BUSY = "The build server does not answer; another session may be using it."
ASKING_AGAIN = BUSY + " Asking once more."
# Messages cuts a line at the window's width: the part of it that is seen
ASKING_SEEN = "may be using it. Asking"
LAUNCH_REQ = "REQ debugSession/start"
WAITING_LAUNCH = "build server to answer `debugSession/start`"


def _launches(tmp_path):
    return _stub_log(tmp_path).count(LAUNCH_REQ)


# @scenario SC-debug-93
def test_a_build_server_that_never_answers_the_debug_launch_ends_the_start(
        tmp_path):
    """Another session holds the build server: the debug launch gets no
    answer.  The wait names the request, the launch is asked once more on a
    fresh launcher with a line in Messages, and a second silence ends the
    start with the sentence that says another session may be using it."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1,
                                           launch_from=99,
                                           launch_s=SLOW_LAUNCH_S)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: WAITING_LAUNCH in _screen(w), ASKED_S), \
                "the wait should name the debug launch:\n%s" % _screen(w)
            assert _wait_for(w, lambda: _hint_seen(w), SAID_S), \
                "after a silence the wait should say why it may be slow, and " \
                "go on:\n%s" % _screen(w)
            assert _wait_for(w, lambda: ASKING_SEEN in _screen(w), SAID_S), \
                "Messages should say the launch is asked once more:\n%s" \
                % _screen(w)
            assert _wait_for(w, lambda: "Error" in _screen(w), SAID_S), \
                "the second silence should end the start in a box:\n%s" \
                % _screen(w)
            assert BUSY in _screen(w), _screen(w)
            assert _starts(tmp_path) == 2, _stub_log(tmp_path)
            assert _launches(tmp_path) == 2, _stub_log(tmp_path)
            assert w.alive(), "the editor ended"
    finally:
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
def test_a_build_server_that_answers_the_second_launch_starts_the_session(
        tmp_path):
    """The first launch gets no answer, the one asked on a fresh launcher
    does: the start goes on with no box that says the server is busy."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=2,
                                           launch_s=LAUNCH_S)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: ASKING_SEEN in _screen(w), ASKED_S), \
                "Messages should say the launch is asked once more:\n%s" \
                % _screen(w)
            assert _wait_for(w, lambda: _launches(tmp_path) == 2, SAID_S), \
                _stub_log(tmp_path)
            assert _starts(tmp_path) == 2, _stub_log(tmp_path)
            w._drain(LAUNCH_S + 1)
            assert _launches(tmp_path) == 2, _stub_log(tmp_path)
            assert w.alive(), "the editor ended"
    finally:
        _end_the_stub(tmp_path)


NOISE_KB = 200          # far past what a pipe holds (64 kB)
COMPILE_WORDS = 8       # the stand-in's compile says this many lines, then answers


# @scenario SC-debug-93
def test_a_launcher_that_says_more_than_a_pipe_holds_still_starts(tmp_path):
    """The launcher writes 200 kB on its error stream before its first
    answer, as a launcher does that reports a long download.  The editor
    empties that stream as it is written, so the launcher is never stopped
    on its own write and the start goes on to the debug launch."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=1,
                                           noise=NOISE_KB)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: LAUNCH_REQ in _stub_log(tmp_path),
                             ASKED_S), \
                "the start should reach the debug launch (log %r):\n%s" \
                % (_stub_log(tmp_path), _screen(w))
            assert _starts(tmp_path) == 1, _stub_log(tmp_path)
            assert w.alive(), "the editor ended"
    finally:
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
def test_a_compile_the_server_reports_on_is_never_cut(tmp_path):
    """The compile takes longer than the silence the editor allows, but the
    server says a log line each second: silence is counted from its last
    word, so the start goes on to the debug launch."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=1,
                                           launch_s=LAUNCH_S + 1,
                                           compile_mode=2)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "REQ buildTarget/compile"
                             in _stub_log(tmp_path), ASKED_S), \
                _stub_log(tmp_path)
            _say_words(w, tmp_path, COMPILE_WORDS, BUSY)
            assert _wait_for(w, lambda: LAUNCH_REQ in _stub_log(tmp_path),
                             ASKED_S), \
                "the start should reach the debug launch (log %r):\n%s" \
                % (_stub_log(tmp_path), _screen(w))
            assert BUSY not in _screen(w), _screen(w)
            assert _starts(tmp_path) == 1, _stub_log(tmp_path)
    finally:
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
def test_a_compile_the_server_never_answers_ends_the_start(tmp_path):
    """A compile that gets no word at all ends the start after the silence
    the editor allows, with the sentence that another session may be using
    the build server; it is not asked again."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=1,
                                           launch_s=LAUNCH_S + 1,
                                           compile_mode=1)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "Error" in _screen(w), ASKED_S), \
                "the silence should end the start in a box:\n%s" % _screen(w)
            assert BUSY in _screen(w), _screen(w)
            assert _starts(tmp_path) == 1, _stub_log(tmp_path)
    finally:
        _end_the_stub(tmp_path)


CHATTER_S = 6
SLOW_LAUNCH_S = 6      # the act figure of the rows that read the hint line
# The status row and the box cut a long line at the window's width: the part
# of each that is seen.
HINT_SEEN = ("another session may be using the build server ...",
             "debug server does not answer yet")


def _hint_seen(w):
    """The waiting line says why it may be slow: the part of it the row it is
    on shows (the status row keeps the end of a long line, Messages the
    start)."""
    return any(part in _screen(w) for part in HINT_SEEN)
CONNECT_BUSY = "debug server does not answer; another session"


# @scenario SC-debug-93
def test_a_scala_adapter_that_goes_quiet_after_initialize_ends_the_start(
        tmp_path):
    """The build server gave the debug endpoint and the adapter answered
    initialize, then says nothing: the waiting line says why it may be
    slow and goes on, and after the longer silence the start ends in a box
    with the sentence that another session may be using the build server."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=1,
                                           launch_s=SLOW_LAUNCH_S,
                                           dap=1)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: "DAP initialize" in _stub_log(tmp_path),
                             ASKED_S), \
                "the adapter should be asked to initialize:\n%s" % _screen(w)
            assert _wait_for(w, lambda: _hint_seen(w), SAID_S), \
                "the wait should say why it may be slow:\n%s" % _screen(w)
            assert _wait_for(w, lambda: CONNECT_BUSY in _screen(w), SAID_S), \
                "the longer silence should end the start with the sentence:" \
                "\n%s" % _screen(w)
            assert _starts(tmp_path) == 1, _stub_log(tmp_path)
            assert w.alive(), "the editor ended"
    finally:
        _end_the_stub(tmp_path)


# @scenario SC-debug-93
@pytest.mark.parametrize("on_stderr", [False, True],
                         ids=["log-lines", "launcher-error-stream"])
def test_a_build_server_that_reports_progress_is_not_taken_for_silent(
        tmp_path, on_stderr):
    """The build server says a log line each second for CHATTER_S seconds
    after the debug launch and then goes quiet (or its launcher reports a
    download on its error stream, as the first start of a Scala version
    does): the wait is counted from the last word, so the launch is asked
    once more no sooner than the chatter lasted, though the wait is shorter
    than that."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=2,
                                           launch_s=LAUNCH_S,
                                           chatter=CHATTER_S,
                                           on_stderr=on_stderr)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: LAUNCH_REQ in _stub_log(tmp_path),
                             ASKED_S), _stub_log(tmp_path)
            _say_words(w, tmp_path, CHATTER_S, ASKING_SEEN)
            assert _wait_for(w, lambda: ASKING_SEEN in _screen(w), ASKED_S), \
                "the launch should be asked once more:\n%s" % _screen(w)
            assert w.alive(), "the editor ended"
    finally:
        _end_the_stub(tmp_path)


READS_PER_S_MAX = 200     # a waiting editor reads a few times a second
SPIN_SAMPLE_S = 4


# @scenario SC-debug-93
@needs("fact:read-count")
def test_a_launcher_that_closes_its_error_stream_is_not_read_in_a_loop(
        tmp_path):
    """The launcher closes its error stream and keeps running, silent: an
    ended stream is always readable, and the editor stops watching it, so
    it does not read it thousands of times a second while it waits."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=99,
                                           launch_s=SLOW_LAUNCH_S,
                                           closes=True)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            assert _wait_for(w, lambda: LAUNCH_REQ in _stub_log(tmp_path),
                             ASKED_S), _stub_log(tmp_path)
            before = procinfo.reads_made(w.proc.pid)
            assert not wait_until(w, lambda: "Error" in _screen(w),
                                  SPIN_SAMPLE_S,
                                  "the launcher's silence to run"), \
                "the start ended in the silence:\n%s" % _screen(w)
            after = procinfo.reads_made(w.proc.pid)
            assert after - before < READS_PER_S_MAX * SPIN_SAMPLE_S, \
                "%d reads in %d s" % (after - before, SPIN_SAMPLE_S)
    finally:
        _end_the_stub(tmp_path)


CTRL_F2 = "\x1b[1;5Q"       # Debug > Quit from the keyboard
CANCEL_KEYS = [("esc", (ESC,)), ("ctrl-g-q", (CTRL_G, "q")),
               ("ctrl-f2", (CTRL_F2,))]


# @scenario SC-debug-93
@pytest.mark.parametrize("keys", [k for _, k in CANCEL_KEYS],
                         ids=[n for n, _ in CANCEL_KEYS])
@pytest.mark.parametrize("second", [False, True], ids=["first", "second"])
def test_esc_while_the_debug_launch_waits_cancels_the_start(tmp_path, second,
                                                            keys):
    """Esc, or Debug > Quit by its Ctrl-G letter or its key, during the first
    wait for the debug launch, or during the wait that follows the second ask,
    cancels the start and ends the launcher."""
    try:
        with WpeSession(str(tmp_path), SEED, filename="p.scala", wait=1.5,
                        env_extra=_project(tmp_path, answers=1, launch_from=99,
                                           launch_s=6)) as w:
            w.key(CTRL_G, "r", delay=0.8)
            if second:
                assert _wait_for(w, lambda: ASKING_SEEN in _screen(w),
                                 ASKED_S), _screen(w)
            else:
                assert _wait_for(w, lambda: WAITING_LAUNCH in _screen(w),
                                 ASKED_S), _screen(w)
            w.key(*keys, delay=0.6)
            assert _wait_for(w, lambda: CANCELLED in _screen(w), SAID_S), \
                "the key should cancel the start and say so:\n%s" % _screen(w)
            assert BUSY + "\n" not in _screen(w)
            assert w.alive(), "the editor ended"
    finally:
        _end_the_stub(tmp_path)
