"""Unit rows of tests/harness_tmp.py, the one owner of what the harness makes
outside a row's own folder.

Each row works in a private parent folder inside the row's tmp_path and never
touches the machine's temporary folders: every ProcessTmp here is made with
that parent as both its bulk and its short parent.  A process that must die,
live on, or fork is a child python started from CHILD_SCRIPT; the row reads
its first line (the root's path) and waits for its end by event, never by a
delay.

Layers that look redundant (see the module's comment): the sweep's lstat and
fstat looks and the open flags guard the same cases, so the rows of a link
and a FIFO are red only when every layer of the case is dropped.
"""
import errno
import json
import os
import signal
import stat
import subprocess
import sys

import pytest

import gui_owner
import harness_tmp
import procinfo

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PYTHON = sys.executable
CHILD_TIMEOUT_S = 60

# A child process for the rows.  argv: tests dir, parent, mode, extra.
#   die    makes a folder with a read-only subfolder and a link to a kept
#          folder inside its root, prints the root, kills itself (SIGKILL)
#   live   prints the root, then waits for its standard input to close
#   fork   prints the root, forks a child that exits normally, prints whether
#          the root still exists after that
#   order  registers its own exit step after making the root and a folder,
#          prints whether the root still exists when that step runs
#   module uses the module-level API with TMPDIR as the parent
CHILD_SCRIPT = r'''
import atexit, os, signal, sys
sys.path.insert(0, sys.argv[1])
import harness_tmp
parent, mode = sys.argv[2], sys.argv[3]

def say(*words):
    print(*words)
    sys.stdout.flush()

def fill(tmp, kept):
    folder = tmp.folder("a")
    sub = os.path.join(folder, "sub")
    os.mkdir(sub)
    open(os.path.join(sub, "f"), "w").close()
    os.chmod(sub, 0o500)
    os.symlink(kept, os.path.join(folder, "link"))

if mode == "module":
    harness_tmp.SHORT_PARENT = parent
    with harness_tmp.temporary("scratch") as path:
        say(path, os.path.isdir(path))
    kept = harness_tmp.folder("kept")
    say(kept, os.path.isdir(kept))
    harness_tmp.remove_folder(kept)
    say(os.path.isdir(kept))
    say(harness_tmp.process().bulk_root().path)
    sys.exit(0)
tmp = harness_tmp.ProcessTmp(parent, parent)
root = tmp.bulk_root().path
if mode == "die":
    fill(tmp, sys.argv[4])
    say(root)
    os.kill(os.getpid(), signal.SIGKILL)
elif mode == "live":
    say(root)
    sys.stdin.read()
elif mode == "fork":
    say(root)
    pid = os.fork()
    if pid == 0:
        sys.exit(0)
    os.waitpid(pid, 0)
    say("after-child", os.path.isdir(root))
elif mode == "order":
    atexit.register(lambda: say("at-exit", os.path.isdir(root)))
    tmp.folder("x")
    say(root)
'''

LOCK_PROBE = r'''
import fcntl, os, sys
fd = os.open(sys.argv[1], os.O_RDONLY)
try:
    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    print("free")
except OSError:
    print("busy")
'''

KEPT_MARKER = "marker"


def make_parent(tmp_path, name="parent"):
    """A private parent folder for one row."""
    path = tmp_path / name
    path.mkdir()
    return str(path)


LONG_PARENT_MARGIN = 20


def make_long_parent(tmp_path):
    """A parent whose own path is longer than a socket path may be, so a
    runtime folder below it cannot hold a socket."""
    pad = max(1, harness_tmp.SOCKET_PATH_MAX + LONG_PARENT_MARGIN
              - len(str(tmp_path)) - len("/long/"))
    path = tmp_path / "long" / ("d" * pad)
    path.mkdir(parents=True)
    return str(path)


def make_kept(tmp_path, name="kept"):
    """A folder with one file that no sweep may touch."""
    path = tmp_path / name
    path.mkdir()
    (path / KEPT_MARKER).write_text("kept")
    return str(path)


def is_kept(path):
    """True when the kept folder still holds its marker."""
    return os.path.isfile(os.path.join(path, KEPT_MARKER))


def start_child(mode, parent, *extra):
    """Start a CHILD_SCRIPT process in @mode."""
    argv = [PYTHON, "-I", "-c", CHILD_SCRIPT, TESTS_DIR, parent, mode] + list(extra)
    return subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)


def read_line(proc):
    """The next line the child printed; its error text when it printed none."""
    line = proc.stdout.readline().strip()
    if not line:
        pytest.fail("the child printed nothing: %s" % proc.stderr.read())
    return line


def end_child(proc):
    """Wait for the child's end and close its pipes."""
    proc.stdin.close()
    proc.wait(timeout=CHILD_TIMEOUT_S)
    proc.stdout.close()
    proc.stderr.close()
    return proc.returncode


def killed_child_root(parent, kept):
    """Run a child that makes a root with content and kills itself.  The
    root's path, the child's pid."""
    proc = start_child("die", parent, kept)
    root = read_line(proc)
    code = end_child(proc)
    assert code == -signal.SIGKILL
    return root, proc.pid


def lock_state(lock_path):
    """"busy" when a process other than this one cannot take the lock."""
    done = subprocess.run([PYTHON, "-I", "-c", LOCK_PROBE, lock_path],
                          capture_output=True, text=True, timeout=CHILD_TIMEOUT_S)
    return done.stdout.strip()


def own_process(parent):
    """A ProcessTmp whose parents are both @parent."""
    return harness_tmp.ProcessTmp(parent, parent)


def prefix_folders(parent):
    """The harness-prefixed names in @parent that are not lock files."""
    return sorted(name for name in os.listdir(parent)
                  if name.startswith(harness_tmp.ROOT_PREFIX)
                  and not name.endswith(harness_tmp.LOCK_SUFFIX))


# @scenario SC-harness-tmp-U1
def test_u1_a_root_is_private_locked_and_never_exists_unlocked(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    seen = []
    monkeypatch.setattr(harness_tmp, "_between_create_and_lock",
                        lambda lock_path: seen.append(prefix_folders(parent)))
    tmp = own_process(parent)
    try:
        root = tmp.bulk_root()
        assert seen == [[]], "a root folder existed before its lock was held"
        assert stat.S_IMODE(os.stat(root.path).st_mode) == harness_tmp.ROOT_MODE
        assert stat.S_IMODE(os.stat(root.lock_path).st_mode) == harness_tmp.LOCK_MODE
        assert root.lock_path == root.path + harness_tmp.LOCK_SUFFIX
        assert lock_state(root.lock_path) == "busy"
        first = tmp.folder("scratch")
        second = tmp.folder("scratch")
        assert first != second
        assert os.listdir(first) == [] and os.listdir(second) == []
        assert os.path.dirname(first) == root.path
    finally:
        tmp.remove()
    assert os.listdir(parent) == []


# @scenario SC-harness-tmp-U2
def test_u2_the_sweep_removes_the_root_of_a_killed_process_and_keeps_what_links_name(tmp_path):
    parent = make_parent(tmp_path)
    kept = make_kept(tmp_path)
    root, _ = killed_child_root(parent, kept)
    assert os.path.isdir(root), "the kill skipped every end, the root is left"
    result = harness_tmp.sweep(parent)
    assert result.removed == [root]
    assert result.busy == 0 and result.failed == []
    assert os.listdir(parent) == []
    assert is_kept(kept)


# @scenario SC-harness-tmp-U3
def test_u3_the_sweep_keeps_the_root_of_a_live_process(tmp_path):
    parent = make_parent(tmp_path)
    proc = start_child("live", parent)
    root = read_line(proc)
    result = harness_tmp.sweep(parent)
    assert result.removed == [] and result.busy == 1 and result.failed == []
    assert os.path.isdir(root)
    assert end_child(proc) == 0
    assert not os.path.exists(root)
    assert os.listdir(parent) == []


def plant_dead_lock(parent, name):
    """A free lock file named @name in @parent: no process holds it."""
    path = os.path.join(parent, name + harness_tmp.LOCK_SUFFIX)
    with open(path, "w") as handle:
        handle.write("dead")
    return path


def plant_folder_with_marker(parent, name):
    """A folder @name in @parent holding one marker file."""
    path = os.path.join(parent, name)
    os.mkdir(path)
    with open(os.path.join(path, KEPT_MARKER), "w") as handle:
        handle.write("kept")
    return path


# @scenario SC-harness-tmp-U4
def test_u4_a_prefix_folder_with_no_lock_file_is_left(tmp_path):
    parent = make_parent(tmp_path)
    leftover = plant_folder_with_marker(parent, "xwpe-t-1-aaaaaaaa")
    result = harness_tmp.sweep(parent)
    assert result == harness_tmp.Swept([], 0, [])
    assert is_kept(leftover)


# @scenario SC-harness-tmp-U4
def test_u4_a_prefix_link_with_no_lock_file_is_left(tmp_path):
    parent = make_parent(tmp_path)
    kept = make_kept(tmp_path)
    link = os.path.join(parent, "xwpe-t-2-bbbbbbbb")
    os.symlink(kept, link)
    harness_tmp.sweep(parent)
    assert os.path.islink(link)
    assert is_kept(kept)


# @scenario SC-harness-tmp-U4
def test_u4_a_lock_that_is_a_link_is_left_with_its_folder(tmp_path):
    parent = make_parent(tmp_path)
    real = plant_dead_lock(make_parent(tmp_path, "elsewhere"), "real")
    lock_link = os.path.join(parent, "xwpe-t-3-cccccccc" + harness_tmp.LOCK_SUFFIX)
    os.symlink(real, lock_link)
    folder = plant_folder_with_marker(parent, "xwpe-t-3-cccccccc")
    result = harness_tmp.sweep(parent)
    assert result.removed == []
    assert is_kept(folder)
    assert os.path.islink(lock_link) and os.path.exists(real)


# @scenario SC-harness-tmp-U4
def test_u4_a_lock_that_is_a_fifo_is_left_and_the_sweep_does_not_hang(tmp_path):
    parent = make_parent(tmp_path)
    fifo = os.path.join(parent, "xwpe-t-4-dddddddd" + harness_tmp.LOCK_SUFFIX)
    os.mkfifo(fifo)
    folder = plant_folder_with_marker(parent, "xwpe-t-4-dddddddd")
    result = harness_tmp.sweep(parent)
    assert result.removed == []
    assert is_kept(folder)
    assert stat.S_ISFIFO(os.lstat(fifo).st_mode)


# @scenario SC-harness-tmp-U4
def test_u4_an_entry_of_another_user_is_left(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    plant_dead_lock(parent, "xwpe-t-5-eeeeeeee")
    folder = plant_folder_with_marker(parent, "xwpe-t-5-eeeeeeee")
    monkeypatch.setattr(harness_tmp, "_my_uid", lambda: os.geteuid() + 1)
    result = harness_tmp.sweep(parent)
    assert result.removed == []
    assert is_kept(folder)


# @scenario SC-harness-tmp-U4
def test_u4_a_root_that_is_a_link_is_unlinked_and_its_target_is_not_followed(tmp_path):
    parent = make_parent(tmp_path)
    kept = make_kept(tmp_path)
    lock = plant_dead_lock(parent, "xwpe-t-6-ffffffff")
    link = os.path.join(parent, "xwpe-t-6-ffffffff")
    os.symlink(kept, link)
    result = harness_tmp.sweep(parent)
    assert result.removed == [link]
    assert not os.path.lexists(link) and not os.path.exists(lock)
    assert is_kept(kept)


# @scenario SC-harness-tmp-U5
def test_u5_a_sweeper_that_takes_the_lock_before_the_maker_does_makes_it_start_again(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    attempts = []

    def sweeper_in_the_gap(lock_path):
        attempts.append(lock_path)
        if len(attempts) == 1:
            result = harness_tmp.sweep(parent)
            assert result.removed != [], "the sweeper must take the free lock"

    monkeypatch.setattr(harness_tmp, "_between_create_and_lock", sweeper_in_the_gap)
    tmp = own_process(parent)
    try:
        root = tmp.bulk_root()
        assert len(attempts) == 2 and attempts[0] != root.lock_path
        assert not os.path.exists(attempts[0])
        assert os.path.exists(root.lock_path) and os.path.isdir(root.path)
        assert lock_state(root.lock_path) == "busy"
    finally:
        tmp.remove()


# @scenario SC-harness-tmp-U6
def test_u6_a_forked_child_that_exits_leaves_the_root_and_the_parents_end_removes_it(tmp_path):
    parent = make_parent(tmp_path)
    proc = start_child("fork", parent)
    root = read_line(proc)
    assert read_line(proc) == "after-child True"
    assert end_child(proc) == 0
    assert not os.path.exists(root)
    assert os.listdir(parent) == []


# @scenario SC-harness-tmp-U7
def test_u7_a_lock_file_with_no_folder_is_removed(tmp_path):
    parent = make_parent(tmp_path)
    lock = plant_dead_lock(parent, "xwpe-t-7-gggggggg")
    result = harness_tmp.sweep(parent)
    assert result.removed == [lock[:-len(harness_tmp.LOCK_SUFFIX)]]
    assert not os.path.exists(lock)


def raise_no_locks(handle):
    """A file system that cannot lock: flock fails with ENOLCK."""
    raise OSError(errno.ENOLCK, os.strerror(errno.ENOLCK))


# @scenario SC-harness-tmp-U8
def test_u8_a_lock_error_other_than_busy_keeps_the_root_and_names_the_errno(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    kept = make_kept(tmp_path)
    root, _ = killed_child_root(parent, kept)
    monkeypatch.setattr(harness_tmp, "_lock_file", raise_no_locks)
    result = harness_tmp.sweep(parent)
    assert result.removed == [] and result.busy == 0
    assert len(result.failed) == 1
    assert "errno %d" % errno.ENOLCK in result.failed[0][1]
    assert os.path.isdir(root)
    monkeypatch.undo()
    assert harness_tmp.sweep(parent).removed == [root]


# @scenario SC-harness-tmp-U8
def test_u8_a_root_that_cannot_be_locked_is_a_hard_error_naming_the_parent(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    monkeypatch.setattr(harness_tmp, "_lock_file", raise_no_locks)
    with pytest.raises(harness_tmp.HarnessTmpError) as caught:
        own_process(parent)
    assert parent in str(caught.value)
    assert "errno %d" % errno.ENOLCK in str(caught.value)
    assert os.listdir(parent) == []


# @scenario SC-harness-tmp-R4
def test_r4_the_sweep_never_opens_the_lock_of_its_own_process(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    tmp = own_process(parent)
    try:
        root = tmp.bulk_root()
        # A file system that emulates flock with record locks lets a process
        # lock its own file again: every lock request succeeds.
        monkeypatch.setattr(harness_tmp, "_lock_file", lambda handle: None)
        result = harness_tmp.sweep(parent)
        monkeypatch.undo()
        assert result == harness_tmp.Swept([], 0, [])
        assert os.path.isdir(root.path) and os.path.exists(root.lock_path)
        assert lock_state(root.lock_path) == "busy"
    finally:
        tmp.remove()


# @scenario SC-harness-tmp-R1
def test_r1_the_root_and_the_sweep_exist_before_any_folder_is_asked(tmp_path):
    parent = make_parent(tmp_path)
    short = make_parent(tmp_path, "short")
    kept = make_kept(tmp_path)
    dead_in_short, _ = killed_child_root(short, kept)
    assert os.path.isdir(dead_in_short)
    tmp = harness_tmp.ProcessTmp(parent, short)
    try:
        assert os.path.isdir(tmp.bulk_root().path)
        assert lock_state(tmp.bulk_root().lock_path) == "busy"
        assert not os.path.exists(dead_in_short), "the short parent is swept at once"
        assert os.listdir(short) == [], "no short root until a runtime folder needs one"
    finally:
        tmp.remove()


# @scenario SC-harness-tmp-R1
def test_r1_the_root_is_removed_after_what_a_later_exit_step_still_needs(tmp_path):
    parent = make_parent(tmp_path)
    proc = start_child("order", parent)
    assert read_line(proc).startswith(parent)
    assert read_line(proc) == "at-exit True"
    assert end_child(proc) == 0
    assert os.listdir(parent) == []


# @scenario SC-harness-tmp-R1
def test_r1_the_module_level_api_makes_its_root_in_the_temporary_folder(tmp_path):
    parent = make_parent(tmp_path)
    env = dict(os.environ, TMPDIR=parent)
    done = subprocess.run([PYTHON, "-I", "-c", CHILD_SCRIPT, TESTS_DIR, parent, "module"],
                          capture_output=True, text=True, env=env, timeout=CHILD_TIMEOUT_S)
    assert done.returncode == 0, done.stderr
    lines = done.stdout.splitlines()
    assert lines[0].endswith(" True") and lines[1].endswith(" True")
    assert lines[2] == "False"
    assert os.path.dirname(lines[3]) == parent
    assert os.listdir(parent) == []


# @scenario SC-harness-tmp-R5
def test_r5_a_runtime_folder_goes_to_the_short_root_only_when_a_socket_would_not_fit(tmp_path, monkeypatch):
    short_bulk = make_parent(tmp_path, "b")
    short = make_parent(tmp_path, "s")
    # The row's own path may be long; the limit is set so this one fits.
    monkeypatch.setattr(harness_tmp, "SOCKET_PATH_MAX", len(str(tmp_path)) + 200)
    tmp = harness_tmp.ProcessTmp(short_bulk, short)
    try:
        group = tmp.group()
        near = group.short_folder("rt")
        assert near.startswith(tmp.bulk_root().path)
    finally:
        tmp.remove()
    monkeypatch.undo()
    long_bulk = make_long_parent(tmp_path)
    tmp = harness_tmp.ProcessTmp(long_bulk, short)
    try:
        group = tmp.group()
        far = group.short_folder("rt")
        assert far.startswith(tmp.root_in(short).path)
        assert not far.startswith(tmp.bulk_root().path)
    finally:
        tmp.remove()
    assert os.listdir(short) == []


# @scenario SC-harness-tmp-R6
def test_r6_a_leftover_folder_of_the_chosen_name_makes_the_maker_choose_another(tmp_path, monkeypatch):
    parent = make_parent(tmp_path)
    attempts = []

    def leftover_in_the_gap(lock_path):
        attempts.append(lock_path)
        if len(attempts) == 1:
            plant_folder_with_marker(parent, lock_path[:-len(harness_tmp.LOCK_SUFFIX)])

    monkeypatch.setattr(harness_tmp, "_between_create_and_lock", leftover_in_the_gap)
    tmp = own_process(parent)
    try:
        root = tmp.bulk_root()
        assert len(attempts) == 2 and root.lock_path == attempts[1]
        assert not os.path.exists(attempts[0]), "the abandoned lock file is gone"
        leftover = attempts[0][:-len(harness_tmp.LOCK_SUFFIX)]
        assert is_kept(leftover), "a prefix folder with no lock is left alone"
    finally:
        tmp.remove()


# @scenario SC-harness-tmp-R7
def test_r7_a_group_removal_goes_on_after_a_failure_and_raises_the_first(tmp_path, monkeypatch):
    short = make_parent(tmp_path, "s")
    long_bulk = make_long_parent(tmp_path)
    tmp = harness_tmp.ProcessTmp(long_bulk, short)
    try:
        group = tmp.group()
        farm = group.folder("farm")
        runtime = group.short_folder("rt")
        real = harness_tmp._remove_tree_forced

        def fails_for_the_farm(path):
            if path.startswith(tmp.bulk_root().path):
                raise OSError(errno.EBUSY, "busy", path)
            real(path)

        monkeypatch.setattr(harness_tmp, "_remove_tree_forced", fails_for_the_farm)
        with pytest.raises(OSError) as caught:
            group.remove()
        assert caught.value.errno == errno.EBUSY
        assert os.path.isdir(farm), "the failed part is still there"
        assert not os.path.exists(runtime), "the other root's part was removed"
    finally:
        monkeypatch.undo()
        tmp.remove()


# @scenario SC-harness-tmp-R7
def test_r7_a_stuck_entry_of_one_group_does_not_keep_its_siblings(tmp_path, monkeypatch):
    """Inside one o<N>: an entry of the farm that cannot be removed leaves the
    tool home and the editors' TMPDIRs of the same group removed."""
    parent = make_parent(tmp_path)
    tmp = own_process(parent)
    try:
        group = tmp.group()
        farm = group.folder("farm")
        stuck = os.path.join(farm, "stuck")
        with open(stuck, "w") as handle:
            handle.write("x")
        tool = group.folder("tool")
        edtmp = group.numbered("edtmp")
        real_walk, real_unlink = os.walk, os.unlink

        def sorted_bottom_up(path, topdown=False):
            """The bottom-up walk in a fixed order: tool, farm, edtmp, so the
            stuck entry comes before edtmp and after tool."""
            return _fixed_bottom_up(real_walk, path)

        def refuse_stuck(path, *args, **kwargs):
            if path == stuck:
                raise OSError(errno.EBUSY, "busy", path)
            return real_unlink(path, *args, **kwargs)

        monkeypatch.setattr(os, "walk", sorted_bottom_up)
        monkeypatch.setattr(os, "unlink", refuse_stuck)
        with pytest.raises(OSError) as caught:
            group.remove()
        monkeypatch.undo()
        assert caught.value.errno == errno.EBUSY
        assert os.path.exists(stuck), "the stuck entry is still there"
        assert not os.path.exists(tool), "the tool home outlived the stuck entry"
        assert not os.path.exists(edtmp), "the editor TMPDIR outlived the stuck entry"
    finally:
        monkeypatch.undo()
        tmp.remove()


def _fixed_bottom_up(real_walk, path):
    """os.walk(path, topdown=False) with the folders of each level visited in
    name order, last name first, so a row can say which entry comes before
    which."""
    levels = []
    for top, dirs, files in real_walk(path, topdown=True):
        dirs.sort()
        levels.append((top, list(dirs), list(files)))
    return iter(levels[::-1])


# @scenario SC-harness-tmp-R13
def test_r13_a_sweep_by_maker_pid_judges_only_that_makers_roots(tmp_path):
    parent = make_parent(tmp_path)
    kept = make_kept(tmp_path)
    first, first_pid = killed_child_root(parent, kept)
    # Another maker's dead root: a free lock and a folder of another pid.  (A
    # second killed child would sweep the first one when it starts.)
    other_name = "%s%d-hhhhhhhh" % (harness_tmp.ROOT_PREFIX, first_pid + 1)
    plant_dead_lock(parent, other_name)
    second = plant_folder_with_marker(parent, other_name)
    result = harness_tmp.sweep(parent, maker_pid=first_pid)
    assert result.removed == [first]
    assert os.path.isdir(second)
    assert harness_tmp.sweep(parent).removed == [second]


# @scenario SC-harness-tmp-R16
def test_r16_a_root_held_by_a_live_process_is_counted_busy_not_live(tmp_path):
    parent = make_parent(tmp_path)
    proc = start_child("live", parent)
    read_line(proc)
    try:
        result = harness_tmp.sweep(parent)
        assert result._fields == ("removed", "busy", "failed")
        assert result.busy == 1
    finally:
        end_child(proc)


def test_a_folder_name_with_a_slash_is_refused(tmp_path):
    parent = make_parent(tmp_path)
    tmp = own_process(parent)
    try:
        with pytest.raises(harness_tmp.HarnessTmpError):
            tmp.folder("a/b")
        with pytest.raises(harness_tmp.HarnessTmpError):
            tmp.remove_folder(str(tmp_path))
    finally:
        tmp.remove()


# ----------------------------------------------------------------------
# Sessions: a pytest of its own that makes an Owner, launches a process,
# asks for a tool home, a runtime folder and an editor TMPDIR, writes where
# they are, and then either ends or sends itself SIGKILL.  The self-kill
# comes after the record and after the launched process has ended, so it has
# no timing in it and leaves no running process for the next session.
# ----------------------------------------------------------------------

# What every session does with its Owner.  INNER_MODE: "kill" sends SIGKILL
# after the record, "wait" blocks until the row writes into INNER_FIFO and
# then ends normally (a live session for another session to meet), "end"
# ends normally at once.
INNER_STEPS = r'''
import json, os, signal, sys
sys.path.insert(0, os.environ["HARNESS_TESTS_DIR"])
import gui_owner

def make_things(owner, home):
    env = {"PATH": os.environ["PATH"], "HOME": home}
    owned = owner.launch(["/bin/sh", "-c", "true"], env, None,
                         owner.tool_home(), "tool", "inner")
    owned.proc.wait()
    return {"farm": owner._farm.root, "tool": owner.tool_home(),
            "runtime": owner.make_runtime_dir(), "edtmp": owner.editor_tmp()}

def record_and_wait(paths):
    with open(os.environ["INNER_RECORD"], "w") as handle:
        json.dump({"pid": os.getpid(), "paths": paths}, handle)
    if os.environ["INNER_MODE"] == "kill":
        os.kill(os.getpid(), signal.SIGKILL)
    if os.environ["INNER_MODE"] == "wait":
        with open(os.environ["INNER_FIFO"]) as fifo:
            fifo.read()
'''

# A pytest session: its own Owner, ended by finish() as the session fixture
# does.
INNER_SESSION = INNER_STEPS + r'''
def test_session(tmp_path):
    owner = gui_owner.Owner(str(tmp_path / "out"))
    owner.begin()
    record_and_wait(make_things(owner, str(tmp_path)))
    owner.finish()
'''

# No pytest at all: the lazy owner of a script, ended by its atexit step.
INNER_SCRIPT = INNER_STEPS + r'''
owner = gui_owner.current()
record_and_wait(make_things(owner, os.environ["HOME"]))
'''

PYTEST_OF_PREFIX = "pytest-of-"


def session_command(row_dir, mode, tmpdir=None, conftest=False, script=False):
    """(argv, env, cwd, record path) of a session.  @mode as INNER_MODE.
    @tmpdir is its TMPDIR, unset when None.  @conftest loads tests/conftest.py
    as a plugin, as an in-tree session has it.  @script runs INNER_SCRIPT with
    no pytest.  The inner launch is a plain process: no display starts, so
    nothing but the harness's own folders is made in TMPDIR."""
    inner = os.path.join(row_dir, "inner")
    os.makedirs(inner, exist_ok=True)
    source = os.path.join(inner, "inner_script.py" if script else "test_inner_session.py")
    with open(source, "w") as handle:
        handle.write(INNER_SCRIPT if script else INNER_SESSION)
    record = os.path.join(row_dir, "record-%s.json" % mode)
    env = {"PATH": os.environ.get("PATH", ""), "HOME": os.path.join(row_dir, "home"),
           "XDG_STATE_HOME": os.path.join(row_dir, "state"),
           "HARNESS_TESTS_DIR": TESTS_DIR, "INNER_MODE": mode,
           "INNER_RECORD": record, "PYTHONDONTWRITEBYTECODE": "1",
           "INNER_FIFO": os.path.join(row_dir, "release.fifo")}
    if tmpdir is not None:
        env["TMPDIR"] = tmpdir
    if script:
        return [PYTHON, source], env, inner, record
    argv = [PYTHON, "-m", "pytest", "-q", "-p", "no:cacheprovider",
            "--basetemp", os.path.join(row_dir, "base")]
    if conftest:
        argv += ["-p", "conftest"]
        env["PYTHONPATH"] = TESTS_DIR
    return argv + [source], env, inner, record


def run_session(row_dir, mode, tmpdir=None, conftest=False, script=False):
    """Run a session to its end and return (exit code, record, the finished
    process).  The record is None when the session wrote none."""
    argv, env, inner, record = session_command(row_dir, mode, tmpdir, conftest, script)
    done = subprocess.run(argv, cwd=inner, env=env, capture_output=True,
                          text=True, timeout=CHILD_TIMEOUT_S)
    facts = None
    if os.path.exists(record):
        with open(record) as handle:
            facts = json.load(handle)
    return done.returncode, facts, done


def remove_recorded(paths):
    """Remove what a red run left, by the exact recorded paths."""
    for path in paths:
        harness_tmp._remove_tree_forced(path)


def listing_without_pytest(folder):
    """The names in @folder that are not pytest's own."""
    return [name for name in os.listdir(folder)
            if not name.startswith(PYTEST_OF_PREFIX)]


def two_sessions(row_dir, tmpdir, conftest=False, script=False):
    """A session killed after its record.  The record, the recorded paths,
    and whether each existed after the kill (the kill skipped every end)."""
    os.makedirs(os.path.join(row_dir, "home"), exist_ok=True)
    code, killed, _ = run_session(row_dir, "kill", tmpdir, conftest, script)
    assert code == -signal.SIGKILL
    paths = sorted(killed["paths"].values())
    existed = [os.path.exists(path) for path in paths]
    return killed, paths, existed


def assert_next_session_swept(row_dir, tmpdir, killed, paths, conftest=False,
                              script=False):
    """Run the next session to its normal end in the same TMPDIR and assert
    that it left nothing and removed every path the killed one recorded."""
    code, _, done = run_session(row_dir, "end", tmpdir, conftest, script)
    assert code == 0, done.stdout + done.stderr
    # An exit step that fails does not change the exit status: read its text.
    assert "Traceback" not in done.stdout + done.stderr, done.stdout + done.stderr
    left = [path for path in paths if os.path.exists(path)]
    assert left == [], "the next session left what the killed one made: %s" % left
    if tmpdir is not None:
        assert listing_without_pytest(tmpdir) == []


# @scenario SC-harness-tmp-F1
def test_f1_a_killed_session_with_the_conftest_loaded_is_swept_by_the_next_one(tmp_path):
    row_dir = str(tmp_path)
    tmpdir = make_parent(tmp_path, "tmpdir")
    killed, paths, existed = two_sessions(row_dir, tmpdir, conftest=True)
    try:
        assert all(existed), "the kill skipped every end: %s" % paths
        base = os.path.join(row_dir, "base")
        under_base = [path for path in paths if path.startswith(base)]
        assert under_base == [], "made under the basetemp pytest empties: %s" % under_base
        assert killed["paths"]["farm"].startswith(tmpdir + os.sep)
        assert_next_session_swept(row_dir, tmpdir, killed, paths, conftest=True)
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F4
def test_f4_a_killed_script_with_no_pytest_is_swept_by_the_next_one(tmp_path):
    row_dir = str(tmp_path)
    tmpdir = make_parent(tmp_path, "tmpdir")
    killed, paths, existed = two_sessions(row_dir, tmpdir, script=True)
    try:
        assert all(existed), "the kill skipped every end: %s" % paths
        assert_next_session_swept(row_dir, tmpdir, killed, paths, script=True)
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F5
def test_f5_a_session_that_starts_and_ends_leaves_a_live_sessions_folders(tmp_path):
    row_dir = str(tmp_path)
    tmpdir = make_parent(tmp_path, "tmpdir")
    os.makedirs(os.path.join(row_dir, "home"))
    fifo = os.path.join(row_dir, "release.fifo")
    os.mkfifo(fifo)
    argv, env, inner, record = session_command(row_dir, "wait", tmpdir)
    live = subprocess.Popen(argv, cwd=inner, env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    release = open(fifo, "w")       # blocks until the live session reads: it has written its record
    paths = []
    try:
        with open(record) as handle:
            paths = sorted(json.load(handle)["paths"].values())
        code, _, done = run_session(row_dir, "end", tmpdir)
        assert code == 0, done.stdout + done.stderr
        gone = [path for path in paths if not os.path.exists(path)]
        assert gone == [], "a second session removed a live session's folders: %s" % gone
    finally:
        release.close()
        output, _ = live.communicate(timeout=CHILD_TIMEOUT_S)
    assert live.returncode == 0, output
    try:
        left = [path for path in paths if os.path.exists(path)]
        assert left == [] and listing_without_pytest(tmpdir) == []
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F6
def test_f6_an_ordinary_session_leaves_nothing_without_any_next_session(tmp_path):
    row_dir = str(tmp_path)
    tmpdir = make_parent(tmp_path, "tmpdir")
    os.makedirs(os.path.join(row_dir, "home"))
    code, facts, done = run_session(row_dir, "end", tmpdir)
    paths = sorted(facts["paths"].values())
    try:
        assert code == 0, done.stdout + done.stderr
        assert [path for path in paths if os.path.exists(path)] == []
        assert listing_without_pytest(tmpdir) == []
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F7
def test_f7_with_a_long_TMPDIR_the_runtime_folder_is_in_tmp_and_both_are_swept(tmp_path):
    row_dir = str(tmp_path)
    tmpdir = make_long_parent(tmp_path)
    killed, paths, existed = two_sessions(row_dir, tmpdir)
    try:
        assert all(existed), "the kill skipped every end: %s" % paths
        runtime = killed["paths"]["runtime"]
        short_root = "%s/%s%d-" % (harness_tmp.SHORT_PARENT, harness_tmp.ROOT_PREFIX,
                                   killed["pid"])
        assert runtime.startswith(short_root), runtime
        assert len(runtime + "/wl-" + "9" * 7) < harness_tmp.SOCKET_PATH_MAX
        assert killed["paths"]["farm"].startswith(tmpdir + os.sep)
        assert_next_session_swept(row_dir, tmpdir, killed, paths)
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F2
def test_f2_a_killed_session_with_no_conftest_is_swept_by_the_next_one(tmp_path):
    row_dir = str(tmp_path)
    tmpdir = make_parent(tmp_path, "tmpdir")
    killed, paths, existed = two_sessions(row_dir, tmpdir)
    try:
        assert all(existed), "the kill skipped every end: %s" % paths
        code, _, done = run_session(row_dir, "end", tmpdir)
        assert code == 0, done.stdout + done.stderr
        gone = [path for path in paths if os.path.exists(path)]
        assert gone == [], "the next session left what the killed one made"
        assert listing_without_pytest(tmpdir) == []
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F3
def test_f3_with_TMPDIR_unset_the_killed_sessions_folders_are_in_one_root_in_tmp(tmp_path):
    row_dir = str(tmp_path)
    killed, paths, existed = two_sessions(row_dir, None)
    root_prefix = "/tmp/%s%d-" % (harness_tmp.ROOT_PREFIX, killed["pid"])
    try:
        assert all(existed), "the kill skipped every end: %s" % paths
        outside = [path for path in paths if not path.startswith(root_prefix)]
        assert outside == [], "made outside the process's root: %s" % outside
        code, _, done = run_session(row_dir, "end", None)
        assert code == 0, done.stdout + done.stderr
        names = [name for name in os.listdir("/tmp")
                 if name.startswith("%s%d-" % (harness_tmp.ROOT_PREFIX, killed["pid"]))]
        assert names == [] and not any(os.path.exists(path) for path in paths)
    finally:
        remove_recorded(paths)


# @scenario SC-harness-tmp-F8
def test_f8_a_program_that_ends_before_its_watch_is_asked_is_ended_not_an_error(tmp_path):
    """Every session launches short programs (the `sh -c true` above); one
    that has ended, and is not reaped yet, when the owner asks for its watch
    reads as ended on every system's watch, never as an error that stops the
    session before its record."""
    proc = start_child("live", make_parent(tmp_path))
    try:
        read_line(proc)
        proc.stdin.close()
        gui_owner.wait_for(lambda: procinfo.run_state(proc.pid) == procinfo.ZOMBIE,
                           "the program to end, not reaped", CHILD_TIMEOUT_S)
        watch = gui_owner.watch_process(proc.pid)
        try:
            assert watch.wait(0), "an ended program's watch says it still runs"
        finally:
            watch.close()
    finally:
        end_child(proc)
