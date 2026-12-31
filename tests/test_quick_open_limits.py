"""Quick Open where something runs out or goes wrong under its walk: no process, no descriptor, many
mounts, mounts inside mounts, crowds of links, odd names, folders replaced while they are read, a reader
that is killed or stopped, Enter before the name is there, a debugger or the assistant at work beside it.

What the user is told must be true, and the editor goes on.  The mounts are memory disks in a
namespace of the editor's own, or those of tests/deadfs.py where one has to be slow.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_quick_open_limits.py
"""
import os
import re
import resource
import shlex
import signal
import socket
import subprocess
import sys

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import test_debugger_integration as dbg  # noqa: E402
import wpe_driver  # noqa: E402
from build_config import requires, skip_on_a_sanitizer_build  # noqa: E402
from host_tools import limit_running, needs  # noqa: E402
from mode_premise import folder_mode_is_obeyed, names_may_be_any_bytes  # noqa: E402
from procinfo import PROC_ROOT, command_line, open_descriptors  # noqa: E402
from test_dead_mount import (CTRL_P, END_DEADLINE_S, ESC, ONE_WAIT_S, WALK_WAIT_S, _screen,  # noqa: E402
                             _seconds_to_show, _session, dead_mount)
from test_far_walks import _editor, _editor_over_mounts, _leave, _server_of, _walkers  # noqa: E402
from wpe_driver import ALT, WAIT_SCALE, WpeSession, wait_screen, wait_until  # noqa: E402

DOWN = "\x1b[B"
F5, F9 = "\x1b[15~", "\x1b[20~"        # Modern keys: run or continue, breakpoint
NOT_ANSWERING = "not answering"
#: The titles of a list that may still grow: the second one from the moment a folder has been silent for a while.
STILL_READING = ("reading folders", "folder not answering yet")
NO_FILES = "No files under this folder"
UNREAD = "could not be read"


def _editor_after(tmp_path, monkeypatch, commands):
    """The editor started in a namespace of its own, after the shell lines @commands."""
    (tmp_path / "starter").mkdir()
    inner = tmp_path / "starter" / "inner"
    inner.write_text("#!/bin/sh\nPATH=/usr/bin:/bin:/usr/sbin:/sbin\n%s\nexec %s \"$@\"\n" % (
        "\n".join(commands), shlex.quote(os.path.abspath(wpe_driver.WPE_BIN))))
    inner.chmod(0o755)
    starter = tmp_path / "starter" / "wpe"
    starter.write_text("#!/bin/sh\nexec unshare -Urm %s \"$@\"\n" % shlex.quote(str(inner)))
    starter.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(starter))


def _memory_disk(folder, *names):
    """The shell lines that put a memory disk on @folder with the files @names."""
    folder = shlex.quote(str(folder))
    return ["mkdir -p %s && mount -t tmpfs t %s" % (folder, folder)] + [
        ": > %s/%s" % (folder, name) for name in names]


def _editor_alone(tmp_path):
    return _session(tmp_path, "local.txt", env={"XWPE_KEYS": "modern"})


def _ready(w):
    assert wait_screen(w, "local text", END_DEADLINE_S), _screen(w)


def test_no_process_to_be_had_is_not_a_silent_folder(tmp_path):
    """The user has as many processes as he may: the list is empty, and the box does not say that the
    folder holds no file or does not answer."""
    with _editor_alone(tmp_path) as w:
        _ready(w)
        old = limit_running(w.proc.pid, resource.RLIMIT_NPROC, 1)
        w.key(CTRL_P, delay=0.5)
        shown = _screen(w)
        assert UNREAD in shown and NO_FILES not in shown and NOT_ANSWERING not in shown, shown
        w.key(ESC, delay=0.3)
        limit_running(w.proc.pid, resource.RLIMIT_NPROC, old)
        w.key(CTRL_P, delay=0.5)
        shown = _screen(w)
        assert "local.txt" in shown and UNREAD not in shown, shown
        _leave(w)


def test_no_descriptor_left_is_not_a_silent_folder(tmp_path):
    """So does an editor that has as many files open as it may."""
    with _editor_alone(tmp_path) as w:
        _ready(w)
        old = limit_running(w.proc.pid, resource.RLIMIT_NOFILE, 3)
        w.key(CTRL_P, delay=0.5)
        shown = _screen(w)
        assert UNREAD in shown and NO_FILES not in shown and NOT_ANSWERING not in shown, shown
        limit_running(w.proc.pid, resource.RLIMIT_NOFILE, old)
        _leave(w)


@dead_mount
@pytest.mark.parametrize("last", [False, True], ids=["killed", "stopped"])
def test_a_reader_that_is_killed_or_stopped_from_outside(tmp_path, monkeypatch, last):
    """What it had not read is missing, and the title says so; the box takes keys and closes."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt"])
    with _editor(tmp_path) as w:
        _ready(w)
        flags["mnt"].write_text("slow 1.0")
        w.key(CTRL_P, delay=0.4)
        readers = _walkers(w)
        assert readers, _screen(w)
        for pid in readers:
            os.kill(pid, signal.SIGSTOP if last else signal.SIGKILL)
        _seconds_to_show(w, NOT_ANSWERING if last else UNREAD, WALK_WAIT_S)
        assert "wanted.txt" in _screen(w), _screen(w)
        w.key("wan", delay=0.3)
        assert "wan_" in _screen(w), _screen(w)
        _leave(w)
        assert wait_until(w, lambda: not any(command_line(pid) for pid in readers), END_DEADLINE_S,
                          what="the readers to be gone")


@dead_mount
def test_six_mounts_one_inside_the_other_are_all_listed(tmp_path, monkeypatch):
    lines, folder = [], tmp_path
    for depth in range(1, 7):
        folder = folder / ("m%d" % depth)
        lines += _memory_disk(folder, "inside%d.txt" % depth)
    _editor_after(tmp_path, monkeypatch, lines)
    with _editor(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=0.3)
        w.key("inside", delay=0.5)
        shown = _screen(w)
        missing = [d for d in range(1, 7) if "inside%d.txt" % d not in shown]
        assert not missing, "%s\n%s" % (missing, shown)
        _leave(w)


@dead_mount
def test_fifty_mounts_are_all_listed(tmp_path, monkeypatch):
    names = ["disk%02d" % n for n in range(50)]
    lines = [line for name in names for line in _memory_disk(tmp_path / name, "only%s.txt" % name[4:])]
    _editor_after(tmp_path, monkeypatch, lines)
    with _editor(tmp_path) as w:
        _ready(w)
        for number in (0, 24, 49):
            w.key(CTRL_P, delay=0.3)
            w.key("only%02d" % number, delay=0.8)
            shown = _screen(w)
            assert "disk%02d/only%02d.txt" % (number, number) in shown, shown
            assert UNREAD not in shown and NOT_ANSWERING not in shown, shown
            w.key(ESC, delay=0.3)
        _leave(w)


@dead_mount
def test_forty_slow_mounts_are_all_listed(tmp_path, monkeypatch):
    """More readers at work at once than the editor's loop has places: none is given up for that."""
    names = ["mnt%02d" % n for n in range(40)]
    flags = _editor_over_mounts(tmp_path, monkeypatch, names)
    with _editor(tmp_path) as w:
        assert wait_screen(w, "local text", 3 * END_DEADLINE_S), _screen(w)
        for flag in flags.values():
            flag.write_text("slow 0.4")
        w.key(CTRL_P, delay=0.3)
        assert wait_until(w, lambda: "reading" not in _screen(w), WALK_WAIT_S, what="the end"), _screen(w)
        assert UNREAD not in _screen(w) and "left out" not in _screen(w), _screen(w)
        for number in (0, 20, 39):
            w.key("mnt%02d/a.txt" % number, delay=0.4)
            assert "x mnt%02d/a.txt" % number in _screen(w), _screen(w)
            w.key("\x7f" * 11, delay=0.3)
        _leave(w)


def _links_into_a_mount(tmp_path, monkeypatch, count):
    farm = tmp_path / "farm"
    farm.mkdir()
    for number in range(count):
        (farm / ("link%06d" % number)).symlink_to("../store/kept.txt")
    _editor_after(tmp_path, monkeypatch, _memory_disk(tmp_path / "store", "kept.txt"))


@dead_mount
def test_three_thousand_links_into_a_mount_are_listed(tmp_path, monkeypatch):
    """A folder of links into a disk of its own, as a package store makes: fewer than the list holds."""
    _links_into_a_mount(tmp_path, monkeypatch, 3000)
    with _editor(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=1.0)
        w.key("link002999", delay=0.5)
        shown = _screen(w)
        assert "farm/link002999" in shown and "cut" not in shown, shown
        _leave(w)


@dead_mount
def test_a_crowd_of_links_into_a_mount_does_not_hold_the_editor(tmp_path, monkeypatch):
    """More links than the list holds, and no more files than a shared /tmp can bear."""
    _links_into_a_mount(tmp_path, monkeypatch, 4900)
    with _editor(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=0.1)
        since = gui_owner.Stopwatch()
        w.key("link", delay=0.05)
        _seconds_to_show(w, "farm/link", WALK_WAIT_S)
        _seconds_to_show(w, "list cut", WALK_WAIT_S)
        assert since.took() < gui_owner.scaled(ONE_WAIT_S), "%.1f s" % since.took()
        _leave(w)


def test_a_place_of_more_folders_than_are_looked_through(tmp_path):
    """As /usr/share/doc: the files of the folders that fit are listed, and the title says that it is cut."""
    for number in range(2100):
        folder = tmp_path / ("pack%04d" % number)
        folder.mkdir()
        (folder / "readme").touch()
    with _editor_alone(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=1.0)
        w.key("readme", delay=0.5)
        shown = _screen(w)
        assert re.search(r"pack\d{4}/readme", shown) and "list cut" in shown, shown
        w.key("\x7f" * 6, "local", delay=0.3)
        assert "x local.txt" in _screen(w), _screen(w)
        _leave(w)


NO_UTF8_NAME = b"raw\xff\xfebytes.txt"
ODD_NAMES = [
    # (the name, what is typed to find it)
    pytest.param([(b"line\nbreak.txt", "break.txt"), (b"n" * 251 + b".txt", "nnnnnn"),
                  ("\u00e1\u00f1o.txt".encode(), "\u00f1o.txt")], id="utf8"),
    pytest.param([(NO_UTF8_NAME, "bytes.txt")], id="not_utf8"),
]


@pytest.mark.parametrize("odd", ODD_NAMES)
def test_odd_names_are_listed_and_opened(tmp_path, odd):
    folder_mode_is_obeyed(str(tmp_path), 0)
    for name, _ in odd:
        names_may_be_any_bytes(str(tmp_path), name)
        with open(os.path.join(os.fsencode(str(tmp_path)), name), "wb") as fh:
            fh.write(b"inside the odd one\n")
    os.mkfifo(str(tmp_path / "pipe.txt"))
    (tmp_path / "round").symlink_to("round")
    (tmp_path / "up").symlink_to("..")
    closed = tmp_path / "closed"
    closed.mkdir()
    closed.chmod(0)
    with _editor_alone(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=0.5)
        shown = _screen(w)
        assert "pipe.txt" not in shown and "round" not in shown, shown
        assert UNREAD not in shown and NOT_ANSWERING not in shown, shown
        for _, typed in odd:
            w.key(typed, delay=0.4)
            w.key("\r", delay=0.6)
            assert wait_screen(w, "inside the odd one", ONE_WAIT_S), "%s\n%s" % (typed, _screen(w))
            w.key("\x17", delay=0.5)
            w.key(CTRL_P, delay=0.4)
        _leave(w)
    closed.chmod(0o700)


@dead_mount
@pytest.mark.parametrize("over", ["project", "slow mount"])
def test_opened_and_closed_thirty_times_leaves_nothing(tmp_path, monkeypatch, over):
    """No reader stays, no descriptor stays, and the folder is not taken for a silent one."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt"])
    with _editor(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=0.5)
        w.key(ESC, delay=0.5)
        if over == "slow mount":
            flags["mnt"].write_text("slow 0.6")
        before = open_descriptors(w.proc.pid)
        for _ in range(30):
            w.key(CTRL_P, delay=0.25)
            w.key(ESC, delay=0.05)
        w.key(CTRL_P, delay=0.1)
        _seconds_to_show(w, "mnt/a.txt", WALK_WAIT_S)
        assert "left out" not in _screen(w) and UNREAD not in _screen(w), _screen(w)
        w.key(ESC, delay=0.1)
        assert wait_until(w, lambda: not _walkers(w), END_DEADLINE_S, what="no reader"), _walkers(w)
        w.key(CTRL_P, delay=0.1)
        w.key(ESC, delay=1.0)
        after = open_descriptors(w.proc.pid)
        assert len(after) <= len(before) + 1, (before, after)
        _leave(w)


@dead_mount
def test_the_editor_stopped_and_resized_during_the_walk(tmp_path, monkeypatch):
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["mnt"])
    with _editor(tmp_path) as w:
        _ready(w)
        flags["mnt"].write_text("slow 0.8")
        w.key(CTRL_P, delay=0.3)
        os.kill(w.proc.pid, signal.SIGSTOP)
        w._read_for(1.0, 1.0)
        os.kill(w.proc.pid, signal.SIGCONT)
        w.resize(90, 30)
        _seconds_to_show(w, "mnt/a.txt", WALK_WAIT_S)
        assert wait_until(w, lambda: "Quick open" in _screen(w) and "reading" not in _screen(w)
                          and NOT_ANSWERING not in _screen(w), WALK_WAIT_S, what="the end"), _screen(w)
        _leave(w)


def _enter_while_the_mount_answers(w, tmp_path):
    """Enter, and in the same moment the mount "mt" gives the names it had held back."""
    server = _server_of(w, tmp_path, "mt")
    w.key("\r", delay=0)
    os.kill(server, signal.SIGUSR2)


def _held_mount_beside(tmp_path, monkeypatch, *names):
    """A project of the files sub/@names and a mount "mt", which holds a.txt; its flag."""
    (tmp_path / "sub").mkdir()
    for name in names:
        (tmp_path / "sub" / name).write_text("text of %s\n" % name)
    return _editor_over_mounts(tmp_path, monkeypatch, ["mt"])["mt"]


@dead_mount
def test_enter_opens_the_row_seen_and_not_one_that_comes_after(tmp_path, monkeypatch):
    """The list shows the one match there is; the better one comes with his Enter."""
    flag = _held_mount_beside(tmp_path, monkeypatch, "a.txt")
    with _editor(tmp_path) as w:
        _ready(w)
        flag.write_text("hold")
        w.key(CTRL_P, delay=0.3)
        w.key("/a.txt", delay=0.5)
        assert wait_screen(w, "x sub/a.txt", ONE_WAIT_S), _screen(w)
        shown = _screen(w)
        assert "mt/a.txt" not in shown and any(title in shown for title in STILL_READING), shown
        _enter_while_the_mount_answers(w, tmp_path)
        assert wait_screen(w, "text of a.txt", ONE_WAIT_S), _screen(w)
        w.key(CTRL_P, delay=0.8)
        w.key("/a.txt", delay=0.5)
        assert wait_until(w, lambda: 0 < _screen(w).find("mt/a.txt") < _screen(w).find("sub/a.txt"), ONE_WAIT_S,
                          what="the better one above the other"), _screen(w)
        _leave(w)


@dead_mount
def test_enter_waits_for_the_match_that_is_not_there_yet(tmp_path, monkeypatch):
    """Nothing matches when he presses Enter: the name that comes a moment later is opened."""
    flag = _held_mount_beside(tmp_path, monkeypatch, "b.txt")
    with _editor(tmp_path) as w:
        _ready(w)
        flag.write_text("hold")
        w.key(CTRL_P, delay=0.3)
        w.key("mt/a.txt", delay=0.5)
        assert "Nothing matches yet" in _screen(w), _screen(w)
        w.key("\r", delay=0.8)
        assert "Nothing matches yet" in _screen(w), "the box stays while more may come\n" + _screen(w)
        _enter_while_the_mount_answers(w, tmp_path)
        assert wait_screen(w, "alpha one", ONE_WAIT_S), _screen(w)
        _leave(w)


@dead_mount
@pytest.mark.parametrize("at_once", ["zz2.txt\r", "\x10zz2.txt\r"], ids=["name", "key and name"])
def test_a_name_and_enter_typed_in_one_go(tmp_path, monkeypatch, at_once):
    """The whole of what he typed decides, not the letters that were drawn first."""
    flag = _held_mount_beside(tmp_path, monkeypatch, "zz1.txt", "zz2.txt", "zz3.txt")
    with _editor(tmp_path) as w:
        _ready(w)
        flag.write_text("hold")
        if not at_once.startswith(CTRL_P):
            w.key(CTRL_P, delay=0.3)
        w.key(at_once, delay=0.3)
        assert wait_screen(w, "text of zz2.txt", ONE_WAIT_S), _screen(w)
        _leave(w)


@dead_mount
def test_the_row_he_went_to_stays_while_names_come_in_above(tmp_path, monkeypatch):
    """And Enter opens that row, however many better ones came."""
    flags = _editor_over_mounts(tmp_path, monkeypatch, ["amnt"])
    for name in ("zz1.txt", "zz2.txt", "zz3.txt"):
        (tmp_path / "sub").mkdir(exist_ok=True)
        (tmp_path / "sub" / name).write_text("text of %s\n" % name)
    with _editor(tmp_path) as w:
        _ready(w)
        flags["amnt"].write_text("slow 1.0")
        w.key(CTRL_P, delay=0.3)
        w.key("txt", delay=0.1)
        listed = re.findall(r"x ([a-z]+(?:/[a-z0-9]+)?\.txt) ", _screen(w))
        w.key(*[DOWN] * listed.index("sub/zz2.txt"), delay=0.02)
        assert "amnt/a.txt" not in _screen(w), _screen(w)
        _seconds_to_show(w, "amnt/a.txt", WALK_WAIT_S)
        w.key("\r", delay=0.5)
        assert wait_screen(w, "text of zz2.txt", ONE_WAIT_S), _screen(w)
        _leave(w)


# Folders that are renamed, replaced by a link out of the project and removed, for ever.
CHURN = """
import os, shutil, sys
os.chdir(sys.argv[1])
while True:
    for n in range(20):
        os.makedirs("t%d/in/side" % n)
        open("t%d/in/side/passing.txt" % n, "w").close()
    for n in range(20):
        os.rename("t%d/in" % n, "t%d/out" % n)
        os.symlink("/", "t%d/in" % n)
        shutil.rmtree("t%d/out" % n)
        os.unlink("t%d/in" % n)
        os.rmdir("t%d" % n)
"""


def test_folders_that_go_and_are_replaced_while_they_are_read(tmp_path):
    """A build or a checkout works in the project: what stays is listed each time, and the title does not
    speak of a folder that could not be read."""
    stays = tmp_path / "z" / "stays"
    stays.mkdir(parents=True)
    (stays / "kept.txt").touch()
    with _editor_alone(tmp_path) as w:
        _ready(w)
        work = gui_owner.current().launch([sys.executable, "-I", "-c", CHURN, str(tmp_path)], gui_owner.tool_env(),
                                          str(tmp_path), str(tmp_path / "z"), "stand-in", "a build at work").proc
        for _ in range(40):
            w.key(CTRL_P, delay=0.05)
            w.key("kept", delay=0.05)
            _seconds_to_show(w, "z/stays/kept.txt", WALK_WAIT_S)
            shown = _screen(w)
            assert UNREAD not in shown and NOT_ANSWERING not in shown, shown
            w.key(ESC, delay=0.05)
        assert work.poll() is None, "the build ended before the looks did"
        _leave(w)


def test_many_folders_of_long_paths_are_all_listed(tmp_path):
    """Nine hundred folders below three of the longest names: no more than are looked through."""
    deep = os.path.join(str(tmp_path), *[letter * 250 for letter in "abc"])
    for number in range(900):
        os.makedirs(os.path.join(deep, "p%03d" % number))
        with open(os.path.join(deep, "p%03d" % number, "leaf%03d" % number), "w"):
            pass
    with _editor_alone(tmp_path) as w:
        _ready(w)
        w.key(CTRL_P, delay=1.0)
        assert "cut" not in _screen(w), _screen(w)
        for number in (0, 450, 899):
            w.key("leaf%03d" % number, delay=0.4)
            assert "x " + "a" * 40 in _screen(w) and "Nothing matches" not in _screen(w), _screen(w)
            w.key("\x7f" * 7, delay=0.2)
        _leave(w)


def test_sockets_and_devices_are_no_files(tmp_path, monkeypatch):
    """Nor are the links that lead to them."""
    monkeypatch.chdir(tmp_path)
    with socket.socket(socket.AF_UNIX) as ear:
        ear.bind("ear.txt")
        (tmp_path / "null.txt").symlink_to("/dev/null")
        (tmp_path / "toear.txt").symlink_to("ear.txt")
        (tmp_path / "gone.txt").symlink_to("nowhere")
        with _editor_alone(tmp_path) as w:
            _ready(w)
            w.key(CTRL_P, delay=0.5)
            w.key("txt", delay=0.3)
            shown = _screen(w)
            assert "x local.txt" in shown and UNREAD not in shown, shown
            assert not re.search(r"(ear|null|gone)\.txt", shown), shown
            _leave(w)


@dead_mount
def test_root_without_proc_lists_the_folder(tmp_path, monkeypatch):
    """As in a small container: a mount of its own is listed too, and no descriptor of the editor stays open
    in the reader for want of a list of them."""
    skip_on_a_sanitizer_build("its look for leaks at the end reads the process table this row takes away")
    _editor_after(tmp_path, monkeypatch, _memory_disk(tmp_path / "disk", "ondisk.txt") + ["mount -t tmpfs t " + PROC_ROOT])
    with _editor(tmp_path) as w:
        _ready(w)
        for _ in range(3):
            w.key(CTRL_P, delay=0.5)
            shown = _screen(w)
            assert "disk/ondisk.txt" in shown and "local.txt" in shown and UNREAD not in shown, shown
            w.key(ESC, delay=0.3)
        _leave(w)


@dead_mount
@needs("gcc|cc", "gdb")
def test_quick_open_while_the_debugged_program_is_stopped(tmp_path, monkeypatch):
    """The names of a slow folder come in, and the next step goes on from where the program stood."""
    flag = _editor_over_mounts(tmp_path, monkeypatch, ["mt"])["mt"]
    with WpeSession(str(tmp_path), dbg.C_PROG, filename="p.c",
                    env_extra={"XWPE_KEYS": "modern", "XWPE_TEST_TOOLS": "unshare"}) as w:
        w.key(*[DOWN] * 7, delay=0.05)
        w.key(F9, delay=0.4)
        w.key(F5, delay=1.0)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == 8, dbg.START_TIMEOUT_S), _screen(w)
        flag.write_text("hold")
        w.key(CTRL_P, delay=0.3)
        w.key("a.txt", delay=0.3)
        assert "Nothing matches yet" in _screen(w), _screen(w)
        os.kill(_server_of(w, tmp_path, "mt"), signal.SIGUSR2)
        _seconds_to_show(w, "mt/a.txt", WALK_WAIT_S)
        w.key(ESC, delay=0.4)
        w.key(dbg.F8, delay=0.5)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == 9, dbg.STEP_TIMEOUT_S), _screen(w)


@dead_mount
@requires("enable-ai")
def test_quick_open_while_the_assistant_works(tmp_path, monkeypatch):
    """Its answer and the names of a slow folder come in side by side; neither is lost."""
    flag = _editor_over_mounts(tmp_path, monkeypatch, ["mt"])["mt"]
    env = {"XWPE_KEYS": "modern", "XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "the whole answer", "XWPE_AI_MOCK_DELAY_MS": str(int(2500 * WAIT_SCALE))}
    with _session(tmp_path, "local.txt", env=env) as w:
        _ready(w)
        w.key(ALT.AI)
        w.key("a", delay=0.8)
        w.key("a question", "\r", delay=0.3)
        flag.write_text("hold")
        w.key(CTRL_P, delay=0.3)
        w.key("mt/a.txt", delay=0.1)
        _seconds_to_show(w, "Nothing matches yet", ONE_WAIT_S)
        assert "the whole answer" not in _screen(w), "the answer came too soon to show anything"
        os.kill(_server_of(w, tmp_path, "mt"), signal.SIGUSR2)
        _seconds_to_show(w, "x mt/a.txt", WALK_WAIT_S)
        w.key(ESC, delay=0.3)
        assert wait_screen(w, "the whole answer", END_DEADLINE_S), _screen(w)
