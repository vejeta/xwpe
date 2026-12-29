"""The editor dies at any step of an answer to a review, and no text is lost.

A library in front of the editor (tests/kill_step_shim.c) counts each call that changes a disk once the answer is
given, and ends the editor before the Nth.  A row counts the steps of one whole answer, takes one N, lets the editor die
there, starts it again and answers the review that waits.  Then every text of the user's, and every text of the run that
a whole answer keeps, is in the project, in the wastebasket or in git, and what the pane says is so.

The suite takes a spread of the steps.  By hand, all of them: XWPE_TEST_KILL_STEPS=1-80 makes a row of each number; a
number past the last step skips.  Each row leaves `table.txt` in its folder: the step, what stood on the disk, what the
next start said.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_killed.py
"""
import os
import signal

import pytest

import gui_owner
import host_git
from build_config import requires
from host_tools import needs
from test_ai_host_review_turn import shown
from test_ai_review_kept import Ws
from test_ai_revert_basket import SECOND_DISK, _review, _ws, other_disk  # noqa: F401  (other_disk is a fixture)
from wpe_driver import WPE_BIN, wait_screen, wait_until

HERE = os.path.dirname(os.path.abspath(__file__))
pytestmark = [pytest.mark.wpe_row_budget(300), requires("enable-ai"), needs("fact:ld-preload"),
              pytest.mark.skipif(gui_owner.is_sanitizer_build(WPE_BIN), reason="a sanitizer wants to be the first library")]

SPREAD = 8                                  # rows of the suite for each way to die
BY_HAND = os.environ.get("XWPE_TEST_KILL_STEPS", "")
ENDS = {"r": "changeset revert all failed=", "a": "changeset keep all", "c": "changeset commit"}
WAITS = "for your review"
BUILD_S = 60

HIS_CHANGED, HIS_GONE, HIS_OVER = "his line, not committed\n", "his second text, not committed\n", "under it, not committed\n"
HIS_LOOSE, MOVED = "his loose file\n", "the text that moves\n"
RUN_CHANGED, RUN_MADE = "the run's own line\n", "the run's new file\n"
HIS = (HIS_CHANGED, HIS_GONE, HIS_OVER, HIS_LOOSE, MOVED)
COMMAND = ("printf \"the run's own line\\n\" > changed.txt; printf \"the run's new file\\n\" > made.txt; mv gone.txt ../went; "
           "mv from.txt to.txt; ln -sfn made.txt link; mv loose.txt over.txt")


def _steps():
    if BY_HAND:
        first, _, last = BY_HAND.partition("-")
        return [pytest.param(n, id="step-%d" % n) for n in range(int(first), int(last or first) + 1)]
    return [pytest.param((i, SPREAD), id="%d-of-%d" % (i + 1, SPREAD)) for i in range(SPREAD)]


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
            self.arm.touch()
            if at:
                s.owned.expect_crash(signal.SIGKILL)
            self.press(key)
            done = lambda: ENDS[key] in ws.trace()
            assert wait_until(s, lambda: s.proc.poll() is not None or (not at and done()), 90, what="the end"), shown(s)
            self.arm.unlink()
            if not at:
                s._drain(0.5)
        return self.log.read_text().splitlines()

    def press(self, key):
        self.ws.answer(key)


def _place(which, key, tmp_path, make):
    """The step a row dies at.  The first row of a way counts the steps of a whole answer."""
    if key not in _counted:
        whole = make(tmp_path / "whole")
        _counted[key] = (len(whole.answer(key[0])), whole.texts())
    total, kept = _counted[key]
    assert total > 0, "the library counted nothing"
    at = which if isinstance(which, int) else 1 + which[0] * (total - 1) // (which[1] - 1)
    if at > total:
        pytest.skip("a whole answer has %d steps" % total)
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
    d = make(tmp_path / "dies")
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
        # Without git nothing holds where a link led, killed or not; with git the next start names it when it cannot tell.
        left_out = {"loose.txt"} | ({"link"} if not git or "link:1: [AI] changed, no copy" in said else set())
        assert {n: after.get(n) for n in d.before if n not in left_out} == \
            {n: t for n, t in d.before.items() if n not in left_out}, "%s\n%s" % (steps[-1], said)
