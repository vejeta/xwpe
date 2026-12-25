"""The editor is killed while the user's hooks run in a commit of the review, where there is no private copy.

The commit had made the run's new files known to git (`git add -N`).  When the hook then refuses, nobody was left to
take that back: ` A new.c` stayed in the index, and `git stash` refused to work.  The names are in the checkpoint's
folder, and the next start takes back what is still only an intent to add when he opens the review.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_commit_killed.py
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
from wpe_driver import wait_screen, wait_until

pytestmark = [requires("enable-ai"), needs("git"), pytest.mark.wpe_row_budget(300)]
NEW = ("new.c", "a name with \"quotes\" and blanks.c")
SCRIPT = "".join("TOOL write_file %s\nint x;\n@@END@@TURN@@" % name for name in ("old.txt", *NEW)) + "DONE ok"


class Killed(Ws):
    """A review is committed; the hook waits at a pipe of the row, and the editor is killed there."""

    def __init__(self, tmp_path, hook_ends):
        super().__init__(tmp_path, builtin=SCRIPT, XWPE_AI_CONTAIN_FORCE="no-bwrap")
        self.began, self.ended, self.goes_on = (tmp_path / n for n in ("began", "ended", "goes_on"))
        os.mkfifo(self.goes_on)
        hook = self.dir / ".git" / "hooks" / "pre-commit"
        hook.parent.mkdir(exist_ok=True)
        hook.write_text("#!/bin/sh\n: > '%s'\nread x < '%s'\n: > '%s'\nexit %d\n" % (self.began, self.goes_on, self.ended, hook_ends))
        hook.chmod(0o755)

    def status(self, *names):
        out = host_git.run(["status", "--porcelain", "--", *(names or NEW)], cwd=self.dir, check=True, capture_output=True, text=True)
        return sorted(line[:2] for line in out.stdout.splitlines())

    def dies_in_the_hook(self):
        s = self.s
        self.ask()
        self.owed()
        self.open_it()
        self.answer("c")
        assert wait_screen(s, "Commit message", 20), shown(s)
        s.key("all of it", delay=0.3)
        s.key("\r", delay=0.8)
        assert wait_screen(s, "hooks run at a commit", 60), shown(s)
        s._drain(1.6)                         # past the quiet second of the question
        s.key("y", delay=0.5)
        assert wait_until(s, self.began.exists, 60, what="the hook"), shown(s) + self.trace()[-1500:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None

    def hook_goes_on(self):
        """The hook and git end with nobody watching."""
        with open(self.goes_on, "w") as pipe:
            pipe.write("on\n")
        gui_owner.wait_for(lambda: self.ended.exists() and not (self.dir / ".git" / "index.lock").exists(), "git to end", 30)

    def left(self):
        at = self.top / "state" / "xwpe" / "checkpoints"
        return [d for d in at.iterdir() if (d / "added").exists()] if at.exists() else []


# @scenario SC-ai-commit-killed-01
@pytest.mark.parametrize("he_stages", [False, True], ids=["left-alone", "he-staged-one"])
def test_the_next_start_takes_back_what_a_killed_commit_had_marked(tmp_path, he_stages):
    ws = Killed(tmp_path, hook_ends=1)
    with ws.start():
        ws.dies_in_the_hook()
    ws.hook_goes_on()
    assert ws.status() == [" A", " A"], ws.status()
    if he_stages:
        ws.git("add", NEW[0])
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert wait_until(s, lambda: ws.status(NEW[1]) == ["??"], 30, what="the mark to go"), ws.status()
        assert ws.status(NEW[0]) == (["A "] if he_stages else ["??"]), ws.status()
        assert not ws.left(), "the names are still kept"


# @scenario SC-ai-commit-killed-04
@pytest.mark.parametrize("he_stages", [False, True], ids=["deleted", "staged-and-deleted"])
def test_the_mark_of_a_deleted_file_goes_and_staged_bytes_stay(tmp_path, he_stages):
    ws = Killed(tmp_path, hook_ends=1)
    with ws.start():
        ws.dies_in_the_hook()
    ws.hook_goes_on()
    if he_stages:
        ws.git("add", NEW[0])
    (ws.dir / NEW[0]).unlink()
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert wait_until(s, lambda: ws.status(NEW[1]) == ["??"], 30, what="the other mark to go"), ws.status()
        assert ws.status(NEW[0]) == (["AD"] if he_stages else []), ws.status()


# @scenario SC-ai-commit-killed-02
def test_while_the_hook_still_works_the_names_wait(tmp_path):
    """git holds the index: nothing is taken back and the pane says so; the next Alt-A O does it."""
    ws = Killed(tmp_path, hook_ends=1)
    with ws.start():
        ws.dies_in_the_hook()
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert ws.left(), "the names are gone while git still works"
        ws.answer("\033")
        ws.hook_goes_on()
        assert ws.status() == [" A", " A"], ws.status()
        s.open_question_by_key()
        ws.opens(count=2)
        assert wait_until(s, lambda: ws.status() == ["??", "??"], 30, what="the marks to go"), ws.status()


# @scenario SC-ai-commit-killed-03
def test_a_commit_that_was_made_after_all_stays_as_it_is(tmp_path):
    ws = Killed(tmp_path, hook_ends=0)
    with ws.start():
        ws.dies_in_the_hook()
    ws.hook_goes_on()

    def subject():
        return host_git.run(["log", "-1", "--format=%s"], cwd=ws.dir, check=True, capture_output=True, text=True).stdout.strip()
    gui_owner.wait_for(lambda: subject() == "all of it", "the commit", 30)
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert wait_until(s, lambda: not ws.left(), 30, what="the names to go")
        assert ws.status() == [], ws.status()
