"""A disk that fills while r writes an old text back costs the user nothing.

The workspace lies on a small file system of its own, mounted in a namespace that outlives the editor, so that one
disk is there for every start of a row.  The disk is filled for real: r cuts the run's text off and can write only
the beginning of the old one.  No answer may give the old text up then, and r puts it back once there is room.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_full_disk.py
"""
import errno
import os
import pathlib
import shlex
import shutil
import signal
import sys

import pytest

import gui_owner
import host_git
import procinfo
import wpe_driver
from build_config import requires
from host_tools import mount_program, needs
from test_ai_contain_d185_commit import COMMIT_ENDS
from test_ai_host_review_turn import in_his_file, shown
from test_ai_revert_basket import GIT, _again, _killed_at, _r, _review, _ws
from test_ai_review_kept import ALT_X
from wpe_driver import pane_says, pane_text_with_history, wait_file_question, wait_screen, wait_until

F3 = "\033OR"                                 # File -> File-Manager

pytestmark = [pytest.mark.wpe_row_budget(300), requires("enable-ai"), needs("nsenter", "fact:bind-mount")]

OLD_BIG = "".join("line %06d of the only copy\n" % i for i in range(3200))      # some 90 KB, committed nowhere
DISK = "2m"
HALF = "may be half written"
NOT_COMMITTED = "changeset not committed"


def start_editors_inside(holder, folder, tmp_path, monkeypatch):
    """From here on every editor starts in the mounts of the process @holder, in @folder, as this user."""
    unshare, nsenter = shutil.which("unshare"), shutil.which("nsenter")
    bin_dir = tmp_path / "editor"
    bin_dir.mkdir()
    editor = bin_dir / "wpe"
    into = [nsenter, "-t", str(holder), "-U", "-m", "--preserve-credentials", "--"]
    back = [unshare, "-U", "--map-user=%d" % os.getuid(), "--map-group=%d" % os.getgid(), "--"]
    editor.write_text('#!/bin/sh\nexec %s sh -c \'cd "$0" && exec "$@"\' %s %s "$@"\n'
                      % (" ".join(map(shlex.quote, into)), shlex.quote(str(folder)),
                         " ".join(map(shlex.quote, back + [os.path.abspath(wpe_driver.WPE_BIN)]))))
    editor.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(editor))


class SmallDisk:
    """The workspace of a row on a tmpfs of its own, kept up by a process of its own until the row ends."""

    def __init__(self, ws, tmp_path, monkeypatch):
        unshare = shutil.which("unshare")
        disk = tmp_path / "disk"      # the workspace is a folder of it, so that the filler is no file of the workspace
        disk.mkdir()
        mount = shlex.quote(mount_program())
        script = ('%s -t tmpfs -o size=%s tmpfs "$2" && mkdir "$2/ws" && cp -a "$1/." "$2/ws/" && '
                  '%s --bind "$2/ws" "$1" && echo ready && read line' % (mount, DISK, mount))
        self.owned = gui_owner.current().launch(
            [unshare, "-Urm", "--propagation", "private", "sh", "-c", script, "sh", str(ws.dir), str(disk)],
            gui_owner.tool_env(extra_env={"XWPE_TEST_TOOLS": "unshare mount"}), str(tmp_path), str(tmp_path), "tool", "the small disk", stdio=gui_owner.PIPES)
        self.holder = self.owned.proc
        assert self.holder.stdout.readline() == b"ready\n", "the small disk was not mounted"
        self.host = ws.dir                                                       # the folder as the editor sees it
        self.dir = pathlib.Path(procinfo.path_as_seen_by(self.holder.pid, ws.dir))      # and as the row does
        self.filler = pathlib.Path(procinfo.path_as_seen_by(self.holder.pid, disk)) / "filler"
        start_editors_inside(self.holder.pid, self.host, tmp_path, monkeypatch)

    def fill(self):
        """Write until the file system has no block left."""
        with open(self.filler, "wb", buffering=0) as fh:
            try:
                while True:
                    fh.write(b"x" * 4096)
            except OSError as full:
                assert full.errno == errno.ENOSPC, full

    def free(self):
        self.filler.unlink()

    def end(self):
        self.holder.stdin.close()
        self.holder.wait(timeout=30)
        self.owned.end()


RUNS = {"file": "echo run > big.txt", "link": "ln -sfn /nonexistent big.txt",
        "moved-folder": "mkdir away; echo run > d/big.txt", "longer": "seq 1 40000 > big.txt"}


@pytest.fixture
def disk_of(tmp_path, monkeypatch):
    """Make the workspace of a row whose run writes over a big file, on its small disk."""
    made = []

    def make(command, git, name="big.txt", state_beside=False, his_own=None):
        """@state_beside: the editor keeps its own files on that disk too; @his_own: called with the workspace while
        it is an ordinary folder, for what he did in it before."""
        ws = _ws(tmp_path, command, git)
        (ws.dir / name).parent.mkdir(exist_ok=True)
        (ws.dir / name).write_text("committed\n")
        if git:
            ws.commit(name)
        (ws.dir / name).write_text(OLD_BIG)
        if his_own:
            his_own(ws)
        disk = SmallDisk(ws, tmp_path, monkeypatch)
        made.append(disk)
        ws.dir = disk.dir
        if state_beside:
            (disk.filler.parent / "state").mkdir()
            ws.env["XDG_STATE_HOME"] = str(tmp_path / "disk" / "state")
        return ws, disk

    yield make
    for disk in made:
        disk.end()


def _says_half(s):
    return HALF in " ".join("\n".join(pane_text_with_history(s, [HALF])).split())


def _cut(path):
    """The text r left: the beginning of the old one and not all of it."""
    text = path.read_text()
    assert OLD_BIG.startswith(text) and len(text) < len(OLD_BIG), (len(text), text[:80])
    return text


def _a_leaves_it(ws, s):
    """a at an open review: the review is not over, and the pane names the file."""
    kept = ws.trace().count("changeset review left")
    ws.answer("a")
    assert wait_until(s, lambda: ws.trace().count("changeset review left") > kept, 40, what="left"), shown(s)
    assert _says_half(s), shown(s)


def _r_puts_it_back(ws, s, name="big.txt"):
    ws.answer("r")
    assert wait_until(s, lambda: (ws.dir / name).is_file() and not (ws.dir / name).is_symlink()
                      and (ws.dir / name).read_text() == OLD_BIG, 60, what="the old text"), shown(s)


def _end(s, how):
    if how == "quit":
        in_his_file(s)
        s.key(ALT_X, delay=1.0)
    else:
        s.kill_editor(signal.SIGKILL)
    assert s.ended_within(30) is not None


def _at_the_next_start(ws, s):
    assert wait_screen(s, "for your review", 30), shown(s)
    ws.open_it()


# @scenario SC-ai-revert-basket-40
@pytest.mark.parametrize("end", ["same-start", "quit", "kill"])
@pytest.mark.parametrize("what", ["file", "link"])
@GIT
def test_a_full_disk_during_r_never_costs_the_old_text(disk_of, git, what, end):
    """r leaves the file cut.  a, there or at the next start, keeps the review; r puts the text back once there is room."""
    ws, disk = disk_of(RUNS[what], git)
    with ws.start() as s:
        _review(ws)
        disk.fill()
        _r(ws)
        cut = _cut(ws.dir / "big.txt")
        if end == "same-start":
            _again(ws)
            _a_leaves_it(ws, s)
            assert (ws.dir / "big.txt").read_text() == cut, shown(s)
            disk.free()
            _again(ws)
            _r_puts_it_back(ws, s)
            return
        _end(s, end)
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _a_leaves_it(ws, s)
        assert (ws.dir / "big.txt").read_text() == cut, shown(s)
    disk.free()
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _r_puts_it_back(ws, s)


# @scenario SC-ai-revert-basket-41
@pytest.mark.parametrize("end", ["same-start", "quit", "killed-in-hand"])
def test_y_on_the_half_file_keeps_it_and_ends_the_review(disk_of, tmp_path, end):
    """The way out that needs no room: f, then y, keeps the file as it is, and the review is over."""
    ws, disk = disk_of(RUNS["file"], True)
    if end == "killed-in-hand":           # the editor died while r wrote: what he says y to stays as it is
        _killed_at(ws, "in-hand", tmp_path)
        (ws.dir / "big.txt").write_text(OLD_BIG[:4096])
        with ws.start() as s:
            _at_the_next_start(ws, s)
            _keeps_it(ws, s, OLD_BIG[:4096])
        return
    with ws.start() as s:
        _review(ws)
        disk.fill()
        _r(ws)
        cut = _cut(ws.dir / "big.txt")
        if end == "same-start":
            _again(ws)
            _keeps_it(ws, s, cut)
            return
        _end(s, end)
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _keeps_it(ws, s, cut)


# @scenario SC-ai-revert-basket-46
@pytest.mark.parametrize("end", ["same-start", "quit", "kill"])
def test_a_full_disk_on_the_way_back_never_costs_his_text(disk_of, end):
    """r gave him his text; bringing the longer one of the run back fills the disk and cuts it.  His text is owed
    again: a keeps the review, there or at the next start, and r puts his text back once there is room."""
    ws, disk = disk_of(RUNS["longer"], True)
    with ws.start() as s:
        _review(ws)
        _r(ws)
        assert (ws.dir / "big.txt").read_text() == OLD_BIG, shown(s)
        _again(ws)                                    # the way back
        disk.fill()
        _r(ws, 2)
        cut = (ws.dir / "big.txt").read_text()
        assert cut.startswith("1\n2\n") and not cut.endswith("40000\n"), cut[-80:]
        if end == "same-start":
            _again(ws)
            _a_leaves_it(ws, s)
            assert (ws.dir / "big.txt").read_text() == cut, shown(s)
            disk.free()
            _again(ws)
            _r_puts_it_back(ws, s)
            return
        _end(s, end)
    disk.free()
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _r_puts_it_back(ws, s)


# @scenario SC-ai-revert-basket-47
@pytest.mark.parametrize("end", ["same-start", "quit"])
def test_a_full_disk_on_the_revert_after_the_way_back_keeps_his_text(disk_of, end):
    """r, the way back, and r again on a full disk: the text r was writing stays owed to him."""
    ws, disk = disk_of(RUNS["file"], True)
    with ws.start() as s:
        _review(ws)
        _r(ws)
        _again(ws)
        _r(ws, 2)
        assert (ws.dir / "big.txt").read_text() == "run\n", shown(s)
        _again(ws)
        disk.fill()
        _r(ws, 3)
        cut = _cut(ws.dir / "big.txt")
        if end == "same-start":
            _again(ws)
            _a_leaves_it(ws, s)
            assert (ws.dir / "big.txt").read_text() == cut, shown(s)
            disk.free()
            _again(ws)
            _r_puts_it_back(ws, s)
            return
        _end(s, end)
    disk.free()
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _r_puts_it_back(ws, s)


# @scenario SC-ai-revert-basket-50
def test_with_no_room_to_keep_his_text_the_way_back_writes_nothing(disk_of):
    """The editor's folder lies on the same disk, as in an ordinary home.  The disk is full when he takes the way back:
    his text cannot be kept, so it is not written over, one line says why, and with room the way back is there."""
    ws, disk = disk_of(RUNS["longer"], True, state_beside=True)
    with ws.start() as s:
        _review(ws)
        _r(ws)
        assert (ws.dir / "big.txt").read_text() == OLD_BIG, shown(s)
        _again(ws)
        disk.fill()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset way back refused" in ws.trace(), 40, what="the refusal"), shown(s)
        s._drain(0.5)
        assert (ws.dir / "big.txt").read_text() == OLD_BIG, shown(s)
        assert "no room to keep your texts" in shown(s), shown(s)
        disk.free()
        _again(ws)
        _r(ws, 2)
        assert (ws.dir / "big.txt").read_text().endswith("\n40000\n"), shown(s)


# @scenario SC-ai-revert-basket-51
@pytest.mark.parametrize("end", ["same-start", "quit"])
def test_after_a_cut_way_back_the_assistants_whole_text_is_offered_again(disk_of, end):
    """The way back was cut by a full disk and r put his text back.  The next way back brings the assistant's whole
    text, never the half one that stood there."""
    ws, disk = disk_of(RUNS["longer"], True)

    def his_text_and_the_way_back(s, reverts):
        _r_puts_it_back(ws, s)
        assert wait_until(s, lambda: ws.trace().count("changeset revert all failed=") >= reverts, 30, what="r"), shown(s)
        _again(ws)
        _r(ws, reverts + 1)
        assert (ws.dir / "big.txt").read_text().endswith("\n40000\n"), shown(s)

    with ws.start() as s:
        _review(ws)
        _r(ws)
        _again(ws)
        disk.fill()
        _r(ws, 2)
        disk.free()
        if end == "same-start":
            _again(ws)
            his_text_and_the_way_back(s, 3)
            return
        _end(s, end)
    with ws.start() as s:
        _at_the_next_start(ws, s)
        his_text_and_the_way_back(s, 1)


def _saves_it_unchanged(ws, s, ends_the_line=""):
    """Open big.txt, type a letter and take it away, save: the bytes are those r left, and @ends_the_line."""
    cut = (ws.dir / "big.txt").read_text()
    s.key(F3, delay=1.2)
    s.key("big.txt", delay=0.6)
    s.key("\r", delay=1.5)
    s.key("x", delay=0.3)
    s.key("\x7f", delay=0.3)
    saved = s.saved_text(path=str(ws.dir / "big.txt"))
    assert saved == cut + ends_the_line, "the save changed the text:\n" + shown(s)


# @scenario SC-ai-revert-basket-48
def test_saving_the_half_file_unchanged_keeps_its_row(disk_of, monkeypatch):
    """A save that changes no byte does not make the half file his: the review names it and r puts the text back."""
    # lines of 32 bytes: the disk cuts at a block, so at the end of a line, and a save adds nothing
    monkeypatch.setattr(sys.modules[__name__], "OLD_BIG",
                        "".join("line %06d of the only copy...\n" % i for i in range(2800)))
    ws, disk = disk_of(RUNS["file"], True)
    with ws.start() as s:
        _review(ws)
        disk.fill()
        _r(ws)
        _cut(ws.dir / "big.txt")
        disk.free()
        _saves_it_unchanged(ws, s)
        in_his_file(s)
        _again(ws)
        _r_puts_it_back(ws, s)


# @scenario SC-ai-revert-basket-52
@pytest.mark.parametrize("end", ["same-start", "quit", "killed-in-hand"])
def test_a_save_that_ends_the_cut_line_does_not_give_the_old_text_up(disk_of, tmp_path, end):
    """The text was cut in the middle of a line, and the Save of a file he only looked at ends that line.  It is as
    half written as before: a keeps the review, and r puts the text back.  After a kill a itself does."""
    ws, disk = disk_of(RUNS["file"], True)
    if end == "killed-in-hand":
        _killed_at(ws, "in-hand", tmp_path)
        (ws.dir / "big.txt").write_text(OLD_BIG[:4090])
    else:
        with ws.start() as s:
            _review(ws)
            disk.fill()
            _r(ws)
            assert not _cut(ws.dir / "big.txt").endswith("\n"), "the disk cut between two lines"
            disk.free()
            if end == "same-start":
                _saves_it_unchanged(ws, s, "\n")
                in_his_file(s)
                _again(ws)
                _a_leaves_it(ws, s)
                _again(ws)
                _r_puts_it_back(ws, s)
                return
            _end(s, end)
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        _saves_it_unchanged(ws, s, "\n")
        in_his_file(s)
        _again(ws)
        if end == "killed-in-hand":       # a finishes the one file that editor was writing
            ws.answer("a")
            assert wait_until(s, lambda: (ws.dir / "big.txt").read_text() == OLD_BIG, 40, what="the old text"), shown(s)
            return
        _a_leaves_it(ws, s)
        _again(ws)
        _r_puts_it_back(ws, s)


def _keeps_it(ws, s, cut):
    ws.answer("f")
    assert wait_file_question(s, "big.txt"), shown(s)
    s._drain(1.6)                     # past the quiet second of the question
    s.key("y", delay=0.8)
    s._drain(2.0)
    assert (ws.dir / "big.txt").read_text() == cut, shown(s)
    _end(s, "quit")
    with ws.start() as s:
        assert not wait_screen(s, "for your review", 6), shown(s)
        assert (ws.dir / "big.txt").read_text() == cut, shown(s)


# @scenario SC-ai-revert-basket-42
@pytest.mark.parametrize("how", ["full-disk", "killed-in-hand"])
def test_a_half_file_whose_folder_became_a_link_is_not_given_up(disk_of, tmp_path, how):
    """r did not finish d/big.txt; then it is gone and its folder is a link: a keeps the review and its old text."""
    ws, disk = disk_of("echo run > d/big.txt", True, name="d/big.txt")
    if how == "full-disk":
        with ws.start() as s:
            _review(ws)
            disk.fill()
            _r(ws)
            _cut(ws.dir / "d/big.txt")
            _end(s, "kill")
        disk.free()
    else:
        _killed_at(ws, "in-hand", tmp_path)
    (ws.dir / "d" / "big.txt").unlink()
    (ws.dir / "d").rmdir()
    (ws.dir / "d").symlink_to("nowhere")
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _a_leaves_it(ws, s)


# @scenario SC-ai-revert-basket-44
def test_a_short_text_of_the_runs_own_is_whole_and_not_half_written(tmp_path):
    """What the run wrote can be the beginning of the old text.  Killed before r wrote a byte, a keeps it and is done."""
    ws = _ws(tmp_path, "echo one > 0.txt")
    (ws.dir / "0.txt").write_text("one\ntwo\n")
    ws.commit("0.txt")
    _killed_at(ws, "in-hand", tmp_path)
    with ws.start() as s:
        _at_the_next_start(ws, s)
        ws.answer("a")
        assert wait_until(s, lambda: "changeset keep all" in ws.trace(), 40, what="the answer"), shown(s)
        s._drain(1.0)
        assert "changeset review left" not in ws.trace().split("changeset keep all")[-1], shown(s)
        assert (ws.dir / "0.txt").read_text() == "one\n", "what he keeps was written over:\n" + shown(s)


# @scenario SC-ai-revert-basket-45
def test_r_that_leaves_a_file_maybe_half_written_leaves_the_review_open(tmp_path):
    """The record of the file r was at is gone.  r does not write what may be his, and the review waits for f."""
    ws = _ws(tmp_path, "echo run > 0.txt")
    (ws.dir / "0.txt").write_text("one\ntwo\n")
    ws.commit("0.txt")
    _killed_at(ws, "in-hand", tmp_path)
    (ws.dir / "0.txt").write_text("one\ntw")
    next((ws.top / "state" / "xwpe" / "checkpoints").glob("*/hand")).unlink()
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _r(ws)
        assert wait_until(s, lambda: "changeset review left" in ws.trace(), 40, what="left"), shown(s)
        assert (ws.dir / "0.txt").read_text() == "one\ntw" and _says_half(s), shown(s)


def _git_says(ws, *args):
    return host_git.run(list(args), cwd=ws.dir, check=True, capture_output=True, text=True).stdout


# @scenario SC-ai-revert-full-disk-lock
def test_a_leftover_lock_is_named_also_where_the_disk_is_nearly_full(disk_of):
    """Little room is left, but what stops the commit is the lock of a git that was killed: the pane says that."""
    ws, disk = disk_of("echo run > made.txt", True)
    with ws.start() as s:
        _review(ws)
        disk.fill()
        os.truncate(disk.filler, disk.filler.stat().st_size - 150 * 4096)
        (ws.dir / ".git" / "index.lock").write_text("")
        s.key("c", delay=1.2)
        s.key("the run", delay=0.4)
        s.key("\r", delay=1.2)
        assert wait_until(s, lambda: NOT_COMMITTED in ws.trace(), 60, what="the end of the commit"), shown(s)
        pane = "\n".join(pane_text_with_history(s, ["could not commit the changeset:"]))
    assert pane_says(pane, "that lock is a leftover"), pane


# @scenario SC-ai-revert-full-disk-commit
@pytest.mark.parametrize("blocks", [0, 1, 2, 3, 4, 5, 8, 9, 12])
def test_c_on_a_full_disk_commits_whole_or_not_at_all(disk_of, blocks):
    """The disk has @blocks blocks left when he answers c, so git fails at one step or another of it.  The branch and
    what he staged stand as they did, the pane says that nothing was committed, and c does it once there is room."""
    def he_stages(ws):
        """Many names: the index takes more blocks than the commit, so the room can end between the two."""
        (ws.dir / "his").mkdir()
        for i in range(250):
            (ws.dir / "his" / ("%03d.txt" % i)).write_text("his own\n")
        ws.git("add", "his")

    ws, disk = disk_of("seq 1 3000 > made.txt", True, his_own=he_stages)
    head, staged = _git_says(ws, "rev-parse", "HEAD"), _git_says(ws, "diff", "--cached", "--name-only")
    assert staged.count("his/") == 250, staged
    with ws.start() as s:
        _review(ws)
        disk.fill()
        os.truncate(disk.filler, disk.filler.stat().st_size - blocks * 4096)
        for room in ("none", "enough"):
            ends = ws.trace().count(COMMIT_ENDS) + ws.trace().count(NOT_COMMITTED)
            s.key("c", delay=1.2)
            s.key("the run", delay=0.4)
            s.key("\r", delay=1.2)
            assert wait_until(s, lambda: ws.trace().count(COMMIT_ENDS) + ws.trace().count(NOT_COMMITTED) > ends, 60,
                              what="the end of the commit"), ws.trace()[-1500:] + shown(s)
            if _git_says(ws, "rev-parse", "HEAD") != head:
                break
            assert room == "none", shown(s) + ws.trace()[-1500:]
            assert _git_says(ws, "diff", "--cached", "--name-only") == staged, shown(s)
            assert not (ws.dir / ".git" / "index.lock").exists(), shown(s)
            ws.opens(count=2)                 # the review is shown again by itself
            # git names the cause of some refusals itself; where it says only "couldn't write", the editor does
            pane = "\n".join(pane_text_with_history(s, ["could not commit the changeset:"]))
            assert pane_says(pane, "No space left on device") or pane_says(pane, "The disk is full or nearly so:"), pane
            disk.free()
        assert _git_says(ws, "show", "--name-only", "--format=", "HEAD").split() == ["made.txt"], shown(s)
        assert _git_says(ws, "diff", "--cached", "--name-only") == staged, shown(s)
        _git_says(ws, "fsck", "--strict")


# @scenario SC-ai-revert-basket-43
def test_c_leaves_a_half_written_file_out_and_keeps_its_old_text(disk_of):
    """c commits what the review shows as the run's.  A file r left cut is not that: it stays out, named."""
    ws, disk = disk_of("echo run > big.txt; echo run > other.txt", True)
    with ws.start() as s:
        _review(ws)
        disk.fill()
        ws.answer("f")
        assert wait_file_question(s, "big.txt"), shown(s)
        s._drain(1.6)                     # past the quiet second of the question
        s.key("n", delay=0.8)
        assert wait_file_question(s, "other.txt"), shown(s)
        _cut(ws.dir / "big.txt")
        disk.free()
        s._drain(1.6)
        s.key("\x1b", delay=1.0)
        assert wait_until(s, lambda: "changeset review left" in ws.trace(), 30, what="left"), shown(s)
        _again(ws)
        s.key("c", delay=1.2)
        s.key("the run", delay=0.4)
        s.key("\r", delay=1.2)
        assert wait_until(s, lambda: COMMIT_ENDS in ws.trace(), 60, what="the end of the commit"), ws.trace()[-1500:]
        s._drain(0.8)
        committed = host_git.run(["show", "--name-only", "--format=", "HEAD"], cwd=ws.dir, check=True,
                                 capture_output=True, text=True).stdout.split()
        assert committed == ["other.txt"], (committed, shown(s))
        pane = pane_text_with_history(s, ["not committed, may be half written: big.txt"])
        assert "not committed, may be half written: big.txt" in " ".join("\n".join(pane).split()), shown(s)
    with ws.start() as s:
        _at_the_next_start(ws, s)
        _r_puts_it_back(ws, s)
