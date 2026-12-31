"""What the assistant's commands download stays until the editor ends.

The layer a command writes in over a build tool's cache lies in a folder in memory that the editor hands from one
command to the next.  The user's own cache is never written.  Where the layer cannot be handed on, the command gets
a layer of its own and runs as ever.  Each row has a stand-in cache in a home of its own and looks, at its end,
that no folder of it is left in /dev/shm.
"""
import os
import pathlib
import shutil
import signal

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
GONE_NOTE = "downloads kept for the commands of an editor that ended were removed"
NPM, MAVEN = ".npm/_cacache", ".m2/repository"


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


def _hold(tmp_path, cache, upper):
    """A sandbox of the row's own on the folders a command of the editor's was given; None while they are taken."""
    work = upper.parent / ("w" + upper.name[1:])
    argv = [host_tools._wrapper("bwrap"), "--die-with-parent", "--dev-bind", "/", "/", "--overlay-src", str(cache),
            "--overlay", str(upper), str(work), "/mnt", "sh", "-c", "echo held; read word"]
    held = gui_owner.current().launch(argv, gui_owner.tool_env(extra_env={"XWPE_TEST_TOOLS": "bwrap"}), None, str(tmp_path), "tool",
                                      "a sandbox that still holds the folders", stdio=gui_owner.PIPES)
    if held.proc.stdout.readline().strip() == b"held":
        return held
    held.end()
    return None


def _take_away(folder):
    """Remove @folder as a logout would: the kernel's own folder in a work folder has no rights at all."""
    for work in folder.glob("w*/work"):
        work.chmod(0o700)
    shutil.rmtree(folder)


# @scenario SC-ai-contain-session-caches-killed
def test_the_command_after_a_killed_one_starts(tmp_path):
    waits = "echo ADDED > ~/%s/new; mkfifo go; echo up > up.txt; read word < go" % NPM
    held = []
    with Asked(tmp_path, [waits, "cat ~/%s/a.jar > got.txt; ls ~/%s >> got.txt" % (NPM, NPM),
                          "cat ~/%s/new > again.txt 2>&1; true" % NPM]) as a:
        a.ask()
        assert wait_until(a.s, (a.work / "up.txt").exists, RUN_POLL_S, what="the first command"), a.traced()
        upper = next(p.parent for p in a.rooms()[0].glob("u*/new"))
        for pid in _bwraps_below(a.s.proc.pid):
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        a.answered()

        def take():
            one = _hold(tmp_path, a.home / NPM, upper)
            if one:
                held.append(one)
            return one is not None

        assert wait_until(a.s, take, RUN_POLL_S, what="the folders to be free of the killed sandbox")
        try:
            got = a.run("got.txt")
            assert got == "JAR %s\na.jar\n" % NPM, got + a.traced()
            assert NOT_USED in a.traced()
        finally:
            held[0].proc.communicate(b"\n", timeout=gui_owner.scaled(RUN_POLL_S))
            held[0].end()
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
    # other editors' folders can be there too: the row judges only the one of its own editor
    look = 'for d in /dev/shm/r.*; do echo "$d:" $(ls "$d" 2>&1) >> got.txt; done; echo END >> got.txt'
    with Asked(tmp_path, ["echo ADDED > ~/%s/new" % NPM, look], env_more={"XWPE_AI_CONTAIN_READ": "/dev/shm"}) as a:
        a.run()
        got = a.run("got.txt")
        rooms = a.rooms()
        assert rooms, a.traced()
        assert "%s:\n" % rooms[0] in got and got.endswith("END\n"), got
    _gone(rooms)


# @scenario SC-ai-contain-session-caches-little-room
def test_little_room_keeps_the_layer_of_one_command(tmp_path):
    with Asked(tmp_path, ["echo ADDED > ~/%s/new && echo wrote > got.txt" % NPM, "ls ~/%s > again.txt" % NPM],
               env_more={"XWPE_TEST_FAULT": "contain-layer-no-room:1"}) as a:
        assert a.run("got.txt") == "wrote\n"
        assert a.run("again.txt") == "a.jar\n"
        assert not a.rooms(), a.traced()
