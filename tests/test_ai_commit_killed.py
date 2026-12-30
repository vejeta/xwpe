"""The editor is killed while the user's hooks run in a commit of the review, where there is no private copy.

The commit had made the run's new files known to git (`git add -N`).  When the hook then refuses, nobody was left to
take that back: ` A new.c` stayed in the index, and a stash refused to work.  The names are in the checkpoint's
folder, and the next start takes back what is still only an intent to add when he opens the review.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_commit_killed.py
"""
import contextlib
import os
import shutil
import signal

import pytest

import gui_owner
import host_git
from build_config import requires
from host_tools import needs
from test_ai_host_review_turn import shown
from test_ai_review_kept import Ws
from wpe_driver import ALT, wait_box_keys, wait_screen, wait_until

pytestmark = [requires("enable-ai"), needs("git"), pytest.mark.wpe_row_budget(300)]
NEW = ("new.c", "a name with \"quotes\" and blanks.c")
SCRIPT = "".join("TOOL write_file %s\nint x;\n@@END@@TURN@@" % name for name in ("old.txt", *NEW)) + "DONE ok"


class Killed(Ws):
    """A review is committed; the hook waits at a pipe of the row, and the editor is killed there."""

    def __init__(self, tmp_path):
        super().__init__(tmp_path, builtin=SCRIPT, XWPE_AI_CONTAIN_FORCE="no-bwrap")
        self.began, self.ended, goes_on = (tmp_path / n for n in ("began", "ended", "goes_on"))
        self.lock = self.dir / ".git" / "index.lock"
        os.mkfifo(goes_on)
        hook = self.dir / ".git" / "hooks" / "pre-commit"
        hook.parent.mkdir(exist_ok=True)
        hook.write_text("#!/bin/sh\n: > '%s'\nread x < '%s'\n: > '%s'\nexit 1\n" % (self.began, goes_on, self.ended))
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
        wait_box_keys(s, self.ai, gui_owner.box_settled("commit-hooks-on-your-files"), 60)
        s.key("y", delay=0.5)
        assert wait_until(s, self.began.exists, 60, what="the hook"), shown(s) + self.trace()[-1500:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
        # What the editor ran ends with it, however it ended: git takes its lock away and commits nothing.
        keeper = "\n".join(line for line in self.trace().splitlines() if "keeper" in line)
        gui_owner.wait_for(lambda: not self.lock.exists(), "git to end\n" + keeper, 30)
        assert not self.ended.exists(), "the hook went on without its editor"

    @contextlib.contextmanager
    def his_git_at_work(self):
        """A git of his own holds the index, as one in another terminal does."""
        self.lock.touch(exist_ok=False)
        try:
            yield
        finally:
            self.lock.unlink()

    def left(self):
        at = self.top / "state" / "xwpe" / "checkpoints"
        return [d for d in at.iterdir() if (d / "added").exists()] if at.exists() else []


# @scenario SC-ai-commit-killed-01
@pytest.mark.parametrize("he_stages", [False, True], ids=["left-alone", "he-staged-one"])
def test_the_next_start_takes_back_what_a_killed_commit_had_marked(tmp_path, he_stages):
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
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
@pytest.mark.parametrize("he_stages", ["", "as-it-is", "empty"],
                         ids=["deleted", "staged-and-deleted", "staged-empty-and-deleted"])
def test_the_mark_of_a_deleted_file_goes_and_staged_bytes_stay(tmp_path, he_stages):
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    if he_stages:
        if he_stages == "empty":
            (ws.dir / NEW[0]).write_text("")
        ws.git("add", NEW[0])
    (ws.dir / NEW[0]).unlink()
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert wait_until(s, lambda: ws.status(NEW[1]) == ["??"], 30, what="the other mark to go"), ws.status()
        assert ws.status(NEW[0]) == (["AD"] if he_stages else []), ws.status()


# @scenario SC-ai-commit-killed-02
def test_while_a_git_holds_the_index_the_names_wait(tmp_path):
    """git holds the index: nothing is taken back and the pane says so; the next Alt-A O does it."""
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    held = ws.his_git_at_work()
    held.__enter__()
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert ws.left(), "the names are gone while git still works"
        ws.answer("\033")
        held.__exit__(None, None, None)
        assert ws.status() == [" A", " A"], ws.status()
        s.open_question_by_key()
        ws.opens(count=2)
        assert wait_until(s, lambda: ws.status() == ["??", "??"], 30, what="the marks to go"), ws.status()


# @scenario SC-ai-commit-killed-09
@pytest.mark.parametrize("answer", ["a", "r", "\033"], ids=["keep", "revert", "later"])
def test_an_answer_given_while_a_git_holds_the_index_keeps_the_names(tmp_path, answer):
    """git holds the index while he answers the review: the list of the marks outlives the answer, and the next
    start takes them back."""
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    with ws.his_git_at_work(), ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        ws.answer(answer)
        assert wait_until(s, lambda: "changeset kept" in ws.trace() or ws.left(), 30), ws.trace()[-1500:]
        s._drain(2.0)
        assert ws.left(), "the only list of the marks is gone"
        s.key("\033x", delay=1.0)
        assert s.ended_within(30) is not None, shown(s)
    assert ws.left(), "the only list of the marks is gone at the quit"
    with ws.start() as s:
        assert wait_until(s, lambda: marks_in(ws.dir).count(" A") == 0, 60, what="the marks to go"), ws.status()
        assert wait_until(s, lambda: not ws.left(), 30, what="the names to go")


# @scenario SC-ai-commit-killed-05
def test_the_marks_go_at_the_next_start_though_he_never_opens_the_review(tmp_path):
    """His index is as it was before the commit without an act of his."""
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        assert wait_until(s, lambda: ws.status() == ["??", "??"], 30, what="the marks to go"), ws.status()
        assert not ws.left(), "the names are still kept"


def marks_in(folder):
    out = host_git.run(["status", "--porcelain", "--", *NEW], cwd=folder, check=True, capture_output=True, text=True)
    return sorted(line[:2] for line in out.stdout.splitlines())


def answers_runs_with_drop(ws, elsewhere):
    """In another project he types /runs and answers N at the question about the killed editor's run."""
    elsewhere.mkdir()
    (elsewhere / "t.c").write_text("int a;\n")
    ws.dir = elsewhere
    s = ws.start()
    s.key(ALT.AI, delay=0.5)
    s.key("a", delay=0.8)
    assert wait_screen(s, "nothing is removed by", 30), shown(s)
    s.key("/runs", delay=0.3)
    s.key("\r", delay=1.0)
    assert wait_screen(s, "removes the copies", 30), shown(s)       # the box breaks its words by the path's length
    s._drain(1.6)                             # past the quiet second of the question
    s.key("n", delay=1.0)
    return s


# @scenario SC-ai-commit-killed-07
def test_when_git_cannot_take_the_marks_back_the_names_are_kept(tmp_path):
    """An index git cannot read: nothing is mended, so the only list of the marks stays for a later time."""
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    index = ws.dir / ".git" / "index"
    good = index.read_bytes()
    index.write_bytes(b"not an index")
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        assert wait_screen(s, "did not take that back", 30), shown(s)
        assert ws.left(), "the only list of the marks is gone"
    index.write_bytes(good)


# @scenario SC-ai-commit-killed-08
@pytest.mark.parametrize("gone", ["repository", "folder", "end-of-the-list"])
def test_the_run_of_a_project_that_is_no_repository_any_more_is_dropped(tmp_path, gone):
    """Nothing is left to mend, or nothing says what: the drop goes on."""
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    if gone == "repository":
        shutil.rmtree(ws.dir / ".git")
    elif gone == "folder":
        shutil.rmtree(ws.dir)
    else:
        names = ws.left()[0] / "added"
        names.write_bytes(names.read_bytes()[:-1])
    with answers_runs_with_drop(ws, tmp_path / "elsewhere") as s:
        assert wait_screen(s, "1 dropped", 30), shown(s)
        assert not ws.left(), "the run is still there"


# @scenario SC-ai-commit-killed-06
@pytest.mark.parametrize("index_free", [True, False], ids=["index-free", "a-git-holds-it"])
def test_dropping_the_run_takes_back_the_marks_first(tmp_path, index_free):
    """/runs drops the copies, and with them the only list of what was marked: the marks go first.  While git
    holds the index they cannot, so the run stays and the pane says why."""
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    mine = ws.dir
    git = contextlib.nullcontext() if index_free else ws.his_git_at_work()
    with git, answers_runs_with_drop(ws, tmp_path / "elsewhere") as s:
        wanted = "1 dropped" if index_free else "not removed, its new files are still marked"
        assert wait_screen(s, wanted, 30), shown(s)
        if index_free:
            assert wait_until(s, lambda: marks_in(mine) == ["??", "??"], 30, what="the marks to go"), marks_in(mine)
            assert not ws.left(), "the run is still there"
        else:
            assert ws.left(), "the only list of the marks is gone"


def test_git_ends_with_the_editor_where_the_system_does_not_name_its_program(tmp_path):
    """macOS and OpenBSD have no /proc/self/exe.  An editor run from the folder it was built in found no helper there,
    so nobody ended git when the editor was killed, and the lock stayed on his index."""
    ws = Killed(tmp_path)
    ws.env["XWPE_TEST_FAULT"] = "contain-no-self-exe:1"
    with ws.start():
        ws.dies_in_the_hook()


# @scenario SC-ai-commit-killed-03
def test_a_commit_he_made_himself_meanwhile_stays_as_it_is(tmp_path):
    ws = Killed(tmp_path)
    with ws.start():
        ws.dies_in_the_hook()
    (ws.dir / ".git" / "hooks" / "pre-commit").unlink()        # it waits for a word no row sends
    ws.commit("old.txt", *NEW)
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert wait_until(s, lambda: not ws.left(), 30, what="the names to go")
        assert ws.status() == [], ws.status()
