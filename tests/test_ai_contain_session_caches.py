"""What the assistant's commands download stays until the editor ends.

The layer a command writes in over a build tool's cache lies in a folder in memory that the editor hands from one
command to the next.  The user's own cache is never written.  Where the layer cannot be handed on, the command gets
a layer of its own and runs as ever.  Each row has a stand-in cache in a home of its own and looks, at its end,
that no folder of it is left in /dev/shm.
"""
import fcntl
import os
import pathlib
import select
import shutil
import signal
import time

import pytest

import gui_owner
import host_tools
import procinfo
from build_config import requires
from host_tools import needs
from test_ai_contain_tool_caches import RUN_POLL_S, SEED, _home, _put, _tree
from wpe_driver import ALT, WpeSession, pane_says, pane_text_with_history, wait_until

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

LAYER = "contain session cache layer "
NOT_USED = "contain session cache layer not used: "
TRY = "contain session cache try "
SWEPT = "contain room left to the sweep "
GONE_NOTE = "downloads kept for the commands of an editor that ended were removed"
NPM, MAVEN = ".npm/_cacache", ".m2/repository"
MANY = 210000           # more entries than one drop removes (WPE_TREE_DROP_MAX, 200000)
SWEEP_S = 120           # the longest the removing process may take
QUIT_S = 15             # Quit does not wait for it


class Asked:
    """An editor whose assistant runs one command for each request of the user's."""

    def __init__(self, tmp_path, commands, env_more=None):
        self.home, self.work = tmp_path / "home", tmp_path / "work"
        if not self.home.exists():
            _home(tmp_path)
            _put(self.home / MAVEN / "m.jar", "JAR maven\n")
        self.work.mkdir(exist_ok=True)
        self.trace = tmp_path / "ui.trace"
        turns = []
        for i, command in enumerate(commands):
            turns += ["TOOL run_command %s" % command, "DONE answer-%d" % i]
        self.env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
                    "HOME": str(self.home), "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns),
                    "XWPE_UI_TRACE": str(self.trace)}
        self.env.update(env_more or {})
        self.asked = 0

    def __enter__(self):
        self.s = WpeSession(str(self.work), SEED, env_extra=self.env, filename="t.c")
        return self

    def __exit__(self, *exc):
        self.s.close()

    def ask(self):
        if self.asked and "AI changeset" in "\n".join(self.s.display()):
            for key in (ALT.AI, "o", "a"):      # keep what the last command wrote in the workspace
                self.s.key(key, delay=0.6)
        self.s.key(ALT.AI, delay=0.6)
        self.s.key("g", delay=0.6)
        self.s.key("build\r", delay=1.0)

    def answered(self):
        """Wait for the end of the request asked last."""
        word = "answer-%d" % self.asked
        self.asked += 1
        assert wait_until(self.s, lambda: pane_says("\n".join(self.s.display()), word), RUN_POLL_S,
                          what=word), "\n".join(self.s.display())

    def run(self, out=None):
        """Ask, wait for the answer, and return what the command left in @out."""
        self.ask()
        self.answered()
        return self.read(out) if out else ""

    def read(self, name):
        path = self.work / name
        return path.read_text() if path.exists() else ""

    def traced(self):
        return self.trace.read_text(errors="replace") if self.trace.exists() else ""

    def rooms(self):
        """The folders the trace says a command was given, in the order they were first seen."""
        seen = []
        for line in self.traced().splitlines():
            if LAYER in line:
                room = pathlib.Path(line.split(LAYER, 1)[1].strip())
                if room not in seen:
                    seen.append(room)
        return seen


def _pane_told(session):
    """Whether the pane, scrolled back if it has to be, says that downloads were dropped."""
    return pane_says("\n".join(pane_text_with_history(session, ["dropped"])), "downloaded was dropped")


def _gone(rooms):
    assert rooms, "no command was given the session's folder"
    left = [str(r) for r in rooms if r.exists()]
    assert not left, "left in memory: %s" % left


# @scenario SC-ai-contain-session-caches-next
def test_a_file_one_command_adds_is_there_for_the_next(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new" % NPM, "cat ~/%s/new > got.txt 2>&1; true" % NPM]) as a:
        before = _tree(a.home / NPM)
        a.run()
        got = a.run("got.txt")
        assert got == "ADDED\n", got
        assert _tree(a.home / NPM) == before, "a command changed the user's own cache"
        rooms = a.rooms()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-deleted
def test_what_a_command_deletes_stays_deleted(tmp_path):
    with Asked(tmp_path, ["rm ~/%s/a.jar" % NPM, "ls ~/%s > got.txt; echo END >> got.txt" % NPM]) as a:
        a.run()
        got = a.run("got.txt")
        assert got == "END\n", got
        assert (a.home / NPM / "a.jar").exists(), "a command removed a file of the user's own cache"
        rooms = a.rooms()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-apart
def test_two_caches_do_not_mix(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new" % NPM, "ls ~/%s ~/%s > got.txt" % (MAVEN, NPM)]) as a:
        a.run()
        got = a.run("got.txt")
        maven, npm = got.split(NPM + ":")
        assert "m.jar" in maven and "new" not in maven and "new" in npm, got
        rooms = a.rooms()
    _gone(rooms)


def _bwraps_below(pid):
    """The bubblewraps among the processes below @pid, which this row started."""
    return [one for one in procinfo.descendants(pid) if gui_owner.command_name(one) == "bwrap"]


def _lock(room, how):
    """A hold of the row's own on the layer's lock file in @room, or None while somebody else's forbids it.

    It stands for a sandbox that still lives.  Nothing is mounted, so no kernel can answer "busy" for it.
    """
    fd = os.open(room / "lock", os.O_RDONLY)
    try:
        fcntl.flock(fd, how | fcntl.LOCK_NB)
    except BlockingIOError:
        os.close(fd)
        return None
    return fd


def _holders(room):
    """The processes /proc/locks names for a lock on the layer's lock file."""
    at = os.stat(room / "lock")
    want = "%02x:%02x:%d" % (os.major(at.st_dev), os.minor(at.st_dev), at.st_ino)
    return [int(f[4]) for f in (line.split() for line in open("/proc/locks")) if f[1] == "FLOCK" and f[5] == want]


def _take_away(folder):
    """Remove @folder as a logout would: the kernel's own folder in a work folder has no rights at all."""
    for work in folder.glob("w*/work"):
        work.chmod(0o700)
    shutil.rmtree(folder)


# @scenario SC-ai-contain-session-caches-killed
def test_the_command_after_a_killed_one_starts(tmp_path):
    waits = "echo ADDED > ~/%s/new; echo up > up.txt; sleep 600" % NPM   # killed below; a command may make no fifo
    held = []
    with Asked(tmp_path, [waits, "cat ~/%s/a.jar > got.txt; ls ~/%s >> got.txt" % (NPM, NPM),
                          "cat ~/%s/new > again.txt 2>&1; true" % NPM]) as a:
        a.ask()
        assert wait_until(a.s, (a.work / "up.txt").exists, RUN_POLL_S, what="the first command"), a.traced()
        room = a.rooms()[0]
        assert any(pid != a.s.proc.pid for pid in _holders(room)), "the sandbox holds no lock of its own: %s" % _holders(room)
        assert _bwraps_below(a.s.proc.pid), "no sandbox is running to be killed"
        assert _lock(room, fcntl.LOCK_EX) is None, "the lock of a running command was free"
        for pid in _bwraps_below(a.s.proc.pid):
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        a.answered()

        def take():
            one = _lock(room, fcntl.LOCK_EX)
            if one is not None:
                fcntl.flock(one, fcntl.LOCK_SH)
                held.append(one)
            return one is not None

        assert wait_until(a.s, take, RUN_POLL_S, what="the lock to be free of the killed sandbox")
        try:
            got = a.run("got.txt")
            assert got == "JAR %s\na.jar\n" % NPM, got + a.traced()
            assert NOT_USED in a.traced()
        finally:
            os.close(held[0])
        again = a.run("again.txt")
        assert again == "ADDED\n", "the folder was free again and was not used:\n" + again + a.traced()
        rooms = a.rooms()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-taken
def test_a_layer_that_was_taken_away_is_made_again(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new" % NPM, "ls ~/%s > got.txt" % NPM,
                          "echo AGAIN > ~/%s/more" % NPM, "cat ~/%s/more > again.txt" % NPM]) as a:
        a.run()
        first = a.rooms()[0]
        _take_away(first)
        got = a.run("got.txt")
        assert got == "a.jar\n", got + a.traced()
        a.run()
        assert a.run("again.txt") == "AGAIN\n"
        rooms = a.rooms()
        assert len(rooms) == 2 and rooms[1] != first, rooms
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-quit
def test_quit_leaves_no_room(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new" % NPM]) as a:
        a.run()
        rooms = a.rooms()
        assert rooms and (rooms[0]).is_dir(), a.traced()
        a.s.key("\x1b", delay=0.6)
        a.s.key("\x1bx", delay=0.6)
        assert a.s.ended_within(RUN_POLL_S) == 0, "\n".join(a.s.display())
        _gone(rooms)


# @scenario SC-ai-contain-session-caches-killed-editor
def test_a_killed_editor_s_room_goes_at_the_next_first_command(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new" % NPM]) as a:
        a.run()
        first = a.rooms()
        assert first and first[0].is_dir(), a.traced()
        a.s.kill_editor()
        a.s.ended_within(RUN_POLL_S)
    with Asked(tmp_path, ["ls ~/%s > got.txt" % NPM]) as b:
        got = b.run("got.txt")
        assert got == "a.jar\n", got
        assert not first[0].exists(), "the killed editor's downloads stayed in memory"
        pane = "\n".join(pane_text_with_history(b.s, [GONE_NOTE]))
        assert pane_says(pane, GONE_NOTE), pane
        rooms = b.rooms()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-mask
def test_the_command_cannot_reach_the_layer_s_folder(tmp_path):
    name = "mine-%d" % os.getpid()
    look = "find /dev/shm -name %s > got.txt 2>/dev/null; echo END >> got.txt" % name
    with Asked(tmp_path, ["echo ADDED > ~/%s/%s" % (NPM, name), look],
               env_more={"XWPE_AI_CONTAIN_READ": "/dev/shm"}) as a:
        a.run()
        got = a.run("got.txt")
        rooms = a.rooms()
        assert rooms, a.traced()
        assert got == "END\n", got
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-others
def test_a_command_never_sees_another_editor_s_downloads(tmp_path):
    name = "theirs-%d" % os.getpid()
    look = "find /dev/shm -name %s > got.txt 2>/dev/null; echo END >> got.txt" % name
    (tmp_path / "one").mkdir()
    (tmp_path / "two").mkdir()
    with Asked(tmp_path / "one", ["echo ADDED > ~/%s/%s && echo wrote > got.txt" % (NPM, name)]) as one:
        assert one.run("got.txt") == "wrote\n"
        rooms = one.rooms()
        assert list(rooms[0].glob("u*/%s" % name)), "the first editor kept nothing: the row judges nothing"
        with Asked(tmp_path / "two", [look], env_more={"XWPE_AI_CONTAIN_READ": "/dev/shm"}) as two:
            got = two.run("got.txt")
            assert got == "END\n", "another editor's downloads are in sight:\n" + got
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-ended
def test_a_command_that_ended_well_is_not_tried_again(tmp_path):
    with Asked(tmp_path, ["echo ONE > ~/%s/new" % NPM, "cat ~/%s/new > got.txt" % NPM,
                          "cat ~/%s/new > again.txt" % NPM]) as a:
        a.run()
        assert a.run("got.txt") == "ONE\n"
        assert a.run("again.txt") == "ONE\n"
        assert a.traced().count(TRY) == 1, "a command after one that ended well was tried first:\n" + a.traced()
        rooms = a.rooms()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-granted
def test_a_folder_allowed_for_reading_starts_the_downloads_anew(tmp_path):
    outside = tmp_path / "outside"
    outside.mkdir()
    (outside / "o.txt").write_text("OUTSIDE\n")
    turns = ["TOOL run_command echo ADDED > ~/%s/new" % NPM, "DONE answer-0",
             "TOOL read_file %s" % (outside / "o.txt"), "DONE answer-1",
             "TOOL run_command ls ~/%s > got.txt; echo MORE > ~/%s/more" % (NPM, NPM), "DONE answer-2",
             "TOOL run_command cat ~/%s/more > again.txt 2>&1; true" % NPM, "DONE answer-3"]
    with Asked(tmp_path, [], env_more={"XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns)}) as a:
        a.run()
        a.ask()
        assert wait_until(a.s, lambda: pane_says("\n".join(a.s.display()), "f this folder"), RUN_POLL_S,
                          what="the read box"), "\n".join(a.s.display())
        a.s.key("f", delay=0.8)
        a.answered()
        got = a.run("got.txt")
        assert got == "a.jar\n", "what was downloaded before the folder was allowed is still there:\n" + got
        assert _pane_told(a.s), "the user is not told"
        assert a.run("again.txt") == "MORE\n", "the new layer keeps nothing:\n" + a.traced()
        rooms = a.rooms()
        assert len(rooms) == 2, a.traced()
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-bound
def test_downloads_past_their_bound_go_and_the_pane_says_it(tmp_path):
    big = "dd if=/dev/zero of=$HOME/%s/big bs=1000 count=2000 2>/dev/null && wc -c < ~/%s/big > got.txt" % (NPM, NPM)
    with Asked(tmp_path, [big, "ls ~/%s > again.txt" % NPM],
               env_more={"XWPE_TEST_FAULT": "contain-layer-small-bound:1"}) as a:
        assert a.run("got.txt").strip() == "2000000", "the command that passed the bound lost its result"
        rooms = a.rooms()
        assert rooms and not rooms[0].exists(), "the downloads past their bound are still in memory"
        assert a.run("again.txt") == "a.jar\n"
        assert _pane_told(a.s), "the user is not told"
        rooms = a.rooms()
    _gone(rooms)


def _sweeps_of(room):
    """A descriptor for each process that is removing @room, to wait for its end."""
    found = []
    for proc in pathlib.Path("/proc").iterdir():
        if not proc.name.isdigit():
            continue
        try:
            words = (proc / "cmdline").read_bytes().split(b"\0")
            if b"--sweep" in words and os.fsencode(str(room)) in words:
                found.append(os.pidfd_open(int(proc.name)))
        except OSError:
            continue                    # it ended while it was looked at
    return found


def _wait_for_sweeps(room):
    """Wait for the end of whatever removes @room."""
    for fd in _sweeps_of(room):
        try:
            assert select.select([fd], [], [], SWEEP_S)[0], "the removal of %s does not end" % room
        finally:
            os.close(fd)


def _quit(a):
    """Quit the editor and return how long that took."""
    if "AI changeset" in "\n".join(a.s.display()):
        for key in (ALT.AI, "o", "a"):          # keep what the command wrote in the workspace
            a.s.key(key, delay=0.6)
    a.s.key("\x1b", delay=0.6)
    started = time.monotonic()
    a.s.key("\x1bx", delay=0.0)
    assert a.s.ended_within(RUN_POLL_S) == 0, "\n".join(a.s.display())
    return time.monotonic() - started


def _clear(rooms):
    """Take away what a failed row would leave in memory: each by its own path, the deepest names first."""
    for room in rooms:
        if room.exists():
            for folder, names, _ in os.walk(room):
                for name in names:
                    os.chmod(os.path.join(folder, name), 0o700, follow_symlinks=False)
            _take_away(room)


# @scenario SC-ai-contain-session-caches-deep
def test_a_tree_of_400_folders_goes(tmp_path):
    deep = "cd ~/%s && i=0 && while [ $i -lt 400 ]; do mkdir d && cd d || exit; i=$((i+1)); done; echo made" % NPM
    with Asked(tmp_path, ["(%s) > got.txt" % deep]) as a:
        assert a.run("got.txt") == "made\n"
        rooms = a.rooms()
        assert rooms and rooms[0].is_dir(), a.traced()
        try:
            _quit(a)
            _wait_for_sweeps(rooms[0])
            _gone(rooms)
        finally:
            _clear(rooms)


# @scenario SC-ai-contain-session-caches-many
def test_more_entries_than_one_drop_removes_still_go(tmp_path):
    many = ("cd ~/%s && mkdir many && cd many && seq 1 %d | xargs touch && echo made" % (NPM, MANY))
    with Asked(tmp_path, ["(%s) > got.txt" % many]) as a:
        assert a.run("got.txt") == "made\n"
        rooms = a.rooms()
        assert rooms, a.traced()
        try:
            assert _quit(a) < QUIT_S, "Quit waited for the removal"
            _wait_for_sweeps(rooms[0])
            _gone(rooms)
        finally:
            _clear(rooms)


# @scenario SC-ai-contain-session-caches-many-killed
def test_a_killed_editor_s_many_files_go_at_the_next_first_command(tmp_path):
    many = ("cd ~/%s && mkdir many && cd many && seq 1 %d | xargs touch && echo made" % (NPM, MANY))
    with Asked(tmp_path, ["(%s) > got.txt; sleep %d" % (many, SWEEP_S)]) as a:
        a.ask()                     # the command is still running when the editor is killed
        assert wait_until(a.s, lambda: a.read("got.txt") == "made\n", SWEEP_S, what="the files"), a.traced()
        first = a.rooms()
        assert first and first[0].is_dir(), a.traced()
        a.s.kill_editor()
        a.s.ended_within(RUN_POLL_S)
    try:
        with Asked(tmp_path, ["true"]) as b:
            b.ask()                     # the first request takes up what the killed editor left
            assert wait_until(b.s, lambda: SWEPT + str(first[0]) in b.traced(), RUN_POLL_S,
                              what="the start of the removal"), b.traced()
            _wait_for_sweeps(first[0])
            _gone(first)
    finally:
        _clear(first)


# @scenario SC-ai-contain-session-caches-unreadable
def test_a_folder_nobody_can_look_into_makes_the_downloads_go(tmp_path):
    closed = ("cd ~/%s && mkdir closed && dd if=/dev/zero of=closed/big bs=1000 count=2000 2>/dev/null"
              " && chmod 0 closed && echo made" % NPM)
    with Asked(tmp_path, ["(%s) > got.txt" % closed, "ls ~/%s > again.txt" % NPM],
               env_more={"XWPE_TEST_FAULT": "contain-layer-small-bound:1"}) as a:
        assert a.run("got.txt") == "made\n"
        rooms = a.rooms()
        try:
            assert rooms and not rooms[0].exists(), "downloads nobody could measure are still in memory"
            assert a.run("again.txt") == "a.jar\n"
            assert _pane_told(a.s), "the user is not told"
            rooms = a.rooms()
        finally:
            _clear(rooms)
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-little-room
def test_little_room_keeps_the_layer_of_one_command(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new && echo wrote > got.txt" % NPM, "ls ~/%s > again.txt" % NPM],
               env_more={"XWPE_TEST_FAULT": "contain-layer-no-room:1"}) as a:
        assert a.run("got.txt") == "wrote\n"
        assert a.run("again.txt") == "a.jar\n"
        assert not a.rooms(), a.traced()
