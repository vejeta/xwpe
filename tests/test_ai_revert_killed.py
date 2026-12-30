"""The editor dies at any step of an answer to a review, and no text is lost.

A library in front of the editor (tests/kill_step_shim.c) counts each call that changes a disk once the answer is
given, and ends the editor before the Nth.  A row counts the steps of one whole answer, takes one N, lets the editor die
there, starts it again and answers the review that waits.  Then every text of the user's, and every text of the run that
a whole answer keeps, is in the project, in the wastebasket or in git, and what the pane says is so.

The suite takes a spread of the steps.  By hand, all of them: XWPE_TEST_KILL_STEPS=1-80 makes a row of each number (1-80/5: of
each fifth); a number past the last step takes the last.  Each row leaves `table.txt` in its folder: the step, what stood on the disk, what the
next start said.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_killed.py
"""
import errno
import os
import re
import select
import signal

import pytest

import gui_owner
import host_git
from build_config import requires
from host_tools import needs
from test_ai_host_review_turn import shown
from test_ai_review_kept import Ws
from test_ai_revert_basket import SECOND_DISK, _again, _r, _review, _ws, other_disk # noqa: F401  (other_disk is a fixture)
from wpe_driver import WPE_BIN, wait_screen, wait_until

HERE = os.path.dirname(os.path.abspath(__file__))
pytestmark = [pytest.mark.wpe_row_budget(300), requires("enable-ai"), needs("fact:ld-preload"),
              pytest.mark.skipif(gui_owner.is_sanitizer_build(WPE_BIN), reason="a sanitizer wants to be the first library")]

SPREAD, FEW = 8, 4                          # rows of the suite for each way to die, and for the ways beside them
BY_HAND = os.environ.get("XWPE_TEST_KILL_STEPS", "")
ENDS = {"r": "changeset revert all failed=", "a": "changeset keep all", "c": "changeset commit end"}
WAITS = "for your review"
BUILD_S = 60

HIS_CHANGED, HIS_GONE, HIS_OVER = "his line, not committed\n", "his second text, not committed\n", "under it, not committed\n"
HIS_LOOSE, MOVED = "his loose file\n", "the text that moves\n"
RUN_CHANGED, RUN_MADE = "the run's own line\n", "the run's new file\n"
HIS = (HIS_CHANGED, HIS_GONE, HIS_OVER, HIS_LOOSE, MOVED)
COMMAND = ("printf \"the run's own line\\n\" > changed.txt; printf \"the run's new file\\n\" > made.txt; mv gone.txt ../went; "
           "mv from.txt to.txt; ln -sfn made.txt link; mv loose.txt over.txt")


def _steps(spread=SPREAD):
    if BY_HAND:
        steps, _, stride = BY_HAND.partition("/")
        first, _, last = steps.partition("-")
        return [pytest.param(n, id="step-%d" % n) for n in range(int(first), int(last or first) + 1, int(stride or 1))]
    return [pytest.param((i, spread), id="%d-of-%d" % (i + 1, spread)) for i in range(spread)]


STEP = pytest.mark.parametrize("which", _steps())
_counted = {}                               # the steps of a whole answer, once for each worker


@pytest.fixture(scope="module")
def shim(tmp_path_factory):
    lib = str(tmp_path_factory.mktemp("shim") / "kill_step_shim.so")
    gui_owner.run_tool(["cc", "-D_GNU_SOURCE", "-shared", "-fPIC", "-I", HERE, "-o", lib,
                        os.path.join(HERE, "kill_step_shim.c"), "-ldl"], BUILD_S, check=True)
    return lib


class Dies:
    """A workspace with a review of six files, and the ways to answer it."""

    def __init__(self, top, shim, git=True, home=None):
        top.mkdir()
        self.ws = ws = _ws(top, COMMAND, git)
        self.top, self.shim = top, shim
        self.arm, self.log = top / "arm", top / "steps"
        for name, text in (("changed.txt", "one\n"), ("gone.txt", "two\n"), ("from.txt", MOVED), ("over.txt", "three\n")):
            (ws.dir / name).write_text(text)
        os.symlink("old.txt", ws.dir / "link")
        if git:
            ws.commit("changed.txt", "gone.txt", "from.txt", "over.txt", "link")
        for name, text in (("changed.txt", HIS_CHANGED), ("gone.txt", HIS_GONE), ("over.txt", HIS_OVER), ("loose.txt", HIS_LOOSE)):
            (ws.dir / name).write_text(text)
        if home:
            os.mkdir(home)
            ws.env["HOME"] = home
        self.basket = os.path.join(ws.env["HOME"], ".wastebasket")
        self.git = git
        self.before = self.project()

    def tree(self, top):
        """Every file below @top with its text, and every link with its target."""
        found = {}
        for folder, folders, files in os.walk(str(top)):
            folders[:] = [d for d in folders if d != ".git"]
            for name in files + [d for d in folders if os.path.islink(os.path.join(folder, d))]:
                at = os.path.join(folder, name)
                found[os.path.relpath(at, str(top))] = "-> " + os.readlink(at) if os.path.islink(at) else \
                    open(at, errors="replace").read()
        return found

    def project(self):
        return {n: t for n, t in self.tree(self.ws.dir).items() if n not in ("engine.py", "t.c")}

    def committed(self):
        """The text of every file of the last commit."""
        if not self.git:
            return []
        names = host_git.run(["ls-files", "--with-tree=HEAD"], cwd=self.ws.dir, check=True, capture_output=True, text=True).stdout
        return [host_git.run(["show", "HEAD:" + n], cwd=self.ws.dir, capture_output=True, text=True).stdout for n in names.splitlines()]

    def texts(self):
        """Every text the user can still find."""
        return set(self.project().values()) | set(self.tree(self.basket).values()) | set(self.committed())

    def answer(self, key, at=0):
        """Answer the review with @key and die before step @at (0: go to the end).  Return: the steps, as written down."""
        ws = self.ws
        env = {"LD_PRELOAD": self.shim, "KILL_STEP_ARM": str(self.arm), "KILL_STEP_LOG": str(self.log), "KILL_STEP_AT": str(at)}
        ws.env.update(env)
        with ws.start() as s:
            for name in env:
                del ws.env[name]
            if ws.starts == 1:
                _review(ws)
            else:
                assert wait_screen(s, WAITS, 30), shown(s)
                ws.open_it()
            self.first, self.ran = shown(s), self.project()
            self.at = at
            self.arm.touch()
            if at:
                s.owned.expect_crash(signal.SIGKILL)
            self.press(key)
            if at:
                s.ended_within(90, what="the kill at step %d" % at)
            else:
                assert wait_until(s, lambda: ENDS[key] in ws.trace(), 90, what="the end of the answer"), shown(s)
                self.settled()
            self.arm.unlink()
        return self.log.read_text().splitlines()

    def settled(self):
        """The trace names the answer before its last steps: read on until those are taken."""
        self.ws.s._drain(QUIET_S)
        self.end = shown(self.ws.s)

    def press(self, key):
        self.ws.answer(key)


def _place(which, key, tmp_path, make):
    """The step a row dies at.  The first row of a way counts the steps of a whole answer."""
    if key not in _counted:
        whole = make(tmp_path / "whole")
        _counted[key] = (len(whole.answer(key[0])), whole.texts())
    total, kept = _counted[key]
    assert total > 0, "the library counted nothing"
    at = min(which, total) if isinstance(which, int) else 1 + which[0] * (total - 1) // (which[1] - 1)
    return at, kept


def _table(d, at, steps, disk, said):
    lines = ["step %d of its run: %s" % (at, steps[-1] if steps else "-"),
             "project: %s" % {n: t for n, t in disk[0].items()}, "basket: %s" % disk[1], "next start:", said, ""]
    (d.top / "table.txt").write_text("\n".join(lines))


def _next_answer(d, key):
    """The next start, and @key to the review that waits, or nothing when the answer had come to its end.  Return: the screen."""
    ws = d.ws
    with ws.start() as s:
        if not wait_screen(s, WAITS, 15):
            return "NO REVIEW\n" + shown(s)
        ws.open_it()
        first = shown(s)
        d.press(key)
        assert wait_until(s, lambda: ENDS[key] in ws.trace(), 60, what="the answer"), shown(s)
        s._drain(1.0)
        return first + "\n----\n" + shown(s)


# @scenario SC-ai-revert-killed-01
@STEP
@pytest.mark.parametrize("then", ["r", "a"])
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_killed_at_any_step_loses_no_text(tmp_path, shim, git, then, which):
    """Killed inside r, and the next start answers r or a."""
    make = lambda top: Dies(top, shim, git)
    at, kept = _place(which, "r-git" if git else "r-plain", tmp_path, make)
    _killed_revert(make(tmp_path / "dies"), at, kept, then)


class DiesInTheWayBack(Dies):
    """The review is reverted whole, and the editor dies when r brings the run's work back."""

    def names(self):
        """What stands at each name that the run changed."""
        project = self.project()
        return {n: project.get(n) for n in ("changed.txt", "gone.txt", "from.txt", "over.txt", "link", "made.txt")}

    def press(self, key):
        self.arm.unlink()
        self.runs = self.names()
        _r(self.ws)
        self.reverted = self.names()
        _again(self.ws)
        self.arm.touch()
        self.ws.answer(key)

    def settled(self):
        assert wait_until(self.ws.s, lambda: self.ws.trace().count(ENDS["r"]) >= 2, 90, what="the way back"), shown(self.ws.s)
        super().settled()


# @scenario SC-ai-revert-killed-10
@pytest.mark.parametrize("which", _steps(FEW))
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_the_way_back_killed_at_any_step_leaves_his_side_to_have(tmp_path, shim, git, which):
    """Killed while the run's files and its link come back: r at the next start makes every name his again."""
    make = lambda top: DiesInTheWayBack(top, shim, git)
    at, _ = _place(which, "r-back-git" if git else "r-back-plain", tmp_path, make)
    d = make(tmp_path / "dies")
    steps = d.answer("r", at)
    stood = d.names()
    with d.ws.start() as s:
        waits = wait_screen(s, WAITS, 15)
        if waits:
            ends = d.ws.trace().count(ENDS["r"])
            d.ws.open_it()
            _r(d.ws, ends + 1)
        said = shown(s)
    _table(d, at, steps, (stood, {}), said)
    assert d.reverted["link"] == "-> old.txt" and d.runs["link"] == "-> made.txt"
    assert waits or stood in (d.reverted, d.runs), said      # nothing was begun, or all of it was done
    assert d.names() == (d.reverted if waits else stood), "%s\n%s\n%s" % (steps[-1], stood, said)
    assert not list(d.ws.dir.glob("xwpe-link-*~")), "%s\n%s" % (steps[-1], said)


# @scenario SC-ai-revert-killed-11
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_the_link_left_half_made_by_a_kill_is_taken_away(tmp_path, shim, git):
    """Killed between making a link and giving it its name: the next start takes that one away, and no other link."""
    make = lambda top: DiesInTheWayBack(top, shim, git)
    whole = make(tmp_path / "whole").answer("r")
    at = 1 + next(i for i, step in enumerate(whole) if step.split()[1] == "renameat" and step.endswith("/link"))
    d = make(tmp_path / "dies")
    steps = d.answer("r", at)
    left = list(d.ws.dir.glob("xwpe-link-*~"))
    assert len(left) == 1, "%s %s" % (steps[-1], left)
    other = d.ws.dir / "xwpe-link-999999999~"
    os.symlink("old.txt", other)
    with d.ws.start() as s:
        assert wait_screen(s, WAITS, 15), shown(s)
        assert wait_until(s, lambda: not os.path.lexists(left[0]), 20, what="the leftover to go"), shown(s)
    assert other.is_symlink()


# @scenario SC-ai-revert-killed-04
@SECOND_DISK
@pytest.mark.parametrize("which", _steps(FEW))
@pytest.mark.parametrize("then", ["r", "a"])
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_killed_with_the_basket_on_another_disk_loses_no_text(tmp_path, shim, other_disk, git, then, which):
    """What goes into the wastebasket is copied there and then deleted here: a kill between the two, and in the copy."""
    make = lambda top: Dies(top, shim, git, os.path.join(other_disk, top.name))
    at, kept = _place(which, "r-far-git" if git else "r-far-plain", tmp_path, make)
    _killed_revert(make(tmp_path / "dies"), at, kept, then)


# @scenario SC-ai-revert-killed-06
@SECOND_DISK
@pytest.mark.parametrize("then", ["r", "a"])
@pytest.mark.parametrize("far", [False, True], ids=["one-disk", "two-disks"])
def test_r_killed_between_the_basket_and_the_old_text(tmp_path, shim, other_disk, far, then):
    """No git.  His loose file is in the wastebasket and over.txt has no text at all yet: it gets one, with r and with a."""
    make = lambda top: Dies(top, shim, False, os.path.join(other_disk, top.name) if far else None)
    whole = make(tmp_path / "whole")
    steps = [line.split(" ", 2)[1:] for line in whole.answer("r")]
    last_away = max(i for i, (what, at) in enumerate(steps) if at.endswith("/over.txt") and
                    (at.startswith(whole.basket) or what.startswith("unlink")))
    back = next(i for i in range(last_away + 1, len(steps)) if steps[i][1] == str(whole.ws.dir / "over.txt"))
    d = make(tmp_path / "dies")
    disk = _killed_revert(d, back + 1, whole.texts(), then)
    assert "over.txt" not in disk[0] and HIS_LOOSE in disk[1].values(), "not the place between the two: %s" % (disk,)


def _killed_revert(d, at, kept, then):
    """Die at step @at of r, look, and answer @then at the next start.  @kept: the texts a whole r keeps."""
    steps = d.answer("r", at)
    disk = d.project(), d.tree(d.basket)
    said = _next_answer(d, then)
    _table(d, at, steps, disk, said)
    after = d.project()
    # What he keeps with a is as the run left it, or as r had put it back already: his old text there goes by his word.
    wanted = set(HIS) | (kept & {RUN_MADE, RUN_CHANGED}) if then == "r" else {HIS_LOOSE, MOVED, RUN_MADE}
    lost = [t for t in wanted if t not in d.texts()]
    assert not lost, "%s\nlost %s\nproject %s\nbasket %s\n%s" % (steps[-1], lost, after, d.tree(d.basket), said)
    assert after.get("link") in ("-> old.txt", "-> made.txt"), "%s\nthe link is gone\n%s" % (steps[-1], said)
    assert after.get("changed.txt") in (HIS_CHANGED, RUN_CHANGED) and after.get("over.txt") in (HIS_OVER, HIS_LOOSE), \
        "%s\na file is empty or half written\n%s\n%s" % (steps[-1], after, said)
    if then == "r":
        left_out = {"loose.txt"}
        assert {n: after.get(n) for n in d.before if n not in left_out} == \
            {n: t for n, t in d.before.items() if n not in left_out}, "%s\n%s" % (steps[-1], said)
    return disk


STAGED, STAGED_LATER = "his staged text\n", "his text after he staged\n"
MESSAGE = "all of it"
QUIET_S = 1.5                               # past the quiet second of a question


class Commits(Dies):
    """The same review, answered with c.  @stage: the user had staged a file of his own.  @hook: a commit hook of his."""

    def __init__(self, top, shim, stage=False, hook=False):
        super().__init__(top, shim)
        self.hook = hook
        if stage:
            (self.ws.dir / "his.txt").write_text(STAGED)
            self.ws.git("add", "his.txt")
            (self.ws.dir / "his.txt").write_text(STAGED_LATER)
        if hook:
            at = self.ws.dir / ".git" / "hooks" / "pre-commit"
            at.parent.mkdir(exist_ok=True)
            at.write_text("#!/bin/sh\nexit 0\n")
            at.chmod(0o755)
        self.staged = self.index("his.txt")
        self.old_head = self.said("rev-parse", "HEAD")

    def said(self, *args):
        return host_git.run([*args], cwd=self.ws.dir, check=True, capture_output=True, text=True).stdout

    def index(self, *names):
        return self.said("ls-files", "-s", "--", *names)

    def press(self, key):
        """c, the message and the question about his hook.  An editor that died on the way takes no more keys."""
        s = self.ws.s
        self.ws.answer(key)
        if key != "c":
            return
        for words, keys in[("Commit message", (MESSAGE, "\r"))] + [("hooks run at a commit", ("y",))] * self.hook:
            assert wait_until(s, lambda: self.died() or words in shown(s), 60, what=words), shown(s)
            s._drain(QUIET_S)
            for k in keys:
                if s.alive():
                    s.key(k, delay=0.5)

    def died(self):
        """The step the row dies at is in the log."""
        return self.at > 0 and self.log.exists() and len(self.log.read_text().splitlines()) >= self.at

    def last_commit(self):
        """Every path the last commit changed, with its bytes' names before and after."""
        return self.said("diff", "--raw", "--no-abbrev", "--no-renames", "HEAD^", "HEAD")

    def in_the_way(self):
        """What a dead git leaves in the repository, and any name of the editor's in the project."""
        top = self.ws.dir
        found = [os.path.join(at, n) for at, _, names in os.walk(str(top / ".git")) for n in names if n.endswith(".lock")]
        return found + [n for n in self.project() if "xwpe-" in n or n.endswith("~")]


def _commit_is_whole_or_not_there(d, holds, where):
    """HEAD is the old one or the whole commit (@holds: its changes), and what he had staged is staged as it was.  Return: is the commit made?"""
    head = d.said("rev-parse", "HEAD")
    assert d.index("his.txt") == d.staged, "%s\nwhat he staged is not as it was\n%s" % (where, d.index())
    assert not d.in_the_way(), "%s\nleft in his way: %s" % (where, d.in_the_way())
    if head == d.old_head:
        return False
    assert d.said("rev-parse", "HEAD^") == d.old_head, "%s\nmore than one commit" % where
    assert d.last_commit() == holds, "%s\na part of the commit\n%s\nand not\n%s" % (where, d.last_commit(), holds)
    others = [line for line in d.said("diff", "--cached", "--name-status", "HEAD").splitlines() if "his.txt" not in line]
    assert not others, "%s\nthe index does not follow the commit: %s" % (where, others)
    return True


def _changed(old, new):
    """What differs between two looks at the project, but for the editor's folder and the driver's logs: name, old text, new text."""
    return [(n, old.get(n), new.get(n)) for n in sorted(set(old) | set(new))
            if old.get(n) != new.get(n) and not n.startswith((".xwpe/", "wpe-"))]


def _killed_commit(d, at, holds):
    """Die at step @at of c, look, start again, and keep what is still offered (a later start offers no c)."""
    steps = d.answer("c", at)
    where = steps[-1]
    disk = d.project(), d.said("status", "--porcelain")
    said = _next_answer(d, "a")
    _table(d, at, steps, disk, said)
    made = _commit_is_whole_or_not_there(d, holds, where)
    offered = not said.startswith("NO REVIEW")
    assert offered != made, "%s\nthe commit is %s and the review is %s\n%s" % (
        where, "made" if made else "not made", "offered" if offered else "not offered", said)
    changed = _changed(disk[0], d.project())
    assert not changed, "%s\nchanged at the next start: %s\n%s" % (where, changed, said)
    lost = [t for t in (RUN_CHANGED, RUN_MADE, HIS_LOOSE, MOVED) if t not in d.texts()]
    assert not lost, "%s\nlost %s\n%s" % (where, lost, said)


# The suite takes the first and the last of them, a sweep by hand all four.
COMMIT_WAYS = [pytest.param(stage, hook, id=way) for way, stage, hook in
               (("plain", False, False), ("staged", True, False), ("hook", False, True), ("staged-hook", True, True))]
_commits = {}                              # what a whole commit holds, for each way


# @scenario SC-ai-revert-killed-02
@STEP
@pytest.mark.parametrize("stage,hook", COMMIT_WAYS if BY_HAND else COMMIT_WAYS[::3])
def test_c_killed_at_any_step_commits_whole_or_not_at_all(tmp_path, shim, stage, hook, which):
    """Killed inside c: the next start offers the run when it is not committed, and says nothing of it when it is."""
    way = "c-%d%d" % (stage, hook)

    def make(top):
        made = Commits(top, shim, stage, hook)
        whole.setdefault(way, made)
        return made

    whole = {}
    at, _ = _place(which, way, tmp_path, make)
    if way not in _commits:
        holds = whole[way].last_commit() if whole[way].said("rev-parse", "HEAD") != whole[way].old_head else ""
        assert _commit_is_whole_or_not_there(whole[way], holds, "a whole answer"), whole[way].end
        _commits[way] = holds
    _killed_commit(make(tmp_path / "dies"), at, _commits[way])


class InGit(Commits):
    """The commit line stops at a pipe while it holds the index, and the editor is killed there."""

    def __init__(self, top, shim, force):
        super().__init__(top, shim, stage=True)
        self.ws.env["XWPE_AI_CONTAIN_FORCE"] = force
        self.at = 0
        self.held = self.ws.dir / ".git" / "xwpe-test-held"
        self.lock = self.ws.dir / ".git" / "index.lock"

    def dies_at(self, point):
        ws = self.ws
        ws.env["XWPE_TEST_FAULT"] = {"held": "commit-wait-held:1", "moved": "commit-wait-moved:1"}[point]
        os.mkfifo(self.held)
        with ws.start() as s:
            _review(ws)
            self.press("c")
            assert wait_until(s, self.git_reads, 60, what="git at the pipe"), shown(s) + ws.trace()[-1500:]
            assert self.lock.exists(), "git does not hold the index there"
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(30) is not None
        gui_owner.wait_for(self.nobody_reads, "git to end", 30)
        os.close(self.pipe)
        self.held.unlink()
        del ws.env["XWPE_TEST_FAULT"]

    def git_reads(self):
        """Take the writing end as soon as somebody reads.  It stays open: an end that closes lets git go on."""
        try:
            self.pipe = os.open(str(self.held), os.O_WRONLY | os.O_NONBLOCK)
        except OSError as e:
            assert e.errno == errno.ENXIO, e
            return False
        return True

    def nobody_reads(self):
        watched = select.poll()
        watched.register(self.pipe, 0)
        return any(event & select.POLLERR for _, event in watched.poll(0))


# @scenario SC-ai-revert-killed-05
@pytest.mark.parametrize("force", ["auto", "no-bwrap", "none"])
@pytest.mark.parametrize("point", ["held", "moved"])
def test_c_killed_while_git_holds_the_index_leaves_no_lock(tmp_path, shim, point, force):
    """Killed before the branch moved, and between the branch and the index: the next start frees the index, the commit is
    whole or not there, and what he had staged is staged."""
    whole = InGit(tmp_path / "whole", shim, force)
    whole.answer("c")
    holds = whole.last_commit()
    d = InGit(tmp_path / "dies", shim, force)
    d.dies_at(point)
    disk = d.project()
    said = _next_answer(d, "a")
    made = _commit_is_whole_or_not_there(d, holds, point + "\n" + said)
    assert made == (point == "moved"), said
    assert said.startswith("NO REVIEW") == made, said
    assert not _changed(disk, d.project()), said
    d.ws.git("add", "--", "his.txt")              # git goes on for him


# @scenario SC-ai-revert-killed-09
@pytest.mark.parametrize("which", _steps(FEW))
@pytest.mark.parametrize("then", ["r", "a"])
def test_r_killed_leaves_what_the_user_staged(tmp_path, shim, then, which):
    """The user staged a file the run then changed: the index holds that text after the kill, and after the next answer."""
    def make(top):
        d = Commits(top, shim, stage=True)
        d.ws.git("add", "changed.txt")
        return d

    at, kept = _place(which, "r-staged", tmp_path, make)
    d = make(tmp_path / "dies")
    before = d.index()
    _killed_revert(d, at, kept, then)
    assert d.index() == before
    assert not d.in_the_way()


# @scenario SC-ai-revert-killed-08
@pytest.mark.parametrize("point", ["held", "moved", "moved-staged-since"])
def test_c_killed_over_a_file_the_user_staged_too_ends_as_a_whole_answer(tmp_path, shim, point):
    """The user staged a text of a file the run then changed: after a kill between the branch and the index the index says
    what it says after a c that came to its end, and before the branch moved it is as they left it.  A text they staged
    after the kill stays staged."""
    def index(d):
        return [line for line in d.index().splitlines() if "engine.py" not in line]      # it names its own folder

    def make(name):
        d = InGit(tmp_path / name, shim, "auto")
        d.ws.git("add", "changed.txt")
        return d

    whole = make("whole")
    whole.answer("c")
    d = make("dies")
    before = index(d)
    d.dies_at(point.split("-")[0])
    since = ""
    if point == "moved-staged-since":
        d.lock.unlink(missing_ok=True)
        (d.ws.dir / "changed.txt").write_text(STAGED_LATER)
        d.ws.git("add", "changed.txt")
        since = d.index("changed.txt")
    said = _next_answer(d, "a")
    if point == "held":
        assert index(d) == before, said
        return
    assert d.said("log", "-1", "--format=%P").strip() == d.old_head.strip(), said
    left = "%s\nthe commit left %s" % (said, d.said("status", "--short"))
    assert not since or d.index("changed.txt") == since, left
    want = [since.strip() if since and "changed.txt" in line else line for line in index(whole)]
    assert index(d) == want, left


class HisGit:
    """A `git commit <file>` of the user's own that waits in their text editor and holds the index all that time."""

    def __init__(self, d):
        self.lock = d.lock
        self.go = d.ws.dir.parent / "his-editor-goes-on"
        os.mkfifo(self.go)
        editor = d.ws.dir.parent / "his-editor"
        editor.write_text("#!/bin/sh\nread -r x < '%s'\necho 'his commit' > \"$1\"\n" % self.go)
        editor.chmod(0o755)
        words = host_git.argv([*host_git.IDENTITY, "-c", "core.editor=%s" % editor, "commit", "his.txt"])
        self.run = gui_owner.current().launch(words, host_git.environment(), str(d.ws.dir), str(d.ws.dir.parent),
                                              "tool", "the user's own commit").proc
        gui_owner.wait_for(self.lock.exists, "the user's git to hold the index", 30)
        self.took = self.lock.stat().st_ino

    def still_holds(self):
        return self.run.poll() is None and self.lock.exists() and self.lock.stat().st_ino == self.took

    def goes_on(self):
        self.go.write_text("\n")
        return self.run.wait(30)


# @scenario SC-ai-revert-killed-07
@pytest.mark.parametrize("force", ["auto", "no-bwrap", "none"])
def test_a_git_the_user_started_after_the_kill_keeps_its_lock(tmp_path, shim, force):
    """The user frees the index themselves after the kill and commits: the next start leaves the index with their git."""
    d = InGit(tmp_path / "dies", shim, force)
    d.dies_at("held")
    d.lock.unlink(missing_ok=True)
    his = HisGit(d)
    try:
        said = _next_answer(d, "a")
        kept = his.still_holds()
    finally:
        status = his.goes_on()
    assert kept, "the lock of the user's git was taken away\n" + said
    line = d.ws.trace()
    assert "left alone: %s, process %d may be using it" % (d.lock, his.run.pid) in line, line[-3000:]
    assert status == 0 and not d.lock.exists(), said
    assert d.said("log", "-1", "--format=%s").strip() == "his commit"
    assert d.said("show", "HEAD:his.txt") == STAGED_LATER


def _rows(screen):
    found = re.search(r"AI changeset: (\d+) change", screen)
    return int(found.group(1)) if found else 0


# @scenario SC-ai-revert-killed-03
@STEP
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_killed_at_any_step_offers_the_whole_review_or_none(tmp_path, shim, git, which):
    """Killed inside a: every text stands as shown, and the next start offers all of it, with the old texts, or nothing."""
    make = lambda top: Dies(top, shim, git)
    at, _ = _place(which, "a-git" if git else "a-plain", tmp_path, make)
    d = make(tmp_path / "dies")
    steps = d.answer("a", at)
    disk = d.project(), d.tree(d.basket)
    assert not _changed(d.ran, disk[0]), "%s\na changed a file: %s" % (steps[-1], _changed(d.ran, disk[0]))
    said = _next_answer(d, "r")
    _table(d, at, steps, disk, said)
    after = d.project()
    if said.startswith("NO REVIEW"):
        assert not _changed(disk[0], after), "%s\nchanged at the next start: %s" % (steps[-1], _changed(disk[0], after))
        return
    assert _rows(said) == _rows(d.first) > 0, "%s\nnot the whole review\n%s\n----\n%s" % (steps[-1], d.first, said)
    lost = [t for t in HIS if t not in d.texts()]
    assert not lost, "%s\nlost %s\n%s" % (steps[-1], lost, said)
    assert {n: after.get(n) for n in ("changed.txt", "gone.txt", "over.txt")} == \
        {"changed.txt": HIS_CHANGED, "gone.txt": HIS_GONE, "over.txt": HIS_OVER}, "%s\n%s\n%s" % (steps[-1], after, said)
