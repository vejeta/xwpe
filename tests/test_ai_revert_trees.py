"""r gives back a whole tree, whatever the run removed in it, made in it, and closed.

Each row makes a tree four folders deep with read-only and private folders and files, commits it, and lets the run do
random things to it: remove files and folders, rewrite, make new ones, and close what is left.  After r the tree is
compared with the one before the run: every name, every text, every mode.  The seed is in the row's name, so a red one
is the same tree again.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_trees.py
"""
import os
import random
import signal
import stat

import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from seen_premise import BIRTHS, proves_age
from test_ai_host_review_turn import shown
from test_ai_review_kept import Ws
from wpe_driver import pane_text_with_history,wait_screen, wait_until

pytestmark = [requires("enable-ai"), needs("git"), pytest.mark.wpe_row_budget(300),
              pytest.mark.skipif(os.getuid() == 0, reason="root enters and writes every folder")]
DEPTH = 4
HIS_FOLDERS = ("555", "700", "755")
HIS_FILES = ("444", "600", "644", "755")
LEFT_FOLDERS = ("000", "111", "555", "700", "755")
LEFT_FILES = ("000", "444", "644", "755")


class Tree:
    """What the user has: {name: (mode, text or None for a folder)}, and the script of the run."""

    def __init__(self, seed):
        self.rng = random.Random(seed)
        self.was = {}
        self._grow("t", 1)
        self.script = self._mess()

    def _grow(self, folder, depth):
        rng = self.rng
        self.was[folder] = (rng.choice(HIS_FOLDERS), None)
        for i in range(rng.randint(1, 3)):
            self.was["%s/f%d.txt" % (folder, i)] = (rng.choice(HIS_FILES), "his %s %d\n" % (folder, i))
        for i in range(rng.randint(1, 2) if depth < DEPTH else 0):
            self._grow("%s/d%d" % (folder, i), depth + 1)

    def _mess(self):
        rng, now = self.rng, dict(self.was)
        lines, made, left = ["chmod -R u+rwx t"], [], {}

        def folders():
            return [n for n in now if now[n][1] is None]
        for i in range(rng.randint(3, 8)):
            what = rng.choice(("rm", "rm", "rm -r", "write", "make", "make in a new folder"))
            files = [n for n in now if now[n][1] is not None]
            inner = [n for n in folders() if n != "t"]
            if what == "rm" and files:
                name = rng.choice(files)
                lines.append("rm -f %s" % name)
                del now[name]
            elif what == "rm -r" and inner:
                name = rng.choice(inner)
                lines.append("rm -rf %s" % name)
                now = {n: v for n, v in now.items() if n != name and not n.startswith(name + "/")}
                made = [n for n in made if not n.startswith(name + "/")]
            elif what == "write" and files:
                lines.append("echo run %d > %s" % (i, rng.choice(files)))
            elif what == "make":
                made.append("%s/made%d.txt" % (rng.choice(folders()), i))
                lines.append("echo made > %s" % made[-1])
            elif what == "make in a new folder":
                name = "%s/new%d" % (rng.choice(folders()), i)
                made += [name, name + "/made.txt"]
                lines.append("mkdir %s; echo made > %s/made.txt" % (name, name))
        for name in sorted(now, reverse=True):          # what is in a folder before the folder
            if rng.random() < 0.6:
                left[name] = rng.choice(LEFT_FOLDERS if now[name][1] is None else LEFT_FILES)
                lines.append("chmod %s %s" % (left[name], name))
        shut = [n for n in left if now[n][1] is None and left[n] in ("000", "111")]
        self.unseen = {n for n in made if any(n.startswith(top + "/") for top in shut)}
        return "\n".join(lines) + "\n"

    def plant(self, top):
        for name, (_, text) in self.was.items():
            if text is None:
                (top / name).mkdir()
            else:
                (top / name).write_text(text)

    def set_modes(self, top):
        for name in sorted(self.was, reverse=True):
            (top / name).chmod(int(self.was[name][0], 8))

    @staticmethod
    def seen(top):
        """The tree as it is; what cannot be entered or read is said so."""
        out = {}

        def look(name):
            mode = os.lstat(top / name).st_mode
            text = None
            try:
                if stat.S_ISDIR(mode):
                    inner = os.listdir(top / name)
                else:
                    inner, text = [], (top / name).read_text()
            except PermissionError:
                inner, text = [], "(closed)"
            out[name] = ("%03o" % stat.S_IMODE(mode), text)
            for leaf in inner:
                try:
                    look(name + "/" + leaf)
                except PermissionError:
                    out[name + "/" + leaf] = ("?", "(closed)")
        look("t")
        return out


def _open_all(top):
    """pytest has to take the folder away."""
    for folder, inner, _ in os.walk(top):
        for name in inner:
            if not os.path.islink(os.path.join(folder, name)):
                os.chmod(os.path.join(folder, name), 0o755)


def _workspace(tmp_path, tree):
    ws = Ws(tmp_path, builtin="TOOL run_command sh mess.sh@@TURN@@DONE ok")
    tree.plant(ws.dir)
    (ws.dir / "mess.sh").write_text(tree.script)
    ws.commit("t", "mess.sh")
    tree.set_modes(ws.dir)
    assert not _differs(tree.was, tree.seen(ws.dir))
    return ws


def _differs(was, now):
    return "\n".join("%-28s was %r, is %r" % (n, was.get(n), now.get(n))
                     for n in sorted(set(was) | set(now)) if was.get(n) != now.get(n))


def _differs_but_for_the_unseen(tree, ws):
    """The tree against the one before the run.  What the run made in a folder it closed had no row: it is there still."""
    now = tree.seen(ws.dir)
    gone = sorted(n for n in tree.unseen if n not in now)
    return "\n".join(["%s was taken away, and no row had named it" % n for n in gone] +
                     [_differs(tree.was, {n: v for n, v in now.items() if n not in tree.unseen})]).strip()


def _owed_lists(ws):
    at = ws.top / "state" / "xwpe" / "checkpoints"
    return [d for d in at.iterdir() if (d / "ways").exists()] if at.exists() else []


# @scenario SC-ai-revert-tree-01
@pytest.mark.parametrize("seed", range(12))
def test_r_gives_back_the_whole_tree(tmp_path, seed):
    tree = Tree(seed)
    ws = _workspace(tmp_path, tree)
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            ws.open_it()
            ws.answer("r")
            assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 90, what="the revert"), shown(s)
            differs = _differs_but_for_the_unseen(tree, ws)
            assert not differs, "seed %d\n%s\n%s%s" % (seed, differs, tree.script, shown(s))
            assert wait_screen(s, "reverted; " if tree.unseen else "ALL changes reverted", 20), shown(s)
            assert not _owed_lists(ws), "the list of the opened folders is still there"
    finally:
        _open_all(ws.dir)


# @scenario SC-ai-revert-tree-02
@pytest.mark.parametrize("seed", (0, 2, 12, 15))      # 2 closes a file it rewrote, 12 and 15 remove whole folders
def test_the_way_back_and_back_again_give_whole_trees(tmp_path, seed):
    tree = Tree(100 + seed)
    ws = _workspace(tmp_path, tree)
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            ran = tree.seen(ws.dir)
            ws.open_it()
            ws.answer("r")
            for turn, (want, words) in enumerate(((tree.was, "ALL"), (ran, "brought back"), (tree.was, "ALL")), 1):
                assert wait_until(s, lambda: ws.trace().count("changeset revert all failed=") >= turn, 90, what="r %d" % turn), shown(s)
                differs = _differs_but_for_the_unseen(tree, ws) if want is tree.was else _differs(want, tree.seen(ws.dir))
                assert not differs, "turn %d\n%s\n%s%s" % (turn, differs, tree.script, shown(s))
                if turn == 3:
                    break
                reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
                s.open_question_by_key()
                ws.opens(count=reviews + 1)
                ws.answer("r")
    finally:
        _open_all(ws.dir)


# @scenario SC-ai-revert-tree-04
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("his", [False, True], ids=["the-runs-only", "his-file-in-it"])
def test_the_folders_the_run_made_go_with_their_files(tmp_path, git, his):
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command mkdir -p x/y/z; echo new > x/y/z/new.txt@@TURN@@DONE ok")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        if his:
            (ws.dir / "x" / "his.txt").write_text("mine\n")
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        assert not (ws.dir / "x" / "y").exists(), shown(s)
        assert (ws.dir / "x").exists() == his, shown(s)
        if his:
            assert (ws.dir / "x" / "his.txt").read_text() == "mine\n"
        else:
            assert wait_screen(s, "ALL changes reverted", 20), shown(s)


RUNS_FOLDERS = {"with a file": "mkdir -p x/y; echo n > x/y/a.txt",
                "an empty one in it": "mkdir -p x/y/z; echo n > x/y/a.txt",
                "empty ones only": "mkdir -p x/y; echo run > b.txt"}


# @scenario SC-ai-revert-tree-06
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("start", ["same", "next"])
@pytest.mark.parametrize("his", [False, True], ids=["the-runs-only", "his-empty-one-in-it"])
@pytest.mark.parametrize("run", RUNS_FOLDERS)
def test_no_empty_folder_of_the_run_stays_behind_all(tmp_path, run, his, start, git):
    """r takes the run's folders away, also at the next start; one that holds something of his stays and is named."""
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command %s@@TURN@@DONE ok" % RUNS_FOLDERS[run])
    (ws.dir / "b.txt").write_text("before\n")
    if git:
        ws.commit("b.txt")

    def r(s, turn=1):
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: ws.trace().count("changeset revert all failed=") >= turn, 60, what="the revert"), shown(s)

    def checked(s):
        assert (ws.dir / "b.txt").read_text() == "before\n", shown(s)
        assert (ws.dir / "x").exists() == his, shown(s)
        if his:
            assert (ws.dir / "x" / "y" / "his").is_dir() and wait_screen(s, "1 kept (the pane", 20), shown(s)
        else:
            assert wait_screen(s, "ALL changes reverted", 20), shown(s)

    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 60, what="the list on disk"), ws.trace()[-800:]
        if his:
            (ws.dir / "x" / "y" / "his").mkdir()
        if start == "same":
            r(s)
            checked(s)
        else:
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(30) is not None
    if start == "next":
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30), shown(s)
            r(s)
            checked(s)


# @scenario SC-ai-revert-tree-07
def test_the_way_back_makes_the_empty_folders_again(tmp_path):
    ws = Ws(tmp_path, builtin="TOOL run_command mkdir -p x/y/z; echo run > b.txt@@TURN@@DONE ok")
    (ws.dir / "b.txt").write_text("before\n")
    ws.commit("b.txt")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        for turn, there in ((1, False), (2, True), (3, False)):
            ws.answer("r")
            assert wait_until(s, lambda: ws.trace().count("changeset revert all failed=") >= turn, 60, what="r %d" % turn), shown(s)
            assert (ws.dir / "x" / "y" / "z").is_dir() == there and (ws.dir / "x").exists() == there, shown(s)
            if turn < 3:
                reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
                s.open_question_by_key()
                ws.opens(count=reviews + 1)


# @scenario SC-ai-revert-tree-11
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_an_empty_folder_he_made_while_the_run_worked_is_named_when_r_takes_it(tmp_path, git):
    """Nobody can tell whose an empty folder is: r takes it and says its name, and the way back brings it again."""
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command echo run > b.txt; read x < go@@TURN@@DONE ok")
    (ws.dir / "b.txt").write_text("before\n")
    if git:
        ws.commit("b.txt")
    os.mkfifo(ws.dir / "go")
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: (ws.dir / "b.txt").read_text() == "run\n", 60, what="the run"), shown(s)
        (ws.dir / "his").mkdir()
        (ws.dir / "go").write_text("\n")
        ws.owed()
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="r"), shown(s)
        assert not (ws.dir / "his").exists(), shown(s)
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        ws.answer("r")
        assert wait_until(s, lambda: (ws.dir / "his").is_dir(), 60, what="the way back"), shown(s)
        said = pane_text_with_history(s, ["Took away the empty folder his."])     # it pages the pane, so it is last
        assert "Took away the empty folder his." in said, said


# @scenario SC-ai-revert-tree-12
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("birth", list(BIRTHS))
def test_beside_a_closed_folder_of_his_no_folder_of_the_run_is_passed_over(tmp_path, birth, git):
    """A folder he keeps closed leaves no whole list of the old ones: a time of birth that only the kernel sets tells
    the run's.  Where there is none, or its owner can set it, nothing tells: the folder stays and the last line does
    not say ALL."""
    told = proves_age(tmp_path, BIRTHS[birth])
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command mkdir made; echo run > b.txt@@TURN@@DONE ok", **BIRTHS[birth])
    (ws.dir / "b.txt").write_text("before\n")
    if git:
        ws.commit("b.txt")
    (ws.dir / "shut").mkdir(mode=0)
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            ws.open_it()
            ws.answer("r")
            assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="r"), shown(s)
            assert wait_screen(s, "reverted", 20), shown(s)
            assert (ws.dir / "b.txt").read_text() == "before\n", shown(s)
            assert (ws.dir / "made").exists() == (not told), shown(s)
            assert "ALL changes" not in s.text(), shown(s)
            said = "\n".join(pane_text_with_history(s, ["Not every folder could be reached or dated"]))      # pages, so last
            assert "Not every folder could be reached or dated" in said, said
    finally:
        (ws.dir / "shut").chmod(0o700)


# @scenario SC-ai-revert-tree-13
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("command", ["mv hers theirs", "rmdir hers"], ids=["moved", "removed"])
def test_an_empty_folder_the_run_moved_or_removed_is_there_again_after_r(tmp_path, command, git):
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command %s; echo run > b.txt@@TURN@@DONE ok" % command)
    (ws.dir / "b.txt").write_text("before\n")
    if git:
        ws.commit("b.txt")
    (ws.dir / "hers").mkdir()
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="r"), shown(s)
        assert wait_screen(s, "reverted", 20), shown(s)
        assert (ws.dir / "hers").is_dir() and not (ws.dir / "theirs").exists(), shown(s)


# @scenario SC-ai-revert-tree-08
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_after_a_kill_in_the_middle_an_empty_folder_that_may_be_his_stays(tmp_path, git):
    """No list was made: a folder he had is not taken for the run's, and a new empty one is not taken away unasked."""
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command mkdir -p x/y; echo run > b.txt; read x < go@@TURN@@DONE ok")
    (ws.dir / "b.txt").write_text("before\n")
    os.mkfifo(ws.dir / "go")
    (ws.dir / "old").mkdir()
    if git:
        ws.commit("b.txt")
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, lambda: (ws.dir / "b.txt").read_text() == "run\n", 60, what="the command's work"), shown(s)
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    with ws.start() as s:
        assert wait_screen(s, "ended while the assistant worked", 40), shown(s)
        ws.open_it()
        lists = [d / "review" for d in (ws.top / "state" / "xwpe" / "checkpoints").iterdir() if (d / "review").exists()]
        named = "".join(p.read_text() for p in lists)
        assert "\nFOLDER %s\n" % (ws.dir / "x" / "y") in named and "/old\n" not in named, named
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        assert (ws.dir / "x" / "y").is_dir() and (ws.dir / "old").is_dir(), shown(s)
        assert "ALL changes reverted" not in shown(s)


# @scenario SC-ai-revert-tree-20
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_the_editors_own_folders_are_none_of_the_run_where_the_workspace_is_his_home(tmp_path, git):
    """The editor makes its state folder in his home as the run starts.  r gives all back and speaks of none of it."""
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command mkdir x; echo n > x/a.txt@@TURN@@DONE ok")
    ws.env["XDG_STATE_HOME"] = str(ws.dir / ".local" / "state")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset left after the revert files=" in ws.trace(), 60, what="the revert"), shown(s)
        assert wait_screen(s, "ALL changes reverted", 20), shown(s)
        assert "Not put back" not in "\n".join(pane_text_with_history(s, ["DONE ok"])), shown(s)
        assert (ws.dir / ".local" / "state" / "xwpe").is_dir() and not (ws.dir / "x").exists()


# @scenario SC-ai-revert-tree-05
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_an_empty_folder_of_his_in_one_of_the_runs_is_named(tmp_path, git):
    """No review can show an empty folder, so the last line counts the folder that stays for it, once, and each r again."""
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command mkdir -p x/y; echo n > x/y/a.txt; echo n > x/y/b.txt; echo n > x/c.txt@@TURN@@DONE ok")
    said = "Not put back: %s still has what the run left, or a later change." % (ws.dir / "x" / "y")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        (ws.dir / "x" / "y" / "his").mkdir()
        ws.open_it()
        for turn in (1, 2, 3):
            ws.answer("r")
            assert wait_until(s, lambda: ws.trace().count("changeset revert all failed=") >= turn, 60, what="r %d" % turn), shown(s)
            assert (ws.dir / "x" / "y" / "his").is_dir() and (ws.dir / "x" / "c.txt").exists() == (turn == 2), shown(s)
            if turn != 2:
                assert wait_screen(s, "reverted; 1 kept (the pane", 20), shown(s)
                assert said in " ".join("\n".join(pane_text_with_history(s, [said])).split()), shown(s)
            if turn < 3:
                reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
                s.open_question_by_key()
                ws.opens(count=reviews + 1)
        (ws.dir / "x" / "y" / "his").rmdir()


# @scenario SC-ai-revert-tree-03
def test_an_editor_killed_in_a_revert_leaves_the_next_one_what_the_folders_are_owed(tmp_path):
    """The kill stands between two files: here it is the state such an editor leaves, a folder open for the revert and
    the line that says what it is owed.  Alt-A O gives the folder its bits; one he changed himself since stays."""
    ws = Ws(tmp_path, builtin="TOOL run_command echo run > b.txt@@TURN@@DONE ok")
    for name in ("private", "his"):
        (ws.dir / name).mkdir()
        (ws.dir / name / "in.txt").write_text("in\n")
    (ws.dir / "b.txt").write_text("b\n")
    ws.commit("b.txt", "private", "his")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    at = ws.top / "state" / "xwpe" / "checkpoints"
    folder = [d for d in at.iterdir() if (d / "review").exists()]
    assert len(folder) == 1, folder
    lines = "".join("w %d %d %s\n" % (0o755, 0o500, ws.dir / name) for name in ("private", "his"))
    (folder[0] / "ways").write_text(lines)
    (folder[0] / "ways").chmod(0o600)         # as the editor makes it: one that others may write to is not read
    (ws.dir / "private").chmod(0o755)
    (ws.dir / "his").chmod(0o711)
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert stat.S_IMODE((ws.dir / "private").stat().st_mode) == 0o500, shown(s)
        assert stat.S_IMODE((ws.dir / "his").stat().st_mode) == 0o711, shown(s)
        assert not _owed_lists(ws), "what was owed is still there"
    (ws.dir / "private").chmod(0o755)
